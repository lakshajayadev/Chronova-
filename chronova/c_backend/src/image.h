#ifndef CHRONOVA_IMAGE_H
#define CHRONOVA_IMAGE_H

#include "common.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int width;
    int height;
    uint8_t *pixels; /* RGBA, width * height * 4 bytes */
} ImageRGBA;

/* Initialize COM for WIC on the current thread (safe to call once at startup). */
bool img_system_init(void);
void img_system_shutdown(void);

void img_free(ImageRGBA *img);
bool img_alloc(ImageRGBA *img, int width, int height);
bool img_clone(const ImageRGBA *src, ImageRGBA *dst);

/* Decode PNG, JPEG, or WebP payload to RGBA, enforcing prototype limits and EXIF/resize. */
bool img_decode(const uint8_t *payload, size_t len, bool for_upload, ImageRGBA *out, Problem *prob);

/* Encode RGBA image to PNG bytes. Caller frees *out_bytes. */
bool img_encode_png(const ImageRGBA *img, uint8_t **out_bytes, size_t *out_len, Problem *prob);

/* Demo drawing helpers for seed_demo */
void img_draw_circle_outline(ImageRGBA *img, int cx, int cy, int radius, int thickness,
                             uint8_t r, uint8_t g, uint8_t b, uint8_t a);
void img_draw_rounded_rect(ImageRGBA *img, int x0, int y0, int x1, int y1, int radius,
                           uint8_t r, uint8_t g, uint8_t b, uint8_t a);
void img_draw_text(ImageRGBA *img, int x, int y, const char *text, int pixel_height,
                   uint8_t r, uint8_t g, uint8_t b, uint8_t a);
void img_to_grayscale(ImageRGBA *img);

#endif
