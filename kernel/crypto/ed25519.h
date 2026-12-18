#ifndef ANGEL_CRYPTO_ED25519_H
#define ANGEL_CRYPTO_ED25519_H
#include <stddef.h>
#include <stdint.h>
#define ED25519_PUBLIC_KEY_SIZE 32
#define ED25519_PRIVATE_SEED_SIZE 32
#define ED25519_SIGNATURE_SIZE 64
int ed25519_public_key(uint8_t public_key[32], const uint8_t seed[32]);
int ed25519_sign(uint8_t signature[64], const uint8_t *message,
                 size_t message_length, const uint8_t seed[32]);
int ed25519_verify(const uint8_t signature[64], const uint8_t *message,
                   size_t message_length, const uint8_t public_key[32]);
int ed25519_self_test(void);
#endif
