/**
 * @file collision.c
 * @brief Entry point: sequences broad phase → narrow phase.
 *
 * @author Steven Kight
 */

#include "collision.h"
#include "octree.h"
#include "sat.h"
#include <stdio.h>
#include <stdlib.h>

/*
 * OctreePool is ~850 KB. Using a static instance avoids blowing the default
 * 8 MB Linux stack while keeping the allocation simple (no caller-managed
 * heap). This means collision_detect is NOT thread-safe if called from
 * multiple threads simultaneously — acceptable for the serial sim loop. The
 * same goes for the static candidate buffer here and the 256 KB pair scratch
 * buffer in octree.c.
 * For a multi-threaded future, replace with a caller-provided pool parameter.
 */
static OctreePool s_pool;

/* Every pair whose AABBs overlap, in ascending (a, b) order, no repeats.
   Used when the octree dropped a body. O(n^2). Returns -1 if malloc fails. */
static int all_pairs(const PhysicsObject *objects, int count,
                     CollisionPair *out, int max_pairs) {
    AABB *boxes = malloc((size_t)count * sizeof(AABB));
    if (!boxes)
        return -1;
    for (int i = 0; i < count; i++)
        boxes[i] = aabb_from_object(&objects[i]);

    int n = 0;
    for (int i = 0; i < count && n < max_pairs; i++)
        for (int j = i + 1; j < count && n < max_pairs; j++)
            if (aabb_overlaps(boxes[i], boxes[j]))
                out[n++] = (CollisionPair){.index_a = i, .index_b = j};
    free(boxes);
    return n;
}

int collision_detect(const PhysicsObject *objects, int count,
                     CollisionPair *pairs_out, int max_pairs) {
    if (count <= 1 || !pairs_out || max_pairs <= 0)
        return 0;

    /* --- Phase 1: broad phase --- */
    octree_build(&s_pool, objects, count);

    static CollisionPair s_candidates[COLLISION_MAX_PAIRS];
    int n_candidates =
        octree_query_pairs(&s_pool, s_candidates, COLLISION_MAX_PAIRS);

    /* The octree lost a body, so its candidates may be incomplete. */
    if (s_pool.dropped) {
        int n = all_pairs(objects, count, s_candidates, COLLISION_MAX_PAIRS);
        if (n >= 0)
            n_candidates = n;
        else
            fprintf(stderr, "collision_detect: out of memory for the "
                            "all-pairs fallback, using octree candidates\n");
    }

    if (n_candidates == 0)
        return 0;

    /* --- Phase 2: narrow phase --- */
    int out_count = 0;
    sat_test_pairs(objects, s_candidates, n_candidates, pairs_out, &out_count,
                   max_pairs);

    return out_count;
}
