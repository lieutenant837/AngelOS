#include "hmac.h"

static void secure_zero(void *memory, size_t length)
{
    volatile uint8_t *p = (volatile uint8_t *)memory;

    while (length--)
        *p++ = 0;
}

void hmac_sha256(
    const uint8_t *key,
    size_t key_length,
    const uint8_t *data,
    size_t data_length,
    uint8_t digest[HMAC_SHA256_DIGEST_SIZE]
)
{
    uint8_t key_block[HMAC_SHA256_BLOCK_SIZE] = {0};
    uint8_t inner_pad[HMAC_SHA256_BLOCK_SIZE];
    uint8_t outer_pad[HMAC_SHA256_BLOCK_SIZE];
    uint8_t inner_digest[SHA256_DIGEST_SIZE];

    sha256_context_t ctx;

    /*
     * Keys longer than the SHA-256 block size
     * are first hashed.
     */
    if (key_length > HMAC_SHA256_BLOCK_SIZE) {
        sha256_compute(
            key,
            key_length,
            key_block
        );
    } else if (key_length > 0) {
        for (size_t i = 0; i < key_length; i++)
            key_block[i] = key[i];
    }

    /*
     * Construct inner and outer pads.
     */
    for (size_t i = 0; i < HMAC_SHA256_BLOCK_SIZE; i++) {
        inner_pad[i] = key_block[i] ^ 0x36;
        outer_pad[i] = key_block[i] ^ 0x5C;
    }

    /*
     * Inner hash:
     * SHA256((K XOR ipad) || message)
     */
    sha256_init(&ctx);

    sha256_update(
        &ctx,
        inner_pad,
        sizeof(inner_pad)
    );

    sha256_update(
        &ctx,
        data,
        data_length
    );

    sha256_final(&ctx, inner_digest);

    /*
     * Outer hash:
     * SHA256((K XOR opad) || inner_hash)
     */
    sha256_init(&ctx);

    sha256_update(
        &ctx,
        outer_pad,
        sizeof(outer_pad)
    );

    sha256_update(
        &ctx,
        inner_digest,
        sizeof(inner_digest)
    );

    sha256_final(&ctx, digest);

    /*
     * Clear temporary sensitive material.
     */
    secure_zero(key_block, sizeof(key_block));
    secure_zero(inner_pad, sizeof(inner_pad));
    secure_zero(outer_pad, sizeof(outer_pad));
    secure_zero(inner_digest, sizeof(inner_digest));
    secure_zero(&ctx, sizeof(ctx));
}

/*
 * Constant-time comparison of two digests.
 *
 * Returns:
 *  1 = match
 *  0 = mismatch
 */
static int constant_time_equal(
    const uint8_t *a,
    const uint8_t *b,
    size_t length
)
{
    uint8_t difference = 0;

    for (size_t i = 0; i < length; i++)
        difference |= a[i] ^ b[i];

    return difference == 0;
}

int hmac_sha256_verify(
    const uint8_t *key,
    size_t key_length,
    const uint8_t *data,
    size_t data_length,
    const uint8_t expected[HMAC_SHA256_DIGEST_SIZE]
)
{
    uint8_t calculated[HMAC_SHA256_DIGEST_SIZE];

    hmac_sha256(
        key,
        key_length,
        data,
        data_length,
        calculated
    );

    int result = constant_time_equal(
        calculated,
        expected,
        HMAC_SHA256_DIGEST_SIZE
    );

    secure_zero(calculated, sizeof(calculated));

    return result;
}

/*
 * Convert a hexadecimal character into a nibble.
 */
static uint8_t hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return (uint8_t)(c - '0');

    if (c >= 'a' && c <= 'f')
        return (uint8_t)(c - 'a' + 10);

    if (c >= 'A' && c <= 'F')
        return (uint8_t)(c - 'A' + 10);

    return 0xFF;
}

static int digest_matches_hex(
    const uint8_t digest[SHA256_DIGEST_SIZE],
    const char *expected
)
{
    for (size_t i = 0; i < SHA256_DIGEST_SIZE; i++) {
        uint8_t high = hex_value(expected[i * 2]);
        uint8_t low = hex_value(expected[i * 2 + 1]);

        if (high > 15 || low > 15)
            return 0;

        if (digest[i] != (uint8_t)((high << 4) | low))
            return 0;
    }

    return expected[64] == '\0';
}

/*
 * RFC 4231 test vectors.
 */
int hmac_sha256_self_test(void)
{
    uint8_t key[20];
    uint8_t data[64];
    uint8_t digest[SHA256_DIGEST_SIZE];

    /*
     * Test 1:
     * Key = 20 bytes of 0x0b
     * Data = "Hi There"
     */
    for (size_t i = 0; i < 20; i++)
        key[i] = 0x0b;

    static const uint8_t test1_data[] = "Hi There";

    hmac_sha256(
        key,
        20,
        test1_data,
        sizeof(test1_data) - 1,
        digest
    );

    if (!digest_matches_hex(
        digest,
        "b0344c61d8db38535ca8afceaf0bf12b"
        "881dc200c9833da726e9376c2e32cff7"
    ))
        return -1;

    /*
     * Test 2:
     * Key = "Jefe"
     * Data = "what do ya want for nothing?"
     */
    static const uint8_t test2_key[] = "Jefe";
    static const uint8_t test2_data[] =
        "what do ya want for nothing?";

    hmac_sha256(
        test2_key,
        sizeof(test2_key) - 1,
        test2_data,
        sizeof(test2_data) - 1,
        digest
    );

    if (!digest_matches_hex(
        digest,
        "5bdcc146bf60754e6a042426089575c7"
        "5a003f089d2739839dec58b964ec3843"
    ))
        return -1;

    /*
     * Test 3:
     * Key = 20 bytes of 0xaa
     * Data = 50 bytes of 0xdd
     */
    for (size_t i = 0; i < 20; i++)
        key[i] = 0xaa;

    for (size_t i = 0; i < 50; i++)
        data[i] = 0xdd;

    hmac_sha256(
        key,
        20,
        data,
        50,
        digest
    );

    if (!digest_matches_hex(
        digest,
        "773ea91e36800e46854db8ebd09181a7"
        "2959098b3ef8c122d9635514ced565fe"
    ))
        return -1;

    /*
     * Test 4:
     * Verify that the comparison function works.
     */
    static const uint8_t verify_key[] = "Jefe";
    static const uint8_t verify_data[] =
        "what do ya want for nothing?";

    hmac_sha256(
        verify_key,
        sizeof(verify_key) - 1,
        verify_data,
        sizeof(verify_data) - 1,
        digest
    );

    if (!hmac_sha256_verify(
        verify_key,
        sizeof(verify_key) - 1,
        verify_data,
        sizeof(verify_data) - 1,
        digest
    ))
        return -1;

    digest[0] ^= 0x01;

    if (hmac_sha256_verify(
        verify_key,
        sizeof(verify_key) - 1,
        verify_data,
        sizeof(verify_data) - 1,
        digest
    ))
        return -1;

    secure_zero(key, sizeof(key));
    secure_zero(data, sizeof(data));
    secure_zero(digest, sizeof(digest));

    return 0;
}