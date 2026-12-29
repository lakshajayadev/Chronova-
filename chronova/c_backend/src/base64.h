#ifndef CHRONOVA_BASE64_H
#define CHRONOVA_BASE64_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* Caller frees returned buffer */
char *base64_encode(const uint8_t *data, size_t len, size_t *out_len);

/* Strict base64 decode; returns NULL on invalid input. Caller frees returned buffer. */
uint8_t *base64_decode(const char *str, size_t len, size_t *out_len);

#endif
