
#include "pmm.h"

/*
 * HaloRoot Physical Memory Manager — 0.8
 *
 * Scalable region-based PMM.
 *
 * Features:
 * - 4 KiB physical pages
 * - No fixed 4 GiB physical-address ceiling
 * - Supports sparse physical memory maps
 * - Uses Limine HHDM for metadata access
 * - Four-bit packed page ownership
 * - Metadata stored in reserved usable physical pages
 * - Kernel and metadata reservation
 * - Ownership-aware allocation and freeing
 * - Physically contiguous allocation within a region
 * - Memory and allocation statistics
 */

#define PMM_MAX_REGIONS 512
#define LIMINE_MEMMAP_USABLE 0

#define PMM_OWNER_BITS 4
#define PMM_OWNER_MASK 0x0F

struct pmm_region {
    uint64_t base;
    uint64_t page_count;
    uint64_t end;

    uint64_t metadata_physical;
    uint64_t metadata_pages;
    uint64_t metadata_bytes;

    uint8_t *owners;
};

static struct pmm_region regions[PMM_MAX_REGIONS];

static uint64_t region_count = 0;

static uint64_t total_pages = 0;
static uint64_t free_pages = 0;

static uint64_t allocation_count = 0;
static uint64_t release_count = 0;

static uint64_t search_hint = 0;
static uint64_t highest_address = 0;
static uint64_t metadata_bytes_total = 0;
static uint64_t hhdm_offset = 0;

static int initialized = 0;


/* =========================================================
   BASIC HELPERS
   ========================================================= */

static int owner_is_valid(pmm_page_owner_t owner)
{
    return owner >= PMM_PAGE_OWNER_GENERAL &&
           owner <= PMM_PAGE_OWNER_SHARED;
}

static int add_overflow_u64(
    uint64_t a,
    uint64_t b,
    uint64_t *result
)
{
    if (a > UINT64_MAX - b) {
        return 1;
    }

    *result = a + b;
    return 0;
}

static uint64_t align_up_page(uint64_t value)
{
    if (value > UINT64_MAX - (PMM_PAGE_SIZE - 1)) {
        return 0;
    }

    return (value + PMM_PAGE_SIZE - 1)
           & ~(PMM_PAGE_SIZE - 1);
}

static uint64_t align_down_page(uint64_t value)
{
    return value & ~(PMM_PAGE_SIZE - 1);
}

static int physical_to_hhdm(
    uint64_t physical,
    uintptr_t *virtual_address
)
{
    if (physical > UINT64_MAX - hhdm_offset) {
        return 0;
    }

    uint64_t address = hhdm_offset + physical;

    if (address > UINTPTR_MAX) {
        return 0;
    }

    if (virtual_address != 0) {
        *virtual_address = (uintptr_t)address;
    }

    return 1;
}

static void zero_memory(void *pointer, uint64_t size)
{
    uint8_t *bytes = (uint8_t *)pointer;

    for (uint64_t i = 0; i < size; i++) {
        bytes[i] = 0;
    }
}


/* =========================================================
   PACKED OWNERSHIP MAP
   ========================================================= */

/*
 * Each physical page uses four bits.
 *
 * Two page owners fit inside one byte.
 *
 * 0 = free
 * 1-7 = allocated owner
 * 8 = reserved
 */

static uint8_t owner_get(
    const struct pmm_region *region,
    uint64_t page
)
{
    uint64_t byte_index = page >> 1;

    uint8_t value = region->owners[byte_index];

    if (page & 1) {
        return (value >> 4) & PMM_OWNER_MASK;
    }

    return value & PMM_OWNER_MASK;
}

static void owner_set(
    struct pmm_region *region,
    uint64_t page,
    uint8_t owner
)
{
    uint64_t byte_index = page >> 1;

    uint8_t value = region->owners[byte_index];

    if (page & 1) {
        value &= 0x0F;
        value |= (uint8_t)((owner & PMM_OWNER_MASK) << 4);
    } else {
        value &= 0xF0;
        value |= owner & PMM_OWNER_MASK;
    }

    region->owners[byte_index] = value;
}


