#include "quadtree.h"
#include <stdlib.h>
#include <string.h>

int quad_regions(int width, int height, QuadRegion out[4]) {
    int xs[2], ws[2], nx = 1;
    int ys[2], hs[2], ny = 1;
    if (width == 1) {
        xs[0] = 0; ws[0] = 1; nx = 1;
    } else {
        xs[0] = 0; ws[0] = width / 2;
        xs[1] = width / 2; ws[1] = width - width / 2;
        nx = 2;
    }
    if (height == 1) {
        ys[0] = 0; hs[0] = 1; ny = 1;
    } else {
        ys[0] = 0; hs[0] = height / 2;
        ys[1] = height / 2; hs[1] = height - height / 2;
        ny = 2;
    }
    int count = 0;
    for (int iy = 0; iy < ny; iy++) {
        for (int ix = 0; ix < nx; ix++) {
            out[count].x = xs[ix];
            out[count].y = ys[iy];
            out[count].w = ws[ix];
            out[count].h = hs[iy];
            count++;
        }
    }
    return count;
}

static bool quad_visit_build(Store *store, const ImageRGBA *img,
                             int rx, int ry, int rw, int rh,
                             const char *old_id, char out_id[65], Problem *prob) {
    JsonVal *prior = NULL;
    if (old_id && old_id[0]) {
        prior = store_node(store, old_id, prob);
        if (!prior) return false;
        int64_t pw = 0, ph = 0;
        json_obj_get_int(prior, "width", &pw);
        json_obj_get_int(prior, "height", &ph);
        if (pw != rw || ph != rh) {
            json_free(prior);
            prior = NULL;
            old_id = NULL;
        }
    }

    int max_dim = rw > rh ? rw : rh;
    if (max_dim <= QUAD_BLOCK_SIZE) {
        size_t block_bytes = (size_t)rw * (size_t)rh * 4u;
        uint8_t *buf = (uint8_t *)malloc(block_bytes);
        if (!buf) {
            json_free(prior);
            problem_set(prob, 500, "Out of memory building quadtree leaf.");
            return false;
        }
        for (int row = 0; row < rh; row++) {
            const uint8_t *src = img->pixels + ((size_t)(ry + row) * (size_t)img->width + (size_t)rx) * 4u;
            memcpy(buf + (size_t)row * (size_t)rw * 4u, src, (size_t)rw * 4u);
        }
        char chunk[65];
        bool ok = store_put_chunk(store, buf, block_bytes, chunk, prob);
        free(buf);
        if (!ok) {
            json_free(prior);
            return false;
        }
        const char *prior_chunk = prior ? json_obj_get_str(prior, "chunk", NULL) : NULL;
        if (prior && prior_chunk && strcmp(prior_chunk, chunk) == 0) {
            snprintf(out_id, 65, "%s", old_id);
            json_free(prior);
            return true;
        }
        json_free(prior);

        JsonVal *leaf = json_obj();
        json_obj_set(leaf, "type", json_str("quad-leaf"));
        json_obj_set(leaf, "width", json_int(rw));
        json_obj_set(leaf, "height", json_int(rh));
        json_obj_set(leaf, "chunk", json_str(chunk));
        ok = store_put_node(store, leaf, out_id, prob);
        json_free(leaf);
        return ok;
    }

    QuadRegion regs[4];
    int nreg = quad_regions(rw, rh, regs);
    JsonVal *prev_children = prior ? json_obj_get(prior, "children") : NULL;
    char child_ids[4][65];
    for (int i = 0; i < nreg; i++) {
        const char *child_old = NULL;
        if (prev_children && prev_children->type == JSON_ARRAY && (size_t)i < prev_children->u.arr.count) {
            JsonVal *item = prev_children->u.arr.items[i];
            if (item && item->type == JSON_STRING) child_old = item->u.str.ptr;
        }
        if (!quad_visit_build(store, img, rx + regs[i].x, ry + regs[i].y,
                              regs[i].w, regs[i].h, child_old, child_ids[i], prob)) {
            json_free(prior);
            return false;
        }
    }

    if (prior && prev_children && prev_children->type == JSON_ARRAY &&
        prev_children->u.arr.count == (size_t)nreg) {
        bool same = true;
        for (int i = 0; i < nreg; i++) {
            JsonVal *item = prev_children->u.arr.items[i];
            if (!item || item->type != JSON_STRING || strcmp(item->u.str.ptr, child_ids[i]) != 0) {
                same = false;
                break;
            }
        }
        if (same) {
            snprintf(out_id, 65, "%s", old_id);
            json_free(prior);
            return true;
        }
    }
    json_free(prior);

    JsonVal *branch = json_obj();
    JsonVal *arr = json_arr();
    for (int i = 0; i < nreg; i++) {
        json_arr_push(arr, json_str(child_ids[i]));
    }
    json_obj_set(branch, "type", json_str("quad-branch"));
    json_obj_set(branch, "width", json_int(rw));
    json_obj_set(branch, "height", json_int(rh));
    json_obj_set(branch, "children", arr);
    bool ok = store_put_node(store, branch, out_id, prob);
    json_free(branch);
    return ok;
}

