
#include "pmm.h"

/*
 * HaloRoot Physical Memory Manager — 0.7
 *
 * - 4 KiB physical pages
 * - Manages physical memory below 4 GiB
 * - Allocates only Limine USABLE memory
 * - Reserves the first 1 MiB
 * - Protects the kernel image
 * - Tracks total, used and free pages
 * - Counts successful allocations and releases
 * - Provides memory reservation diagnostics
 * - Tracks physical page ownership
 * - Supports ownership-aware allocation and freeing
 */

#define PMM_MAX_PHYSICAL_ADDRESS (4ULL * 1024 * 1024 * 1024)

#define PMM_MAX_FRAMES \
    (PMM_MAX_PHYSICAL_ADDRESS / PMM_PAGE_SIZE)

#define PMM_BITMAP_BYTES \
    ((PMM_MAX_FRAMES + 7) / 8)

#define LIMINE_MEMMAP_USABLE 0

static uint8_t used_bitmap[PMM_BITMAP_BYTES];
static uint8_t managed_bitmap[PMM_BITMAP_BYTES];
static uint8_t reserved_bitmap[PMM_BITMAP_BYTES];

/*
 * One ownership entry per physical frame.
 *
 * This consumes approximately 1 MiB for the 4 GiB
 * physical-address range.
 */
static uint8_t ownership_table[PMM_MAX_FRAMES];

static uint64_t total_pages = 0;
static uint64_t free_pages = 0;

static uint64_t allocation_count = 0;
static uint64_t release_count = 0;

static uint64_t search_hint = 0;

static int bit_test(const uint8_t *bitmap, uint64_t frame)
{
    return (bitmap[frame / 8] >> (frame % 8)) & 1;
}

static void bit_set(uint8_t *bitmap, uint64_t frame)
{
    bitmap[frame / 8] |= (uint8_t)(1U << (frame % 8));
}

static void bit_clear(uint8_t *bitmap, uint64_t frame)
{
    bitmap[frame / 8] &= (uint8_t)~(1U << (frame % 8));
}

static int owner_is_valid(pmm_page_owner_t owner)
{
    return owner > PMM_PAGE_OWNER_NONE &&
           owner < PMM_PAGE_OWNER_RESERVED;
}

static int get_frame(uint64_t physical_address, uint64_t *frame)
{
    if (physical_address == 0 ||
        physical_address % PMM_PAGE_SIZE != 0) {
        return 0;
    }

    uint64_t index = physical_address / PMM_PAGE_SIZE;

    if (index >= PMM_MAX_FRAMES) {
        return 0;
    }

    if (frame != 0) {
        *frame = index;
    }

    return 1;
}

/*
 * Reserve a physical address range.
 * The end address is exclusive.
 */
static void reserve_range(uint64_t start, uint64_t end)
{
    if (end <= start) {
        return;
    }

    uint64_t first_frame = start / PMM_PAGE_SIZE;
    uint64_t last_frame = end / PMM_PAGE_SIZE;

    if ((end % PMM_PAGE_SIZE) != 0) {
        last_frame++;
    }

    if (first_frame >= PMM_MAX_FRAMES) {
        return;
    }

    if (last_frame > PMM_MAX_FRAMES) {
        last_frame = PMM_MAX_FRAMES;
    }

    for (uint64_t frame = first_frame;
         frame < last_frame;
         frame++) {

        bit_set(reserved_bitmap, frame);
        ownership_table[frame] = PMM_PAGE_OWNER_RESERVED;

        if (bit_test(managed_bitmap, frame) &&
            !bit_test(used_bitmap, frame)) {

            bit_set(used_bitmap, frame);
            free_pages--;
        }
    }
}

int pmm_init(
    const struct limine_memmap_response *response,
    uint64_t kernel_physical_start,
    uint64_t kernel_physical_end
)
{
    if (response == 0 ||
        response->entries == 0 ||
        response->entry_count == 0) {
        return 0;
    }

    /* Initially, every page is unavailable. */

    for (uint64_t i = 0; i < PMM_BITMAP_BYTES; i++) {
        used_bitmap[i] = 0xFF;
        managed_bitmap[i] = 0x00;
        reserved_bitmap[i] = 0x00;
    }

    for (uint64_t i = 0; i < PMM_MAX_FRAMES; i++) {
        ownership_table[i] = PMM_PAGE_OWNER_NONE;
    }

    total_pages = 0;
    free_pages = 0;

    allocation_count = 0;
    release_count = 0;

    search_hint = 0;

    /* Make usable physical memory available. */

    for (uint64_t i = 0; i < response->entry_count; i++) {

        const struct limine_memmap_entry *entry =
            response->entries[i];

        if (entry == 0 ||
            entry->type != LIMINE_MEMMAP_USABLE) {
            continue;
        }

        if (entry->length == 0 ||
            entry->base > UINT64_MAX - entry->length) {
            continue;
        }

        uint64_t start = entry->base;
        uint64_t end = entry->base + entry->length;

        /* Keep the first 1 MiB reserved. */

        if (start < 0x100000ULL) {
            start = 0x100000ULL;
        }

        if (start > UINT64_MAX - (PMM_PAGE_SIZE - 1)) {
            continue;
        }

        start = (start + PMM_PAGE_SIZE - 1)
                & ~(PMM_PAGE_SIZE - 1);

        end &= ~(PMM_PAGE_SIZE - 1);

        if (start >= PMM_MAX_PHYSICAL_ADDRESS) {
            continue;
        }

        if (end > PMM_MAX_PHYSICAL_ADDRESS) {
            end = PMM_MAX_PHYSICAL_ADDRESS;
        }

        if (start >= end) {
            continue;
        }

        uint64_t first_frame = start / PMM_PAGE_SIZE;
        uint64_t last_frame = end / PMM_PAGE_SIZE;

        for (uint64_t frame = first_frame;
             frame < last_frame;
             frame++) {

            if (!bit_test(managed_bitmap, frame)) {
                bit_set(managed_bitmap, frame);
                bit_clear(used_bitmap, frame);

                ownership_table[frame] = PMM_PAGE_OWNER_NONE;

                total_pages++;
                free_pages++;
            }
        }
    }

    /* Protect the complete kernel image. */

    reserve_range(
        kernel_physical_start,
        kernel_physical_end
    );

    return free_pages > 0;
}