/* =========================================================
   REGION LOOKUP
   ========================================================= */

static struct pmm_region *find_region(
    uint64_t physical_address,
    uint64_t *page_index
)
{
    if (physical_address % PMM_PAGE_SIZE != 0) {
        return 0;
    }

    for (uint64_t i = 0; i < region_count; i++) {
        struct pmm_region *region = &regions[i];

        if (physical_address < region->base ||
            physical_address >= region->end) {
            continue;
        }

        uint64_t page =
            (physical_address - region->base) /
            PMM_PAGE_SIZE;

        if (page >= region->page_count) {
            return 0;
        }

        if (page_index != 0) {
            *page_index = page;
        }

        return region;
    }

    return 0;
}


/* =========================================================
   METADATA PLACEMENT
   ========================================================= */

/*
 * Find a contiguous metadata allocation inside a usable
 * region. The metadata allocation must not overlap the
 * physical kernel image.
 */

static uint64_t find_metadata_run(
    uint64_t region_start,
    uint64_t region_end,
    uint64_t required_pages,
    uint64_t kernel_start,
    uint64_t kernel_end
)
{
    if (required_pages == 0 ||
        region_end <= region_start) {
        return 0;
    }

    uint64_t required_bytes;

    if (required_pages > UINT64_MAX / PMM_PAGE_SIZE) {
        return 0;
    }

    required_bytes = required_pages * PMM_PAGE_SIZE;

    if (required_bytes > region_end - region_start) {
        return 0;
    }

    uint64_t last_candidate =
        region_end - required_bytes;

    for (uint64_t candidate = region_start;
         candidate <= last_candidate;
         candidate += PMM_PAGE_SIZE) {

        uint64_t candidate_end =
            candidate + required_bytes;

        int overlaps_kernel =
            kernel_start < kernel_end &&
            candidate < kernel_end &&
            candidate_end > kernel_start;

        if (!overlaps_kernel) {
            return candidate;
        }
    }

    return 0;
}


/* =========================================================
   RESERVATION
   ========================================================= */

static void reserve_region_range(
    struct pmm_region *region,
    uint64_t start,
    uint64_t end
)
{
    if (end <= start) {
        return;
    }

    if (start < region->base) {
        start = region->base;
    }

    if (end > region->end) {
        end = region->end;
    }

    uint64_t first = start <= region->base
        ? 0
        : (start - region->base) / PMM_PAGE_SIZE;

    uint64_t last = end - region->base;

    last = last / PMM_PAGE_SIZE;

    if ((end - region->base) % PMM_PAGE_SIZE) {
        last++;
    }

    if (last > region->page_count) {
        last = region->page_count;
    }

    for (uint64_t page = first; page < last; page++) {
        if (owner_get(region, page) == PMM_PAGE_OWNER_NONE) {
            owner_set(
                region,
                page,
                PMM_PAGE_OWNER_RESERVED
            );

            if (free_pages > 0) {
                free_pages--;
            }
        }
    }
}


/* =========================================================
   INITIALIZATION
   ========================================================= */

