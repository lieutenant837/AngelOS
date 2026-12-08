#include "vmm.h"
#include "pmm.h"

#include <stddef.h>

#define PAGE_ADDRESS_MASK 0x000FFFFFFFFFF000ULL
#define PAGE_SIZE_4K 4096ULL
#define PAGE_ENTRIES 512
#define PML4_KERNEL_START 256

#define CPUID_EXTENDED_FEATURES 0x80000001
#define CPUID_NX_BIT (1U << 20)
#define EFER_MSR 0xC0000080
#define EFER_NXE (1ULL << 11)

static uint64_t hhdm_offset = 0;
static int vmm_initialized = 0;
static int nx_available = 0;
static uint64_t kernel_pml4_physical = 0;

static uint64_t read_msr(uint32_t msr)
{
    uint32_t low;
    uint32_t high;

    __asm__ volatile (
        "rdmsr"
        : "=a"(low), "=d"(high)
        : "c"(msr)
    );

    return ((uint64_t)high << 32) | low;
}

static void write_msr(uint32_t msr, uint64_t value)
{
    uint32_t low = (uint32_t)value;
    uint32_t high = (uint32_t)(value >> 32);

    __asm__ volatile (
        "wrmsr"
        :
        : "a"(low), "d"(high), "c"(msr)
    );
}

static void cpuid(
    uint32_t leaf,
    uint32_t subleaf,
    uint32_t *a,
    uint32_t *b,
    uint32_t *c,
    uint32_t *d
)
{
    __asm__ volatile (
        "cpuid"
        : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
        : "a"(leaf), "c"(subleaf)
    );
}

static void detect_nx(void)
{
    uint32_t a, b, c, d;

    cpuid(0x80000000, 0, &a, &b, &c, &d);

    if (a < CPUID_EXTENDED_FEATURES) {
        nx_available = 0;
        return;
    }

    cpuid(CPUID_EXTENDED_FEATURES, 0, &a, &b, &c, &d);

    if (!(d & CPUID_NX_BIT)) {
        nx_available = 0;
        return;
    }

    uint64_t efer = read_msr(EFER_MSR);

    if (!(efer & EFER_NXE)) {
        write_msr(EFER_MSR, efer | EFER_NXE);
    }

    nx_available = 1;
}

int vmm_nx_supported(void)
{
    return nx_available;
}

static volatile uint64_t *get_page_table(uint64_t physical)
{
    uintptr_t virtual_address = vmm_phys_to_virt(physical);

    if (virtual_address == 0) {
        return 0;
    }

    return (volatile uint64_t *)virtual_address;
}

static uint64_t read_page_entry(
    uint64_t table_physical,
    uint64_t index
)
{
    volatile uint64_t *table = get_page_table(table_physical);

    if (table == 0 || index >= PAGE_ENTRIES) {
        return 0;
    }

    return table[index];
}

/*
 * Verify that a physical page is an allocated page-table page.
 */
static int is_owned_page_table(uint64_t physical)
{
    return physical != 0 &&
           (physical & (PAGE_SIZE_4K - 1)) == 0 &&
           pmm_is_managed_page(physical) &&
           pmm_is_page_allocated(physical) &&
           pmm_is_page_owned_by(
               physical,
               PMM_PAGE_OWNER_PAGE_TABLE
           );
}

/*
 * Allocate and clear a page-table page.
 */
static uint64_t allocate_page_table(void)
{
    uint64_t physical = pmm_alloc_page_owned(
        PMM_PAGE_OWNER_PAGE_TABLE
    );

    if (physical == 0) {
        return 0;
    }

    volatile uint64_t *table = get_page_table(physical);

    if (table == 0) {
        pmm_free_page_owned(
            physical,
            PMM_PAGE_OWNER_PAGE_TABLE
        );

        return 0;
    }

    for (uint64_t i = 0; i < PAGE_ENTRIES; i++) {
        table[i] = 0;
    }

    return physical;
}

/*
 * Create or extend a page-table level.
 *
 * This version is used for the existing HHDM/kernel mappings.
 * Those mappings can contain page tables originally created
 * by the bootloader, so they are not required to be PMM-owned.
 */
static int ensure_page_table(
    volatile uint64_t *entry,
    int user
)
{
    if (*entry & VMM_PAGE_PRESENT) {
        if (*entry & VMM_PAGE_HUGE) {
            return 0;
        }

        *entry |= VMM_PAGE_WRITABLE;

        if (user) {
            *entry |= VMM_PAGE_USER;
        }

        return 1;
    }

    uint64_t new_table = allocate_page_table();

    if (new_table == 0) {
        return 0;
    }

    *entry =
        (new_table & PAGE_ADDRESS_MASK) |
        VMM_PAGE_PRESENT |
        VMM_PAGE_WRITABLE;

    if (user) {
        *entry |= VMM_PAGE_USER;
    }

    return 1;
}

/*
 * Create or extend a page-table level inside a private
 * address space.
 *
 * Every existing child table must be owned by the PMM
 * as a PAGE_TABLE page.
 */
