#ifndef CHRONOVA_PERSISTENT_TREE_H
#define CHRONOVA_PERSISTENT_TREE_H

#include <stddef.h>
#include <stdbool.h>

/* Phase 2 immutable, leaf-indexed persistent binary tree (reference-counted). */
typedef struct PTNode {
    size_t refcount;
    size_t size;           /* Number of descendant leaves */
    char *value;           /* Non-NULL only for leaves */
    struct PTNode *left;   /* Non-NULL for branches */
    struct PTNode *right;  /* Non-NULL for branches */
} PTNode;

PTNode *pt_leaf(const char *value);
PTNode *pt_branch(PTNode *left, PTNode *right);
PTNode *pt_retain(PTNode *node);
void pt_release(PTNode *node);

PTNode *pt_build(const char *const *values, size_t count);
const char *pt_get(const PTNode *root, size_t index);
PTNode *pt_replace(PTNode *root, size_t index, const char *value);
bool pt_reconstruct(const PTNode *root, const char ***out_values, size_t *out_count);
size_t pt_collect_nodes(const PTNode *root, const PTNode ***out_nodes);

#endif