int pmm_init(
    const struct limine_memmap_response *response,
    uint64_t kernel_physical_start,
    uint64_t kernel_physical_end,
    uint64_t offset
)
{
    initialized = 0;

    region_count = 0;

    total_pages = 0;
    free_pages = 0;

    allocation_count = 0;
    release_count = 0;

    search_hint = 0;
    highest_address = 0;
    metadata_bytes_total = 0;

    hhdm_offset = offset;

    if (response == 0 ||
        response->entries == 0 ||
        response->entry_count == 0 ||
        hhdm_offset == 0 ||
        kernel_physical_end < kernel_physical_start) {
        return 0;
    }

    for (uint64_t i = 0; i < PMM_MAX_REGIONS; i++) {
        regions[i].base = 0;
        regions[i].page_count = 0;
        regions[i].end = 0;
        regions[i].metadata_physical = 0;
        regions[i].metadata_pages = 0;
        regions[i].metadata_bytes = 0;
        regions[i].owners = 0;
    }

    /*
     * Process every usable Limine memory-map entry.
     */

    for (uint64_t i = 0; i < response->entry_count; i++) {
        struct limine_memmap_entry *entry =
            response->entries[i];

        if (entry == 0 ||
            entry->type != LIMINE_MEMMAP_USABLE ||
            entry->length == 0) {
            continue;
        }

        uint64_t raw_end;

        if (add_overflow_u64(
                entry->base,
                entry->length,
                &raw_end)) {
            continue;
        }

        uint64_t start = entry->base;

        /*
         * Preserve the first 1 MiB.
         */

        if (start < 0x100000ULL) {
            start = 0x100000ULL;
        }

        start = align_up_page(start);

        if (start == 0) {
            continue;
        }

        uint64_t end = align_down_page(raw_end);

        if (start >= end) {
            continue;
        }

        uint64_t page_count =
            (end - start) / PMM_PAGE_SIZE;

        /*
         * Four-bit ownership metadata:
         * two pages per metadata byte.
         */

        if (page_count > UINT64_MAX / PMM_PAGE_SIZE) {
            return 0;
        }

        uint64_t owner_bytes = (page_count + 1) / 2;

        uint64_t metadata_pages =
            owner_bytes / PMM_PAGE_SIZE;

        if (owner_bytes % PMM_PAGE_SIZE) {
            metadata_pages++;
        }

        /*
         * Metadata must leave at least one allocatable
         * physical page in this region.
         */

        if (metadata_pages == 0 ||
            metadata_pages >= page_count) {
            continue;
        }

        /*
         * Find physical pages for the ownership table.
         */

        uint64_t metadata_physical =
            find_metadata_run(
                start,
                end,
                metadata_pages,
                kernel_physical_start,
                kernel_physical_end
            );

        if (metadata_physical == 0) {
            continue;
        }

        /*
         * Convert the metadata physical address to HHDM.
         */

        uintptr_t metadata_virtual;

        if (!physical_to_hhdm(
                metadata_physical,
                &metadata_virtual)) {
            continue;
        }

        if (region_count >= PMM_MAX_REGIONS) {
            return 0;
        }

        struct pmm_region *region =
            &regions[region_count];

        region->base = start;
        region->end = end;
        region->page_count = page_count;

        region->metadata_physical = metadata_physical;
        region->metadata_pages = metadata_pages;
        region->metadata_bytes = owner_bytes;

        region->owners = (uint8_t *)metadata_virtual;

        /*
         * Initialize all page ownership entries to FREE.
         */

        zero_memory(region->owners, owner_bytes);

        region_count++;

        total_pages += page_count;
        free_pages += page_count;

        if (end > highest_address) {
            highest_address = end;
        }

        uint64_t allocated_metadata_bytes =
            metadata_pages * PMM_PAGE_SIZE;

        metadata_bytes_total += allocated_metadata_bytes;

        /*
         * Reserve the metadata pages themselves.
         */

        reserve_region_range(
            region,
            metadata_physical,
            metadata_physical + allocated_metadata_bytes
        );

        /*
         * Reserve the kernel image if it lies in this region.
         */

        reserve_region_range(
            region,
            kernel_physical_start,
            kernel_physical_end
        );
    }

    if (region_count == 0 || free_pages == 0) {
        return 0;
    }

    search_hint = 0;
    initialized = 1;

    return 1;
}


/* =========================================================
   PAGE ALLOCATION
   ========================================================= */

uint64_t pmm_alloc_page_owned(pmm_page_owner_t owner)
{
    if (!initialized ||
        free_pages == 0 ||
        !owner_is_valid(owner)) {
        return 0;
    }

    return pmm_alloc_contiguous_pages(1, owner);
}