static int ensure_owned_page_table(
    volatile uint64_t *entry,
    int user
)
{
    if (*entry & VMM_PAGE_PRESENT) {
        if (*entry & VMM_PAGE_HUGE) {
            return 0;
        }

        uint64_t child = *entry & PAGE_ADDRESS_MASK;

        if (!is_owned_page_table(child)) {
            return 0;
        }

        *entry |= VMM_PAGE_WRITABLE;

        if (user) {
            *entry |= VMM_PAGE_USER;
        }

        return 1;
    }

    uint64_t new_table = allocate_page_table();

    if (new_table == 0) {
        return 0;
    }

    *entry =
        (new_table & PAGE_ADDRESS_MASK) |
        VMM_PAGE_PRESENT |
        VMM_PAGE_WRITABLE;

    if (user) {
        *entry |= VMM_PAGE_USER;
    }

    return 1;
}

/*
 * Recursively audit a kernel page-table subtree.
 *
 * level:
 *   3 = PDPT
 *   2 = PD
 *   1 = PT
 *
 * inherited_user represents the effective USER permission
 * inherited from all parent entries.
 *
 * A page is user-accessible only if every entry in its
 * translation path has the USER bit set.
 */
static int audit_kernel_page_table(
    uint64_t physical,
    uint32_t level,
    int inherited_user
)
{
    if (physical == 0 || level == 0) {
        return 0;
    }

    volatile uint64_t *table = get_page_table(physical);

    if (table == 0) {
        return 0;
    }

    for (uint64_t i = 0; i < PAGE_ENTRIES; i++) {
        uint64_t entry = table[i];

        if (!(entry & VMM_PAGE_PRESENT)) {
            continue;
        }

        int effective_user =
            inherited_user &&
            ((entry & VMM_PAGE_USER) != 0);

        /*
         * At PT level every present entry is a 4 KiB leaf.
         * At PDPT and PD levels bit 7 indicates a huge page.
         */
        int is_leaf =
            (level == 1) ||
            ((level > 1) && (entry & VMM_PAGE_HUGE));

        if (is_leaf) {
            if (effective_user) {
                return 0;
            }

            continue;
        }

        uint64_t child = entry & PAGE_ADDRESS_MASK;

        if (child == 0) {
            return 0;
        }

        if (!audit_kernel_page_table(
                child,
                level - 1,
                effective_user)) {
            return 0;
        }
    }

    return 1;
}

/*
 * Verify every higher-half kernel mapping.
 *
 * This checks effective permissions, not merely the USER
 * bit in the PML4 entry.
 *
 * It includes 1 GiB and 2 MiB huge-page mappings.
 */
static int kernel_mappings_are_supervisor(void)
{
    if (kernel_pml4_physical == 0 ||
        (kernel_pml4_physical & (PAGE_SIZE_4K - 1)) != 0) {
        return 0;
    }

    volatile uint64_t *pml4 =
        get_page_table(kernel_pml4_physical);

    if (pml4 == 0) {
        return 0;
    }

    for (uint64_t i = PML4_KERNEL_START;
         i < PAGE_ENTRIES;
         i++) {

        uint64_t entry = pml4[i];

        if (!(entry & VMM_PAGE_PRESENT)) {
            continue;
        }

        /*
         * Huge pages are not valid at PML4 level.
         */
        if (entry & VMM_PAGE_HUGE) {
            return 0;
        }

        uint64_t child = entry & PAGE_ADDRESS_MASK;

        if (child == 0) {
            return 0;
        }

        int inherited_user =
            (entry & VMM_PAGE_USER) != 0;

        if (!audit_kernel_page_table(
                child,
                3,
                inherited_user)) {
            return 0;
        }
    }

    return 1;
}

int vmm_init(const struct limine_hhdm_response *response)
{
    if (response == 0 || response->offset == 0) {
        return 0;
    }

    hhdm_offset = response->offset;

    kernel_pml4_physical = vmm_get_current_pml4();

    if (kernel_pml4_physical == 0) {
        hhdm_offset = 0;
        return 0;
    }

    detect_nx();

    /*
     * Enable address translation helpers before auditing
     * the current kernel page tables.
     */
    vmm_initialized = 1;

    if (!kernel_mappings_are_supervisor()) {
        vmm_initialized = 0;
        hhdm_offset = 0;
        kernel_pml4_physical = 0;
        return 0;
    }

    return 1;
}

uint64_t vmm_get_hhdm_offset(void)
{
    return hhdm_offset;
}

uint64_t vmm_get_current_pml4(void)
{
    uint64_t cr3;

    __asm__ volatile (
        "mov %%cr3, %0"
        : "=r"(cr3)
    );

    return cr3 & PAGE_ADDRESS_MASK;
}

uintptr_t vmm_phys_to_virt(uint64_t physical_address)
{
    if (!vmm_initialized) {
        return 0;
    }

    if (physical_address > UINTPTR_MAX - hhdm_offset) {
        return 0;
    }

    return (uintptr_t)(physical_address + hhdm_offset);
}

