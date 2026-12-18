#ifndef ANGEL_CRYPTO_X25519_H
#define ANGEL_CRYPTO_X25519_H

#include <stdint.h>

/*
 * RFC 7748 X25519.
 *
 * x25519_public_key() derives a public key from a 32-byte private scalar.
 * x25519_shared_secret() derives a shared secret and rejects an all-zero
 * result (including low-order peer public keys).
 *
 * Returns 1 on success and 0 on failure. Output is cleared on failure.
 */
int x25519_public_key(uint8_t public_key[32],
                      const uint8_t private_key[32]);

int x25519_shared_secret(uint8_t shared_secret[32],
                         const uint8_t private_key[32],
                         const uint8_t peer_public_key[32]);

/* RFC 7748 known-answer and low-order-point tests. */
int x25519_self_test(void);

#endif
