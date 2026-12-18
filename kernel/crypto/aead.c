#include "aead.h"

#include <stdint.h>

#define AEAD_MAX_BLOCKS ((uint64_t)UINT32_MAX)

static void aead_secure_zero(void *memory, size_t length)
{
    volatile uint8_t *p = (volatile uint8_t *)memory;
    while (length-- != 0U) {
        *p++ = 0;
    }
}

static void aead_store64_le(uint8_t output[8], uint64_t value)
{
    unsigned int i;
    for (i = 0; i < 8U; ++i) {
        output[i] = (uint8_t)(value >> (i * 8U));
    }
}

static int aead_length_valid(size_t length)
{
    uint64_t blocks = (uint64_t)(length / CHACHA20_BLOCK_SIZE);
    if ((length % CHACHA20_BLOCK_SIZE) != 0U) {
        ++blocks;
    }
    return blocks <= AEAD_MAX_BLOCKS;
}

static int aead_make_tag(
    const uint8_t one_time_key[POLY1305_KEY_SIZE],
    const uint8_t *aad, size_t aad_length,
    const uint8_t *ciphertext, size_t ciphertext_length,
    uint8_t tag[POLY1305_TAG_SIZE])
{
    static const uint8_t zero_pad[16] = {0};
    uint8_t lengths[16];
    poly1305_context_t ctx;
    size_t padding;
    int result = -1;

    if (poly1305_init(&ctx, one_time_key) != 0) {
        return -1;
    }

    if (aad_length != 0U &&
        poly1305_update(&ctx, aad, aad_length) != 0) {
        goto cleanup;
    }
    padding = (16U - (aad_length & 15U)) & 15U;
    if (padding != 0U && poly1305_update(&ctx, zero_pad, padding) != 0) {
        goto cleanup;
    }

    if (ciphertext_length != 0U &&
        poly1305_update(&ctx, ciphertext, ciphertext_length) != 0) {
        goto cleanup;
    }
    padding = (16U - (ciphertext_length & 15U)) & 15U;
    if (padding != 0U && poly1305_update(&ctx, zero_pad, padding) != 0) {
        goto cleanup;
    }

    aead_store64_le(lengths, (uint64_t)aad_length);
    aead_store64_le(lengths + 8, (uint64_t)ciphertext_length);
    if (poly1305_update(&ctx, lengths, sizeof(lengths)) != 0 ||
        poly1305_finish(&ctx, tag) != 0) {
        goto cleanup;
    }

    result = 0;

cleanup:
    aead_secure_zero(&ctx, sizeof(ctx));
    aead_secure_zero(lengths, sizeof(lengths));
    return result;
}

static int aead_derive_poly_key(
    const uint8_t key[CHACHA20_POLY1305_KEY_SIZE],
    const uint8_t nonce[CHACHA20_POLY1305_NONCE_SIZE],
    uint8_t one_time_key[POLY1305_KEY_SIZE])
{
    uint8_t block[CHACHA20_BLOCK_SIZE];

    chacha20_block(key, 0U, nonce, block);
    {
        unsigned int i;
        for (i = 0; i < POLY1305_KEY_SIZE; ++i) {
            one_time_key[i] = block[i];
        }
    }
    aead_secure_zero(block, sizeof(block));
    return 0;
}

int chacha20_poly1305_encrypt(
    const uint8_t key[CHACHA20_POLY1305_KEY_SIZE],
    const uint8_t nonce[CHACHA20_POLY1305_NONCE_SIZE],
    const uint8_t *aad, size_t aad_length,
    const uint8_t *plaintext, uint8_t *ciphertext, size_t length,
    uint8_t tag[CHACHA20_POLY1305_TAG_SIZE])
{
    uint8_t one_time_key[POLY1305_KEY_SIZE];
    int result = -1;

    if (key == NULL || nonce == NULL || tag == NULL ||
        (aad_length != 0U && aad == NULL) ||
        (length != 0U && (plaintext == NULL || ciphertext == NULL)) ||
        !aead_length_valid(length)) {
        return -1;
    }

    aead_derive_poly_key(key, nonce, one_time_key);

    if (length != 0U &&
        chacha20_xor(key, nonce, 1U, plaintext, ciphertext, length) != 0) {
        goto cleanup;
    }

    if (aead_make_tag(one_time_key, aad, aad_length,
                      ciphertext, length, tag) != 0) {
        if (length != 0U) {
            aead_secure_zero(ciphertext, length);
        }
        goto cleanup;
    }

    result = 0;

cleanup:
    aead_secure_zero(one_time_key, sizeof(one_time_key));
    return result;
}

