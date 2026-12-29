#include "base64.h"
#include <stdlib.h>

static const char B64_ENC[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

char *base64_encode(const uint8_t *data, size_t len, size_t *out_len) {
    size_t elen = ((len + 2) / 3) * 4;
    char *out = (char *)malloc(elen + 1);
    if (!out) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t a = data[i];
        uint32_t b = (i + 1 < len) ? data[i + 1] : 0;
        uint32_t c = (i + 2 < len) ? data[i + 2] : 0;
        uint32_t triple = (a << 16) | (b << 8) | c;
        out[j++] = B64_ENC[(triple >> 18) & 0x3F];
        out[j++] = B64_ENC[(triple >> 12) & 0x3F];
        out[j++] = (i + 1 < len) ? B64_ENC[(triple >> 6) & 0x3F] : '=';
        out[j++] = (i + 2 < len) ? B64_ENC[triple & 0x3F] : '=';
    }
    out[j] = '\0';
    if (out_len) *out_len = j;
    return out;
}

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

uint8_t *base64_decode(const char *str, size_t len, size_t *out_len) {
    if (!str || (len % 4) != 0) return NULL;
    if (len == 0) {
        uint8_t *empty = (uint8_t *)malloc(1);
        if (out_len) *out_len = 0;
        return empty;
    }
    size_t pad = 0;
    if (str[len - 1] == '=') pad++;
    if (str[len - 2] == '=') pad++;
    size_t dlen = (len / 4) * 3 - pad;
    uint8_t *out = (uint8_t *)malloc(dlen + 1);
    if (!out) return NULL;

    size_t j = 0;
    for (size_t i = 0; i < len; i += 4) {
        int a = b64_val((unsigned char)str[i]);
        int b = b64_val((unsigned char)str[i + 1]);
        bool is_last = (i + 4 == len);
        int c = (str[i + 2] == '=' && is_last) ? 0 : b64_val((unsigned char)str[i + 2]);
        int d = (str[i + 3] == '=' && is_last) ? 0 : b64_val((unsigned char)str[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) {
            free(out);
            return NULL;
        }
        if (str[i + 2] == '=' && str[i + 3] != '=') {
            free(out);
            return NULL;
        }
        uint32_t triple = ((uint32_t)a << 18) | ((uint32_t)b << 12) | ((uint32_t)c << 6) | (uint32_t)d;
        if (j < dlen) out[j++] = (uint8_t)((triple >> 16) & 0xFF);
        if (j < dlen) out[j++] = (uint8_t)((triple >> 8) & 0xFF);
        if (j < dlen) out[j++] = (uint8_t)(triple & 0xFF);
    }
    out[dlen] = 0;
    if (out_len) *out_len = dlen;
    return out;
}
