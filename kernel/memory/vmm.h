
#ifndef HALOROOT_VMM_H
#define HALOROOT_VMM_H

#include <stdint.h>

struct limine_hhdm_response {
    uint64_t revision;
    uint64_t offset;
};

struct limine_hhdm_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_hhdm_response *response;
};

/* Page table flags */
#define VMM_PAGE_PRESENT  (1ULL << 0)
#define VMM_PAGE_WRITABLE (1ULL << 1)
#define VMM_PAGE_USER     (1ULL << 2)
#define VMM_PAGE_PWT      (1ULL << 3)
#define VMM_PAGE_PCD      (1ULL << 4)
#define VMM_PAGE_HUGE     (1ULL << 7)
#define VMM_PAGE_NX       (1ULL << 63)

/* Mapping flags */
#define VMM_MAP_WRITABLE VMM_PAGE_WRITABLE
#define VMM_MAP_USER     VMM_PAGE_USER
#define VMM_MAP_NX       VMM_PAGE_NX

#define VMM_USER_ADDRESS_LIMIT 0x0000800000000000ULL

struct vmm_mapping_info {
    int mapped;
    int page_size;
    int writable;
    int user;
    int executable;
    uint64_t physical_address;
    uint64_t page_entry;
};

struct vmm_address_space {
    uint64_t pml4_physical;
};

/* Initialization */
int vmm_init(const struct limine_hhdm_response *response);

uint64_t vmm_get_hhdm_offset(void);
uint64_t vmm_get_current_pml4(void);
uintptr_t vmm_phys_to_virt(uint64_t physical_address);

int vmm_nx_supported(void);

/* Mapping inspection */
int vmm_get_mapping(
    uintptr_t virtual_address,
    struct vmm_mapping_info *info
);

int vmm_get_mapping_in(
    const struct vmm_address_space *space,
    uintptr_t virtual_address,
    struct vmm_mapping_info *info
);

int vmm_get_hhdm_mapping(
    uint64_t physical_address,
    struct vmm_mapping_info *info
);

/* HHDM mapping */
int vmm_map_hhdm_page(uint64_t physical_address);
int vmm_map_hhdm_page_uncached(uint64_t physical_address);

/* Address-space management */
int vmm_address_space_create(
    struct vmm_address_space *space
);

int vmm_address_space_map(
    struct vmm_address_space *space,
    uintptr_t virtual_address,
    uint64_t physical_address,
    uint64_t flags
);

int vmm_address_space_unmap(
    struct vmm_address_space *space,
    uintptr_t virtual_address
);

int vmm_address_space_destroy(
    struct vmm_address_space *space
);

/* Address-space switching */
int vmm_switch_address_space(
    const struct vmm_address_space *space
);

int vmm_switch_to_kernel_address_space(void);

/* Tests */
int vmm_address_space_test(void);

#endif
