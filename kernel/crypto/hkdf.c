#include "hkdf.h"
#include "hmac.h"

#define HKDF_BLOCK_SIZE 32U
#define HKDF_MAX_INFO_SIZE 1024U

static void hkdf_secure_zero(void *memory, size_t length)
{
    volatile uint8_t *p = (volatile uint8_t *)memory;
    while (length--)
        *p++ = 0;
}

int hkdf_sha256_extract(
    const uint8_t *salt, size_t salt_length,
    const uint8_t *ikm, size_t ikm_length,
    uint8_t prk[HKDF_SHA256_HASH_SIZE])
{
    static const uint8_t zero_salt[HKDF_SHA256_HASH_SIZE] = {0};

    if (!prk || (!ikm && ikm_length) || (!salt && salt_length))
        return 0;

    if (!salt || salt_length == 0) {
        salt = zero_salt;
        salt_length = sizeof(zero_salt);
    }

    hmac_sha256(salt, salt_length, ikm, ikm_length, prk);
    return 1;
}

int hkdf_sha256_expand(
    const uint8_t prk[HKDF_SHA256_HASH_SIZE],
    const uint8_t *info, size_t info_length,
    uint8_t *output, size_t output_length)
{
    uint8_t t[HKDF_BLOCK_SIZE];
    uint8_t input[HKDF_BLOCK_SIZE + HKDF_MAX_INFO_SIZE + 1U];
    size_t t_length = 0;
    size_t produced = 0;
    uint8_t counter = 1;

    if (!prk || (!info && info_length) || (!output && output_length))
        return 0;
    if (output_length > HKDF_SHA256_MAX_OUTPUT ||
        info_length > HKDF_MAX_INFO_SIZE)
        return 0;
    if (output_length == 0)
        return 1;

    while (produced < output_length) {
        size_t input_length = 0;

        if (t_length) {
            for (size_t i = 0; i < t_length; i++)
                input[input_length++] = t[i];
        }
        for (size_t i = 0; i < info_length; i++)
            input[input_length++] = info[i];

        input[input_length++] = counter;

        hmac_sha256(prk, HKDF_SHA256_HASH_SIZE,
                    input, input_length, t);
        t_length = sizeof(t);

        size_t amount = output_length - produced;
        if (amount > sizeof(t))
            amount = sizeof(t);

        for (size_t i = 0; i < amount; i++)
            output[produced + i] = t[i];

        produced += amount;
        counter++;
    }

    hkdf_secure_zero(t, sizeof(t));
    hkdf_secure_zero(input, sizeof(input));
    return 1;
}

int hkdf_sha256(
    const uint8_t *salt, size_t salt_length,
    const uint8_t *ikm, size_t ikm_length,
    const uint8_t *info, size_t info_length,
    uint8_t *output, size_t output_length)
{
    uint8_t prk[HKDF_SHA256_HASH_SIZE];
    int ok;

    if (!output && output_length)
        return 0;

    if (!hkdf_sha256_extract(salt, salt_length, ikm, ikm_length, prk))
        return 0;

    ok = hkdf_sha256_expand(prk, info, info_length, output, output_length);
    hkdf_secure_zero(prk, sizeof(prk));
    return ok;
}

static int hkdf_matches_hex(const uint8_t *data, size_t length,
                            const char *hex)
{
    static const char digits[] = "0123456789abcdef";

    for (size_t i = 0; i < length; i++) {
        if (digits[data[i] >> 4] != hex[i * 2] ||
            digits[data[i] & 15] != hex[i * 2 + 1])
            return 0;
    }
    return hex[length * 2] == '\0';
}

static void hkdf_fill(uint8_t *p, size_t n, uint8_t value)
{
    for (size_t i = 0; i < n; i++)
        p[i] = value;
}

int hkdf_sha256_self_test(void)
{
    uint8_t ikm[22], salt[13], info[10], prk[32], okm[42];

    hkdf_fill(ikm, sizeof(ikm), 0x0b);
    for (size_t i = 0; i < sizeof(salt); i++)
        salt[i] = (uint8_t)i;
    for (size_t i = 0; i < sizeof(info); i++)
        info[i] = (uint8_t)(0xf0U + i);

    if (!hkdf_sha256_extract(salt, sizeof(salt), ikm, sizeof(ikm), prk))
        goto fail;
    if (!hkdf_matches_hex(prk, sizeof(prk),
        "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5"))
        goto fail;

    if (!hkdf_sha256_expand(prk, info, sizeof(info), okm, sizeof(okm)))
        goto fail;
    if (!hkdf_matches_hex(okm, sizeof(okm),
        "3cb25f25faacd57a90434f64d0362f2a"
        "2d2d0a90cf1a5a4c5db02d56ecc4c5bf"
        "34007208d5b887185865"))
        goto fail;

    hkdf_secure_zero(ikm, sizeof(ikm));
    hkdf_secure_zero(salt, sizeof(salt));
    hkdf_secure_zero(info, sizeof(info));
    hkdf_secure_zero(prk, sizeof(prk));
    hkdf_secure_zero(okm, sizeof(okm));
    return 0;

fail:
    hkdf_secure_zero(ikm, sizeof(ikm));
    hkdf_secure_zero(salt, sizeof(salt));
    hkdf_secure_zero(info, sizeof(info));
    hkdf_secure_zero(prk, sizeof(prk));
    hkdf_secure_zero(okm, sizeof(okm));
    return -1;
}
