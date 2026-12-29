#ifndef CHRONOVA_SHA256_H
#define CHRONOVA_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t state[8];
    uint64_t count;
    uint8_t buf[64];
} Sha256Ctx;

void sha256_init(Sha256Ctx *ctx);
void sha256_update(Sha256Ctx *ctx, const void *data, size_t len);
void sha256_final(Sha256Ctx *ctx, uint8_t digest[32]);

void sha256_hex(const void *data, size_t len, char out_hex[65]);

#endif
