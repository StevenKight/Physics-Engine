/**
 * @file gravity_gpu.cu
 * @brief CUDA kernels and wrappers for bodies kept in GPU memory.
 *
 * The gravity kernel evaluates the same formula as the matrix version in
 * gravity.c, but each thread sums one row directly instead of building N×N
 * intermediates, so memory is O(N).
 *
 * @author Steven Kight
 * @date 2026-12-18
 */

#include "gravity_gpu.h"

#include <cuda_runtime.h>
#include <stdlib.h>

// Arrays of `count` doubles packed back to back in one buffer.
enum { MASS, PX, PY, PZ, VX, VY, VZ, AX, AY, AZ, FIELDS };

// Fastest of 16, 32, 64 and 128 on an RTX 3070 for N up to 8192.
static const int BLOCK_SIZE = 32;

struct GpuBodies {
    int count;
    double *host; // staging buffer, same layout as dev
    double *dev;
};

/**
 * a_i = G · Σ_j m_j · (p_j − p_i) / r³, with 1 added to r² on the diagonal
 * (r²_safe = r² + I) so the self term is zero instead of 0/0.
 */
__global__ void gravity_kernel(double *b, int n) {
    const double g = 6.67430e-11;
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n)
        return;

    const double *m = b + MASS * n;
    const double *x = b + PX * n, *y = b + PY * n, *z = b + PZ * n;
    const double xi = x[i], yi = y[i], zi = z[i];
    double ax = 0.0, ay = 0.0, az = 0.0;

    for (int j = 0; j < n; j++) {
        const double dx = x[j] - xi, dy = y[j] - yi, dz = z[j] - zi;
        const double r2 = dx * dx + dy * dy + dz * dz + (i == j ? 1.0 : 0.0);
        const double inv_r = rsqrt(r2);
        const double s = m[j] * inv_r * inv_r * inv_r;
        ax += s * dx;
        ay += s * dy;
        az += s * dz;
    }

    b[AX * n + i] = g * ax;
    b[AY * n + i] = g * ay;
    b[AZ * n + i] = g * az;
}

/** Half-step velocity, then move if @p drift. See object_update_position() and
 * object_update_velocity(). */
__global__ void kick_kernel(double *b, int n, double dt, bool drift) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n)
        return;

    for (int axis = 0; axis < 3; axis++) {
        double *v = b + (VX + axis) * n + i;
        *v += b[(AX + axis) * n + i] * (0.5 * dt);
        if (drift)
            b[(PX + axis) * n + i] += *v * dt;
    }
}

static int blocks(int n) { return (n + BLOCK_SIZE - 1) / BLOCK_SIZE; }

// Peek, not Get: a failure stays visible to later calls on the same bodies.
static bool ok(void) { return cudaPeekAtLastError() == cudaSuccess; }

extern "C" GpuBodies *gpu_bodies_create(int count) {
    cudaGetLastError(); // drop errors left over from unrelated calls

    GpuBodies *b = (GpuBodies *)calloc(1, sizeof(GpuBodies));
    if (!b)
        return NULL;
    const size_t bytes = (size_t)count * FIELDS * sizeof(double);
    b->count = count;
    b->host = (double *)malloc(bytes);
    if (!b->host || cudaMalloc((void **)&b->dev, bytes) != cudaSuccess) {
        free(b->host);
        free(b);
        return NULL;
    }
    return b;
}

extern "C" void gpu_bodies_destroy(GpuBodies *b) {
    if (!b)
        return;
    cudaFree(b->dev);
    free(b->host);
    free(b);
}

static void pack(double *h, int n, int i, int field, Vec3 v) {
    h[field * n + i] = v.x;
    h[(field + 1) * n + i] = v.y;
    h[(field + 2) * n + i] = v.z;
}

static Vec3 unpack(const double *h, int n, int i, int field) {
    Vec3 v = {h[field * n + i], h[(field + 1) * n + i], h[(field + 2) * n + i]};
    return v;
}

extern "C" bool gpu_bodies_upload(GpuBodies *b, const PhysicsObject *objects) {
    const int n = b->count;
    for (int i = 0; i < n; i++) {
        b->host[MASS * n + i] = objects[i].mass;
        pack(b->host, n, i, PX, objects[i].position);
        pack(b->host, n, i, VX, objects[i].velocity);
        pack(b->host, n, i, AX, objects[i].acceleration);
    }
    return cudaMemcpy(b->dev, b->host, (size_t)n * FIELDS * sizeof(double),
                      cudaMemcpyHostToDevice) == cudaSuccess;
}

extern "C" bool gpu_bodies_download(GpuBodies *b, PhysicsObject *objects) {
    const int n = b->count;
    // Mass never changes, so start after it.
    if (cudaMemcpy(b->host + n, b->dev + n,
                   (size_t)n * (FIELDS - 1) * sizeof(double),
                   cudaMemcpyDeviceToHost) != cudaSuccess)
        return false;
    for (int i = 0; i < n; i++) {
        objects[i].position = unpack(b->host, n, i, PX);
        objects[i].velocity = unpack(b->host, n, i, VX);
        objects[i].acceleration = unpack(b->host, n, i, AX);
    }
    return true;
}

extern "C" bool gpu_bodies_gravity(GpuBodies *b) {
    gravity_kernel<<<blocks(b->count), BLOCK_SIZE>>>(b->dev, b->count);
    return ok();
}

extern "C" bool gpu_bodies_step(GpuBodies *b, double time_step) {
    const int n = b->count;
    kick_kernel<<<blocks(n), BLOCK_SIZE>>>(b->dev, n, time_step, true);
    gravity_kernel<<<blocks(n), BLOCK_SIZE>>>(b->dev, n);
    kick_kernel<<<blocks(n), BLOCK_SIZE>>>(b->dev, n, time_step, false);
    return ok();
}

extern "C" bool newtonian_gravity_gpu(const PhysicsObject *objects, int count,
                                      Vec3 *forces_out) {
    GpuBodies *b = gpu_bodies_create(count);
    const size_t n = count;
    bool done =
        b && gpu_bodies_upload(b, objects) && gpu_bodies_gravity(b) &&
        cudaMemcpy(b->host + AX * n, b->dev + AX * n, 3 * n * sizeof(double),
                   cudaMemcpyDeviceToHost) == cudaSuccess;
    for (int i = 0; done && i < count; i++)
        forces_out[i] =
            vec3_scale(unpack(b->host, count, i, AX), objects[i].mass);
    gpu_bodies_destroy(b);
    return done;
}
