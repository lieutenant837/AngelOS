#ifndef ANGEL_CRYPTO_SHA512_H
#define ANGEL_CRYPTO_SHA512_H

#include <stdint.h>
#include <stddef.h>

#define SHA512_DIGEST_SIZE 64

typedef struct {
    uint64_t state[8];
    uint64_t bit_length_high;
    uint64_t bit_length_low;
    uint8_t buffer[128];
    uint32_t buffer_length;
} sha512_context_t;

void sha512_init(sha512_context_t *ctx);
void sha512_update(sha512_context_t *ctx, const uint8_t *data, size_t length);
void sha512_final(sha512_context_t *ctx, uint8_t digest[SHA512_DIGEST_SIZE]);
void sha512_compute(const uint8_t *data, size_t length,
                    uint8_t digest[SHA512_DIGEST_SIZE]);
int sha512_self_test(void);

#endif
