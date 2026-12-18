#include "sha512.h"

#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))
#define CH(x, y, z) (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define EP0(x) (ROR64((x), 28) ^ ROR64((x), 34) ^ ROR64((x), 39))
#define EP1(x) (ROR64((x), 14) ^ ROR64((x), 18) ^ ROR64((x), 41))
#define SIG0(x) (ROR64((x), 1) ^ ROR64((x), 8) ^ ((x) >> 7))
#define SIG1(x) (ROR64((x), 19) ^ ROR64((x), 61) ^ ((x) >> 6))

static const uint64_t k[80] = {
    0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,
    0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
    0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
    0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL
};

static uint64_t load_be64(const uint8_t *p)
{
    uint64_t v = 0;
    for (uint32_t i = 0; i < 8; i++)
        v = (v << 8) | p[i];
    return v;
}

static void store_be64(uint8_t *p, uint64_t v)
{
    for (int i = 7; i >= 0; i--) {
        p[i] = (uint8_t)v;
        v >>= 8;
    }
}

static void sha512_transform(sha512_context_t *ctx, const uint8_t block[128])
{
    uint64_t w[80];

    for (uint32_t i = 0; i < 16; i++)
        w[i] = load_be64(block + i * 8);

    for (uint32_t i = 16; i < 80; i++)
        w[i] = SIG1(w[i - 2]) + w[i - 7] + SIG0(w[i - 15]) + w[i - 16];

    uint64_t a = ctx->state[0], b = ctx->state[1];
    uint64_t c = ctx->state[2], d = ctx->state[3];
    uint64_t e = ctx->state[4], f = ctx->state[5];
    uint64_t g = ctx->state[6], h = ctx->state[7];

    for (uint32_t i = 0; i < 80; i++) {
        uint64_t t1 = h + EP1(e) + CH(e, f, g) + k[i] + w[i];
        uint64_t t2 = EP0(a) + MAJ(a, b, c);
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b;
    ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f;
    ctx->state[6] += g; ctx->state[7] += h;

    volatile uint64_t *wipe = w;
    for (size_t i = 0; i < sizeof(w) / sizeof(w[0]); i++)
        wipe[i] = 0;
}

void sha512_init(sha512_context_t *ctx)
{
    if (!ctx) return;
    static const uint64_t initial[8] = {
        0x6a09e667f3bcc908ULL,0xbb67ae8584caa73bULL,
        0x3c6ef372fe94f82bULL,0xa54ff53a5f1d36f1ULL,
        0x510e527fade682d1ULL,0x9b05688c2b3e6c1fULL,
        0x1f83d9abfb41bd6bULL,0x5be0cd19137e2179ULL
    };
    for (uint32_t i = 0; i < 8; i++) ctx->state[i] = initial[i];
    ctx->bit_length_high = 0;
    ctx->bit_length_low = 0;
    ctx->buffer_length = 0;
}

void sha512_update(sha512_context_t *ctx, const uint8_t *data, size_t length)
{
    if (!ctx || (!data && length != 0)) return;

    for (size_t i = 0; i < length; i++) {
        ctx->buffer[ctx->buffer_length++] = data[i];
        uint64_t old = ctx->bit_length_low;
        ctx->bit_length_low += 8;
        if (ctx->bit_length_low < old) ctx->bit_length_high++;

        if (ctx->buffer_length == 128) {
            sha512_transform(ctx, ctx->buffer);
            ctx->buffer_length = 0;
        }
    }
}

void sha512_final(sha512_context_t *ctx, uint8_t digest[SHA512_DIGEST_SIZE])
{
    if (!ctx || !digest) return;

    uint64_t high = ctx->bit_length_high;
    uint64_t low = ctx->bit_length_low;
    uint32_t i = ctx->buffer_length;

    ctx->buffer[i++] = 0x80;
    if (i > 112) {
        while (i < 128) ctx->buffer[i++] = 0;
        sha512_transform(ctx, ctx->buffer);
        i = 0;
    }
    while (i < 112) ctx->buffer[i++] = 0;
    store_be64(ctx->buffer + 112, high);
    store_be64(ctx->buffer + 120, low);
    sha512_transform(ctx, ctx->buffer);

    for (uint32_t j = 0; j < 8; j++)
        store_be64(digest + j * 8, ctx->state[j]);

    volatile uint8_t *wipe = (volatile uint8_t *)ctx;
    for (size_t j = 0; j < sizeof(*ctx); j++) wipe[j] = 0;
}

void sha512_compute(const uint8_t *data, size_t length,
                    uint8_t digest[SHA512_DIGEST_SIZE])
{
    sha512_context_t ctx;
    sha512_init(&ctx);
    sha512_update(&ctx, data, length);
    sha512_final(&ctx, digest);
}

static int digest_equals(const uint8_t a[SHA512_DIGEST_SIZE],
                         const uint8_t b[SHA512_DIGEST_SIZE])
{
    uint8_t difference = 0;
    for (uint32_t i = 0; i < SHA512_DIGEST_SIZE; i++)
        difference |= (uint8_t)(a[i] ^ b[i]);
    return difference == 0;
}

int sha512_self_test(void)
{
    static const uint8_t empty_expected[64] = {
        0xcf,0x83,0xe1,0x35,0x7e,0xef,0xb8,0xbd,0xf1,0x54,0x28,0x50,0xd6,0x6d,0x80,0x07,
        0xd6,0x20,0xe4,0x05,0x0b,0x57,0x15,0xdc,0x83,0xf4,0xa9,0x21,0xd3,0x6c,0xe9,0xce,
        0x47,0xd0,0xd1,0x3c,0x5d,0x85,0xf2,0xb0,0xff,0x83,0x18,0xd2,0x87,0x7e,0xec,0x2f,
        0x63,0xb9,0x31,0xbd,0x47,0x41,0x7a,0x81,0xa5,0x38,0x32,0x7a,0xf9,0x27,0xda,0x3e
    };
    static const uint8_t abc_expected[64] = {
        0xdd,0xaf,0x35,0xa1,0x93,0x61,0x7a,0xba,0xcc,0x41,0x73,0x49,0xae,0x20,0x41,0x31,
        0x12,0xe6,0xfa,0x4e,0x89,0xa9,0x7e,0xa2,0x0a,0x9e,0xee,0xe6,0x4b,0x55,0xd3,0x9a,
        0x21,0x92,0x99,0x2a,0x27,0x4f,0xc1,0xa8,0x36,0xba,0x3c,0x23,0xa3,0xfe,0xeb,0xbd,
        0x45,0x4d,0x44,0x23,0x64,0x3c,0xe8,0x0e,0x2a,0x9a,0xc9,0x4f,0xa5,0x4c,0xa4,0x9f
    };

    uint8_t digest[SHA512_DIGEST_SIZE];
    sha512_compute(NULL, 0, digest);
    int ok_empty = digest_equals(digest, empty_expected);
    sha512_compute((const uint8_t *)"abc", 3, digest);
    int ok_abc = digest_equals(digest, abc_expected);

    /* Also verify streaming updates across multiple block boundaries. */
    sha512_context_t ctx;
    sha512_init(&ctx);
    static const uint8_t message[] = "abc";
    sha512_update(&ctx, message, 1);
    sha512_update(&ctx, message + 1, 2);
    sha512_final(&ctx, digest);
    int ok_stream = digest_equals(digest, abc_expected);

    volatile uint8_t *wipe = digest;
    for (size_t i = 0; i < sizeof(digest); i++) wipe[i] = 0;

    return (ok_empty && ok_abc && ok_stream) ? 0 : -1;
}