int vmm_get_mapping_in(
    const struct vmm_address_space *space,
    uintptr_t virtual_address,
    struct vmm_mapping_info *info
)
{
    if (!vmm_initialized || space == 0 ||
        info == 0 || space->pml4_physical == 0) {
        return 0;
    }

    info->mapped = 0;
    info->page_size = 0;
    info->writable = 0;
    info->user = 0;
    info->executable = 0;
    info->physical_address = 0;
    info->page_entry = 0;

    uint64_t pml4_index =
        ((uint64_t)virtual_address >> 39) & 0x1FF;

    uint64_t pdpt_index =
        ((uint64_t)virtual_address >> 30) & 0x1FF;

    uint64_t pd_index =
        ((uint64_t)virtual_address >> 21) & 0x1FF;

    uint64_t pt_index =
        ((uint64_t)virtual_address >> 12) & 0x1FF;

    uint64_t pml4_entry =
        read_page_entry(space->pml4_physical, pml4_index);

    if (!(pml4_entry & VMM_PAGE_PRESENT)) {
        return 1;
    }

    uint64_t permissions = pml4_entry;
    uint64_t nx_permissions = pml4_entry;

    uint64_t pdpt = pml4_entry & PAGE_ADDRESS_MASK;

    uint64_t pdpt_entry = read_page_entry(pdpt, pdpt_index);

    if (!(pdpt_entry & VMM_PAGE_PRESENT)) {
        return 1;
    }

    permissions &= pdpt_entry;
    nx_permissions |= pdpt_entry;

    if (pdpt_entry & VMM_PAGE_HUGE) {
        info->mapped = 1;
        info->page_size = 1073741824;

        info->physical_address =
            (pdpt_entry & 0x000FFFFFC0000000ULL) |
            ((uint64_t)virtual_address & 0x3FFFFFFFULL);

        info->page_entry = pdpt_entry;
        info->writable = (permissions & VMM_PAGE_WRITABLE) != 0;
        info->user = (permissions & VMM_PAGE_USER) != 0;
        info->executable = (nx_permissions & VMM_PAGE_NX) == 0;

        return 1;
    }

    uint64_t pd = pdpt_entry & PAGE_ADDRESS_MASK;
    uint64_t pd_entry = read_page_entry(pd, pd_index);

    if (!(pd_entry & VMM_PAGE_PRESENT)) {
        return 1;
    }

    permissions &= pd_entry;
    nx_permissions |= pd_entry;

    if (pd_entry & VMM_PAGE_HUGE) {
        info->mapped = 1;
        info->page_size = 2097152;

        info->physical_address =
            (pd_entry & 0x000FFFFFFFE00000ULL) |
            ((uint64_t)virtual_address & 0x1FFFFFULL);

        info->page_entry = pd_entry;
        info->writable = (permissions & VMM_PAGE_WRITABLE) != 0;
        info->user = (permissions & VMM_PAGE_USER) != 0;
        info->executable = (nx_permissions & VMM_PAGE_NX) == 0;

        return 1;
    }

    uint64_t pt = pd_entry & PAGE_ADDRESS_MASK;
    uint64_t pt_entry = read_page_entry(pt, pt_index);

    if (!(pt_entry & VMM_PAGE_PRESENT)) {
        return 1;
    }

    permissions &= pt_entry;
    nx_permissions |= pt_entry;

    info->mapped = 1;
    info->page_size = 4096;

    info->physical_address =
        (pt_entry & PAGE_ADDRESS_MASK) |
        ((uint64_t)virtual_address & 0xFFFULL);

    info->page_entry = pt_entry;
    info->writable = (permissions & VMM_PAGE_WRITABLE) != 0;
    info->user = (permissions & VMM_PAGE_USER) != 0;
    info->executable = (nx_permissions & VMM_PAGE_NX) == 0;

    return 1;
}

int vmm_get_mapping(
    uintptr_t virtual_address,
    struct vmm_mapping_info *info
)
{
    struct vmm_address_space current;

    current.pml4_physical = vmm_get_current_pml4();

    return vmm_get_mapping_in(&current, virtual_address, info);
}

int vmm_get_hhdm_mapping(
    uint64_t physical_address,
    struct vmm_mapping_info *info
)
{
    if (!vmm_initialized ||
        physical_address > UINTPTR_MAX - hhdm_offset) {
        return 0;
    }

    uintptr_t virtual_address =
        (uintptr_t)(physical_address + hhdm_offset);

    return vmm_get_mapping(virtual_address, info);
}

int vmm_map_hhdm_page(uint64_t physical_address)
{
    if (!vmm_initialized) {
        return 0;
    }

    physical_address &= ~(PAGE_SIZE_4K - 1);

    if (physical_address > UINTPTR_MAX - hhdm_offset) {
        return 0;
    }

    uintptr_t virtual_address =
        (uintptr_t)(hhdm_offset + physical_address);

    struct vmm_mapping_info info;

    if (!vmm_get_mapping(virtual_address, &info)) {
        return 0;
    }

    if (info.mapped) {
        return 1;
    }

    uint64_t pml4_physical = vmm_get_current_pml4();
    volatile uint64_t *pml4 = get_page_table(pml4_physical);

    if (pml4 == 0) {
        return 0;
    }

    uint64_t pml4_index =
        ((uint64_t)virtual_address >> 39) & 0x1FF;

    uint64_t pdpt_index =
        ((uint64_t)virtual_address >> 30) & 0x1FF;

    uint64_t pd_index =
        ((uint64_t)virtual_address >> 21) & 0x1FF;

    uint64_t pt_index =
        ((uint64_t)virtual_address >> 12) & 0x1FF;

    if (!ensure_page_table(&pml4[pml4_index], 0)) {
        return 0;
    }

    uint64_t pdpt_physical =
        pml4[pml4_index] & PAGE_ADDRESS_MASK;

    volatile uint64_t *pdpt = get_page_table(pdpt_physical);

    if (pdpt == 0 ||
        !ensure_page_table(&pdpt[pdpt_index], 0)) {
        return 0;
    }

    uint64_t pd_physical =
        pdpt[pdpt_index] & PAGE_ADDRESS_MASK;

    volatile uint64_t *pd = get_page_table(pd_physical);

    if (pd == 0 ||
        !ensure_page_table(&pd[pd_index], 0)) {
        return 0;
    }

    uint64_t pt_physical =
        pd[pd_index] & PAGE_ADDRESS_MASK;

    volatile uint64_t *pt = get_page_table(pt_physical);

    if (pt == 0) {
        return 0;
    }

    if (pt[pt_index] & VMM_PAGE_PRESENT) {
        return 1;
    }

    pt[pt_index] =
        (physical_address & PAGE_ADDRESS_MASK) |
        VMM_PAGE_PRESENT |
        VMM_PAGE_WRITABLE;

    __asm__ volatile (
        "invlpg (%0)"
        :
        : "r"(virtual_address)
        : "memory"
    );

    return 1;
}

