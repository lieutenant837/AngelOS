#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kernel/crypto/poly1305.h"

static int hex_to_bytes(const char *hex, uint8_t *out, size_t out_size)
{
    if (strlen(hex) != out_size * 2)
        return 0;
    for (size_t i = 0; i < out_size; i++) {
        unsigned int value;
        if (sscanf(hex + i * 2, "%2x", &value) != 1)
            return 0;
        out[i] = (uint8_t)value;
    }
    return 1;
}

static int vector(const char *key_hex, const char *message,
                  size_t message_length, const char *tag_hex)
{
    uint8_t key[32];
    uint8_t tag[16];
    uint8_t expected[16];
    if (!hex_to_bytes(key_hex, key, sizeof(key)) ||
        !hex_to_bytes(tag_hex, expected, sizeof(expected)))
        return 0;
    if (poly1305_mac(key, (const uint8_t *)message, message_length, tag) != 0)
        return 0;
    return memcmp(tag, expected, sizeof(tag)) == 0;
}

int main(void)
{
    int failures = 0;

    static const char text2[] =
        "Any submission to the IETF intended by the Contributor "
        "for publication as all or part of an IETF Internet-Draft "
        "or RFC and any statement made within the context of an "
        "IETF activity is considered an \"IETF Contribution\". "
        "Such statements include oral statements in IETF sessions, "
        "as well as written and electronic communications made at "
        "any time or place, which are addressed to";

    if (!vector(
        "0000000000000000000000000000000036e5f6b5c5e06070f0efca967a863e",
        text2, sizeof(text2) - 1,
        "36e5f6b5c5e06070f0efca967a863e"))
        failures++;

    static const char text3[] =
        "Any submission to the IETF intended by the Contributor "
        "for publication as all or part of an IETF Internet-Draft "
        "or RFC and any statement made within the context of an "
        "IETF activity is considered an \"IETF Contribution\". "
        "Such statements include oral statements in IETF sessions, "
        "as well as written and electronic communications made at "
        "any time or place, which are addressed to";

    if (!vector(
        "36e5f6b5c5e06070f0efca967a863e00000000000000000000000000000000",
        text3, sizeof(text3) - 1,
        "f3477e7cd95417af89a6b8794c310cf0"))
        failures++;

    static const char text4[] =
        "'Twas brillig, and the slithy toves\n"
        "Did gyre and gimble in the wabe:\n"
        "All mimsy were the borogoves,\n"
        "And the mome raths outgrabe.";

    if (!vector(
        "1c9240a5eb55d38af333888604f6b5f0473917c1402b80099dca5cbc20750c0",
        text4, sizeof(text4) - 1,
        "4541669a7aaee61e708dc7bcc5eb62"))
        failures++;

    if (poly1305_self_test() != 0)
        failures++;

    printf("Poly1305 hosted failures: %d\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
