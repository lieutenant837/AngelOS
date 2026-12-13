#include "rng.h"
#include "hmac.h"

#define RNG_ENTROPY_SIZE 48U
#define RNG_DRBG_SEED_MAX 64U
#define RNG_HW_RETRIES 10U

#define RNG_STATUS_UNINITIALIZED 0
#define RNG_STATUS_READY         1
#define RNG_STATUS_FAILED        2

typedef struct {
    uint8_t key[HMAC_SHA256_DIGEST_SIZE];
    uint8_t value[HMAC_SHA256_DIGEST_SIZE];
    uint64_t reseed_counter;
    uint64_t generated_bytes;
    int initialized;
} hmac_drbg_state_t;

static hmac_drbg_state_t rng_state;
static volatile int rng_status = RNG_STATUS_UNINITIALIZED;
static rng_entropy_source_t rng_entropy_source = RNG_ENTROPY_NONE;
static const char *rng_failure_reason = "Not initialized";
static uint32_t rng_cpuid_features_checked;
static uint32_t rng_has_rdseed;
static uint32_t rng_has_rdrand;

static void rng_secure_zero(void *memory, size_t length)
{
    volatile uint8_t *p = (volatile uint8_t *)memory;

    while (length--)
        *p++ = 0;
}

/*
 * AngelOS currently runs on one CPU. Saving RFLAGS and disabling interrupts
 * prevents timer-driven task preemption while the DRBG state is being changed.
 * RNG APIs must not be called from interrupt context. A future SMP kernel must
 * replace this UP critical section with an IRQ-safe multiprocessor lock.
 */
static uint64_t rng_lock(void)
{
    uint64_t flags;

    __asm__ volatile (
        "pushfq\n\t"
        "popq %0\n\t"
        "cli\n\t"
        : "=r"(flags)
        :
        : "memory"
    );

    return flags;
}

static void rng_unlock(uint64_t flags)
{
    if (flags & (1ULL << 9))
        __asm__ volatile ("sti" ::: "memory");
    else
        __asm__ volatile ("cli" ::: "memory");
}

static void cpu_cpuid(
    uint32_t leaf,
    uint32_t subleaf,
    uint32_t *eax,
    uint32_t *ebx,
    uint32_t *ecx,
    uint32_t *edx
)
{
    uint32_t a, b, c, d;

    __asm__ volatile (
        "cpuid"
        : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
        : "a"(leaf), "c"(subleaf)
    );

    if (eax) *eax = a;
    if (ebx) *ebx = b;
    if (ecx) *ecx = c;
    if (edx) *edx = d;
}

static void rng_detect_cpu_features(void)
{
    uint32_t max_leaf = 0;
    uint32_t eax, ebx, ecx, edx;

    if (rng_cpuid_features_checked)
        return;

    cpu_cpuid(0, 0, &max_leaf, 0, 0, 0);

    if (max_leaf >= 1) {
        cpu_cpuid(1, 0, &eax, &ebx, &ecx, &edx);
        rng_has_rdrand = (ecx >> 30) & 1U;
    }

    if (max_leaf >= 7) {
        cpu_cpuid(7, 0, &eax, &ebx, &ecx, &edx);
        rng_has_rdseed = (ebx >> 18) & 1U;
    }

    rng_cpuid_features_checked = 1;
}

static int rng_rdseed64(uint64_t *value)
{
    uint8_t success;

    __asm__ volatile (
        "rdseed %0\n\t"
        "setc %1"
        : "=r"(*value), "=qm"(success)
        :
        : "cc"
    );

    return success != 0;
}

static int rng_rdrand64(uint64_t *value)
{
    uint8_t success;

    __asm__ volatile (
        "rdrand %0\n\t"
        "setc %1"
        : "=r"(*value), "=qm"(success)
        :
        : "cc"
    );

    return success != 0;
}

