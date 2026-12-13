#ifndef ANGEL_CRYPTO_HMAC_H
#define ANGEL_CRYPTO_HMAC_H

#include <stdint.h>
#include <stddef.h>

#include "sha256.h"

#define HMAC_SHA256_BLOCK_SIZE 64
#define HMAC_SHA256_DIGEST_SIZE SHA256_DIGEST_SIZE

void hmac_sha256(
    const uint8_t *key,
    size_t key_length,
    const uint8_t *data,
    size_t data_length,
    uint8_t digest[HMAC_SHA256_DIGEST_SIZE]
);

int hmac_sha256_verify(
    const uint8_t *key,
    size_t key_length,
    const uint8_t *data,
    size_t data_length,
    const uint8_t expected[HMAC_SHA256_DIGEST_SIZE]
);

int hmac_sha256_self_test(void);

#endif