/**
 * @file octree.c
 * @brief Octree node-pool implementation.
 *
 * @author Steven Kight
 */

#include "octree.h"
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Internal helpers                                                      */
/* ------------------------------------------------------------------ */

static int alloc_node(OctreePool *pool, AABB bounds, int depth) {
    if (pool->node_count >= OCTREE_MAX_NODES) {
        pool->dropped = 1;
        return OCTREE_NULL;
    }

    int idx = pool->node_count++;
    OctreeNode *n = &pool->nodes[idx];
    memset(n, 0, sizeof(*n));
    n->bounds = bounds;
    n->depth = depth;
    n->is_leaf = 1;
    n->body_count = 0;
    for (int i = 0; i < 8; i++)
        n->children[i] = OCTREE_NULL;
    return idx;
}

/* Grow an AABB to encompass the given corner point. */
static void expand_to(AABB *box, Vec3 p) {
    if (p.x < box->min.x)
        box->min.x = p.x;
    if (p.y < box->min.y)
        box->min.y = p.y;
    if (p.z < box->min.z)
        box->min.z = p.z;
    if (p.x > box->max.x)
        box->max.x = p.x;
    if (p.y > box->max.y)
        box->max.y = p.y;
    if (p.z > box->max.z)
        box->max.z = p.z;
}

/* ------------------------------------------------------------------ */
/* Insertion                                                             */
/* ------------------------------------------------------------------ */

/*
 * Recursively insert body_idx into all leaves of node_idx whose bounds
 * overlap body_aabb. On capacity overflow, the leaf is split and existing
 * bodies redistributed before the new body is inserted.
 *
 * objects is needed during splits to recompute AABBs for redistributed bodies.
 */
