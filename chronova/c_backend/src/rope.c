#include "rope.h"
#include <stdlib.h>
#include <string.h>

static bool node_metrics(Store *store, const char *root, int64_t *out_len, int64_t *out_h,
                         int64_t *out_lines, char children[2][65], char chunk_id[65],
                         bool *is_leaf, Problem *prob) {
    if (!root || !root[0]) {
        if (out_len) *out_len = 0;
        if (out_h) *out_h = 0;
        if (out_lines) *out_lines = 0;
        if (is_leaf) *is_leaf = false;
        return true;
    }
    JsonVal *n = store_node(store, root, prob);
    if (!n) return false;

    int64_t len = 0, h = 0, lines = 0;
    json_obj_get_int(n, "length", &len);
    json_obj_get_int(n, "height", &h);
    json_obj_get_int(n, "lines", &lines);
    if (out_len) *out_len = len;
    if (out_h) *out_h = h;
    if (out_lines) *out_lines = lines;

    const char *ch = json_obj_get_str(n, "chunk", NULL);
    if (ch) {
        if (is_leaf) *is_leaf = true;
        if (chunk_id) snprintf(chunk_id, 65, "%s", ch);
    } else {
        if (is_leaf) *is_leaf = false;
        if (children) {
            JsonVal *arr = json_obj_get(n, "children");
            if (arr && arr->type == JSON_ARRAY && arr->u.arr.count >= 2) {
                snprintf(children[0], 65, "%s", arr->u.arr.items[0]->u.str.ptr);
                snprintf(children[1], 65, "%s", arr->u.arr.items[1]->u.str.ptr);
            } else {
                children[0][0] = '\0';
                children[1][0] = '\0';
            }
        }
    }
    json_free(n);
    return true;
}

bool rope_length(Store *store, const char *root, size_t *out_len, Problem *prob) {
    int64_t len = 0;
    if (!node_metrics(store, root, &len, NULL, NULL, NULL, NULL, NULL, prob)) return false;
    *out_len = (size_t)len;
    return true;
}

bool rope_height(Store *store, const char *root, int *out_height, Problem *prob) {
    int64_t h = 0;
    if (!node_metrics(store, root, NULL, &h, NULL, NULL, NULL, NULL, prob)) return false;
    *out_height = (int)h;
    return true;
}

bool rope_leaf(Store *store, const char *text, size_t byte_len, char out_root[65], Problem *prob) {
    if (!text || byte_len == 0) {
        out_root[0] = '\0';
        return true;
    }
    char chunk_key[65];
    if (!store_put_chunk(store, (const uint8_t *)text, byte_len, chunk_key, prob)) return false;

    size_t cp_len = utf8_strlen(text, byte_len);
    int64_t lines = 0;
    for (size_t i = 0; i < byte_len; i++) {
        if (text[i] == '\n') lines++;
    }

    JsonVal *obj = json_obj();
    json_obj_set(obj, "type", json_str("rope-leaf"));
    json_obj_set(obj, "chunk", json_str(chunk_key));
    json_obj_set(obj, "length", json_int((int64_t)cp_len));
    json_obj_set(obj, "height", json_int(1));
    json_obj_set(obj, "lines", json_int(lines));
    bool ok = store_put_node(store, obj, out_root, prob);
    json_free(obj);
    return ok;
}

bool rope_branch(Store *store, const char *left, const char *right, char out_root[65], Problem *prob) {
    if (!left || !left[0]) {
        snprintf(out_root, 65, "%s", right ? right : "");
        return true;
    }
    if (!right || !right[0]) {
        snprintf(out_root, 65, "%s", left);
        return true;
    }
    int64_t alen = 0, ah = 0, alines = 0;
    int64_t blen = 0, bh = 0, blines = 0;
    if (!node_metrics(store, left, &alen, &ah, &alines, NULL, NULL, NULL, prob)) return false;
    if (!node_metrics(store, right, &blen, &bh, &blines, NULL, NULL, NULL, prob)) return false;

    JsonVal *obj = json_obj();
    JsonVal *ch = json_arr();
    json_arr_push(ch, json_str(left));
    json_arr_push(ch, json_str(right));
    json_obj_set(obj, "type", json_str("rope-branch"));
    json_obj_set(obj, "children", ch);
    json_obj_set(obj, "length", json_int(alen + blen));
    json_obj_set(obj, "height", json_int(1 + (ah > bh ? ah : bh)));
    json_obj_set(obj, "lines", json_int(alines + blines));
    bool ok = store_put_node(store, obj, out_root, prob);
    json_free(obj);
    return ok;
}

