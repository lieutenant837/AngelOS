#include "chacha20.h"

static uint32_t load32_le(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void store32_le(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static uint32_t rotate_left(uint32_t value, unsigned int bits)
{
    return (value << bits) | (value >> (32U - bits));
}

#define QR(a, b, c, d) do { \
    a += b; d ^= a; d = rotate_left(d, 16); \
    c += d; b ^= c; b = rotate_left(b, 12); \
    a += b; d ^= a; d = rotate_left(d, 8);  \
    c += d; b ^= c; b = rotate_left(b, 7);  \
} while (0)

void chacha20_block(
    const uint8_t key[32],
    uint32_t counter,
    const uint8_t nonce[12],
    uint8_t output[64])
{
    static const uint32_t constants[4] = {
        0x61707865U, 0x3320646eU,
        0x79622d32U, 0x6b206574U
    };

    uint32_t state[16];
    uint32_t x[16];

    state[0] = constants[0];
    state[1] = constants[1];
    state[2] = constants[2];
    state[3] = constants[3];

    for (unsigned int i = 0; i < 8; i++)
        state[4 + i] = load32_le(key + i * 4);

    state[12] = counter;
    state[13] = load32_le(nonce);
    state[14] = load32_le(nonce + 4);
    state[15] = load32_le(nonce + 8);

    for (unsigned int i = 0; i < 16; i++)
        x[i] = state[i];

    for (unsigned int i = 0; i < 10; i++) {
        QR(x[0], x[4], x[8],  x[12]);
        QR(x[1], x[5], x[9],  x[13]);
        QR(x[2], x[6], x[10], x[14]);
        QR(x[3], x[7], x[11], x[15]);

        QR(x[0], x[5], x[10], x[15]);
        QR(x[1], x[6], x[11], x[12]);
        QR(x[2], x[7], x[8],  x[13]);
        QR(x[3], x[4], x[9],  x[14]);
    }

    for (unsigned int i = 0; i < 16; i++)
        store32_le(output + i * 4, x[i] + state[i]);
}

#undef QR

int chacha20_xor(
    const uint8_t key[32],
    const uint8_t nonce[12],
    uint32_t counter,
    const uint8_t *input,
    uint8_t *output,
    size_t length)
{
    if (!key || !nonce || (length && (!input || !output)))
        return -1;

    size_t blocks = length / 64U + (length % 64U != 0U);

    if (blocks &&
        (uint64_t)(blocks - 1U) > (uint64_t)(UINT32_MAX - counter))
        return -1;

    uint8_t keystream[64];
    size_t offset = 0;

    while (offset < length) {
        chacha20_block(key, counter, nonce, keystream);

        size_t chunk = length - offset;
        if (chunk > 64U)
            chunk = 64U;

        for (size_t i = 0; i < chunk; i++)
            output[offset + i] = input[offset + i] ^ keystream[i];

        offset += chunk;
        counter++;
    }

    return 0;
}

int chacha20_self_test(void)
{
    static const uint8_t expected[64] = {
        0x10,0xf1,0xe7,0xe4,0xd1,0x3b,0x59,0x15,
        0x50,0x0f,0xdd,0x1f,0xa3,0x20,0x71,0xc4,
        0xc7,0xd1,0xf4,0xc7,0x33,0xc0,0x68,0x03,
        0x04,0x22,0xaa,0x9a,0xc3,0xd4,0x6c,0x4e,
        0xd2,0x82,0x64,0x46,0x07,0x9f,0xaa,0x09,
        0x14,0xc2,0xd7,0x05,0xd9,0x8b,0x02,0xa2,
        0xb5,0x12,0x9c,0xd1,0xde,0x16,0x4e,0xb9,
        0xcb,0xd0,0x83,0xe8,0xa2,0x50,0x3c,0x4e
    };

    uint8_t key[32];
    uint8_t nonce[12] = {
        0x00,0x00,0x00,0x09,0x00,0x00,
        0x00,0x4a,0x00,0x00,0x00,0x00
    };

    for (unsigned int i = 0; i < 32; i++)
        key[i] = (uint8_t)i;

    uint8_t block[64];
    chacha20_block(key, 1, nonce, block);

    for (unsigned int i = 0; i < 64; i++)
        if (block[i] != expected[i])
            return -1;

    uint8_t plain[128];
    uint8_t encrypted[128];
    uint8_t decrypted[128];

    for (unsigned int i = 0; i < sizeof(plain); i++)
        plain[i] = (uint8_t)(i * 7U + 3U);

    if (chacha20_xor(key, nonce, 1, plain, encrypted,
                     sizeof(plain)) != 0)
        return -1;

    if (chacha20_xor(key, nonce, 1, encrypted, decrypted,
                     sizeof(decrypted)) != 0)
        return -1;

    for (unsigned int i = 0; i < sizeof(plain); i++)
        if (plain[i] != decrypted[i])
            return -1;

    return 0;
}
