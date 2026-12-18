#ifndef ANGEL_CRYPTO_AEAD_H
#define ANGEL_CRYPTO_AEAD_H

#include <stddef.h>
#include <stdint.h>

#include "chacha20.h"
#include "poly1305.h"

#define CHACHA20_POLY1305_KEY_SIZE   32U
#define CHACHA20_POLY1305_NONCE_SIZE 12U
#define CHACHA20_POLY1305_TAG_SIZE   16U

/*
 * RFC 8439 ChaCha20-Poly1305 AEAD.
 *
 * Encryption permits input == output. Decryption authenticates the complete
 * ciphertext before writing plaintext. On authentication failure, output is
 * zeroed for 'length' bytes.
 *
 * The caller MUST ensure a nonce is never reused with the same key.
 * AAD and input may be NULL only when their respective lengths are zero.
 */
int chacha20_poly1305_encrypt(
    const uint8_t key[CHACHA20_POLY1305_KEY_SIZE],
    const uint8_t nonce[CHACHA20_POLY1305_NONCE_SIZE],
    const uint8_t *aad, size_t aad_length,
    const uint8_t *plaintext, uint8_t *ciphertext, size_t length,
    uint8_t tag[CHACHA20_POLY1305_TAG_SIZE]);

int chacha20_poly1305_decrypt(
    const uint8_t key[CHACHA20_POLY1305_KEY_SIZE],
    const uint8_t nonce[CHACHA20_POLY1305_NONCE_SIZE],
    const uint8_t *aad, size_t aad_length,
    const uint8_t *ciphertext, uint8_t *plaintext, size_t length,
    const uint8_t tag[CHACHA20_POLY1305_TAG_SIZE]);

int chacha20_poly1305_self_test(void);

#endif