/*
 * Ownership-aware physical page allocation.
 */
uint64_t pmm_alloc_page_owned(pmm_page_owner_t owner)
{
    if (free_pages == 0 || !owner_is_valid(owner)) {
        return 0;
    }

    for (uint64_t offset = 0;
         offset < PMM_MAX_FRAMES;
         offset++) {

        uint64_t frame = search_hint + offset;

        if (frame >= PMM_MAX_FRAMES) {
            frame -= PMM_MAX_FRAMES;
        }

        if (bit_test(managed_bitmap, frame) &&
            !bit_test(used_bitmap, frame) &&
            !bit_test(reserved_bitmap, frame)) {

            bit_set(used_bitmap, frame);

            ownership_table[frame] = (uint8_t)owner;

            free_pages--;
            allocation_count++;

            search_hint = frame + 1;

            if (search_hint >= PMM_MAX_FRAMES) {
                search_hint = 0;
            }

            return frame * PMM_PAGE_SIZE;
        }
    }

    return 0;
}

/*
 * Existing allocation interface.
 *
 * Existing code continues to work. Pages allocated
 * through this function receive GENERAL ownership.
 */
uint64_t pmm_alloc_page(void)
{
    return pmm_alloc_page_owned(PMM_PAGE_OWNER_GENERAL);
}


/*
 * Allocate physically contiguous pages.
 *
 * The allocation never crosses the 4 GiB boundary.
 * Every page receives the requested ownership.
 */
uint64_t pmm_alloc_contiguous_pages(
    uint64_t count,
    pmm_page_owner_t owner
)
{
    if (count == 0 ||
        count > PMM_MAX_FRAMES ||
        !owner_is_valid(owner) ||
        count > free_pages) {
        return 0;
    }

    for (uint64_t offset = 0;
         offset < PMM_MAX_FRAMES;
         offset++) {

        uint64_t frame = search_hint + offset;

        if (frame >= PMM_MAX_FRAMES) {
            frame -= PMM_MAX_FRAMES;
        }

        /* Do not cross the physical-address limit. */
        if (count > PMM_MAX_FRAMES - frame) {
            continue;
        }

        uint64_t i = 0;

        for (; i < count; i++) {
            uint64_t current = frame + i;

            if (!bit_test(managed_bitmap, current) ||
                bit_test(used_bitmap, current) ||
                bit_test(reserved_bitmap, current)) {
                break;
            }
        }

        if (i != count) {
            continue;
        }

        /* Claim the complete allocation. */
        for (i = 0; i < count; i++) {
            uint64_t current = frame + i;

            bit_set(used_bitmap, current);
            ownership_table[current] = (uint8_t)owner;
        }

        free_pages -= count;
        allocation_count += count;

        search_hint = frame + count;

        if (search_hint >= PMM_MAX_FRAMES) {
            search_hint = 0;
        }

        return frame * PMM_PAGE_SIZE;
    }

    return 0;
}

/*
 * Release a contiguous allocation.
 *
 * The entire range is validated before any page is freed.
 */
int pmm_free_contiguous_pages(
    uint64_t physical_address,
    uint64_t count,
    pmm_page_owner_t expected_owner
)
{
    if (physical_address == 0 ||
        physical_address % PMM_PAGE_SIZE != 0 ||
        count == 0 ||
        !owner_is_valid(expected_owner)) {
        return 0;
    }

    uint64_t first_frame =
        physical_address / PMM_PAGE_SIZE;

    if (first_frame >= PMM_MAX_FRAMES ||
        count > PMM_MAX_FRAMES - first_frame) {
        return 0;
    }

    /* Validate every page before modifying anything. */
    for (uint64_t i = 0; i < count; i++) {
        uint64_t frame = first_frame + i;

        if (!bit_test(managed_bitmap, frame) ||
            !bit_test(used_bitmap, frame) ||
            bit_test(reserved_bitmap, frame) ||
            ownership_table[frame] !=
                (uint8_t)expected_owner) {
            return 0;
        }
    }

    /* Release the validated allocation. */
    for (uint64_t i = 0; i < count; i++) {
        uint64_t frame = first_frame + i;

        bit_clear(used_bitmap, frame);
        ownership_table[frame] = PMM_PAGE_OWNER_NONE;

        free_pages++;
        release_count++;

        if (frame < search_hint) {
            search_hint = frame;
        }
    }

    return 1;
}