int chacha20_poly1305_decrypt(
    const uint8_t key[CHACHA20_POLY1305_KEY_SIZE],
    const uint8_t nonce[CHACHA20_POLY1305_NONCE_SIZE],
    const uint8_t *aad, size_t aad_length,
    const uint8_t *ciphertext, uint8_t *plaintext, size_t length,
    const uint8_t tag[CHACHA20_POLY1305_TAG_SIZE])
{
    uint8_t one_time_key[POLY1305_KEY_SIZE];
    uint8_t calculated_tag[POLY1305_TAG_SIZE];
    int result = -1;

    if (key == NULL || nonce == NULL || tag == NULL ||
        (aad_length != 0U && aad == NULL) ||
        (length != 0U && (ciphertext == NULL || plaintext == NULL)) ||
        !aead_length_valid(length)) {
        return -1;
    }

    aead_derive_poly_key(key, nonce, one_time_key);

    if (aead_make_tag(one_time_key, aad, aad_length,
                      ciphertext, length, calculated_tag) != 0) {
        goto cleanup;
    }

    if (poly1305_verify(tag, calculated_tag) != 0) {
        if (length != 0U) {
            aead_secure_zero(plaintext, length);
        }
        goto cleanup;
    }

    if (chacha20_xor(key, nonce, 1U, ciphertext, plaintext, length) != 0) {
        if (length != 0U) {
            aead_secure_zero(plaintext, length);
        }
        goto cleanup;
    }

    result = 0;

cleanup:
    aead_secure_zero(one_time_key, sizeof(one_time_key));
    aead_secure_zero(calculated_tag, sizeof(calculated_tag));
    return result;
}

static int aead_hex_equal(const uint8_t *actual, const char *expected,
                          size_t length)
{
    static const char hex[] = "0123456789abcdef";
    size_t i;
    for (i = 0; i < length; ++i) {
        if (hex[(actual[i] >> 4) & 0x0fU] != expected[i * 2U] ||
            hex[actual[i] & 0x0fU] != expected[i * 2U + 1U]) {
            return 0;
        }
    }
    return 1;
}

int chacha20_poly1305_self_test(void)
{
    static const uint8_t key[32] = {
        0x80,0x81,0x82,0x83,0x84,0x85,0x86,0x87,
        0x88,0x89,0x8a,0x8b,0x8c,0x8d,0x8e,0x8f,
        0x90,0x91,0x92,0x93,0x94,0x95,0x96,0x97,
        0x98,0x99,0x9a,0x9b,0x9c,0x9d,0x9e,0x9f
    };
    static const uint8_t nonce[12] = {
        0x07,0x00,0x00,0x00,0x40,0x41,0x42,0x43,
        0x44,0x45,0x46,0x47
    };
    static const uint8_t aad[12] = {
        0x50,0x51,0x52,0x53,0xc0,0xc1,
        0xc2,0xc3,0xc4,0xc5,0xc6,0xc7
    };
    static const uint8_t plaintext[] =
        "Ladies and Gentlemen of the class of '99: If I could offer you "
        "only one tip for the future, sunscreen would be it.";
    static const char expected_tag[] =
        "1ae10b594f09e26a7e902ecbd0600691";
    uint8_t ciphertext[sizeof(plaintext) - 1U];
    uint8_t recovered[sizeof(plaintext) - 1U];
    uint8_t tag[16];
    uint8_t bad_tag[16];
    size_t i;
    int passed = 0;

    if (chacha20_poly1305_encrypt(key, nonce, aad, sizeof(aad),
                                  plaintext, ciphertext,
                                  sizeof(ciphertext), tag) != 0) {
        goto cleanup;
    }
    if (!aead_hex_equal(tag, expected_tag, sizeof(tag))) {
        goto cleanup;
    }
    ++passed;

    if (chacha20_poly1305_decrypt(key, nonce, aad, sizeof(aad),
                                  ciphertext, recovered,
                                  sizeof(ciphertext), tag) != 0) {
        goto cleanup;
    }
    for (i = 0; i < sizeof(recovered); ++i) {
        if (recovered[i] != plaintext[i]) {
            goto cleanup;
        }
    }
    ++passed;

    for (i = 0; i < sizeof(bad_tag); ++i) {
        bad_tag[i] = tag[i];
    }
    bad_tag[0] ^= 1U;
    for (i = 0; i < sizeof(recovered); ++i) {
        recovered[i] = 0xa5U;
    }
    if (chacha20_poly1305_decrypt(key, nonce, aad, sizeof(aad),
                                  ciphertext, recovered,
                                  sizeof(ciphertext), bad_tag) == 0) {
        goto cleanup;
    }
    for (i = 0; i < sizeof(recovered); ++i) {
        if (recovered[i] != 0U) {
            goto cleanup;
        }
    }
    ++passed;

    /* Ciphertext tampering must be rejected before plaintext is released. */
    {
        uint8_t altered_ciphertext[sizeof(ciphertext)];
        for (i = 0; i < sizeof(ciphertext); ++i) {
            altered_ciphertext[i] = ciphertext[i];
        }
        altered_ciphertext[0] ^= 1U;
        if (chacha20_poly1305_decrypt(key, nonce, aad, sizeof(aad),
                                      altered_ciphertext, recovered,
                                      sizeof(altered_ciphertext), tag) == 0) {
            goto cleanup;
        }
    }
    ++passed;

    /* AAD tampering must also invalidate the authentication tag. */
    {
        uint8_t altered_aad[sizeof(aad)];
        for (i = 0; i < sizeof(aad); ++i) {
            altered_aad[i] = aad[i];
        }
        altered_aad[0] ^= 1U;
        if (chacha20_poly1305_decrypt(key, nonce, altered_aad,
                                      sizeof(altered_aad), ciphertext,
                                      recovered, sizeof(ciphertext), tag) == 0) {
            goto cleanup;
        }
    }
    ++passed;

cleanup:
    aead_secure_zero(ciphertext, sizeof(ciphertext));
    aead_secure_zero(recovered, sizeof(recovered));
    aead_secure_zero(tag, sizeof(tag));
    aead_secure_zero(bad_tag, sizeof(bad_tag));
    return passed == 5 ? 0 : -1;
}
