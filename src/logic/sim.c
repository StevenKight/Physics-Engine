/**
 * @file sim.c
 * @brief Top-level simulation loop: force accumulation and Verlet integration.
 *
 * @author Steven Kight
 * @date 2026-04-14
 */

#include "sim.h"

#include "../models/object.h"
#include "collision/collision.h"
#include "forces/collision.h"
#include "forces/gravity.h"
#include "forces/gravity_gpu.h"

#include <omp.h>
#include <stdbool.h>
#include <stdlib.h>

// Compute net gravitational force on each body at its current position.
static void apply_gravity(PhysicsObject *objects, int count, Vec3 *forces) {
    newtonian_gravity(objects, count, forces);

    for (int i = 0; i < count; i++) {
        objects[i].force = forces[i];
    }
}

// Detect collisions and apply the response to the velocities. Returns the
// number of colliding pairs.
static int apply_collisions(PhysicsObject *objects, int count,
                            CollisionPair *pairs) {
    int n = collision_detect(objects, count, pairs, COLLISION_MAX_PAIRS);

    // TODO: Optimize the list of collisions for parallel work
    for (int i = 0; i < n; i++) {
        inelastic_collision(&objects[pairs[i].index_a],
                            &objects[pairs[i].index_b], 0.5);
    }
    return n;
}

// Run the ticks on the GPU. The bodies stay in GPU memory throughout; they are
// copied back once at the end, or every tick when collisions (pairs != NULL)
// need them on the host. Returns false if the GPU failed, with *tick set to the
// tick that objects is valid for, so the CPU can carry on from there.
static bool run_gpu(PhysicsObject *objects, int count, double time_step,
                    int num_steps, CollisionPair *pairs, int *tick) {
    GpuBodies *bodies = gpu_bodies_create(count);
    bool ok = bodies && gpu_bodies_upload(bodies, objects) &&
              gpu_bodies_gravity(bodies) &&
              gpu_bodies_download(bodies, objects);

    for (int t = 0; ok && t < num_steps; t++) {
        if (pairs && apply_collisions(objects, count, pairs) > 0)
            ok = gpu_bodies_upload(bodies, objects);

        ok = ok && gpu_bodies_step(bodies, time_step);

        if (ok && (pairs || t == num_steps - 1)) {
            ok = gpu_bodies_download(bodies, objects);
            if (ok)
                *tick = t + 1;
        }
    }

    gpu_bodies_destroy(bodies);
    return ok;
}

void sim_run(PhysicsObject *objects, int count, double time_step,
             int num_steps) {
    // Only bodies with a mesh can collide, so a scene with fewer than two
    // skips collision detection.
    int meshes = 0;
    for (int i = 0; i < count; i++) {
        objects[i].force = (Vec3){0.0, 0.0, 0.0};
        meshes += objects[i].vertex_count > 0;
    }
    CollisionPair *pairs =
        meshes > 1 ? malloc(COLLISION_MAX_PAIRS * sizeof(CollisionPair)) : NULL;

    int tick = 0;
    if (gravity_use_gpu(count) &&
        run_gpu(objects, count, time_step, num_steps, pairs, &tick)) {
        free(pairs);
        return;
    }

    Vec3 *forces = malloc(count * sizeof(Vec3));

    // Velocity Verlet needs a_t before the first position update. The stored
    // acceleration can't be trusted (new objects start at zero), so compute it
    // from the current positions.
    apply_gravity(objects, count, forces);
    for (int i = 0; i < count; i++) {
        objects[i].acceleration = vec3_div(objects[i].force, objects[i].mass);
        objects[i].force = (Vec3){0.0, 0.0, 0.0};
    }

    for (; tick < num_steps; tick++) {
        if (pairs)
            apply_collisions(objects, count, pairs);

// Half-step velocity and move each body to x_{t+dt} using a_t.
#pragma omp parallel for schedule(static)
        for (int i = 0; i < count; i++) {
            object_update_position(&objects[i], time_step);
        }

        // Forces must come from the new positions for a true Verlet step.
        apply_gravity(objects, count, forces);

// Finish the velocity update with a_{t+dt}; resets obj->force to zero.
#pragma omp parallel for schedule(static)
        for (int i = 0; i < count; i++) {
            object_update_velocity(&objects[i], time_step);
        }
    }

    free(forces);
    free(pairs);
}