static bool rope_balance(Store *store, const char *left, const char *right, char out_root[65], Problem *prob) {
    int hl = 0, hr = 0;
    if (!rope_height(store, left, &hl, prob) || !rope_height(store, right, &hr, prob)) return false;

    if (hl > hr + 1) {
        char lc[2][65];
        if (!node_metrics(store, left, NULL, NULL, NULL, lc, NULL, NULL, prob)) return false;
        int hll = 0, hlr = 0;
        if (!rope_height(store, lc[0], &hll, prob) || !rope_height(store, lc[1], &hlr, prob)) return false;
        if (hll >= hlr) {
            char nr[65];
            if (!rope_branch(store, lc[1], right, nr, prob)) return false;
            return rope_branch(store, lc[0], nr, out_root, prob);
        }
        char lrc[2][65], nl[65], nr[65];
        if (!node_metrics(store, lc[1], NULL, NULL, NULL, lrc, NULL, NULL, prob)) return false;
        if (!rope_branch(store, lc[0], lrc[0], nl, prob)) return false;
        if (!rope_branch(store, lrc[1], right, nr, prob)) return false;
        return rope_branch(store, nl, nr, out_root, prob);
    }

    if (hr > hl + 1) {
        char rc[2][65];
        if (!node_metrics(store, right, NULL, NULL, NULL, rc, NULL, NULL, prob)) return false;
        int hrl = 0, hrr = 0;
        if (!rope_height(store, rc[0], &hrl, prob) || !rope_height(store, rc[1], &hrr, prob)) return false;
        if (hrr >= hrl) {
            char nl[65];
            if (!rope_branch(store, left, rc[0], nl, prob)) return false;
            return rope_branch(store, nl, rc[1], out_root, prob);
        }
        char rlc[2][65], nl[65], nr[65];
        if (!node_metrics(store, rc[0], NULL, NULL, NULL, rlc, NULL, NULL, prob)) return false;
        if (!rope_branch(store, left, rlc[0], nl, prob)) return false;
        if (!rope_branch(store, rlc[1], rc[1], nr, prob)) return false;
        return rope_branch(store, nl, nr, out_root, prob);
    }

    return rope_branch(store, left, right, out_root, prob);
}

bool rope_join(Store *store, const char *left, const char *right, char out_root[65], Problem *prob) {
    if (!left || !left[0]) {
        snprintf(out_root, 65, "%s", right ? right : "");
        return true;
    }
    if (!right || !right[0]) {
        snprintf(out_root, 65, "%s", left);
        return true;
    }
    int hl = 0, hr = 0;
    if (!rope_height(store, left, &hl, prob) || !rope_height(store, right, &hr, prob)) return false;

    if (hl > hr + 1) {
        char lc[2][65], joined[65];
        if (!node_metrics(store, left, NULL, NULL, NULL, lc, NULL, NULL, prob)) return false;
        if (!rope_join(store, lc[1], right, joined, prob)) return false;
        return rope_balance(store, lc[0], joined, out_root, prob);
    }
    if (hr > hl + 1) {
        char rc[2][65], joined[65];
        if (!node_metrics(store, right, NULL, NULL, NULL, rc, NULL, NULL, prob)) return false;
        if (!rope_join(store, left, rc[0], joined, prob)) return false;
        return rope_balance(store, joined, rc[1], out_root, prob);
    }
    return rope_branch(store, left, right, out_root, prob);
}

typedef char LeafId[65];

static bool assemble_leaves(Store *store, LeafId *leaves, size_t start, size_t end,
                            char out_root[65], Problem *prob) {
    if (start == end) {
        out_root[0] = '\0';
        return true;
    }
    if (end - start == 1) {
        snprintf(out_root, 65, "%s", leaves[start]);
        return true;
    }
    size_t mid = start + (end - start) / 2;
    char l[65], r[65];
    if (!assemble_leaves(store, leaves, start, mid, l, prob)) return false;
    if (!assemble_leaves(store, leaves, mid, end, r, prob)) return false;
    return rope_branch(store, l, r, out_root, prob);
}

