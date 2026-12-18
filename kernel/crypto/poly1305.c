
#include "poly1305.h"

#define POLY1305_MASK26 0x3ffffffU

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

static void secure_zero(void *ptr, size_t length)
{
    volatile uint8_t *p = (volatile uint8_t *)ptr;

    while (length--)
        *p++ = 0;
}

static void poly1305_blocks(
    poly1305_context_t *ctx,
    const uint8_t *message,
    size_t blocks,
    uint32_t hibit)
{
    uint32_t r0 = ctx->r[0];
    uint32_t r1 = ctx->r[1];
    uint32_t r2 = ctx->r[2];
    uint32_t r3 = ctx->r[3];
    uint32_t r4 = ctx->r[4];

    uint32_t s1 = r1 * 5U;
    uint32_t s2 = r2 * 5U;
    uint32_t s3 = r3 * 5U;
    uint32_t s4 = r4 * 5U;

    uint32_t h0 = ctx->h[0];
    uint32_t h1 = ctx->h[1];
    uint32_t h2 = ctx->h[2];
    uint32_t h3 = ctx->h[3];
    uint32_t h4 = ctx->h[4];

    while (blocks--) {
        uint64_t d0, d1, d2, d3, d4;
        uint32_t c;

        h0 += load32_le(message + 0) & POLY1305_MASK26;
        h1 += (load32_le(message + 3) >> 2) & POLY1305_MASK26;
        h2 += (load32_le(message + 6) >> 4) & POLY1305_MASK26;
        h3 += (load32_le(message + 9) >> 6) & POLY1305_MASK26;
        h4 += (load32_le(message + 12) >> 8) | hibit;

        d0 = (uint64_t)h0 * r0 +
             (uint64_t)h1 * s4 +
             (uint64_t)h2 * s3 +
             (uint64_t)h3 * s2 +
             (uint64_t)h4 * s1;

        d1 = (uint64_t)h0 * r1 +
             (uint64_t)h1 * r0 +
             (uint64_t)h2 * s4 +
             (uint64_t)h3 * s3 +
             (uint64_t)h4 * s2;

        d2 = (uint64_t)h0 * r2 +
             (uint64_t)h1 * r1 +
             (uint64_t)h2 * r0 +
             (uint64_t)h3 * s4 +
             (uint64_t)h4 * s3;

        d3 = (uint64_t)h0 * r3 +
             (uint64_t)h1 * r2 +
             (uint64_t)h2 * r1 +
             (uint64_t)h3 * r0 +
             (uint64_t)h4 * s4;

        d4 = (uint64_t)h0 * r4 +
             (uint64_t)h1 * r3 +
             (uint64_t)h2 * r2 +
             (uint64_t)h3 * r1 +
             (uint64_t)h4 * r0;

        c = (uint32_t)(d0 >> 26);
        h0 = (uint32_t)d0 & POLY1305_MASK26;
        d1 += c;

        c = (uint32_t)(d1 >> 26);
        h1 = (uint32_t)d1 & POLY1305_MASK26;
        d2 += c;

        c = (uint32_t)(d2 >> 26);
        h2 = (uint32_t)d2 & POLY1305_MASK26;
        d3 += c;

        c = (uint32_t)(d3 >> 26);
        h3 = (uint32_t)d3 & POLY1305_MASK26;
        d4 += c;

        c = (uint32_t)(d4 >> 26);
        h4 = (uint32_t)d4 & POLY1305_MASK26;

        h0 += c * 5U;

        c = h0 >> 26;
        h0 &= POLY1305_MASK26;
        h1 += c;

        message += POLY1305_BLOCK_SIZE;
    }

    ctx->h[0] = h0;
    ctx->h[1] = h1;
    ctx->h[2] = h2;
    ctx->h[3] = h3;
    ctx->h[4] = h4;
}

int poly1305_init(
    poly1305_context_t *ctx,
    const uint8_t key[POLY1305_KEY_SIZE])
{
    if (!ctx || !key)
        return -1;

    secure_zero(ctx, sizeof(*ctx));

    ctx->r[0] = load32_le(key + 0) & 0x3ffffffU;
    ctx->r[1] = (load32_le(key + 3) >> 2) & 0x3ffff03U;
    ctx->r[2] = (load32_le(key + 6) >> 4) & 0x3ffc0ffU;
    ctx->r[3] = (load32_le(key + 9) >> 6) & 0x3f03fffU;
    ctx->r[4] = (load32_le(key + 12) >> 8) & 0x00fffffU;

    ctx->pad[0] = load32_le(key + 16);
    ctx->pad[1] = load32_le(key + 20);
    ctx->pad[2] = load32_le(key + 24);
    ctx->pad[3] = load32_le(key + 28);

    return 0;
}