uint64_t pmm_alloc_page(void)
{
    return pmm_alloc_page_owned(PMM_PAGE_OWNER_GENERAL);
}


/* =========================================================
   CONTIGUOUS ALLOCATION
   ========================================================= */

static uint64_t allocate_in_region(
    struct pmm_region *region,
    uint64_t count,
    pmm_page_owner_t owner,
    uint64_t start_page,
    uint64_t end_page
)
{
    if (count == 0 ||
        count > region->page_count ||
        start_page >= end_page ||
        end_page > region->page_count ||
        count > end_page - start_page) {
        return 0;
    }

    uint64_t last = end_page - count;

    for (uint64_t candidate = start_page;
         candidate <= last;
         candidate++) {

        uint64_t i = 0;

        for (; i < count; i++) {
            if (owner_get(region, candidate + i) !=
                PMM_PAGE_OWNER_NONE) {
                break;
            }
        }

        if (i != count) {
            continue;
        }

        for (i = 0; i < count; i++) {
            owner_set(
                region,
                candidate + i,
                (uint8_t)owner
            );
        }

        uint64_t physical =
            region->base + candidate * PMM_PAGE_SIZE;

        free_pages -= count;
        allocation_count += count;

        search_hint = physical + count * PMM_PAGE_SIZE;

        return physical;
    }

    return 0;
}

uint64_t pmm_alloc_contiguous_pages(
    uint64_t count,
    pmm_page_owner_t owner
)
{
    if (!initialized ||
        count == 0 ||
        count > free_pages ||
        !owner_is_valid(owner)) {
        return 0;
    }

    /*
     * First pass: search from the current physical hint.
     */

    for (uint64_t i = 0; i < region_count; i++) {
        struct pmm_region *region = &regions[i];

        if (search_hint >= region->end ||
            search_hint < region->base) {
            continue;
        }

        uint64_t start_page =
            (search_hint - region->base) / PMM_PAGE_SIZE;

        uint64_t result = allocate_in_region(
            region,
            count,
            owner,
            start_page,
            region->page_count
        );

        if (result != 0) {
            return result;
        }
    }

    /*
     * Second pass: wrap around and search earlier pages.
     */

    for (uint64_t i = 0; i < region_count; i++) {
        struct pmm_region *region = &regions[i];

        uint64_t end_page = region->page_count;

        if (search_hint > region->base &&
            search_hint < region->end) {
            end_page =
                (search_hint - region->base) /
                PMM_PAGE_SIZE;
        }

        uint64_t result = allocate_in_region(
            region,
            count,
            owner,
            0,
            end_page
        );

        if (result != 0) {
            return result;
        }
    }

    return 0;
}


/* =========================================================
   PAGE FREEING
   ========================================================= */

int pmm_free_page(uint64_t physical_address)
{
    if (!initialized) {
        return 0;
    }

    uint64_t page;

    struct pmm_region *region =
        find_region(physical_address, &page);

    if (region == 0) {
        return 0;
    }

    uint8_t owner = owner_get(region, page);

    if (owner == PMM_PAGE_OWNER_NONE ||
        owner == PMM_PAGE_OWNER_RESERVED) {
        return 0;
    }

    owner_set(region, page, PMM_PAGE_OWNER_NONE);

    free_pages++;
    release_count++;

    if (physical_address < search_hint) {
        search_hint = physical_address;
    }

    return 1;
}

int pmm_free_page_owned(
    uint64_t physical_address,
    pmm_page_owner_t expected_owner
)
{
    if (!initialized ||
        !owner_is_valid(expected_owner)) {
        return 0;
    }

    uint64_t page;

    struct pmm_region *region =
        find_region(physical_address, &page);

    if (region == 0) {
        return 0;
    }

    if (owner_get(region, page) !=
        (uint8_t)expected_owner) {
        return 0;
    }

    return pmm_free_page(physical_address);
}


/* =========================================================
   CONTIGUOUS FREEING
   ========================================================= */

