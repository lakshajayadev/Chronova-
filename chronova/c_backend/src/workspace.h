#ifndef CHRONOVA_WORKSPACE_H
#define CHRONOVA_WORKSPACE_H

#include "store.h"
#include "image.h"
#include "json.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    Store *store;
} Workspace;

void ws_init(Workspace *ws, Store *store);

/* All returned JsonVal* must be freed with json_free(). Returns NULL and sets prob on error. */
JsonVal *ws_files(Workspace *ws, Problem *prob);
JsonVal *ws_file(Workspace *ws, int64_t file_id, Problem *prob);
JsonVal *ws_version(Workspace *ws, int64_t version_id, Problem *prob);
JsonVal *ws_version_details(Workspace *ws, int64_t version_id, Problem *prob);
JsonVal *ws_details(Workspace *ws, int64_t file_id, Problem *prob);

JsonVal *ws_create_text(Workspace *ws, const char *name, const char *text, size_t byte_len,
                        int64_t original_size, Problem *prob);
JsonVal *ws_create_image(Workspace *ws, const char *name, const ImageRGBA *img,
                         int64_t original_size, Problem *prob);
JsonVal *ws_create_city(Workspace *ws, const char *name, const ImageRGBA *img,
                        int64_t original_size, Problem *prob);

JsonVal *ws_save_text(Workspace *ws, int64_t file_id, int64_t branch_id, int64_t base,
                      const char *text, size_t byte_len, const char *message, Problem *prob);
JsonVal *ws_save_image(Workspace *ws, int64_t file_id, int64_t branch_id, int64_t base,
                       const ImageRGBA *img, const char *message, Problem *prob);

JsonVal *ws_create_branch(Workspace *ws, int64_t file_id, int64_t version_id,
                          const char *name, Problem *prob);
JsonVal *ws_restore(Workspace *ws, int64_t file_id, int64_t branch_id, int64_t version_id,
                    int64_t expected_head, const char *description, Problem *prob);
bool ws_delete_file(Workspace *ws, int64_t file_id, Problem *prob);

/* Content retrieval: sets either *out_text (for text) or *out_img (for image) and *out_kind */
bool ws_content(Workspace *ws, int64_t version_id, char **out_kind, char **out_name,
                char **out_text, size_t *out_text_len, ImageRGBA *out_img, Problem *prob);

JsonVal *ws_tree(Workspace *ws, int64_t version_id, int64_t against_id, int depth, Problem *prob);
JsonVal *ws_inspect(Workspace *ws, const char *key, Problem *prob);
JsonVal *ws_analytics(Workspace *ws, int64_t file_id, const char *db_path, Problem *prob);

JsonVal *ws_compare(Workspace *ws, int64_t a_id, int64_t b_id, Problem *prob);
JsonVal *ws_compare_images(const ImageRGBA *left, const ImageRGBA *right, Problem *prob);
JsonVal *ws_picture_structure(Workspace *ws, int64_t version_id, int64_t against_id,
                              const ImageRGBA *draft_pixels, Problem *prob);

bool ws_seed_demo(Workspace *ws, const char *static_demo_dir, Problem *prob);

#endif
