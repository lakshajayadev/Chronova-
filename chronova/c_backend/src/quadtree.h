#ifndef CHRONOVA_QUADTREE_H
#define CHRONOVA_QUADTREE_H

#include "store.h"
#include "image.h"
#include <stdbool.h>
#include <stddef.h>

#define QUAD_BLOCK_SIZE 32

typedef struct {
    int x;
    int y;
    int w;
    int h;
} QuadRegion;

/* Returns 1, 2, or 4 regions in NW, NE, SW, SE order. */
int quad_regions(int width, int height, QuadRegion out[4]);

bool quad_build(Store *store, const ImageRGBA *img, const char *previous_root,
                char out_root[65], Problem *prob);

bool quad_reconstruct(Store *store, const char *root, ImageRGBA *out_img, Problem *prob);

#endif