bool rope_build(Store *store, const char *text, size_t byte_len, char out_root[65], Problem *prob) {
    if (!text || byte_len == 0) {
        out_root[0] = '\0';
        return true;
    }
    size_t cap = 16, count = 0;
    LeafId *leaves = (LeafId *)malloc(cap * sizeof(LeafId));
    if (!leaves) { problem_set(prob, 500, "Out of memory"); return false; }

    size_t pos = 0;
    while (pos < byte_len) {
        size_t next = pos + utf8_byte_offset(text + pos, byte_len - pos, ROPE_CHUNK_SIZE);
        if (next == pos) next = byte_len;
        if (count == cap) {
            cap *= 2;
            LeafId *nl = (LeafId *)realloc(leaves, cap * sizeof(LeafId));
            if (!nl) { free(leaves); problem_set(prob, 500, "Out of memory"); return false; }
            leaves = nl;
        }
        if (!rope_leaf(store, text + pos, next - pos, leaves[count], prob)) {
            free(leaves);
            return false;
        }
        count++;
        pos = next;
    }
    bool ok = assemble_leaves(store, leaves, 0, count, out_root, prob);
    free(leaves);
    return ok;
}

bool rope_split(Store *store, const char *root, size_t position,
                char out_left[65], char out_right[65], Problem *prob) {
    size_t total = 0;
    if (!rope_length(store, root, &total, prob)) return false;
    if (position > total) {
        problem_set(prob, 400, "Character position outside rope");
        return false;
    }
    if (position == 0) {
        out_left[0] = '\0';
        snprintf(out_right, 65, "%s", root ? root : "");
        return true;
    }
    if (position == total) {
        snprintf(out_left, 65, "%s", root ? root : "");
        out_right[0] = '\0';
        return true;
    }

    bool is_leaf = false;
    char ch[2][65], chunk_id[65];
    if (!node_metrics(store, root, NULL, NULL, NULL, ch, chunk_id, &is_leaf, prob)) return false;

    if (is_leaf) {
        const uint8_t *payload = NULL;
        size_t plen = 0;
        if (!store_chunk(store, chunk_id, &payload, &plen, prob)) return false;
        size_t split_byte = utf8_byte_offset((const char *)payload, plen, position);
        if (!rope_leaf(store, (const char *)payload, split_byte, out_left, prob)) return false;
        return rope_leaf(store, (const char *)payload + split_byte, plen - split_byte, out_right, prob);
    }

    size_t weight = 0;
    if (!rope_length(store, ch[0], &weight, prob)) return false;
    if (position < weight) {
        char a[65], b[65];
        if (!rope_split(store, ch[0], position, a, b, prob)) return false;
        snprintf(out_left, 65, "%s", a);
        return rope_join(store, b, ch[1], out_right, prob);
    }
    char a[65], b[65];
    if (!rope_split(store, ch[1], position - weight, a, b, prob)) return false;
    if (!rope_join(store, ch[0], a, out_left, prob)) return false;
    snprintf(out_right, 65, "%s", b);
    return true;
}

bool rope_replace(Store *store, const char *root, size_t start, size_t end,
                  const char *text, size_t byte_len, char out_root[65], Problem *prob) {
    size_t total = 0;
    if (!rope_length(store, root, &total, prob)) return false;
    if (start > end || end > total) {
        problem_set(prob, 400, "Invalid replacement range");
        return false;
    }
    char left[65], rem[65], unused[65], right[65], mid[65], lr[65];
    if (!rope_split(store, root, start, left, rem, prob)) return false;
    if (!rope_split(store, rem, end - start, unused, right, prob)) return false;
    if (!rope_build(store, text, byte_len, mid, prob)) return false;
    if (!rope_join(store, left, mid, lr, prob)) return false;
    return rope_join(store, lr, right, out_root, prob);
}

bool rope_insert(Store *store, const char *root, size_t position,
                 const char *text, size_t byte_len, char out_root[65], Problem *prob) {
    return rope_replace(store, root, position, position, text, byte_len, out_root, prob);
}

bool rope_delete(Store *store, const char *root, size_t start, size_t end, char out_root[65], Problem *prob) {
    return rope_replace(store, root, start, end, "", 0, out_root, prob);
}

