#ifndef ANGEL_CRYPTO_CERT_H
#define ANGEL_CRYPTO_CERT_H
#include <stddef.h>
#include <stdint.h>
#include "ed25519.h"

#define AOS_CERT_NAME_SIZE 64U
#define AOS_CERT_SERIAL_SIZE 16U
#define AOS_CERT_SIGNATURE_SIZE 64U
#define AOS_CERT_MAX_TRUST_ANCHORS 8U

#define AOS_CERT_OK 0
#define AOS_CERT_ERR_ARGUMENT -1
#define AOS_CERT_ERR_FORMAT -2
#define AOS_CERT_ERR_ISSUER -3
#define AOS_CERT_ERR_SIGNATURE -4
#define AOS_CERT_ERR_TIME -5
#define AOS_CERT_ERR_IDENTITY -6
#define AOS_CERT_ERR_TRUST -7

typedef struct {
    uint8_t serial[AOS_CERT_SERIAL_SIZE];
    uint64_t not_before;
    uint64_t not_after;
    char subject[AOS_CERT_NAME_SIZE];
    char issuer[AOS_CERT_NAME_SIZE];
    uint8_t subject_public_key[ED25519_PUBLIC_KEY_SIZE];
    uint8_t issuer_public_key[ED25519_PUBLIC_KEY_SIZE];
    uint8_t signature[AOS_CERT_SIGNATURE_SIZE];
} aos_certificate_t;

typedef struct {
    uint8_t public_keys[AOS_CERT_MAX_TRUST_ANCHORS][ED25519_PUBLIC_KEY_SIZE];
    size_t count;
} aos_cert_trust_store_t;

/* AngelOS-native v1 certificate format; not an X.509 DER certificate. */
int aos_cert_issue(aos_certificate_t *cert, const uint8_t issuer_seed[32]);
int aos_cert_verify(const aos_certificate_t *cert,
                    const uint8_t trusted_issuer_public_key[32],
                    uint64_t unix_time, const char *expected_identity);
void aos_cert_trust_store_init(aos_cert_trust_store_t *store);
int aos_cert_trust_store_add(aos_cert_trust_store_t *store,
                             const uint8_t root_public_key[32]);
int aos_cert_validate_chain(const aos_certificate_t *chain, size_t chain_length,
                            const aos_cert_trust_store_t *trust_store,
                            uint64_t unix_time, const char *expected_identity);
int aos_cert_self_test(void);

#endif
