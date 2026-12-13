#ifndef ANGEL_CRYPTO_HKDF_H
#define ANGEL_CRYPTO_HKDF_H

#include <stddef.h>
#include <stdint.h>

#define HKDF_SHA256_HASH_SIZE 32U
#define HKDF_SHA256_MAX_OUTPUT (255U * HKDF_SHA256_HASH_SIZE)

int hkdf_sha256_extract(
    const uint8_t *salt, size_t salt_length,
    const uint8_t *ikm, size_t ikm_length,
    uint8_t prk[HKDF_SHA256_HASH_SIZE]);

int hkdf_sha256_expand(
    const uint8_t prk[HKDF_SHA256_HASH_SIZE],
    const uint8_t *info, size_t info_length,
    uint8_t *output, size_t output_length);

int hkdf_sha256(
    const uint8_t *salt, size_t salt_length,
    const uint8_t *ikm, size_t ikm_length,
    const uint8_t *info, size_t info_length,
    uint8_t *output, size_t output_length);

int hkdf_sha256_self_test(void);

#endif
