#include "cert.h"
#include <stddef.h>
#include <stdint.h>

#define CERT_SIGNED_SIZE (8U + 16U + 8U + 8U + AOS_CERT_NAME_SIZE + AOS_CERT_NAME_SIZE + 32U + 32U)
#define CERT_MAGIC_0 'A'
#define CERT_MAGIC_1 'O'
#define CERT_MAGIC_2 'S'
#define CERT_MAGIC_3 'C'

static void cert_copy(uint8_t *d, const uint8_t *s, size_t n)
{
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}
static void cert_zero(uint8_t *d, size_t n)
{
    for (size_t i = 0; i < n; ++i) d[i] = 0;
}
static void put64(uint8_t *p, uint64_t v)
{
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (i * 8));
}
static int fixed_string_valid(const char s[AOS_CERT_NAME_SIZE])
{
    size_t i;
    for (i = 0; i < AOS_CERT_NAME_SIZE; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0) return i != 0;
        if (c < 0x20 || c > 0x7e) return 0;
    }
    return 0;
}
static int string_equal(const char *a, const char *b)
{
    size_t i = 0;
    if (!a || !b) return 0;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) return 0;
        ++i;
    }
    return a[i] == b[i];
}
static int all_zero(const uint8_t *p, size_t n)
{
    uint8_t v = 0;
    for (size_t i = 0; i < n; ++i) v |= p[i];
    return v == 0;
}
static int serialize(const aos_certificate_t *c, uint8_t out[CERT_SIGNED_SIZE])
{
    size_t o = 0;
    if (!c || !fixed_string_valid(c->subject) || !fixed_string_valid(c->issuer) ||
        c->not_after <= c->not_before ||
        all_zero(c->serial, sizeof(c->serial)) ||
        all_zero(c->subject_public_key, 32) || all_zero(c->issuer_public_key, 32))
        return AOS_CERT_ERR_FORMAT;

    out[o++] = CERT_MAGIC_0; out[o++] = CERT_MAGIC_1;
    out[o++] = CERT_MAGIC_2; out[o++] = CERT_MAGIC_3;
    out[o++] = 1; /* format version */
    out[o++] = 0; out[o++] = 0; out[o++] = 0;
    cert_copy(out + o, c->serial, 16); o += 16;
    put64(out + o, c->not_before); o += 8;
    put64(out + o, c->not_after); o += 8;
    cert_copy(out + o, (const uint8_t *)c->subject, AOS_CERT_NAME_SIZE); o += AOS_CERT_NAME_SIZE;
    cert_copy(out + o, (const uint8_t *)c->issuer, AOS_CERT_NAME_SIZE); o += AOS_CERT_NAME_SIZE;
    cert_copy(out + o, c->subject_public_key, 32); o += 32;
    cert_copy(out + o, c->issuer_public_key, 32); o += 32;
    return o == CERT_SIGNED_SIZE ? AOS_CERT_OK : AOS_CERT_ERR_FORMAT;
}

int aos_cert_issue(aos_certificate_t *cert, const uint8_t issuer_seed[32])
{
    uint8_t issuer_public[32];
    uint8_t encoded[CERT_SIGNED_SIZE];
    if (!cert || !issuer_seed) return AOS_CERT_ERR_ARGUMENT;
    if (ed25519_public_key(issuer_public, issuer_seed) == 0)
        return AOS_CERT_ERR_ARGUMENT;
    cert_copy(cert->issuer_public_key, issuer_public, 32);
    if (serialize(cert, encoded) != AOS_CERT_OK) return AOS_CERT_ERR_FORMAT;
    if (ed25519_sign(cert->signature, encoded, sizeof(encoded), issuer_seed) == 0)
        return AOS_CERT_ERR_SIGNATURE;
    return AOS_CERT_OK;
}

int aos_cert_verify(const aos_certificate_t *cert,
                    const uint8_t trusted_issuer_public_key[32],
                    uint64_t unix_time, const char *expected_identity)
{
    uint8_t encoded[CERT_SIGNED_SIZE];
    if (!cert || !trusted_issuer_public_key || !expected_identity)
        return AOS_CERT_ERR_ARGUMENT;
    if (serialize(cert, encoded) != AOS_CERT_OK) return AOS_CERT_ERR_FORMAT;
    uint8_t diff = 0;
    for (size_t i = 0; i < 32; ++i)
        diff |= cert->issuer_public_key[i] ^ trusted_issuer_public_key[i];
    if (diff) return AOS_CERT_ERR_ISSUER;
    if (unix_time < cert->not_before || unix_time > cert->not_after)
        return AOS_CERT_ERR_TIME;
    if (!string_equal(cert->subject, expected_identity))
        return AOS_CERT_ERR_IDENTITY;
    if (ed25519_verify(cert->signature, encoded, sizeof(encoded),
                       trusted_issuer_public_key) == 0)
        return AOS_CERT_ERR_SIGNATURE;
    return AOS_CERT_OK;
}


void aos_cert_trust_store_init(aos_cert_trust_store_t *store)
{
    if (!store) return;
    cert_zero((uint8_t *)store, sizeof(*store));
}