static int split_hhdm_1g_page(volatile uint64_t *entry)
{
    uint64_t old = *entry;

    if (!(old & VMM_PAGE_PRESENT) ||
        !(old & VMM_PAGE_HUGE)) {
        return 0;
    }

    uint64_t pd_physical = allocate_page_table();

    if (pd_physical == 0) {
        return 0;
    }

    volatile uint64_t *pd = get_page_table(pd_physical);

    if (pd == 0) {
        pmm_free_page_owned(
            pd_physical,
            PMM_PAGE_OWNER_PAGE_TABLE
        );
        return 0;
    }

    uint64_t base = old & 0x000FFFFFC0000000ULL;
    uint64_t flags = old & ~0x000FFFFFC0000000ULL;

    for (uint64_t i = 0; i < PAGE_ENTRIES; i++) {
        pd[i] = (base + i * 0x200000ULL) | flags;
    }

    uint64_t parent_flags =
        old & (VMM_PAGE_PRESENT |
               VMM_PAGE_WRITABLE |
               VMM_PAGE_USER |
               VMM_PAGE_PWT |
               VMM_PAGE_PCD |
               (1ULL << 5) |
               VMM_PAGE_NX);

    *entry = pd_physical | parent_flags;

    return 1;
}

static int split_hhdm_2m_page(volatile uint64_t *entry)
{
    uint64_t old = *entry;

    if (!(old & VMM_PAGE_PRESENT) ||
        !(old & VMM_PAGE_HUGE)) {
        return 0;
    }

    uint64_t pt_physical = allocate_page_table();

    if (pt_physical == 0) {
        return 0;
    }

    volatile uint64_t *pt = get_page_table(pt_physical);

    if (pt == 0) {
        pmm_free_page_owned(
            pt_physical,
            PMM_PAGE_OWNER_PAGE_TABLE
        );
        return 0;
    }

    uint64_t base = old & 0x000FFFFFFFE00000ULL;

    uint64_t flags =
        old & ~(0x000FFFFFFFE00000ULL |
                (1ULL << 12) |
                VMM_PAGE_HUGE);

    /* Convert the huge-page PAT bit to the 4 KB PAT bit. */
    if (old & (1ULL << 12)) {
        flags |= (1ULL << 7);
    }

    for (uint64_t i = 0; i < PAGE_ENTRIES; i++) {
        pt[i] = (base + i * PAGE_SIZE_4K) | flags;
    }

    uint64_t parent_flags =
        old & (VMM_PAGE_PRESENT |
               VMM_PAGE_WRITABLE |
               VMM_PAGE_USER |
               VMM_PAGE_PWT |
               VMM_PAGE_PCD |
               (1ULL << 5) |
               VMM_PAGE_NX);

    *entry = pt_physical | parent_flags;

    return 1;
}

int vmm_map_hhdm_page_uncached(uint64_t physical_address)
{
    if (!vmm_initialized) {
        return 0;
    }

    physical_address &= ~(PAGE_SIZE_4K - 1);

    if ((physical_address & ~PAGE_ADDRESS_MASK) ||
        physical_address > UINTPTR_MAX - hhdm_offset) {
        return 0;
    }

    uintptr_t virtual_address =
        (uintptr_t)(hhdm_offset + physical_address);

    struct vmm_mapping_info info;

    if (!vmm_get_mapping(virtual_address, &info)) {
        return 0;
    }

    if (!info.mapped) {
        if (!vmm_map_hhdm_page(physical_address)) {
            return 0;
        }
    }

    uint64_t pml4_index =
        ((uint64_t)virtual_address >> 39) & 0x1FF;

    uint64_t pdpt_index =
        ((uint64_t)virtual_address >> 30) & 0x1FF;

    uint64_t pd_index =
        ((uint64_t)virtual_address >> 21) & 0x1FF;

    uint64_t pt_index =
        ((uint64_t)virtual_address >> 12) & 0x1FF;

    volatile uint64_t *pml4 =
        get_page_table(vmm_get_current_pml4());

    if (pml4 == 0 ||
        !(pml4[pml4_index] & VMM_PAGE_PRESENT)) {
        return 0;
    }

    volatile uint64_t *pdpt =
        get_page_table(pml4[pml4_index] & PAGE_ADDRESS_MASK);

    if (pdpt == 0 ||
        !(pdpt[pdpt_index] & VMM_PAGE_PRESENT)) {
        return 0;
    }

    /* Split a 1 GB mapping if necessary. */
    if (pdpt[pdpt_index] & VMM_PAGE_HUGE) {
        if (!split_hhdm_1g_page(&pdpt[pdpt_index])) {
            return 0;
        }
    }

    volatile uint64_t *pd =
        get_page_table(pdpt[pdpt_index] & PAGE_ADDRESS_MASK);

    if (pd == 0 ||
        !(pd[pd_index] & VMM_PAGE_PRESENT)) {
        return 0;
    }

    /* Split a 2 MB mapping if necessary. */
    if (pd[pd_index] & VMM_PAGE_HUGE) {
        if (!split_hhdm_2m_page(&pd[pd_index])) {
            return 0;
        }
    }

    volatile uint64_t *pt =
        get_page_table(pd[pd_index] & PAGE_ADDRESS_MASK);

    if (pt == 0 ||
        !(pt[pt_index] & VMM_PAGE_PRESENT)) {
        return 0;
    }

    if ((pt[pt_index] & PAGE_ADDRESS_MASK) != physical_address) {
        return 0;
    }

    /* Mark the device's 4 KB page uncached. */
    pt[pt_index] |= VMM_PAGE_PCD | VMM_PAGE_PWT;

    __asm__ volatile (
        "invlpg (%0)"
        :
        : "r"(virtual_address)
        : "memory"
    );

    return 1;
}