int poly1305_update(
    poly1305_context_t *ctx,
    const uint8_t *message,
    size_t length)
{
    if (!ctx || ctx->finalized || (length && !message))
        return -1;

    if (ctx->leftover >= POLY1305_BLOCK_SIZE)
        return -1;

    /* Avoid even zero-offset arithmetic on a NULL message pointer. */
    if (length == 0)
        return 0;

    if (ctx->leftover) {
        size_t want = POLY1305_BLOCK_SIZE - ctx->leftover;

        if (want > length)
            want = length;

        for (size_t i = 0; i < want; i++)
            ctx->buffer[ctx->leftover + i] = message[i];

        message += want;
        length -= want;
        ctx->leftover += want;

        if (ctx->leftover < POLY1305_BLOCK_SIZE)
            return 0;

        poly1305_blocks(
            ctx, ctx->buffer, 1, 1U << 24);

        ctx->leftover = 0;
    }

    if (length >= POLY1305_BLOCK_SIZE) {
        size_t blocks = length / POLY1305_BLOCK_SIZE;

        poly1305_blocks(
            ctx,
            message,
            blocks,
            1U << 24);

        size_t consumed = blocks * POLY1305_BLOCK_SIZE;
        message += consumed;
        length -= consumed;
    }

    if (length) {
        for (size_t i = 0; i < length; i++)
            ctx->buffer[i] = message[i];

        ctx->leftover = length;
    }

    return 0;
}

int poly1305_finish(
    poly1305_context_t *ctx,
    uint8_t tag[POLY1305_TAG_SIZE])
{
    if (!ctx || !tag || ctx->finalized)
        return -1;

    if (ctx->leftover >= POLY1305_BLOCK_SIZE)
        return -1;

    if (ctx->leftover) {
        ctx->buffer[ctx->leftover] = 1;

        for (size_t i = ctx->leftover + 1;
             i < POLY1305_BLOCK_SIZE;
             i++)
            ctx->buffer[i] = 0;

        poly1305_blocks(ctx, ctx->buffer, 1, 0);
    }

    uint32_t h0 = ctx->h[0];
    uint32_t h1 = ctx->h[1];
    uint32_t h2 = ctx->h[2];
    uint32_t h3 = ctx->h[3];
    uint32_t h4 = ctx->h[4];

    uint32_t c;

    c = h1 >> 26;
    h1 &= POLY1305_MASK26;
    h2 += c;

    c = h2 >> 26;
    h2 &= POLY1305_MASK26;
    h3 += c;

    c = h3 >> 26;
    h3 &= POLY1305_MASK26;
    h4 += c;

    c = h4 >> 26;
    h4 &= POLY1305_MASK26;
    h0 += c * 5U;

    c = h0 >> 26;
    h0 &= POLY1305_MASK26;
    h1 += c;

    uint32_t g0 = h0 + 5U;
    c = g0 >> 26;
    g0 &= POLY1305_MASK26;

    uint32_t g1 = h1 + c;
    c = g1 >> 26;
    g1 &= POLY1305_MASK26;

    uint32_t g2 = h2 + c;
    c = g2 >> 26;
    g2 &= POLY1305_MASK26;

    uint32_t g3 = h3 + c;
    c = g3 >> 26;
    g3 &= POLY1305_MASK26;

    uint32_t g4 = h4 + c - (1U << 26);

    uint32_t mask = (g4 >> 31) - 1U;
    uint32_t inverse_mask = ~mask;

    h0 = (h0 & inverse_mask) | (g0 & mask);
    h1 = (h1 & inverse_mask) | (g1 & mask);
    h2 = (h2 & inverse_mask) | (g2 & mask);
    h3 = (h3 & inverse_mask) | (g3 & mask);
    h4 = (h4 & inverse_mask) | (g4 & mask);

    /* Pack each limb group to 32 bits before propagating pad carries. */
    uint32_t w0 = h0 | (h1 << 26);
    uint32_t w1 = (h1 >> 6) | (h2 << 20);
    uint32_t w2 = (h2 >> 12) | (h3 << 14);
    uint32_t w3 = (h3 >> 18) | (h4 << 8);

    uint64_t f0 = (uint64_t)w0 + ctx->pad[0];
    uint64_t f1 = (uint64_t)w1 + ctx->pad[1] + (f0 >> 32);
    uint64_t f2 = (uint64_t)w2 + ctx->pad[2] + (f1 >> 32);
    uint64_t f3 = (uint64_t)w3 + ctx->pad[3] + (f2 >> 32);

    store32_le(tag + 0, (uint32_t)f0);
    store32_le(tag + 4, (uint32_t)f1);
    store32_le(tag + 8, (uint32_t)f2);
    store32_le(tag + 12, (uint32_t)f3);

    ctx->finalized = 1;

    secure_zero(ctx->r, sizeof(ctx->r));
    secure_zero(ctx->h, sizeof(ctx->h));
    secure_zero(ctx->pad, sizeof(ctx->pad));
    secure_zero(ctx->buffer, sizeof(ctx->buffer));
    ctx->leftover = 0;

    return 0;
}

