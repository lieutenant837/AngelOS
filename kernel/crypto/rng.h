#ifndef ANGEL_CRYPTO_RNG_H
#define ANGEL_CRYPTO_RNG_H

#include <stdint.h>
#include <stddef.h>

#define RNG_MAX_REQUEST_SIZE 1024U
#define RNG_RESEED_INTERVAL 65536ULL
#define RNG_RESEED_BYTE_LIMIT (1024ULL * 1024ULL)

typedef enum {
    RNG_ENTROPY_NONE = 0,
    RNG_ENTROPY_RDSEED,
    RNG_ENTROPY_RDRAND
} rng_entropy_source_t;

/* Initialize once during boot, before normal task execution. */
int rng_init(void);

/* Generate cryptographically secure bytes. Returns 1 on success. */
int rng_generate(uint8_t *output, size_t length);

int rng_is_ready(void);
rng_entropy_source_t rng_get_entropy_source(void);
uint64_t rng_get_reseed_counter(void);
uint64_t rng_get_generated_bytes(void);
const char *rng_get_failure_reason(void);

/* Deterministic NIST-style HMAC-DRBG known-answer test; no hardware required. */
int rng_self_test(void);

#endif