int vmm_address_space_create(struct vmm_address_space *space)
{
    if (!vmm_initialized ||
        space == 0 ||
        !kernel_mappings_are_supervisor()) {
        return 0;
    }

    space->pml4_physical = 0;

    uint64_t new_pml4_physical = allocate_page_table();

    if (new_pml4_physical == 0) {
        return 0;
    }

    volatile uint64_t *new_pml4 =
        get_page_table(new_pml4_physical);

    volatile uint64_t *current_pml4 =
        get_page_table(kernel_pml4_physical);

    if (new_pml4 == 0 || current_pml4 == 0) {
        pmm_free_page_owned(
            new_pml4_physical,
            PMM_PAGE_OWNER_PAGE_TABLE
        );

        return 0;
    }

    /*
     * Copy the upper-half kernel mappings.
     * These page tables are shared, not owned by this address space.
     */
    for (uint64_t i = PML4_KERNEL_START;
         i < PAGE_ENTRIES;
         i++) {

        new_pml4[i] = current_pml4[i];
    }

    space->pml4_physical = new_pml4_physical;

    return 1;
}

int vmm_address_space_map(
    struct vmm_address_space *space,
    uintptr_t virtual_address,
    uint64_t physical_address,
    uint64_t flags
)
{
    if (!vmm_initialized ||
        space == 0 ||
        space->pml4_physical == 0 ||
        !is_owned_page_table(space->pml4_physical)) {
        return 0;
    }

    if ((virtual_address & 0xFFFULL) != 0 ||
        (physical_address & 0xFFFULL) != 0) {
        return 0;
    }

    if ((uint64_t)virtual_address >= VMM_USER_ADDRESS_LIMIT) {
        return 0;
    }

    if (physical_address & ~PAGE_ADDRESS_MASK) {
        return 0;
    }

    if (flags & ~(VMM_PAGE_WRITABLE |
                  VMM_PAGE_USER |
                  VMM_PAGE_NX)) {
        return 0;
    }

    if ((flags & VMM_PAGE_NX) && !nx_available) {
        return 0;
    }

    /*
     * Only allocated PMM pages may be mapped.
     */
    if (!pmm_is_managed_page(physical_address) ||
        !pmm_is_page_allocated(physical_address)) {
        return 0;
    }

    /*
     * User-accessible mappings must use USER or SHARED pages.
     */
    if (flags & VMM_PAGE_USER) {
        pmm_page_owner_t owner =
            pmm_get_page_owner(physical_address);

        if (owner != PMM_PAGE_OWNER_USER &&
            owner != PMM_PAGE_OWNER_SHARED) {
            return 0;
        }
    }

    int user = (flags & VMM_PAGE_USER) != 0;

    uint64_t pml4_index =
        ((uint64_t)virtual_address >> 39) & 0x1FF;

    uint64_t pdpt_index =
        ((uint64_t)virtual_address >> 30) & 0x1FF;

    uint64_t pd_index =
        ((uint64_t)virtual_address >> 21) & 0x1FF;

    uint64_t pt_index =
        ((uint64_t)virtual_address >> 12) & 0x1FF;

    volatile uint64_t *pml4 =
        get_page_table(space->pml4_physical);

    if (pml4 == 0 ||
        !ensure_owned_page_table(&pml4[pml4_index], user)) {
        return 0;
    }

    uint64_t pdpt_physical =
        pml4[pml4_index] & PAGE_ADDRESS_MASK;

    volatile uint64_t *pdpt = get_page_table(pdpt_physical);

    if (pdpt == 0 ||
        !ensure_owned_page_table(&pdpt[pdpt_index], user)) {
        return 0;
    }

    uint64_t pd_physical =
        pdpt[pdpt_index] & PAGE_ADDRESS_MASK;

    volatile uint64_t *pd = get_page_table(pd_physical);

    if (pd == 0 ||
        !ensure_owned_page_table(&pd[pd_index], user)) {
        return 0;
    }

    uint64_t pt_physical =
        pd[pd_index] & PAGE_ADDRESS_MASK;

    if (!is_owned_page_table(pt_physical)) {
        return 0;
    }

    volatile uint64_t *pt = get_page_table(pt_physical);

    if (pt == 0 || (pt[pt_index] & VMM_PAGE_PRESENT)) {
        return 0;
    }

    pt[pt_index] =
        (physical_address & PAGE_ADDRESS_MASK) |
        VMM_PAGE_PRESENT |
        flags;

    if (vmm_get_current_pml4() == space->pml4_physical) {
        __asm__ volatile (
            "invlpg (%0)"
            :
            : "r"(virtual_address)
            : "memory"
        );
    }

    return 1;
}