bool quad_build(Store *store, const ImageRGBA *img, const char *previous_root,
                char out_root[65], Problem *prob) {
    if (!img || !img->pixels || img->width <= 0 || img->height <= 0) {
        problem_set(prob, 400, "Image dimensions must be positive");
        return false;
    }
    return quad_visit_build(store, img, 0, 0, img->width, img->height, previous_root, out_root, prob);
}

static bool quad_visit_reconstruct(Store *store, const char *key, ImageRGBA *out,
                                   int x, int y, Problem *prob) {
    JsonVal *item = store_node(store, key, prob);
    if (!item) return false;
    int64_t w64 = 0, h64 = 0;
    json_obj_get_int(item, "width", &w64);
    json_obj_get_int(item, "height", &h64);
    int w = (int)w64, h = (int)h64;

    const char *chunk = json_obj_get_str(item, "chunk", NULL);
    if (chunk) {
        const uint8_t *payload = NULL;
        size_t plen = 0;
        bool ok = store_chunk(store, chunk, &payload, &plen, prob);
        json_free(item);
        if (!ok) return false;
        size_t expected = (size_t)w * (size_t)h * 4u;
        if (plen != expected) {
            problem_set(prob, 500, "Corrupt quadtree leaf chunk size.");
            return false;
        }
        for (int row = 0; row < h; row++) {
            uint8_t *dst = out->pixels + ((size_t)(y + row) * (size_t)out->width + (size_t)x) * 4u;
            memcpy(dst, payload + (size_t)row * (size_t)w * 4u, (size_t)w * 4u);
        }
        return true;
    }

    JsonVal *children = json_obj_get(item, "children");
    QuadRegion regs[4];
    int nreg = quad_regions(w, h, regs);
    bool ok = true;
    if (!children || children->type != JSON_ARRAY || children->u.arr.count != (size_t)nreg) {
        problem_set(prob, 500, "Corrupt quadtree branch children.");
        ok = false;
    } else {
        for (int i = 0; i < nreg; i++) {
            JsonVal *ch = children->u.arr.items[i];
            if (!ch || ch->type != JSON_STRING ||
                !quad_visit_reconstruct(store, ch->u.str.ptr, out, x + regs[i].x, y + regs[i].y, prob)) {
                ok = false;
                break;
            }
        }
    }
    json_free(item);
    return ok;
}

bool quad_reconstruct(Store *store, const char *root, ImageRGBA *out_img, Problem *prob) {
    JsonVal *node = store_node(store, root, prob);
    if (!node) return false;
    int64_t w = 0, h = 0;
    json_obj_get_int(node, "width", &w);
    json_obj_get_int(node, "height", &h);
    json_free(node);
    if (!img_alloc(out_img, (int)w, (int)h)) {
        problem_set(prob, 500, "Out of memory reconstructing image.");
        return false;
    }
    if (!quad_visit_reconstruct(store, root, out_img, 0, 0, prob)) {
        img_free(out_img);
        return false;
    }
    return true;
}
