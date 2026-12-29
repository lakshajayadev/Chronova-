#ifndef CHRONOVA_COMMON_H
#define CHRONOVA_COMMON_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} Buf;

static inline void buf_init(Buf *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static inline void buf_free(Buf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static inline bool buf_reserve(Buf *b, size_t extra) {
    size_t need = b->len + extra + 1;
    if (need <= b->cap) return true;
    size_t ncap = b->cap ? b->cap : 128;
    while (ncap < need) {
        if (ncap > ((size_t)-1) / 2) {
            ncap = need;
            break;
        }
        ncap *= 2;
    }
    char *nd = (char *)realloc(b->data, ncap);
    if (!nd) return false;
    b->data = nd;
    b->cap = ncap;
    return true;
}

static inline bool buf_append(Buf *b, const void *ptr, size_t n) {
    if (!buf_reserve(b, n)) return false;
    if (n > 0 && ptr) memcpy(b->data + b->len, ptr, n);
    b->len += n;
    b->data[b->len] = '\0';
    return true;
}

static inline bool buf_append_str(Buf *b, const char *s) {
    return buf_append(b, s, strlen(s));
}

static inline bool buf_append_char(Buf *b, char c) {
    return buf_append(b, &c, 1);
}

static inline char *buf_detach(Buf *b, size_t *out_len) {
    if (!b->data) {
        char *empty = (char *)malloc(1);
        if (empty) empty[0] = '\0';
        if (out_len) *out_len = 0;
        return empty;
    }
    char *res = b->data;
    if (out_len) *out_len = b->len;
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    return res;
}

typedef struct {
    int status;
    char message[512];
} Problem;

static inline void problem_clear(Problem *p) {
    if (!p) return;
    p->status = 0;
    p->message[0] = '\0';
}

static inline void problem_set(Problem *p, int status, const char *msg) {
    if (!p) return;
    p->status = status;
    snprintf(p->message, sizeof(p->message), "%s", msg ? msg : "Error");
}

static inline char *xstrdup(const char *s) {
    if (!s) return NULL;
    size_t n = strlen(s);
    char *copy = (char *)malloc(n + 1);
    if (copy) memcpy(copy, s, n + 1);
    return copy;
}

static inline char *xstrndup(const char *s, size_t n) {
    char *copy = (char *)malloc(n + 1);
    if (copy) {
        if (n > 0 && s) memcpy(copy, s, n);
        copy[n] = '\0';
    }
    return copy;
}

/* UTF-8 helpers: count Unicode codepoints and advance by N codepoints */
static inline size_t utf8_char_len(unsigned char c) {
    if ((c & 0x80) == 0) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static inline size_t utf8_strlen(const char *s, size_t byte_len) {
    size_t count = 0;
    size_t i = 0;
    while (i < byte_len) {
        size_t step = utf8_char_len((unsigned char)s[i]);
        if (i + step > byte_len) step = byte_len - i;
        i += step;
        count++;
    }
    return count;
}

static inline size_t utf8_byte_offset(const char *s, size_t byte_len, size_t cp_index) {
    size_t count = 0;
    size_t i = 0;
    while (i < byte_len && count < cp_index) {
        size_t step = utf8_char_len((unsigned char)s[i]);
        if (i + step > byte_len) step = byte_len - i;
        i += step;
        count++;
    }
    return i;
}

static inline bool utf8_validate(const char *s, size_t len) {
    size_t i = 0;
    while (i < len) {
        unsigned char c = (unsigned char)s[i];
        if (c <= 0x7F) {
            i++;
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 >= len) return false;
            unsigned char c1 = (unsigned char)s[i + 1];
            if ((c1 & 0xC0) != 0x80) return false;
            uint32_t cp = ((uint32_t)(c & 0x1F) << 6) | (c1 & 0x3F);
            if (cp < 0x80) return false;
            i += 2;
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 >= len) return false;
            unsigned char c1 = (unsigned char)s[i + 1];
            unsigned char c2 = (unsigned char)s[i + 2];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
            uint32_t cp = ((uint32_t)(c & 0x0F) << 12) | ((uint32_t)(c1 & 0x3F) << 6) | (c2 & 0x3F);
            if (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
            i += 3;
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 >= len) return false;
            unsigned char c1 = (unsigned char)s[i + 1];
            unsigned char c2 = (unsigned char)s[i + 2];
            unsigned char c3 = (unsigned char)s[i + 3];
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return false;
            uint32_t cp = ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(c1 & 0x3F) << 12) |
                          ((uint32_t)(c2 & 0x3F) << 6) | (c3 & 0x3F);
            if (cp < 0x10000 || cp > 0x10FFFF) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

#endif