static int table_is_empty(volatile uint64_t *table)
{
    if (table == 0) {
        return 1;
    }

    for (uint64_t i = 0; i < PAGE_ENTRIES; i++) {
        if (table[i] & VMM_PAGE_PRESENT) {
            return 0;
        }
    }

    return 1;
}

int vmm_address_space_unmap(
    struct vmm_address_space *space,
    uintptr_t virtual_address
)
{
    if (!vmm_initialized ||
        space == 0 ||
        space->pml4_physical == 0 ||
        (virtual_address & 0xFFFULL) != 0 ||
        (uint64_t)virtual_address >= VMM_USER_ADDRESS_LIMIT ||
        !is_owned_page_table(space->pml4_physical)) {
        return 0;
    }

    uint64_t pml4_index =
        ((uint64_t)virtual_address >> 39) & 0x1FF;

    uint64_t pdpt_index =
        ((uint64_t)virtual_address >> 30) & 0x1FF;

    uint64_t pd_index =
        ((uint64_t)virtual_address >> 21) & 0x1FF;

    uint64_t pt_index =
        ((uint64_t)virtual_address >> 12) & 0x1FF;

    volatile uint64_t *pml4 =
        get_page_table(space->pml4_physical);

    if (pml4 == 0 ||
        !(pml4[pml4_index] & VMM_PAGE_PRESENT)) {
        return 0;
    }

    uint64_t pdpt_physical =
        pml4[pml4_index] & PAGE_ADDRESS_MASK;

    if (!is_owned_page_table(pdpt_physical)) {
        return 0;
    }

    volatile uint64_t *pdpt = get_page_table(pdpt_physical);

    if (pdpt == 0 ||
        !(pdpt[pdpt_index] & VMM_PAGE_PRESENT) ||
        (pdpt[pdpt_index] & VMM_PAGE_HUGE)) {
        return 0;
    }

    uint64_t pd_physical =
        pdpt[pdpt_index] & PAGE_ADDRESS_MASK;

    if (!is_owned_page_table(pd_physical)) {
        return 0;
    }

    volatile uint64_t *pd = get_page_table(pd_physical);

    if (pd == 0 ||
        !(pd[pd_index] & VMM_PAGE_PRESENT) ||
        (pd[pd_index] & VMM_PAGE_HUGE)) {
        return 0;
    }

    uint64_t pt_physical =
        pd[pd_index] & PAGE_ADDRESS_MASK;

    if (!is_owned_page_table(pt_physical)) {
        return 0;
    }

    volatile uint64_t *pt = get_page_table(pt_physical);

    if (pt == 0 ||
        !(pt[pt_index] & VMM_PAGE_PRESENT)) {
        return 0;
    }

    /*
     * All page-table levels have been ownership-checked.
     * Clear the mapping, but leave the data page allocated.
     * Its owner is responsible for freeing it.
     */
    pt[pt_index] = 0;

    if (vmm_get_current_pml4() == space->pml4_physical) {
        __asm__ volatile (
            "invlpg (%0)"
            :
            : "r"(virtual_address)
            : "memory"
        );
    }

    /*
     * Reclaim empty page-table levels.
     */
    if (table_is_empty(pt)) {
        pd[pd_index] = 0;

        if (!pmm_free_page_owned(
                pt_physical,
                PMM_PAGE_OWNER_PAGE_TABLE)) {
            return 0;
        }

        if (table_is_empty(pd)) {
            pdpt[pdpt_index] = 0;

            if (!pmm_free_page_owned(
                    pd_physical,
                    PMM_PAGE_OWNER_PAGE_TABLE)) {
                return 0;
            }

            if (table_is_empty(pdpt)) {
                pml4[pml4_index] = 0;

                if (!pmm_free_page_owned(
                        pdpt_physical,
                        PMM_PAGE_OWNER_PAGE_TABLE)) {
                    return 0;
                }
            }
        }
    }

    return 1;
}

/*
 * Validate a page-table tree before switching to or destroying it.
 */
static int validate_page_table_tree(
    uint64_t physical,
    uint32_t level
)
{
    if (level == 0 || !is_owned_page_table(physical)) {
        return 0;
    }

    volatile uint64_t *table = get_page_table(physical);

    if (table == 0) {
        return 0;
    }

    for (uint64_t i = 0; i < PAGE_ENTRIES; i++) {
        uint64_t entry = table[i];

        if (!(entry & VMM_PAGE_PRESENT)) {
            continue;
        }

        /*
         * Bit 7 means a huge page at PDPT/PD levels.
         * At PT level, bit 7 is the PAT flag.
         */
        if (level > 1 && (entry & VMM_PAGE_HUGE)) {
            return 0;
        }

        if (level > 1) {
            uint64_t child = entry & PAGE_ADDRESS_MASK;

            if (!validate_page_table_tree(
                    child,
                    level - 1)) {
                return 0;
            }
        }
    }

    return 1;
}

/*
 * Free only page-table pages.
 * Leaf data pages are deliberately not freed here.
 */