bool rope_reconstruct(Store *store, const char *root, char **out_text, size_t *out_bytes, Problem *prob) {
    Buf b;
    buf_init(&b);
    if (!root || !root[0]) {
        *out_text = buf_detach(&b, out_bytes);
        return true;
    }

    size_t cap = 64, sp = 0;
    char **stack = (char **)malloc(cap * sizeof(char *));
    if (!stack) { problem_set(prob, 500, "Out of memory"); return false; }
    stack[sp++] = xstrdup(root);

    bool ok = true;
    while (sp > 0) {
        char *key = stack[--sp];
        bool is_leaf = false;
        char ch[2][65], chunk_id[65];
        if (!node_metrics(store, key, NULL, NULL, NULL, ch, chunk_id, &is_leaf, prob)) {
            free(key);
            ok = false;
            break;
        }
        free(key);
        if (is_leaf) {
            const uint8_t *payload = NULL;
            size_t plen = 0;
            if (!store_chunk(store, chunk_id, &payload, &plen, prob)) { ok = false; break; }
            if (!buf_append(&b, payload, plen)) { ok = false; break; }
        } else {
            if (sp + 2 > cap) {
                cap *= 2;
                char **ns = (char **)realloc(stack, cap * sizeof(char *));
                if (!ns) { ok = false; break; }
                stack = ns;
            }
            stack[sp++] = xstrdup(ch[1]);
            stack[sp++] = xstrdup(ch[0]);
        }
    }

    for (size_t i = 0; i < sp; i++) free(stack[i]);
    free(stack);
    if (!ok) {
        buf_free(&b);
        return false;
    }
    *out_text = buf_detach(&b, out_bytes);
    return *out_text != NULL;
}

bool rope_update(Store *store, const char *root, const char *text, size_t byte_len,
                 char out_root[65], Problem *prob) {
    char *prev = NULL;
    size_t prev_bytes = 0;
    if (!rope_reconstruct(store, root, &prev, &prev_bytes, prob)) return false;

    if (prev_bytes == byte_len && (byte_len == 0 || memcmp(prev, text, byte_len) == 0)) {
        free(prev);
        snprintf(out_root, 65, "%s", root ? root : "");
        return true;
    }

    /* Find longest common prefix and suffix on UTF-8 codepoint boundaries */
    size_t i_prev = 0, i_new = 0, prefix_cp = 0;
    while (i_prev < prev_bytes && i_new < byte_len) {
        size_t s1 = utf8_char_len((unsigned char)prev[i_prev]);
        size_t s2 = utf8_char_len((unsigned char)text[i_new]);
        if (i_prev + s1 > prev_bytes) s1 = prev_bytes - i_prev;
        if (i_new + s2 > byte_len) s2 = byte_len - i_new;
        if (s1 != s2 || memcmp(prev + i_prev, text + i_new, s1) != 0) break;
        i_prev += s1;
        i_new += s2;
        prefix_cp++;
    }

    size_t prev_rem_cp = utf8_strlen(prev + i_prev, prev_bytes - i_prev);
    size_t new_rem_cp = utf8_strlen(text + i_new, byte_len - i_new);
    size_t max_suffix_cp = prev_rem_cp < new_rem_cp ? prev_rem_cp : new_rem_cp;

    size_t end_prev = prev_bytes;
    size_t end_new = byte_len;
    size_t suffix_cp = 0;
    while (suffix_cp < max_suffix_cp) {
        /* Step back one UTF-8 codepoint in both strings */
        size_t p1 = end_prev - 1;
        while (p1 > i_prev && (((unsigned char)prev[p1] & 0xC0) == 0x80)) p1--;
        size_t p2 = end_new - 1;
        while (p2 > i_new && (((unsigned char)text[p2] & 0xC0) == 0x80)) p2--;
        size_t s1 = end_prev - p1;
        size_t s2 = end_new - p2;
        if (s1 != s2 || memcmp(prev + p1, text + p2, s1) != 0) break;
        end_prev = p1;
        end_new = p2;
        suffix_cp++;
    }

    size_t prev_total_cp = prefix_cp + prev_rem_cp;
    free(prev);
    return rope_replace(store, root, prefix_cp, prev_total_cp - suffix_cp,
                        text + i_new, end_new - i_new, out_root, prob);
}
