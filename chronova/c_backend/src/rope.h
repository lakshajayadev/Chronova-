#ifndef CHRONOVA_ROPE_H
#define CHRONOVA_ROPE_H

#include "store.h"
#include <stdbool.h>
#include <stddef.h>

#define ROPE_CHUNK_SIZE 192

/* Root IDs are 64-char SHA-256 hex strings; empty rope is represented by "" (empty string). */
bool rope_length(Store *store, const char *root, size_t *out_len, Problem *prob);
bool rope_height(Store *store, const char *root, int *out_height, Problem *prob);

bool rope_leaf(Store *store, const char *text, size_t byte_len, char out_root[65], Problem *prob);
bool rope_branch(Store *store, const char *left, const char *right, char out_root[65], Problem *prob);
bool rope_build(Store *store, const char *text, size_t byte_len, char out_root[65], Problem *prob);
bool rope_split(Store *store, const char *root, size_t position, char out_left[65], char out_right[65], Problem *prob);
bool rope_join(Store *store, const char *left, const char *right, char out_root[65], Problem *prob);
bool rope_replace(Store *store, const char *root, size_t start, size_t end,
                  const char *text, size_t byte_len, char out_root[65], Problem *prob);
bool rope_insert(Store *store, const char *root, size_t position,
                 const char *text, size_t byte_len, char out_root[65], Problem *prob);
bool rope_delete(Store *store, const char *root, size_t start, size_t end, char out_root[65], Problem *prob);

/* Reconstruct full UTF-8 text. Caller frees *out_text. */
bool rope_reconstruct(Store *store, const char *root, char **out_text, size_t *out_bytes, Problem *prob);

/* Scan full draft and replace only differing middle range (codepoint-accurate). */
bool rope_update(Store *store, const char *root, const char *text, size_t byte_len,
                 char out_root[65], Problem *prob);

#endif