static int free_page_table_tree(
    uint64_t physical,
    uint32_t level
)
{
    if (level == 0 || !is_owned_page_table(physical)) {
        return 0;
    }

    volatile uint64_t *table = get_page_table(physical);

    if (table == 0) {
        return 0;
    }

    for (uint64_t i = 0; i < PAGE_ENTRIES; i++) {
        uint64_t entry = table[i];

        if (!(entry & VMM_PAGE_PRESENT)) {
            continue;
        }

        if (level > 1) {
            uint64_t child = entry & PAGE_ADDRESS_MASK;

            if (!free_page_table_tree(child, level - 1)) {
                return 0;
            }
        }
    }

    return pmm_free_page_owned(
        physical,
        PMM_PAGE_OWNER_PAGE_TABLE
    );
}

int vmm_address_space_destroy(struct vmm_address_space *space)
{
    if (!vmm_initialized ||
        space == 0 ||
        space->pml4_physical == 0 ||
        !is_owned_page_table(space->pml4_physical)) {
        return 0;
    }

    /*
     * Never destroy the currently active address space.
     */
    if (vmm_get_current_pml4() == space->pml4_physical) {
        return 0;
    }

    volatile uint64_t *pml4 =
        get_page_table(space->pml4_physical);

    if (pml4 == 0) {
        return 0;
    }

    /*
     * Validate every private lower-half page-table tree
     * before freeing anything.
     */
    for (uint64_t i = 0; i < PML4_KERNEL_START; i++) {
        uint64_t entry = pml4[i];

        if (!(entry & VMM_PAGE_PRESENT)) {
            continue;
        }

        if (!validate_page_table_tree(
                entry & PAGE_ADDRESS_MASK,
                3)) {
            return 0;
        }
    }

    /*
     * Free the validated private lower-half trees.
     */
    for (uint64_t i = 0; i < PML4_KERNEL_START; i++) {
        uint64_t entry = pml4[i];

        if (!(entry & VMM_PAGE_PRESENT)) {
            continue;
        }

        if (!free_page_table_tree(
                entry & PAGE_ADDRESS_MASK,
                3)) {
            return 0;
        }

        pml4[i] = 0;
    }

    /*
     * Upper-half kernel entries are shared and are not freed.
     */
    uint64_t root = space->pml4_physical;

    if (!pmm_free_page_owned(
            root,
            PMM_PAGE_OWNER_PAGE_TABLE)) {
        return 0;
    }

    space->pml4_physical = 0;

    return 1;
}

int vmm_switch_address_space(
    const struct vmm_address_space *space
)
{
    if (!vmm_initialized ||
        space == 0 ||
        space->pml4_physical == 0 ||
        (space->pml4_physical & 0xFFFULL) != 0) {
        return 0;
    }

    /*
     * Never switch to an address space if the kernel's
     * shared mappings have become user-accessible.
     */
    if (!kernel_mappings_are_supervisor()) {
        return 0;
    }

    /*
     * Address-space roots must be allocated page-table pages.
     */
    if (!is_owned_page_table(space->pml4_physical)) {
        return 0;
    }

    /*
     * Validate the private lower-half page-table tree
     * before allowing CR3 to reference it.
     */
    volatile uint64_t *pml4 =
        get_page_table(space->pml4_physical);

    if (pml4 == 0) {
        return 0;
    }

    for (uint64_t i = 0; i < PML4_KERNEL_START; i++) {
        uint64_t entry = pml4[i];

        if (!(entry & VMM_PAGE_PRESENT)) {
            continue;
        }

        if (!validate_page_table_tree(
                entry & PAGE_ADDRESS_MASK,
                3)) {
            return 0;
        }
    }

    /*
     * Synchronize upper-half kernel mappings.
     * These entries point to shared kernel page tables.
     */
    volatile uint64_t *kernel_pml4 =
        get_page_table(kernel_pml4_physical);

    if (kernel_pml4 == 0) {
        return 0;
    }

    for (uint64_t i = PML4_KERNEL_START;
         i < PAGE_ENTRIES;
         i++) {

        pml4[i] = kernel_pml4[i];
    }

    /*
     * Load the new CR3.
     * Writing CR3 also flushes non-global TLB entries.
     */
    __asm__ volatile (
        "mov %0, %%cr3"
        :
        : "r"(space->pml4_physical)
        : "memory"
    );

    return 1;
}

int vmm_switch_to_kernel_address_space(void)
{
    if (!vmm_initialized ||
        kernel_pml4_physical == 0 ||
        !kernel_mappings_are_supervisor()) {
        return 0;
    }

    __asm__ volatile (
        "mov %0, %%cr3"
        :
        : "r"(kernel_pml4_physical)
        : "memory"
    );

    return 1;
}

