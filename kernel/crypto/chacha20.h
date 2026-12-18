#ifndef ANGEL_CRYPTO_CHACHA20_H
#define ANGEL_CRYPTO_CHACHA20_H

#include <stddef.h>
#include <stdint.h>

#define CHACHA20_KEY_SIZE 32U
#define CHACHA20_NONCE_SIZE 12U
#define CHACHA20_BLOCK_SIZE 64U

void chacha20_block(
    const uint8_t key[CHACHA20_KEY_SIZE],
    uint32_t counter,
    const uint8_t nonce[CHACHA20_NONCE_SIZE],
    uint8_t output[CHACHA20_BLOCK_SIZE]);

int chacha20_xor(
    const uint8_t key[CHACHA20_KEY_SIZE],
    const uint8_t nonce[CHACHA20_NONCE_SIZE],
    uint32_t counter,
    const uint8_t *input,
    uint8_t *output,
    size_t length);

int chacha20_self_test(void);

#endif
