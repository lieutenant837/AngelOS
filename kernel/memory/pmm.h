
#ifndef HALOROOT_PMM_H
#define HALOROOT_PMM_H

#include <stdint.h>

#define PMM_PAGE_SIZE 4096ULL

typedef enum {
    PMM_PAGE_OWNER_NONE       = 0,
    PMM_PAGE_OWNER_GENERAL    = 1,
    PMM_PAGE_OWNER_KERNEL     = 2,
    PMM_PAGE_OWNER_HEAP       = 3,
    PMM_PAGE_OWNER_PAGE_TABLE = 4,
    PMM_PAGE_OWNER_USER       = 5,
    PMM_PAGE_OWNER_DRIVER     = 6,
    PMM_PAGE_OWNER_SHARED     = 7,
    PMM_PAGE_OWNER_RESERVED   = 8,
    PMM_PAGE_OWNER_INVALID    = 255
} pmm_page_owner_t;

struct limine_memmap_entry {
    uint64_t base;
    uint64_t length;
    uint64_t type;
};

struct limine_memmap_response {
    uint64_t revision;
    uint64_t entry_count;
    struct limine_memmap_entry **entries;
};

struct limine_memmap_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_memmap_response *response;
};

struct limine_kernel_address_response {
    uint64_t revision;
    uint64_t physical_base;
    uint64_t virtual_base;
};

struct limine_kernel_address_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_kernel_address_response *response;
};


int pmm_init(
    const struct limine_memmap_response *response,
    uint64_t kernel_physical_start,
    uint64_t kernel_physical_end,
    uint64_t hhdm_offset
);

uint64_t pmm_alloc_page(void);
uint64_t pmm_alloc_page_owned(pmm_page_owner_t owner);

int pmm_free_page(uint64_t physical_address);
int pmm_free_page_owned(
    uint64_t physical_address,
    pmm_page_owner_t expected_owner
);

uint64_t pmm_alloc_contiguous_pages(
    uint64_t count,
    pmm_page_owner_t owner
);

int pmm_free_contiguous_pages(
    uint64_t physical_address,
    uint64_t count,
    pmm_page_owner_t expected_owner
);

pmm_page_owner_t pmm_get_page_owner(uint64_t physical_address);

int pmm_set_page_owner(
    uint64_t physical_address,
    pmm_page_owner_t owner
);

int pmm_is_page_allocated(uint64_t physical_address);

int pmm_is_page_owned_by(
    uint64_t physical_address,
    pmm_page_owner_t owner
);

uint64_t pmm_get_total_pages(void);
uint64_t pmm_get_used_pages(void);
uint64_t pmm_get_free_pages(void);

uint64_t pmm_get_allocation_count(void);
uint64_t pmm_get_release_count(void);

int pmm_is_managed_page(uint64_t physical_address);
int pmm_is_reserved_page(uint64_t physical_address);

uint64_t pmm_get_region_count(void);
uint64_t pmm_get_highest_address(void);
uint64_t pmm_get_metadata_bytes(void);

#endif