int vmm_address_space_test(void)
{
    struct vmm_address_space test_space = {0};
    struct vmm_address_space fake_space = {0};
    struct vmm_mapping_info info;

    const uintptr_t test_virtual = 0x00400000;

    uint64_t test_physical = 0;
    uint64_t general_physical = 0;
    uint64_t kernel_physical = 0;

    uint64_t flags = VMM_MAP_USER | VMM_MAP_WRITABLE;

    int result = 0;
    int switched = 0;

    volatile uint64_t *test_memory =
        (volatile uint64_t *)test_virtual;

    const uint64_t test_pattern_1 =
        0xA05A1234DEADBEEFULL;

    const uint64_t test_pattern_2 =
        0x123456789ABCDEF0ULL;

    if (vmm_nx_supported()) {
        flags |= VMM_MAP_NX;
    }

    /*
     * 1. Verify all kernel mappings are supervisor-only.
     */
    if (!kernel_mappings_are_supervisor()) {
        return 14;
    }

    /* 2. Create address space. */
    if (!vmm_address_space_create(&test_space)) {
        return 1;
    }

    /*
     * 3. Allocate a GENERAL-owned page.
     * It must not be accepted as user memory.
     */
    general_physical = pmm_alloc_page_owned(
        PMM_PAGE_OWNER_GENERAL
    );

    if (general_physical == 0) {
        result = 15;
        goto cleanup;
    }

    fake_space.pml4_physical = general_physical;

    /*
     * A GENERAL-owned page must not be accepted as an
     * address-space root.
     */
    if (vmm_switch_address_space(&fake_space)) {
        result = 16;
        goto cleanup;
    }

    /*
     * A GENERAL-owned page must not be accepted as a
     * page-table root for mapping either.
     */
    if (vmm_address_space_map(
            &fake_space,
            test_virtual,
            general_physical,
            flags)) {
        result = 17;
        goto cleanup;
    }

    /*
     * A GENERAL-owned page must not be mapped as
     * user-accessible memory in a valid address space.
     */
    if (vmm_address_space_map(
            &test_space,
            test_virtual,
            general_physical,
            flags)) {
        result = 18;
        goto cleanup;
    }

    /*
     * 4. Allocate a KERNEL-owned page.
     * It must also be rejected as user memory.
     */
    kernel_physical = pmm_alloc_page_owned(
        PMM_PAGE_OWNER_KERNEL
    );

    if (kernel_physical == 0) {
        result = 19;
        goto cleanup;
    }

    if (vmm_address_space_map(
            &test_space,
            test_virtual,
            kernel_physical,
            flags)) {
        result = 20;
        goto cleanup;
    }

    /*
     * 5. Allocate a USER-owned physical page.
     */
    test_physical = pmm_alloc_page_owned(
        PMM_PAGE_OWNER_USER
    );

    if (test_physical == 0) {
        result = 2;
        goto cleanup;
    }

    if (!pmm_is_page_owned_by(
            test_physical,
            PMM_PAGE_OWNER_USER)) {
        result = 13;
        goto cleanup;
    }

    /* 6. Map the USER-owned page. */
    if (!vmm_address_space_map(
            &test_space,
            test_virtual,
            test_physical,
            flags)) {
        result = 3;
        goto cleanup;
    }

    /* 7. Read mapping. */
    if (!vmm_get_mapping_in(
            &test_space,
            test_virtual,
            &info)) {
        result = 4;
        goto cleanup;
    }

    /* 8. Verify mapping and permissions. */
    if (!info.mapped ||
        info.page_size != 4096 ||
        !info.user ||
        !info.writable ||
        info.physical_address != test_physical ||
        (vmm_nx_supported() && info.executable)) {
        result = 5;
        goto cleanup;
    }

    /* 9. Unmap test page. */
    if (!vmm_address_space_unmap(
            &test_space,
            test_virtual)) {
        result = 6;
        goto cleanup;
    }

    /* 10. Verify page is unmapped. */
    if (!vmm_get_mapping_in(
            &test_space,
            test_virtual,
            &info)) {
        result = 4;
        goto cleanup;
    }

    if (info.mapped) {
        result = 7;
        goto cleanup;
    }

    /* Map it again for the actual switching test. */
    if (!vmm_address_space_map(
            &test_space,
            test_virtual,
            test_physical,
            flags)) {
        result = 3;
        goto cleanup;
    }

    /* 11. Switch into the test address space. */
    if (!vmm_switch_address_space(&test_space)) {
        result = 10;
        goto cleanup;
    }

    switched = 1;

    /* 12. Test actual virtual memory access. */
    test_memory[0] = test_pattern_1;

    if (test_memory[0] != test_pattern_1) {
        result = 11;
        goto cleanup;
    }

    test_memory[0] = test_pattern_2;

    if (test_memory[0] != test_pattern_2) {
        result = 11;
        goto cleanup;
    }

    /* 13. Return to the kernel address space. */
    if (!vmm_switch_to_kernel_address_space()) {
        return 12;
    }

    switched = 0;

    if (vmm_get_current_pml4() != kernel_pml4_physical) {
        return 12;
    }

cleanup:

    /* Restore kernel address space if necessary. */
    if (switched) {
        if (!vmm_switch_to_kernel_address_space()) {
            return 12;
        }

        switched = 0;
    }

    /* 14. Destroy test address space. */
    if (test_space.pml4_physical != 0) {
        if (!vmm_address_space_destroy(&test_space)) {
            return 8;
        }
    }

    /* 15. Release the USER-owned physical page. */
    if (test_physical != 0) {
        if (!pmm_free_page_owned(
                test_physical,
                PMM_PAGE_OWNER_USER)) {
            return 9;
        }
    }

    /* 16. Release the GENERAL-owned test page. */
    if (general_physical != 0) {
        if (!pmm_free_page_owned(
                general_physical,
                PMM_PAGE_OWNER_GENERAL)) {
            return 21;
        }
    }

    /* 17. Release the KERNEL-owned test page. */
    if (kernel_physical != 0) {
        if (!pmm_free_page_owned(
                kernel_physical,
                PMM_PAGE_OWNER_KERNEL)) {
            return 22;
        }
    }

    return result;
}
