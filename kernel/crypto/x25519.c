#include "x25519.h"

#include <stddef.h>
#include <stdint.h>

/*
 * Field arithmetic adapted from the public-domain TweetNaCl approach.
 * Values are radix-2^16 limbs modulo 2^255-19.
 */
typedef int64_t x25519_gf[16];

static const x25519_gf x25519_121665 = {0xDB41, 1};

static void x25519_secure_zero(void *memory, size_t length)
{
    volatile uint8_t *p = (volatile uint8_t *)memory;
    while (length--)
        *p++ = 0;
}

static void x25519_carry(x25519_gf out)
{
    int i;
    int64_t carry;

    for (i = 0; i < 16; i++) {
        out[i] += (int64_t)1 << 16;
        carry = out[i] >> 16;
        out[(i + 1) & 15] += carry - 1 + (i == 15 ? 37 * (carry - 1) : 0);
        out[i] -= carry * 65536;
    }
}

static void x25519_select(x25519_gf p, x25519_gf q, int bit)
{
    int i;
    int64_t mask = ~(int64_t)(bit - 1);

    for (i = 0; i < 16; i++) {
        int64_t t = mask & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void x25519_pack(uint8_t output[32], const x25519_gf input)
{
    x25519_gf t, m;
    int i, j;
    int64_t carry, borrow;

    for (i = 0; i < 16; i++)
        t[i] = input[i];

    x25519_carry(t);
    x25519_carry(t);
    x25519_carry(t);

    for (j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (i = 1; i < 15; i++) {
            borrow = (m[i - 1] >> 16) & 1;
            m[i - 1] &= 0xffff;
            m[i] = t[i] - 0xffff - borrow;
        }
        borrow = (m[14] >> 16) & 1;
        m[14] &= 0xffff;
        m[15] = t[15] - 0x7fff - borrow;

        carry = (m[15] >> 16) & 1;
        x25519_select(t, m, (int)(1 - carry));
    }

    for (i = 0; i < 16; i++) {
        output[2 * i] = (uint8_t)(t[i] & 0xff);
        output[2 * i + 1] = (uint8_t)((t[i] >> 8) & 0xff);
    }

    x25519_secure_zero(t, sizeof(t));
    x25519_secure_zero(m, sizeof(m));
}

static void x25519_unpack(x25519_gf output, const uint8_t input[32])
{
    int i;
    for (i = 0; i < 16; i++)
        output[i] = (int64_t)input[2 * i] |
                    ((int64_t)input[2 * i + 1] << 8);
    output[15] &= 0x7fff;
}

static void x25519_add(x25519_gf out,
                       const x25519_gf a,
                       const x25519_gf b)
{
    int i;
    for (i = 0; i < 16; i++)
        out[i] = a[i] + b[i];
}

static void x25519_sub(x25519_gf out,
                       const x25519_gf a,
                       const x25519_gf b)
{
    int i;
    for (i = 0; i < 16; i++)
        out[i] = a[i] - b[i];
}

static void x25519_mul(x25519_gf out,
                       const x25519_gf a,
                       const x25519_gf b)
{
    int i, j;
    int64_t t[31] = {0};

    for (i = 0; i < 16; i++)
        for (j = 0; j < 16; j++)
            t[i + j] += a[i] * b[j];

    for (i = 0; i < 15; i++)
        t[i] += 38 * t[i + 16];

    for (i = 0; i < 16; i++)
        out[i] = t[i];

    x25519_carry(out);
    x25519_carry(out);
    x25519_secure_zero(t, sizeof(t));
}

static void x25519_square(x25519_gf out, const x25519_gf a)
{
    x25519_mul(out, a, a);
}

static void x25519_inverse(x25519_gf out, const x25519_gf input)
{
    x25519_gf c;
    int i;

    for (i = 0; i < 16; i++)
        c[i] = input[i];

    for (i = 253; i >= 0; i--) {
        x25519_square(c, c);
        if (i != 2 && i != 4)
            x25519_mul(c, c, input);
    }

    for (i = 0; i < 16; i++)
        out[i] = c[i];

    x25519_secure_zero(c, sizeof(c));
}

static void x25519_scalarmult_raw(uint8_t output[32],
                                  const uint8_t scalar[32],
                                  const uint8_t point[32])
{
    uint8_t z[32];
    x25519_gf x, a, b, c, d, e, f;
    int i;
    int bit;

    for (i = 0; i < 32; i++)
        z[i] = scalar[i];

    z[0] &= 248;
    z[31] &= 127;
    z[31] |= 64;

    x25519_unpack(x, point);

    for (i = 0; i < 16; i++) {
        b[i] = x[i];
        a[i] = 0;
        c[i] = 0;
        d[i] = 0;
    }
    a[0] = 1;
    d[0] = 1;

    for (i = 254; i >= 0; i--) {
        bit = (z[i >> 3] >> (i & 7)) & 1;

        x25519_select(a, b, bit);
        x25519_select(c, d, bit);

        x25519_add(e, a, c);
        x25519_sub(a, a, c);
        x25519_add(c, b, d);
        x25519_sub(b, b, d);

        x25519_square(d, e);
        x25519_square(f, a);
        x25519_mul(a, c, a);
        x25519_mul(c, b, e);

        x25519_add(e, a, c);
        x25519_sub(a, a, c);
        x25519_square(b, a);
        x25519_sub(c, d, f);
        x25519_mul(a, c, x25519_121665);
        x25519_add(a, a, d);
        x25519_mul(c, c, a);
        x25519_mul(a, d, f);
        x25519_mul(d, b, x);
        x25519_square(b, e);

        x25519_select(a, b, bit);
        x25519_select(c, d, bit);
    }

    x25519_inverse(c, c);
    x25519_mul(a, a, c);
    x25519_pack(output, a);

    x25519_secure_zero(z, sizeof(z));
    x25519_secure_zero(x, sizeof(x));
    x25519_secure_zero(a, sizeof(a));
    x25519_secure_zero(b, sizeof(b));
    x25519_secure_zero(c, sizeof(c));
    x25519_secure_zero(d, sizeof(d));
    x25519_secure_zero(e, sizeof(e));
    x25519_secure_zero(f, sizeof(f));
}

static int x25519_is_zero(const uint8_t value[32])
{
    uint8_t accumulator = 0;
    size_t i;

    for (i = 0; i < 32; i++)
        accumulator |= value[i];

    return accumulator == 0;
}

int x25519_public_key(uint8_t public_key[32],
                      const uint8_t private_key[32])
{
    static const uint8_t basepoint[32] = {9};

    if (public_key == NULL || private_key == NULL)
        return 0;

    x25519_scalarmult_raw(public_key, private_key, basepoint);
    return 1;
}

int x25519_shared_secret(uint8_t shared_secret[32],
                         const uint8_t private_key[32],
                         const uint8_t peer_public_key[32])
{
    if (shared_secret == NULL || private_key == NULL ||
        peer_public_key == NULL)
        return 0;

    x25519_scalarmult_raw(shared_secret, private_key, peer_public_key);

    /* RFC 7748: reject an all-zero result to prevent small-subgroup attacks. */
    if (x25519_is_zero(shared_secret)) {
        x25519_secure_zero(shared_secret, 32);
        return 0;
    }

    return 1;
}

static int x25519_hex_decode(uint8_t *output, size_t output_length,
                             const char *hex)
{
    size_t i;

    for (i = 0; i < output_length; i++) {
        unsigned int high, low;
        char a = hex[2 * i];
        char b = hex[2 * i + 1];

        high = (a >= '0' && a <= '9') ? (unsigned int)(a - '0') :
               (a >= 'a' && a <= 'f') ? (unsigned int)(a - 'a' + 10) :
               (a >= 'A' && a <= 'F') ? (unsigned int)(a - 'A' + 10) : 16U;
        low = (b >= '0' && b <= '9') ? (unsigned int)(b - '0') :
              (b >= 'a' && b <= 'f') ? (unsigned int)(b - 'a' + 10) :
              (b >= 'A' && b <= 'F') ? (unsigned int)(b - 'A' + 10) : 16U;

        if (high > 15U || low > 15U)
            return 0;

        output[i] = (uint8_t)((high << 4) | low);
    }

    return hex[2 * output_length] == '\0';
}

static int x25519_equal(const uint8_t *a, const uint8_t *b, size_t length)
{
    uint8_t difference = 0;
    size_t i;

    for (i = 0; i < length; i++)
        difference |= (uint8_t)(a[i] ^ b[i]);

    return difference == 0;
}

int x25519_self_test(void)
{
    static const char alice_private_hex[] =
        "77076d0a7318a57d3c16c17251b26645"
        "df4c2f87ebc0992ab177fba51db92c2a";
    static const char alice_public_hex[] =
        "8520f0098930a754748b7ddcb43ef75a"
        "0dbf3a0d26381af4eba4a98eaa9b4e6a";
    static const char bob_private_hex[] =
        "5dab087e624a8a4b79e17f8b83800ee6"
        "6f3bb1292618b6fd1c2f8b27ff88e0eb";
    static const char bob_public_hex[] =
        "de9edb7d7b7dc1b4d35b61c2ece43537"
        "3f8343c85b78674dadfc7e146f882b4f";
    static const char shared_hex[] =
        "4a5d9d5ba4ce2de1728e3bf480350f25"
        "e07e21c947d19e3376f09b3c1e161742";

    uint8_t alice_private[32], alice_public[32], expected_alice[32];
    uint8_t bob_private[32], bob_public[32], expected_bob[32];
    uint8_t shared_a[32], shared_b[32], expected_shared[32];
    uint8_t low_order[32] = {0};
    uint8_t rejected[32];
    int ok = 0;

    if (!x25519_hex_decode(alice_private, 32, alice_private_hex) ||
        !x25519_hex_decode(expected_alice, 32, alice_public_hex) ||
        !x25519_hex_decode(bob_private, 32, bob_private_hex) ||
        !x25519_hex_decode(expected_bob, 32, bob_public_hex) ||
        !x25519_hex_decode(expected_shared, 32, shared_hex))
        goto cleanup;

    if (!x25519_public_key(alice_public, alice_private) ||
        !x25519_equal(alice_public, expected_alice, 32))
        goto cleanup;

    if (!x25519_public_key(bob_public, bob_private) ||
        !x25519_equal(bob_public, expected_bob, 32))
        goto cleanup;

    if (!x25519_shared_secret(shared_a, alice_private, bob_public) ||
        !x25519_shared_secret(shared_b, bob_private, alice_public))
        goto cleanup;

    if (!x25519_equal(shared_a, expected_shared, 32) ||
        !x25519_equal(shared_b, expected_shared, 32))
        goto cleanup;

    if (x25519_shared_secret(rejected, alice_private, low_order))
        goto cleanup;

    if (!x25519_is_zero(rejected))
        goto cleanup;

    ok = 1;

cleanup:
    x25519_secure_zero(alice_private, sizeof(alice_private));
    x25519_secure_zero(alice_public, sizeof(alice_public));
    x25519_secure_zero(expected_alice, sizeof(expected_alice));
    x25519_secure_zero(bob_private, sizeof(bob_private));
    x25519_secure_zero(bob_public, sizeof(bob_public));
    x25519_secure_zero(expected_bob, sizeof(expected_bob));
    x25519_secure_zero(shared_a, sizeof(shared_a));
    x25519_secure_zero(shared_b, sizeof(shared_b));
    x25519_secure_zero(expected_shared, sizeof(expected_shared));
    x25519_secure_zero(rejected, sizeof(rejected));
    return ok ? 0 : -1;
}
