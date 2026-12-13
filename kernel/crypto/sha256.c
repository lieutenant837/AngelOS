#include "sha256.h"

#define ROTR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

#define CH(x, y, z)  (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))

#define EP0(x) (ROTR((x), 2) ^ ROTR((x), 13) ^ ROTR((x), 22))
#define EP1(x) (ROTR((x), 6) ^ ROTR((x), 11) ^ ROTR((x), 25))

#define SIG0(x) (ROTR((x), 7) ^ ROTR((x), 18) ^ ((x) >> 3))
#define SIG1(x) (ROTR((x), 17) ^ ROTR((x), 19) ^ ((x) >> 10))

static const uint32_t k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
    0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

static uint32_t load_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void store_be32(uint8_t *p, uint32_t value)
{
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static void store_be64(uint8_t *p, uint64_t value)
{
    for (int i = 7; i >= 0; i--) {
        p[i] = (uint8_t)value;
        value >>= 8;
    }
}

static void sha256_transform(sha256_context_t *ctx,
                             const uint8_t block[64])
{
    uint32_t w[64];

    for (uint32_t i = 0; i < 16; i++)
        w[i] = load_be32(block + i * 4);

    for (uint32_t i = 16; i < 64; i++)
        w[i] = SIG1(w[i - 2]) + w[i - 7] +
               SIG0(w[i - 15]) + w[i - 16];

    uint32_t a = ctx->state[0];
    uint32_t b = ctx->state[1];
    uint32_t c = ctx->state[2];
    uint32_t d = ctx->state[3];
    uint32_t e = ctx->state[4];
    uint32_t f = ctx->state[5];
    uint32_t g = ctx->state[6];
    uint32_t h = ctx->state[7];

    for (uint32_t i = 0; i < 64; i++) {
        uint32_t t1 = h + EP1(e) + CH(e, f, g) + k[i] + w[i];
        uint32_t t2 = EP0(a) + MAJ(a, b, c);

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

void sha256_init(sha256_context_t *ctx)
{
    if (!ctx)
        return;

    ctx->state[0] = 0x6a09e667;
    ctx->state[1] = 0xbb67ae85;
    ctx->state[2] = 0x3c6ef372;
    ctx->state[3] = 0xa54ff53a;
    ctx->state[4] = 0x510e527f;
    ctx->state[5] = 0x9b05688c;
    ctx->state[6] = 0x1f83d9ab;
    ctx->state[7] = 0x5be0cd19;

    ctx->bit_length = 0;
    ctx->buffer_length = 0;
}

void sha256_update(sha256_context_t *ctx,
                   const uint8_t *data,
                   size_t length)
{
    if (!ctx || (!data && length != 0))
        return;

    for (size_t i = 0; i < length; i++) {
        ctx->buffer[ctx->buffer_length++] = data[i];

        if (ctx->buffer_length == 64) {
            sha256_transform(ctx, ctx->buffer);
            ctx->bit_length += 512;
            ctx->buffer_length = 0;
        }
    }
}

void sha256_final(sha256_context_t *ctx,
                  uint8_t digest[SHA256_DIGEST_SIZE])
{
    if (!ctx || !digest)
        return;

    uint32_t i = ctx->buffer_length;

    ctx->buffer[i++] = 0x80;

    if (i > 56) {
        while (i < 64)
            ctx->buffer[i++] = 0;

        sha256_transform(ctx, ctx->buffer);
        i = 0;
    }

    while (i < 56)
        ctx->buffer[i++] = 0;

    uint64_t total_bits =
        ctx->bit_length + ((uint64_t)ctx->buffer_length * 8);

    store_be64(ctx->buffer + 56, total_bits);
    sha256_transform(ctx, ctx->buffer);

    for (uint32_t j = 0; j < 8; j++)
        store_be32(digest + j * 4, ctx->state[j]);

    /* Clear sensitive intermediate state. */
    volatile uint8_t *p = (volatile uint8_t *)ctx;

    for (size_t j = 0; j < sizeof(*ctx); j++)
        p[j] = 0;
}

void sha256_compute(const uint8_t *data,
                    size_t length,
                    uint8_t digest[SHA256_DIGEST_SIZE])
{
    sha256_context_t ctx;

    sha256_init(&ctx);
    sha256_update(&ctx, data, length);
    sha256_final(&ctx, digest);
}

int sha256_self_test(void)
{
    static const uint8_t expected_empty[32] = {
        0xe3,0xb0,0xc4,0x42,0x98,0xfc,0x1c,0x14,
        0x9a,0xfb,0xf4,0xc8,0x99,0x6f,0xb9,0x24,
        0x27,0xae,0x41,0xe4,0x64,0x9b,0x93,0x4c,
        0xa4,0x95,0x99,0x1b,0x78,0x52,0xb8,0x55
    };

    static const uint8_t expected_abc[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,
        0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,
        0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };

    uint8_t digest[SHA256_DIGEST_SIZE];
    uint32_t failures = 0;

    sha256_compute(NULL, 0, digest);

    for (uint32_t i = 0; i < 32; i++) {
        if (digest[i] != expected_empty[i]) {
            failures++;
            break;
        }
    }

    sha256_compute((const uint8_t *)"abc", 3, digest);

    for (uint32_t i = 0; i < 32; i++) {
        if (digest[i] != expected_abc[i]) {
            failures++;
            break;
        }
    }

    return failures == 0 ? 0 : -1;
}
