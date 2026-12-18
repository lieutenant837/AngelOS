#ifndef ANGEL_CRYPTO_POLY1305_H
#define ANGEL_CRYPTO_POLY1305_H

#include <stddef.h>
#include <stdint.h>

#define POLY1305_KEY_SIZE 32U
#define POLY1305_TAG_SIZE 16U
#define POLY1305_BLOCK_SIZE 16U

typedef struct {
    uint32_t r[5];
    uint32_t h[5];
    uint32_t pad[4];
    uint8_t buffer[POLY1305_BLOCK_SIZE];
    size_t leftover;
    int finalized;
} poly1305_context_t;

int poly1305_init(poly1305_context_t *ctx,
                  const uint8_t key[POLY1305_KEY_SIZE]);
int poly1305_update(poly1305_context_t *ctx,
                    const uint8_t *message, size_t length);
int poly1305_finish(poly1305_context_t *ctx,
                    uint8_t tag[POLY1305_TAG_SIZE]);
int poly1305_auth(uint8_t tag[POLY1305_TAG_SIZE],
                  const uint8_t *message, size_t length,
                  const uint8_t key[POLY1305_KEY_SIZE]);
int poly1305_verify(const uint8_t expected[POLY1305_TAG_SIZE],
                    const uint8_t actual[POLY1305_TAG_SIZE]);
int poly1305_self_test(void);

#endif