int pmm_free_contiguous_pages(
    uint64_t physical_address,
    uint64_t count,
    pmm_page_owner_t expected_owner
)
{
    if (!initialized ||
        physical_address == 0 ||
        physical_address % PMM_PAGE_SIZE != 0 ||
        count == 0 ||
        !owner_is_valid(expected_owner)) {
        return 0;
    }

    uint64_t first_page;

    struct pmm_region *region =
        find_region(physical_address, &first_page);

    if (region == 0 ||
        count > region->page_count - first_page) {
        return 0;
    }

    /*
     * Validate the entire range before freeing anything.
     */

    for (uint64_t i = 0; i < count; i++) {
        if (owner_get(region, first_page + i) !=
            (uint8_t)expected_owner) {
            return 0;
        }
    }

    /*
     * Release the complete range.
     */

    for (uint64_t i = 0; i < count; i++) {
        owner_set(
            region,
            first_page + i,
            PMM_PAGE_OWNER_NONE
        );
    }

    free_pages += count;
    release_count += count;

    if (physical_address < search_hint) {
        search_hint = physical_address;
    }

    return 1;
}


/* =========================================================
   OWNERSHIP
   ========================================================= */

pmm_page_owner_t pmm_get_page_owner(
    uint64_t physical_address
)
{
    if (!initialized) {
        return PMM_PAGE_OWNER_INVALID;
    }

    uint64_t page;

    struct pmm_region *region =
        find_region(physical_address, &page);

    if (region == 0) {
        return PMM_PAGE_OWNER_INVALID;
    }

    return (pmm_page_owner_t)owner_get(region, page);
}

int pmm_set_page_owner(
    uint64_t physical_address,
    pmm_page_owner_t owner
)
{
    if (!initialized || !owner_is_valid(owner)) {
        return 0;
    }

    uint64_t page;

    struct pmm_region *region =
        find_region(physical_address, &page);

    if (region == 0 ||
        owner_get(region, page) == PMM_PAGE_OWNER_NONE ||
        owner_get(region, page) == PMM_PAGE_OWNER_RESERVED) {
        return 0;
    }

    owner_set(region, page, (uint8_t)owner);

    return 1;
}

int pmm_is_page_allocated(uint64_t physical_address)
{
    if (!initialized) {
        return 0;
    }

    uint64_t page;

    struct pmm_region *region =
        find_region(physical_address, &page);

    if (region == 0) {
        return 0;
    }

    return owner_get(region, page) != PMM_PAGE_OWNER_NONE;
}

int pmm_is_page_owned_by(
    uint64_t physical_address,
    pmm_page_owner_t owner
)
{
    if (!initialized || !owner_is_valid(owner)) {
        return 0;
    }

    uint64_t page;

    struct pmm_region *region =
        find_region(physical_address, &page);

    if (region == 0) {
        return 0;
    }

    return owner_get(region, page) == (uint8_t)owner;
}


/* =========================================================
   MEMORY STATISTICS
   ========================================================= */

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

uint64_t pmm_get_allocation_count(void)
{
    return allocation_count;
}

uint64_t pmm_get_release_count(void)
{
    return release_count;
}


/* =========================================================
   DIAGNOSTICS
   ========================================================= */

int pmm_is_managed_page(uint64_t physical_address)
{
    if (!initialized) {
        return 0;
    }

    return find_region(physical_address, 0) != 0;
}

int pmm_is_reserved_page(uint64_t physical_address)
{
    if (!initialized) {
        return 0;
    }

    uint64_t page;

    struct pmm_region *region =
        find_region(physical_address, &page);

    if (region == 0) {
        return 0;
    }

    return owner_get(region, page) ==
           PMM_PAGE_OWNER_RESERVED;
}

uint64_t pmm_get_region_count(void)
{
    return region_count;
}

uint64_t pmm_get_highest_address(void)
{
    return highest_address;
}

uint64_t pmm_get_metadata_bytes(void)
{
    return metadata_bytes_total;
}