static int rng_collect_with_rdseed(uint8_t output[RNG_ENTROPY_SIZE])
{
    for (size_t offset = 0; offset < RNG_ENTROPY_SIZE; offset += 8) {
        uint64_t value = 0;
        int obtained = 0;

        for (uint32_t attempt = 0; attempt < RNG_HW_RETRIES; attempt++) {
            if (rng_rdseed64(&value)) {
                obtained = 1;
                break;
            }
        }

        if (!obtained) {
            rng_secure_zero(output, RNG_ENTROPY_SIZE);
            rng_secure_zero(&value, sizeof(value));
            return 0;
        }

        for (uint32_t i = 0; i < 8; i++)
            output[offset + i] = (uint8_t)(value >> (i * 8));

        rng_secure_zero(&value, sizeof(value));
    }

    return 1;
}

static int rng_collect_with_rdrand(uint8_t output[RNG_ENTROPY_SIZE])
{
    for (size_t offset = 0; offset < RNG_ENTROPY_SIZE; offset += 8) {
        uint64_t value = 0;
        int obtained = 0;

        for (uint32_t attempt = 0; attempt < RNG_HW_RETRIES; attempt++) {
            if (rng_rdrand64(&value)) {
                obtained = 1;
                break;
            }
        }

        if (!obtained) {
            rng_secure_zero(output, RNG_ENTROPY_SIZE);
            rng_secure_zero(&value, sizeof(value));
            return 0;
        }

        for (uint32_t i = 0; i < 8; i++)
            output[offset + i] = (uint8_t)(value >> (i * 8));

        rng_secure_zero(&value, sizeof(value));
    }

    return 1;
}

static int rng_collect_entropy(
    uint8_t output[RNG_ENTROPY_SIZE],
    rng_entropy_source_t *source
)
{
    rng_detect_cpu_features();

    rng_secure_zero(output, RNG_ENTROPY_SIZE);

    if (rng_has_rdseed && rng_collect_with_rdseed(output)) {
        if (source)
            *source = RNG_ENTROPY_RDSEED;
        return 1;
    }

    if (rng_has_rdrand && rng_collect_with_rdrand(output)) {
        if (source)
            *source = RNG_ENTROPY_RDRAND;
        return 1;
    }

    if (source)
        *source = RNG_ENTROPY_NONE;

    rng_secure_zero(output, RNG_ENTROPY_SIZE);
    return 0;
}

/* SP 800-90A HMAC-DRBG Update function. */
static void drbg_update(
    hmac_drbg_state_t *state,
    const uint8_t *provided_data,
    size_t provided_data_length
)
{
    uint8_t input[HMAC_SHA256_DIGEST_SIZE + 1 + RNG_DRBG_SEED_MAX];
    uint8_t new_key[HMAC_SHA256_DIGEST_SIZE];
    uint8_t new_value[HMAC_SHA256_DIGEST_SIZE];
    size_t input_length = HMAC_SHA256_DIGEST_SIZE + 1;

    for (size_t i = 0; i < HMAC_SHA256_DIGEST_SIZE; i++)
        input[i] = state->value[i];

    input[HMAC_SHA256_DIGEST_SIZE] = 0x00;

    if (provided_data && provided_data_length) {
        if (provided_data_length > RNG_DRBG_SEED_MAX)
            provided_data_length = RNG_DRBG_SEED_MAX;

        for (size_t i = 0; i < provided_data_length; i++)
            input[input_length + i] = provided_data[i];

        input_length += provided_data_length;
    }

    hmac_sha256(
        state->key, sizeof(state->key),
        input, input_length,
        new_key
    );

    hmac_sha256(
        new_key, sizeof(new_key),
        state->value, sizeof(state->value),
        new_value
    );

    for (size_t i = 0; i < sizeof(state->key); i++) {
        state->key[i] = new_key[i];
        state->value[i] = new_value[i];
    }

    if (provided_data && provided_data_length) {
        input_length = HMAC_SHA256_DIGEST_SIZE + 1;

        for (size_t i = 0; i < HMAC_SHA256_DIGEST_SIZE; i++)
            input[i] = state->value[i];

        input[HMAC_SHA256_DIGEST_SIZE] = 0x01;

        for (size_t i = 0; i < provided_data_length; i++)
            input[input_length + i] = provided_data[i];

        input_length += provided_data_length;

        hmac_sha256(
            state->key, sizeof(state->key),
            input, input_length,
            new_key
        );

        hmac_sha256(
            new_key, sizeof(new_key),
            state->value, sizeof(state->value),
            new_value
        );

        for (size_t i = 0; i < sizeof(state->key); i++) {
            state->key[i] = new_key[i];
            state->value[i] = new_value[i];
        }
    }

    rng_secure_zero(input, sizeof(input));
    rng_secure_zero(new_key, sizeof(new_key));
    rng_secure_zero(new_value, sizeof(new_value));
}

