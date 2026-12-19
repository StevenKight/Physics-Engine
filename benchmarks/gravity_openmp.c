/**
 * @file gravity_openmp.c
 * @brief Multithreaded CPU gravity, the baseline for the CUDA speedup.
 *
 * Replaces gravity.c in bench_openmp. It sums the same formula as the CUDA
 * kernel (gravity_gpu.cu), with one thread per block of bodies and SIMD over
 * the inner loop, so the comparison is the same algorithm on both processors.
 *
 * @author Steven Kight
 * @date 2026-12-18
 */

#include "forces/gravity.h"

#include <math.h>
#include <stdlib.h>

bool gravity_use_gpu(int count) {
    (void)count;
    return false;
}

void newtonian_gravity(const PhysicsObject *objects, int count,
                       Vec3 *forces_out) {
    const double g = 6.67430e-11;
    const size_t n = count;
    double *m = malloc(4 * n * sizeof(double));
    double *x = m + n, *y = x + n, *z = y + n;
    for (int i = 0; i < count; i++) {
        m[i] = objects[i].mass;
        x[i] = objects[i].position.x;
        y[i] = objects[i].position.y;
        z[i] = objects[i].position.z;
    }

#pragma omp parallel for schedule(static)
    for (int i = 0; i < count; i++) {
        const double xi = x[i], yi = y[i], zi = z[i];
        double ax = 0.0, ay = 0.0, az = 0.0;
#pragma omp simd reduction(+ : ax, ay, az)
        for (int j = 0; j < count; j++) {
            const double dx = x[j] - xi, dy = y[j] - yi, dz = z[j] - zi;
            const double r2 =
                dx * dx + dy * dy + dz * dz + (i == j ? 1.0 : 0.0);
            const double s = m[j] / (r2 * sqrt(r2));
            ax += s * dx;
            ay += s * dy;
            az += s * dz;
        }
        forces_out[i] = vec3_scale((Vec3){ax, ay, az}, g * m[i]);
    }
    free(m);
}