int poly1305_auth(
    uint8_t tag[POLY1305_TAG_SIZE],
    const uint8_t *message,
    size_t length,
    const uint8_t key[POLY1305_KEY_SIZE])
{
    if (!tag || !key || (length && !message))
        return -1;

    poly1305_context_t ctx;

    if (poly1305_init(&ctx, key) != 0)
        return -1;

    if (poly1305_update(&ctx, message, length) != 0) {
        secure_zero(&ctx, sizeof(ctx));
        return -1;
    }

    if (poly1305_finish(&ctx, tag) != 0) {
        secure_zero(&ctx, sizeof(ctx));
        return -1;
    }

    secure_zero(&ctx, sizeof(ctx));
    return 0;
}

int poly1305_verify(
    const uint8_t expected[POLY1305_TAG_SIZE],
    const uint8_t actual[POLY1305_TAG_SIZE])
{
    if (!expected || !actual)
        return -1;

    uint32_t difference = 0;

    for (size_t i = 0; i < POLY1305_TAG_SIZE; i++)
        difference |= (uint32_t)(expected[i] ^ actual[i]);

    return difference == 0 ? 0 : -1;
}

int poly1305_self_test(void)
{
    static const uint8_t key[32] = {
        0x85,0xd6,0xbe,0x78,0x57,0x55,0x6d,0x33,
        0x7f,0x44,0x52,0xfe,0x42,0xd5,0x06,0xa8,
        0x01,0x03,0x80,0x8a,0xfb,0x0d,0xb2,0xfd,
        0x4a,0xbf,0xf6,0xaf,0x41,0x49,0xf5,0x1b
    };

    static const uint8_t expected[16] = {
        0xa8,0x06,0x1d,0xc1,
        0x30,0x51,0x36,0xc6,
        0xc2,0x2b,0x8b,0xaf,
        0x0c,0x01,0x27,0xa9
    };

    static const uint8_t message[] =
        "Cryptographic Forum Research Group";

    uint8_t tag[POLY1305_TAG_SIZE];

    /* Test one-shot authentication. */
    if (poly1305_auth(
            tag,
            message,
            sizeof(message) - 1,
            key) != 0)
        return -1;

    if (poly1305_verify(expected, tag) != 0)
        return -1;

    /* Test incremental processing. */
    poly1305_context_t ctx;

    if (poly1305_init(&ctx, key) != 0)
        return -1;

    if (poly1305_update(&ctx, message, 7) != 0)
        return -1;

    if (poly1305_update(
            &ctx,
            message + 7,
            13) != 0)
        return -1;

    if (poly1305_update(
            &ctx,
            message + 20,
            sizeof(message) - 1 - 20) != 0)
        return -1;

    uint8_t incremental_tag[POLY1305_TAG_SIZE];

    if (poly1305_finish(&ctx, incremental_tag) != 0)
        return -1;

    if (poly1305_verify(expected, incremental_tag) != 0)
        return -1;

    /* Verify that modified tags are rejected. */
    tag[0] ^= 1U;

    if (poly1305_verify(expected, tag) == 0)
        return -1;

    /* Verify that finalized contexts cannot be reused. */
    if (poly1305_update(&ctx, message, 1) == 0)
        return -1;

    secure_zero(&ctx, sizeof(ctx));
    secure_zero(tag, sizeof(tag));
    secure_zero(incremental_tag, sizeof(incremental_tag));

    return 0;
}