/*
 * Existing page-freeing interface.
 *
 * This remains compatible with existing callers.
 * Reserved pages can never be released.
 */
int pmm_free_page(uint64_t physical_address)
{
    uint64_t frame;

    if (!get_frame(physical_address, &frame)) {
        return 0;
    }

    if (!bit_test(managed_bitmap, frame) ||
        !bit_test(used_bitmap, frame) ||
        bit_test(reserved_bitmap, frame)) {
        return 0;
    }

    bit_clear(used_bitmap, frame);

    ownership_table[frame] = PMM_PAGE_OWNER_NONE;

    free_pages++;
    release_count++;

    if (frame < search_hint) {
        search_hint = frame;
    }

    return 1;
}

/*
 * Ownership-aware freeing.
 *
 * Refuses to release a page if its current owner
 * does not match the expected owner.
 */
int pmm_free_page_owned(
    uint64_t physical_address,
    pmm_page_owner_t expected_owner
)
{
    uint64_t frame;

    if (!get_frame(physical_address, &frame)) {
        return 0;
    }

    if (!owner_is_valid(expected_owner)) {
        return 0;
    }

    if (!bit_test(managed_bitmap, frame) ||
        !bit_test(used_bitmap, frame) ||
        bit_test(reserved_bitmap, frame)) {
        return 0;
    }

    if (ownership_table[frame] != (uint8_t)expected_owner) {
        return 0;
    }

    return pmm_free_page(physical_address);
}

/*
 * Return the owner of a physical page.
 */
pmm_page_owner_t pmm_get_page_owner(uint64_t physical_address)
{
    uint64_t frame;

    if (!get_frame(physical_address, &frame)) {
        return PMM_PAGE_OWNER_INVALID;
    }

    return (pmm_page_owner_t)ownership_table[frame];
}

/*
 * Change the owner of an allocated page.
 *
 * Reserved pages and free pages cannot be reassigned.
 */
int pmm_set_page_owner(
    uint64_t physical_address,
    pmm_page_owner_t owner
)
{
    uint64_t frame;

    if (!get_frame(physical_address, &frame) ||
        !owner_is_valid(owner)) {
        return 0;
    }

    if (!bit_test(managed_bitmap, frame) ||
        !bit_test(used_bitmap, frame) ||
        bit_test(reserved_bitmap, frame)) {
        return 0;
    }

    ownership_table[frame] = (uint8_t)owner;

    return 1;
}

/*
 * Check whether a managed page is currently allocated.
 */
int pmm_is_page_allocated(uint64_t physical_address)
{
    uint64_t frame;

    if (!get_frame(physical_address, &frame)) {
        return 0;
    }

    return bit_test(managed_bitmap, frame) &&
           bit_test(used_bitmap, frame);
}

/*
 * Check whether a page belongs to a particular owner.
 */
int pmm_is_page_owned_by(
    uint64_t physical_address,
    pmm_page_owner_t owner
)
{
    uint64_t frame;

    if (!get_frame(physical_address, &frame) ||
        !owner_is_valid(owner)) {
        return 0;
    }

    if (!bit_test(managed_bitmap, frame) ||
        !bit_test(used_bitmap, frame)) {
        return 0;
    }

    return ownership_table[frame] == (uint8_t)owner;
}

/* Memory statistics. */

uint64_t pmm_get_total_pages(void)
{
    return total_pages;
}

uint64_t pmm_get_used_pages(void)
{
    return total_pages - free_pages;
}

uint64_t pmm_get_free_pages(void)
{
    return free_pages;
}

/* Allocation statistics. */

uint64_t pmm_get_allocation_count(void)
{
    return allocation_count;
}

uint64_t pmm_get_release_count(void)
{
    return release_count;
}

/* Diagnostic functions. */

int pmm_is_managed_page(uint64_t physical_address)
{
    if (physical_address % PMM_PAGE_SIZE != 0) {
        return 0;
    }

    uint64_t frame = physical_address / PMM_PAGE_SIZE;

    if (frame >= PMM_MAX_FRAMES) {
        return 0;
    }

    return bit_test(managed_bitmap, frame);
}

int pmm_is_reserved_page(uint64_t physical_address)
{
    if (physical_address % PMM_PAGE_SIZE != 0) {
        return 0;
    }

    uint64_t frame = physical_address / PMM_PAGE_SIZE;

    if (frame >= PMM_MAX_FRAMES) {
        return 0;
    }

    return bit_test(reserved_bitmap, frame);
}
