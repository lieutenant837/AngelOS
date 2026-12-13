#ifndef ANGEL_CRYPTO_SHA256_H
#define ANGEL_CRYPTO_SHA256_H

#include <stdint.h>
#include <stddef.h>

#define SHA256_DIGEST_SIZE 32

typedef struct {
    uint32_t state[8];
    uint64_t bit_length;
    uint8_t buffer[64];
    uint32_t buffer_length;
} sha256_context_t;

void sha256_init(sha256_context_t *ctx);

void sha256_update(
    sha256_context_t *ctx,
    const uint8_t *data,
    size_t length
);

void sha256_final(
    sha256_context_t *ctx,
    uint8_t digest[SHA256_DIGEST_SIZE]
);

void sha256_compute(
    const uint8_t *data,
    size_t length,
    uint8_t digest[SHA256_DIGEST_SIZE]
);

int sha256_self_test(void);

#endif
