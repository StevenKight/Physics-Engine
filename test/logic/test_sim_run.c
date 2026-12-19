/**
 * @file test_sim_run.c
 * @brief Checks large runs, which use the GPU, against a plain CPU loop.
 *
 * N = 400 is above GRAVITY_GPU_THRESHOLD, so newtonian_gravity() and sim_run()
 * take the CUDA path. Without a GPU they fall back to Fortran, and the same
 * answers are expected.
 *
 * @author Steven Kight
 * @date 2026-12-18
 */

#include "collision/collision.h"
#include "forces/collision.h"
#include "forces/gravity.h"
#include "sim.h"
#include "test_runner.h"

#include <stdlib.h>
#include <string.h>

#define N 400
#define TICKS 20

static const double G = 6.67430e-11;

static PhysicsObject objects[N], expected[N];
static Vec3 forces[N], expected_forces[N];
static CollisionPair pairs[COLLISION_MAX_PAIRS];

static double uniform(double low, double high) {
    return low + (high - low) * rand() / RAND_MAX;
}

static void make_points(void) {
    srand(42);
    for (int i = 0; i < N; i++) {
        memset(&objects[i], 0, sizeof(objects[i]));
        object_init(&objects[i], uniform(1e20, 1e22), uniform(0, 1e6),
                    uniform(0, 1e6), uniform(0, 1e6));
        objects[i].velocity.y = uniform(-100, 100);
    }
    memcpy(expected, objects, sizeof(objects));
}

// Pairs of unit cubes heading for each other, each pair far from the others.
static void make_colliding_boxes(void) {
    static const int faces[12][3] = {
        {0, 2, 1}, {0, 3, 2}, {4, 5, 6}, {4, 6, 7}, {0, 1, 5}, {0, 5, 4},
        {2, 3, 7}, {2, 7, 6}, {1, 2, 6}, {1, 6, 5}, {0, 4, 7}, {0, 7, 3},
    };
    for (int i = 0; i < N; i++) {
        PhysicsObject *o = &objects[i];
        memset(o, 0, sizeof(*o));
        object_init(o, 1.0 + i % 3, 10.0 * (i / 2 % 15) + 1.5 * (i % 2),
                    10.0 * (i / 30), 0.0);
        o->velocity.x = i % 2 ? -1.0 : 1.0;
        for (int v = 0; v < 8; v++) {
            o->local_verts[v].x = (v & 3) == 1 || (v & 3) == 2 ? 0.5 : -0.5;
            o->local_verts[v].y = v & 2 ? 0.5 : -0.5;
            o->local_verts[v].z = v & 4 ? 0.5 : -0.5;
        }
        memcpy(o->face_indices, faces, sizeof(faces));
        o->vertex_count = 8;
        o->face_count = 12;
    }
    memcpy(expected, objects, sizeof(objects));
}

static void direct_gravity(const PhysicsObject *o, Vec3 *out) {
    for (int i = 0; i < N; i++) {
        out[i] = (Vec3){0.0, 0.0, 0.0};
        for (int j = 0; j < N; j++) {
            if (i == j)
                continue;
            Vec3 d = vec3_sub(o[j].position, o[i].position);
            double r = vec3_magnitude(d);
            out[i] = vec3_add(
                out[i], vec3_scale(d, G * o[i].mass * o[j].mass / (r * r * r)));
        }
    }
}

// sim_run() written out on the CPU. Returns the number of collisions seen.
static int reference_run(PhysicsObject *o, double dt) {
    int collisions = 0;
    direct_gravity(o, expected_forces);
    for (int i = 0; i < N; i++)
        o[i].acceleration = vec3_div(expected_forces[i], o[i].mass);

    for (int t = 0; t < TICKS; t++) {
        int n = collision_detect(o, N, pairs, COLLISION_MAX_PAIRS);
        collisions += n;
        for (int k = 0; k < n; k++)
            inelastic_collision(&o[pairs[k].index_a], &o[pairs[k].index_b],
                                0.5);
        for (int i = 0; i < N; i++)
            object_update_position(&o[i], dt);
        direct_gravity(o, expected_forces);
        for (int i = 0; i < N; i++) {
            o[i].force = expected_forces[i];
            object_update_velocity(&o[i], dt);
        }
    }
    return collisions;
}

static int close_to(Vec3 a, Vec3 b) {
    return vec3_magnitude(vec3_sub(a, b)) <= 1e-9 * vec3_magnitude(b) + 1e-15;
}

static char *compare_objects(void) {
    for (int i = 0; i < N; i++) {
        mu_assert("position differs",
                  close_to(objects[i].position, expected[i].position));
        mu_assert("velocity differs",
                  close_to(objects[i].velocity, expected[i].velocity));
        mu_assert("acceleration differs",
                  close_to(objects[i].acceleration, expected[i].acceleration));
        mu_assert("force not reset", vec3_magnitude(objects[i].force) == 0.0);
    }
    return NULL;
}

static char *test_gravity_matches_direct_sum(void) {
    make_points();
    newtonian_gravity(objects, N, forces);
    direct_gravity(objects, expected_forces);
    for (int i = 0; i < N; i++)
        mu_assert("force differs", close_to(forces[i], expected_forces[i]));
    return NULL;
}

static char *test_point_masses(void) {
    make_points();
    sim_run(objects, N, 1.0, TICKS);
    reference_run(expected, 1.0);
    return compare_objects();
}

static char *test_colliding_boxes(void) {
    make_colliding_boxes();
    sim_run(objects, N, 0.05, TICKS);
    mu_assert("no collisions in the scene", reference_run(expected, 0.05) > 0);
    return compare_objects();
}

static char *test_zero_steps(void) {
    make_points();
    sim_run(objects, N, 1.0, 0);
    direct_gravity(expected, expected_forces);
    for (int i = 0; i < N; i++)
        expected[i].acceleration =
            vec3_div(expected_forces[i], expected[i].mass);
    return compare_objects();
}

static const TestCase tests[] = {
    {"gravity_matches_direct_sum", test_gravity_matches_direct_sum},
    {"point_masses", test_point_masses},
    {"colliding_boxes", test_colliding_boxes},
    {"zero_steps", test_zero_steps},
};

int main(void) {
    int failed =
        run_suite("sim_run, large N", tests, sizeof(tests) / sizeof(tests[0]));
    return finish_suite(failed);
}
