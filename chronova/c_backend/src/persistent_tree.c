#include "persistent_tree.h"
#include "common.h"
#include <stdlib.h>
#include <string.h>

PTNode *pt_retain(PTNode *node) {
    if (node) node->refcount++;
    return node;
}

void pt_release(PTNode *node) {
    if (!node) return;
    if (node->refcount > 1) {
        node->refcount--;
        return;
    }
    pt_release(node->left);
    pt_release(node->right);
    free(node->value);
    free(node);
}

PTNode *pt_leaf(const char *value) {
    if (!value) return NULL;
    PTNode *n = (PTNode *)calloc(1, sizeof(PTNode));
    if (!n) return NULL;
    n->refcount = 1;
    n->size = 1;
    n->value = xstrdup(value);
    if (!n->value) { free(n); return NULL; }
    return n;
}

PTNode *pt_branch(PTNode *left, PTNode *right) {
    if (!left || !right) return NULL;
    PTNode *n = (PTNode *)calloc(1, sizeof(PTNode));
    if (!n) return NULL;
    n->refcount = 1;
    n->left = pt_retain(left);
    n->right = pt_retain(right);
    n->size = left->size + right->size;
    return n;
}

static PTNode *build_range(const char *const *values, size_t start, size_t end) {
    if (end - start == 1) {
        return pt_leaf(values[start]);
    }
    size_t mid = start + (end - start) / 2;
    PTNode *l = build_range(values, start, mid);
    PTNode *r = build_range(values, mid, end);
    if (!l || !r) {
        pt_release(l);
        pt_release(r);
        return NULL;
    }
    PTNode *b = pt_branch(l, r);
    pt_release(l);
    pt_release(r);
    return b;
}

PTNode *pt_build(const char *const *values, size_t count) {
    if (count == 0 || !values) return NULL;
    return build_range(values, 0, count);
}

const char *pt_get(const PTNode *root, size_t index) {
    if (!root || index >= root->size) return NULL;
    const PTNode *node = root;
    while (node->left != NULL) {
        if (index < node->left->size) {
            node = node->left;
        } else {
            index -= node->left->size;
            node = node->right;
        }
    }
    return node->value;
}

static PTNode *copy_path(PTNode *node, size_t position, const char *value) {
    if (!node->left) {
        if (strcmp(node->value, value) == 0) {
            return pt_retain(node);
        }
        return pt_leaf(value);
    }
    if (position < node->left->size) {
        PTNode *left = copy_path(node->left, position, value);
        if (!left) return NULL;
        if (left == node->left) {
            pt_release(left);
            return pt_retain(node);
        }
        PTNode *res = pt_branch(left, node->right);
        pt_release(left);
        return res;
    }
    PTNode *right = copy_path(node->right, position - node->left->size, value);
    if (!right) return NULL;
    if (right == node->right) {
        pt_release(right);
        return pt_retain(node);
    }
    PTNode *res = pt_branch(node->left, right);
    pt_release(right);
    return res;
}

PTNode *pt_replace(PTNode *root, size_t index, const char *value) {
    if (!root || !value || index >= root->size) return NULL;
    return copy_path(root, index, value);
}

static void visit_reconstruct(const PTNode *node, const char **arr, size_t *idx) {
    if (!node->left) {
        arr[(*idx)++] = node->value;
        return;
    }
    visit_reconstruct(node->left, arr, idx);
    visit_reconstruct(node->right, arr, idx);
}

bool pt_reconstruct(const PTNode *root, const char ***out_values, size_t *out_count) {
    if (!root) {
        *out_values = NULL;
        *out_count = 0;
        return true;
    }
    const char **arr = (const char **)malloc(root->size * sizeof(char *));
    if (!arr) return false;
    size_t idx = 0;
    visit_reconstruct(root, arr, &idx);
    *out_values = arr;
    *out_count = idx;
    return true;
}

static bool ptr_seen(const PTNode **arr, size_t count, const PTNode *target) {
    for (size_t i = 0; i < count; i++) {
        if (arr[i] == target) return true;
    }
    return false;
}

size_t pt_collect_nodes(const PTNode *root, const PTNode ***out_nodes) {
    if (!root) {
        if (out_nodes) *out_nodes = NULL;
        return 0;
    }
    size_t cap = 64, count = 0;
    const PTNode **found = (const PTNode **)malloc(cap * sizeof(PTNode *));
    size_t scap = 64, sp = 0;
    const PTNode **stack = (const PTNode **)malloc(scap * sizeof(PTNode *));
    if (!found || !stack) { free(found); free(stack); return 0; }
    stack[sp++] = root;
    while (sp > 0) {
        const PTNode *n = stack[--sp];
        if (ptr_seen(found, count, n)) continue;
        if (count == cap) {
            cap *= 2;
            const PTNode **nf = (const PTNode **)realloc(found, cap * sizeof(PTNode *));
            if (!nf) break;
            found = nf;
        }
        found[count++] = n;
        if (n->left) {
            if (sp + 2 > scap) {
                scap *= 2;
                const PTNode **ns = (const PTNode **)realloc(stack, scap * sizeof(PTNode *));
                if (!ns) break;
                stack = ns;
            }
            stack[sp++] = n->right;
            stack[sp++] = n->left;
        }
    }
    free(stack);
    if (out_nodes) *out_nodes = found;
    else free(found);
    return count;
}