static void drbg_instantiate(
    hmac_drbg_state_t *state,
    const uint8_t *seed_material,
    size_t seed_material_length
)
{
    for (size_t i = 0; i < sizeof(state->key); i++) {
        state->key[i] = 0x00;
        state->value[i] = 0x01;
    }

    state->reseed_counter = 1;
    state->generated_bytes = 0;
    state->initialized = 1;

    drbg_update(state, seed_material, seed_material_length);
}

static int drbg_reseed(
    hmac_drbg_state_t *state,
    const uint8_t *seed_material,
    size_t seed_material_length
)
{
    if (!state || !state->initialized || !seed_material ||
        seed_material_length == 0 ||
        seed_material_length > RNG_DRBG_SEED_MAX)
        return 0;

    drbg_update(state, seed_material, seed_material_length);
    state->reseed_counter = 1;
    state->generated_bytes = 0;
    return 1;
}

static int drbg_generate(
    hmac_drbg_state_t *state,
    uint8_t *output,
    size_t output_length
)
{
    uint8_t next_value[HMAC_SHA256_DIGEST_SIZE];
    size_t produced = 0;

    if (!state || !state->initialized || !output ||
        output_length == 0 || output_length > RNG_MAX_REQUEST_SIZE)
        return 0;

    while (produced < output_length) {
        hmac_sha256(
            state->key, sizeof(state->key),
            state->value, sizeof(state->value),
            next_value
        );

        for (size_t i = 0; i < sizeof(state->value); i++)
            state->value[i] = next_value[i];

        size_t amount = output_length - produced;
        if (amount > sizeof(next_value))
            amount = sizeof(next_value);

        for (size_t i = 0; i < amount; i++)
            output[produced + i] = next_value[i];

        produced += amount;
    }

    drbg_update(state, 0, 0);
    state->reseed_counter++;
    state->generated_bytes += output_length;

    rng_secure_zero(next_value, sizeof(next_value));
    return 1;
}

static void rng_fail_closed(const char *reason)
{
    rng_secure_zero(&rng_state, sizeof(rng_state));
    rng_entropy_source = RNG_ENTROPY_NONE;
    rng_failure_reason = reason;
    rng_status = RNG_STATUS_FAILED;
}

int rng_init(void)
{
    uint8_t entropy[RNG_ENTROPY_SIZE];
    rng_entropy_source_t source = RNG_ENTROPY_NONE;
    uint64_t flags = rng_lock();

    if (rng_status == RNG_STATUS_READY) {
        rng_unlock(flags);
        return 1;
    }

    rng_secure_zero(&rng_state, sizeof(rng_state));
    rng_entropy_source = RNG_ENTROPY_NONE;
    rng_failure_reason = "No supported hardware entropy source";

    if (!rng_collect_entropy(entropy, &source)) {
        rng_secure_zero(entropy, sizeof(entropy));
        rng_fail_closed("RDSEED/RDRAND unavailable or failed");
        rng_unlock(flags);
        return 0;
    }

    drbg_instantiate(&rng_state, entropy, sizeof(entropy));
    rng_secure_zero(entropy, sizeof(entropy));

    rng_entropy_source = source;
    rng_failure_reason = "None";
    rng_status = RNG_STATUS_READY;

    rng_unlock(flags);
    return 1;
}