static void insert_body(OctreePool *pool, int node_idx, int body_idx,
                        AABB body_aabb, const PhysicsObject *objects) {
    if (!aabb_overlaps(pool->nodes[node_idx].bounds, body_aabb))
        return;

    OctreeNode *node = &pool->nodes[node_idx];

    if (node->is_leaf) {
        if (node->body_count < OCTREE_LEAF_CAPACITY ||
            node->depth >= OCTREE_MAX_DEPTH) {
            /* A full leaf at max depth cannot grow: the body is lost here. */
            if (node->body_count < OCTREE_LEAF_CAPACITY)
                node->body_indices[node->body_count++] = body_idx;
            else
                pool->dropped = 1;
            return;
        }

        /* Capacity exceeded and room to split — create 8 children. */
        AABB child_bounds[8];
        aabb_split_octants(node->bounds, child_bounds);

        int saved[OCTREE_LEAF_CAPACITY];
        int saved_count = node->body_count;
        memcpy(saved, node->body_indices, saved_count * sizeof(int));

        for (int c = 0; c < 8; c++) {
            int ci = alloc_node(pool, child_bounds[c], node->depth + 1);
            pool->nodes[node_idx].children[c] = ci;
        }
        pool->nodes[node_idx].is_leaf = 0;
        pool->nodes[node_idx].body_count = 0;

        /* Redistribute existing bodies into children. */
        for (int k = 0; k < saved_count; k++) {
            AABB saved_aabb = aabb_from_object(&objects[saved[k]]);
            for (int c = 0; c < 8; c++) {
                int ci = pool->nodes[node_idx].children[c];
                if (ci != OCTREE_NULL)
                    insert_body(pool, ci, saved[k], saved_aabb, objects);
            }
        }
    }

    /* Insert the new body into all overlapping children (internal node path).
     */
    if (!pool->nodes[node_idx].is_leaf) {
        for (int c = 0; c < 8; c++) {
            int ci = pool->nodes[node_idx].children[c];
            if (ci != OCTREE_NULL)
                insert_body(pool, ci, body_idx, body_aabb, objects);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Public: octree_build                                                  */
/* ------------------------------------------------------------------ */

void octree_build(OctreePool *pool, const PhysicsObject *objects, int count) {
    pool->node_count = 0;
    pool->dropped = 0;

    if (count == 0) {
        alloc_node(pool, (AABB){{0, 0, 0}, {0, 0, 0}}, 0);
        return;
    }

    /* Compute world AABB spanning all object meshes. */
    AABB world = aabb_from_object(&objects[0]);
    for (int i = 1; i < count; i++) {
        AABB b = aabb_from_object(&objects[i]);
        expand_to(&world, b.min);
        expand_to(&world, b.max);
    }

    /* Small padding prevents degenerate zero-size octant splits. */
    world.min.x -= 1e-6;
    world.min.y -= 1e-6;
    world.min.z -= 1e-6;
    world.max.x += 1e-6;
    world.max.y += 1e-6;
    world.max.z += 1e-6;

    alloc_node(pool, world, 0); /* root is always node 0 */

    for (int i = 0; i < count; i++) {
        AABB body_aabb = aabb_from_object(&objects[i]);
        insert_body(pool, 0, i, body_aabb, objects);
    }
}

/* ------------------------------------------------------------------ */
/* Pair collection                                                        */
/* ------------------------------------------------------------------ */

/* Raw pairs land here, repeats included (a pair spanning k leaves is emitted
   k times). 4x the output capacity leaves room before compaction is needed. */
#define SCRATCH_CAP (4 * COLLISION_MAX_PAIRS)
static CollisionPair s_scratch[SCRATCH_CAP];
static int s_n;     /* entries in s_scratch */
static int s_limit; /* most unique pairs to keep */
static int s_done;  /* s_limit unique pairs found: stop collecting */

static int cmp_pair(const void *x, const void *y) {
    const CollisionPair *a = x, *b = y;
    if (a->index_a != b->index_a)
        return a->index_a < b->index_a ? -1 : 1;
    return (a->index_b > b->index_b) - (a->index_b < b->index_b);
}

/* Sort and drop repeats; keep only the s_limit lowest pairs. */
static void compact(void) {
    qsort(s_scratch, s_n, sizeof(CollisionPair), cmp_pair);
    int u = 0;
    for (int k = 0; k < s_n; k++) {
        if (u > 0 && cmp_pair(&s_scratch[u - 1], &s_scratch[k]) == 0)
            continue;
        s_scratch[u++] = s_scratch[k];
    }
    s_n = u;
    if (s_n >= s_limit) {
        s_n = s_limit;
        s_done = 1;
    }
}

static void emit_pair(int ia, int ib) {
    if (ia > ib) {
        int t = ia;
        ia = ib;
        ib = t;
    } /* canonical: smaller index first */
    if (s_n == SCRATCH_CAP) {
        compact();
        if (s_done)
            return;
    }
    s_scratch[s_n++] = (CollisionPair){.index_a = ia, .index_b = ib};
}

static void collect_leaf_pairs(const OctreePool *pool, int node_idx) {
    const OctreeNode *node = &pool->nodes[node_idx];

    if (node->is_leaf) {
        /* All combinations of the k bodies in this leaf. */
        for (int i = 0; i < node->body_count; i++) {
            for (int j = i + 1; j < node->body_count; j++) {
                if (s_done)
                    return;
                emit_pair(node->body_indices[i], node->body_indices[j]);
            }
        }
    } else {
        for (int c = 0; c < 8 && !s_done; c++) {
            if (node->children[c] != OCTREE_NULL)
                collect_leaf_pairs(pool, node->children[c]);
        }
    }
}

int octree_query_pairs(const OctreePool *pool, CollisionPair *pairs_out,
                       int max_pairs) {
    s_n = 0;
    s_done = 0;
    s_limit = max_pairs < COLLISION_MAX_PAIRS ? max_pairs : COLLISION_MAX_PAIRS;
    if (s_limit <= 0)
        return 0;
    if (pool->node_count > 0)
        collect_leaf_pairs(pool, 0);
    compact();
    memcpy(pairs_out, s_scratch, s_n * sizeof(CollisionPair));
    return s_n;
}
