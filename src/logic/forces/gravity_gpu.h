/**
 * @file gravity_gpu.h
 * @brief Bodies that live on the GPU for a whole simulation run.
 *
 * Mass, position, velocity and acceleration are uploaded once and stay in GPU
 * memory. Gravity and the Velocity Verlet step run on them in place, so the
 * host only copies data back when it needs it (output or collisions).
 *
 * Every function returning bool returns false if CUDA reported an error; the
 * host copy of the bodies is then untouched and the caller can carry on with
 * the CPU backend.
 *
 * @author Steven Kight
 * @date 2026-12-18
 */

#ifndef GRAVITY_GPU_H
#define GRAVITY_GPU_H

#include "../../models/object.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Opaque handle to a set of bodies in GPU memory. */
typedef struct GpuBodies GpuBodies;

/** @brief Allocates room for @p count bodies. NULL if there is no usable GPU
 * or not enough memory. Release with gpu_bodies_destroy(). */
GpuBodies *gpu_bodies_create(int count);

/** @brief Frees the bodies. NULL is allowed. */
void gpu_bodies_destroy(GpuBodies *bodies);

/** @brief Copies mass, position, velocity and acceleration to the GPU. */
bool gpu_bodies_upload(GpuBodies *bodies, const PhysicsObject *objects);

/** @brief Copies position, velocity and acceleration back to @p objects. */
bool gpu_bodies_download(GpuBodies *bodies, PhysicsObject *objects);

/** @brief Sets every acceleration from gravity at the current positions. */
bool gpu_bodies_gravity(GpuBodies *bodies);

/** @brief Advances every body by one Velocity Verlet step under gravity. The
 * accelerations must already match the current positions. */
bool gpu_bodies_step(GpuBodies *bodies, double time_step);

/** @brief GPU version of newtonian_gravity(): one upload, one kernel, one
 * download. */
bool newtonian_gravity_gpu(const PhysicsObject *objects, int count,
                           Vec3 *forces_out);

#ifdef __cplusplus
}
#endif

#endif // GRAVITY_GPU_H