int rng_generate(uint8_t *output, size_t length)
{
    uint8_t entropy[RNG_ENTROPY_SIZE];
    rng_entropy_source_t source = RNG_ENTROPY_NONE;
    uint64_t flags;
    int result = 0;

    if (!output || length == 0 || length > RNG_MAX_REQUEST_SIZE)
        return 0;

    flags = rng_lock();

    if (rng_status != RNG_STATUS_READY || !rng_state.initialized) {
        rng_unlock(flags);
        return 0;
    }

    if (rng_state.reseed_counter > RNG_RESEED_INTERVAL ||
        length > RNG_RESEED_BYTE_LIMIT -
                 rng_state.generated_bytes) {
        if (!rng_collect_entropy(entropy, &source)) {
            rng_secure_zero(entropy, sizeof(entropy));
            rng_fail_closed("Hardware entropy unavailable during reseed");
            rng_unlock(flags);
            return 0;
        }

        if (!drbg_reseed(&rng_state, entropy, sizeof(entropy))) {
            rng_secure_zero(entropy, sizeof(entropy));
            rng_fail_closed("DRBG reseed failed");
            rng_unlock(flags);
            return 0;
        }

        rng_secure_zero(entropy, sizeof(entropy));
        rng_entropy_source = source;
    }

    result = drbg_generate(&rng_state, output, length);

    if (!result) {
        rng_secure_zero(output, length);
        rng_fail_closed("DRBG generation failed");
    }

    rng_unlock(flags);
    return result;
}

int rng_is_ready(void)
{
    return rng_status == RNG_STATUS_READY;
}

rng_entropy_source_t rng_get_entropy_source(void)
{
    return rng_entropy_source;
}

uint64_t rng_get_reseed_counter(void)
{
    return rng_state.reseed_counter;
}

uint64_t rng_get_generated_bytes(void)
{
    return rng_state.generated_bytes;
}

const char *rng_get_failure_reason(void)
{
    return rng_failure_reason;
}

static int rng_digest_matches_hex(
    const uint8_t *digest,
    const char *expected,
    size_t digest_length
)
{
    static const char hex[] = "0123456789abcdef";

    for (size_t i = 0; i < digest_length; i++) {
        uint8_t high = (uint8_t)expected[i * 2];
        uint8_t low = (uint8_t)expected[i * 2 + 1];
        uint8_t actual_high = (uint8_t)hex[digest[i] >> 4];
        uint8_t actual_low = (uint8_t)hex[digest[i] & 0x0F];

        if (high != actual_high || low != actual_low)
            return 0;
    }

    return expected[digest_length * 2] == '\0';
}

int rng_self_test(void)
{
    static const char expected_first[] =
        "0ffb80875a3e9022a4941a3fa1b0d361"
        "1df14e1cf651a73ce9229b9f3ad56887"
        "680428845710288ea4391ca6f21df8cd"
        "88b7b27a8dfc16559540739759480c16";

    static const char expected_second[] =
        "cac8490ba9b23ffc16f14f9b05d42adb"
        "abc2f9b96b2abe2561240450cdd38b52"
        "b99c232018196a00059115679eebe7a0"
        "08d1b17782e91af7357cfeda72415fe4";

    hmac_drbg_state_t test_state;
    uint8_t seed[RNG_ENTROPY_SIZE];
    uint8_t output[64];
    int result = -1;

    for (size_t i = 0; i < sizeof(seed); i++)
        seed[i] = (uint8_t)i;

    rng_secure_zero(&test_state, sizeof(test_state));
    drbg_instantiate(&test_state, seed, sizeof(seed));

    if (!drbg_generate(&test_state, output, sizeof(output)))
        goto cleanup;

    if (!rng_digest_matches_hex(output, expected_first, sizeof(output)))
        goto cleanup;

    if (!drbg_generate(&test_state, output, sizeof(output)))
        goto cleanup;

    if (!rng_digest_matches_hex(output, expected_second, sizeof(output)))
        goto cleanup;

    result = 0;

cleanup:
    rng_secure_zero(&test_state, sizeof(test_state));
    rng_secure_zero(seed, sizeof(seed));
    rng_secure_zero(output, sizeof(output));
    return result;
}