int aos_cert_trust_store_add(aos_cert_trust_store_t *store,
                             const uint8_t root_public_key[32])
{
    if (!store || !root_public_key || all_zero(root_public_key, 32))
        return AOS_CERT_ERR_ARGUMENT;
    for (size_t i = 0; i < store->count && i < AOS_CERT_MAX_TRUST_ANCHORS; ++i) {
        uint8_t diff = 0;
        for (size_t j = 0; j < 32; ++j)
            diff |= store->public_keys[i][j] ^ root_public_key[j];
        if (!diff) return AOS_CERT_OK;
    }
    if (store->count >= AOS_CERT_MAX_TRUST_ANCHORS)
        return AOS_CERT_ERR_TRUST;
    cert_copy(store->public_keys[store->count], root_public_key, 32);
    store->count++;
    return AOS_CERT_OK;
}

int aos_cert_validate_chain(const aos_certificate_t *chain, size_t chain_length,
                            const aos_cert_trust_store_t *trust_store,
                            uint64_t unix_time, const char *expected_identity)
{
    if (!chain || !trust_store || !expected_identity || chain_length == 0 ||
        chain_length > 8 || trust_store->count > AOS_CERT_MAX_TRUST_ANCHORS)
        return AOS_CERT_ERR_ARGUMENT;

    /* Each child is signed by the subject key in the next certificate. */
    for (size_t i = 0; i + 1 < chain_length; ++i) {
        if (!string_equal(chain[i].issuer, chain[i + 1].subject))
            return AOS_CERT_ERR_ISSUER;
        int r = aos_cert_verify(&chain[i], chain[i + 1].subject_public_key,
                                unix_time, i == 0 ? expected_identity : chain[i].subject);
        if (r != AOS_CERT_OK) return r;
    }

    /* The final certificate must be a self-issued root present in the trust store. */
    const aos_certificate_t *root = &chain[chain_length - 1];
    if (!string_equal(root->subject, root->issuer))
        return AOS_CERT_ERR_ISSUER;
    for (size_t a = 0; a < trust_store->count; ++a) {
        uint8_t diff = 0;
        for (size_t j = 0; j < 32; ++j)
            diff |= root->subject_public_key[j] ^ trust_store->public_keys[a][j];
        if (!diff) {
            return aos_cert_verify(root, trust_store->public_keys[a],
                                   unix_time, root->subject);
        }
    }
    return AOS_CERT_ERR_TRUST;
}

int aos_cert_self_test(void)
{
    aos_certificate_t c;
    uint8_t ca_seed[32], leaf_seed[32], ca_public[32], leaf_public[32];
    cert_zero((uint8_t *)&c, sizeof(c));
    for (size_t i = 0; i < 32; ++i) {
        ca_seed[i] = (uint8_t)(i + 1);
        leaf_seed[i] = (uint8_t)(0xa0U + i);
    }
    if (ed25519_public_key(ca_public, ca_seed) == 0 ||
        ed25519_public_key(leaf_public, leaf_seed) == 0) return -1;
    for (size_t i = 0; i < 16; ++i) c.serial[i] = (uint8_t)(i + 1);
    c.not_before = 1000; c.not_after = 9000;
    const char subject[] = "angelos.example";
    const char issuer[] = "AngelOS Test Root";
    cert_copy((uint8_t *)c.subject, (const uint8_t *)subject, sizeof(subject));
    cert_copy((uint8_t *)c.issuer, (const uint8_t *)issuer, sizeof(issuer));
    cert_copy(c.subject_public_key, leaf_public, 32);
    if (aos_cert_issue(&c, ca_seed) != AOS_CERT_OK) return -2;
    if (aos_cert_verify(&c, ca_public, 2000, subject) != AOS_CERT_OK) return -3;
    if (aos_cert_verify(&c, ca_public, 999, subject) != AOS_CERT_ERR_TIME) return -4;
    if (aos_cert_verify(&c, ca_public, 2000, "wrong.example") != AOS_CERT_ERR_IDENTITY) return -5;
    c.not_after++;
    if (aos_cert_verify(&c, ca_public, 2000, subject) != AOS_CERT_ERR_SIGNATURE) return -6;
    c.not_after--;
    if (aos_cert_verify(&c, leaf_public, 2000, subject) != AOS_CERT_ERR_ISSUER) return -7;

    aos_certificate_t root;
    cert_zero((uint8_t *)&root, sizeof(root));
    for (size_t i = 0; i < 16; ++i) root.serial[i] = (uint8_t)(0x40U + i);
    root.not_before = 1000; root.not_after = 9000;
    const char root_name[] = "AngelOS Test Root";
    cert_copy((uint8_t *)root.subject, (const uint8_t *)root_name, sizeof(root_name));
    cert_copy((uint8_t *)root.issuer, (const uint8_t *)root_name, sizeof(root_name));
    cert_copy(root.subject_public_key, ca_public, 32);
    if (aos_cert_issue(&root, ca_seed) != AOS_CERT_OK) return -8;
    aos_cert_trust_store_t store;
    aos_cert_trust_store_init(&store);
    if (aos_cert_trust_store_add(&store, ca_public) != AOS_CERT_OK) return -9;
    aos_certificate_t chain[2];
    chain[0] = c;
    chain[1] = root;
    if (aos_cert_validate_chain(chain, 2, &store, 2000, subject) != AOS_CERT_OK) return -10;
    if (aos_cert_validate_chain(&root, 1, &store, 2000, root_name) != AOS_CERT_OK) return -11;
    if (aos_cert_trust_store_add(&store, ca_public) != AOS_CERT_OK || store.count != 1) return -12;
    return 0;
}
