#include "memory.h"
#include "cpu.h"
#include "screen.h"
#include <stddef.h>

struct memmap_entry {
    uint64_t base;
    uint64_t length;
    uint64_t type;
};

struct memmap_response {
    uint64_t revision;
    uint64_t count;
    struct memmap_entry **entries;
};

struct hhdm_response {
    uint64_t revision;
    uint64_t offset;
};

__attribute__((used, section(".limine_requests")))
static volatile struct {
    uint64_t id[4];
    uint64_t revision;
    struct memmap_response *response;
} memmap = {
    .id = { 0xc7b1dd30df4c8b88, 0x0a82e883a194f07b,
            0x67cf3d9d378a806f, 0xe304acdfc50c3c62 }
};

__attribute__((used, section(".limine_requests")))
static volatile struct {
    uint64_t id[4];
    uint64_t revision;
    struct hhdm_response *response;
} hhdm = {
    .id = { 0xc7b1dd30df4c8b88, 0x0a82e883a194f07b,
            0x48dcf1cb8ad2b852, 0x63984e959a98244b }
};

struct region {
    struct region *next;
    uint64_t base;
    uint64_t count;
    uint64_t hint;
    uint8_t bitmap[];
};

static struct region *regions;
static uint64_t direct_offset;
static uint64_t free_count;

void *phys_ptr(uint64_t addr)
{
    return (void *)(uintptr_t)(direct_offset + addr);
}

bool memory_init(void)
{
    struct memmap_response *map = memmap.response;
    struct hhdm_response *direct = hhdm.response;

    if (!map || !direct)
        return false;
    direct_offset = direct->offset;

    for (uint64_t i = 0; i < map->count; i++) {
        struct memmap_entry *entry = map->entries[i];
        uint64_t base = entry->base;
        uint64_t count = entry->length / PAGE_SIZE;

        if (entry->type != 0 || !count)
            continue;
        if (!base) {
            base += PAGE_SIZE;
            count--;
        }

        uint64_t bytes = sizeof(struct region) + (count + 7) / 8;
        uint64_t reserved = (bytes + PAGE_SIZE - 1) / PAGE_SIZE;
        if (count <= reserved)
            continue;

        struct region *r = phys_ptr(base);
        r->next = regions;
        r->base = base + reserved * PAGE_SIZE;
        r->count = count - reserved;
        r->hint = 0;
        for (uint64_t j = 0; j < (r->count + 7) / 8; j++)
            r->bitmap[j] = 0;
        regions = r;
        free_count += r->count;
    }
    return free_count != 0;
}

uint64_t page_alloc(void)
{
    uint64_t flags = irq_save();
    for (struct region *r = regions; r; r = r->next) {
        for (uint64_t i = r->hint; i < r->count; i++) {
            uint8_t mask = 1u << (i % 8);
            if (r->bitmap[i / 8] & mask)
                continue;
            r->bitmap[i / 8] |= mask;
            r->hint = i + 1;
            free_count--;
            uint64_t addr = r->base + i * PAGE_SIZE;
            irq_restore(flags);
            return addr;
        }
    }
    irq_restore(flags);
    return 0;
}

bool page_free(uint64_t addr)
{
    if (addr % PAGE_SIZE)
        return false;
    uint64_t flags = irq_save();
    for (struct region *r = regions; r; r = r->next) {
        if (addr < r->base || (addr - r->base) / PAGE_SIZE >= r->count)
            continue;
        uint64_t i = (addr - r->base) / PAGE_SIZE;
        uint8_t mask = 1u << (i % 8);
        if (!(r->bitmap[i / 8] & mask))
            break;
        r->bitmap[i / 8] &= (uint8_t)~mask;
        if (i < r->hint)
            r->hint = i;
        free_count++;
        irq_restore(flags);
        return true;
    }
    irq_restore(flags);
    return false;
}

#define PTE_PRESENT  (1ULL << 0)
#define PTE_WRITE    (1ULL << 1)
#define PTE_USER     (1ULL << 2)
#define PTE_LARGE    (1ULL << 7)
#define PTE_NX       (1ULL << 63)
#define PTE_ADDR     0x000ffffffffff000ULL
#define LARGE_SIZE   (512 * PAGE_SIZE)
#define LOWER_LIMIT  (1ULL << 47)
#define PTE_COMBINE  ((1ULL << 7) | (1ULL << 3))
#define STACK_AREA       0xffffff0000000000ULL
#define STACK_PHYS_LIMIT (1ULL << 38)

struct executable_response {
    uint64_t revision;
    uint64_t physical_base;
    uint64_t virtual_base;
};

__attribute__((used, section(".limine_requests")))
static volatile struct {
    uint64_t id[4];
    uint64_t revision;
    struct executable_response *response;
} executable = {
    .id = { 0xc7b1dd30df4c8b88, 0x0a82e883a194f07b,
            0x71ba76863cc55f63, 0xb2644a48c516a487 }
};

extern char requests_begin[], requests_end_addr[];
extern char text_begin[], text_end[], rodata_begin[], rodata_end[];
extern char data_begin[], data_end[];

static uint64_t root;

static uint64_t table_alloc(void)
{
    uint64_t addr = page_alloc();
    if (addr) {
        uint64_t *table = phys_ptr(addr);
        for (unsigned i = 0; i < 512; i++)
            table[i] = 0;
    }
    return addr;
}

static bool map_entry(uint64_t table, unsigned level, unsigned leaf,
                      uint64_t va, uint64_t pa, uint64_t flags)
{
    uint64_t *entries = phys_ptr(table);
    uint64_t *entry = &entries[(va >> (12 + 9 * level)) & 511];

    if (level == leaf) {
        if (*entry & PTE_PRESENT)
            return false;
        *entry = pa | flags | PTE_PRESENT;
        return true;
    }
    if (*entry & PTE_LARGE)
        return false;
    bool created = !(*entry & PTE_PRESENT);
    if (created) {
        uint64_t addr = table_alloc();
        if (!addr)
            return false;
        *entry = addr | PTE_PRESENT | PTE_WRITE | (flags & PTE_USER);
    }
    if (map_entry(*entry & PTE_ADDR, level - 1, leaf, va, pa, flags))
        return true;
    if (created) {
        uint64_t addr = *entry & PTE_ADDR;
        *entry = 0;
        page_free(addr);
    }
    return false;
}

static bool map_range(uint64_t va, uint64_t pa, uint64_t size,
                      uint64_t flags, bool large)
{
    while (size) {
        bool huge = large && size >= LARGE_SIZE &&
                    !((va | pa) & (LARGE_SIZE - 1));
        uint64_t step = huge ? LARGE_SIZE : PAGE_SIZE;
        if (!map_entry(root, 3, huge ? 1 : 0, va, pa,
                       flags | (huge ? PTE_LARGE : 0)))
            return false;
        va += step;
        pa += step;
        size -= step;
    }
    return true;
}

static bool map_kernel(char *begin, char *end, uint64_t flags)
{
    struct executable_response *image = executable.response;
    uint64_t va = (uintptr_t)begin;
    uint64_t pa = image->physical_base + (va - image->virtual_base);
    return map_range(va, pa, (uintptr_t)end - va, flags, false);
}

static bool enable_protection(void)
{
    uint32_t a, b, c, d;
    uint64_t cr4, cr0;

    __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                      : "a"(0x80000000), "c"(0));
    if (a < 0x80000001)
        return false;
    __asm__ volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                      : "a"(0x80000001), "c"(0));
    if (!(d & (1u << 20)))
        return false;
    __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
    if (cr4 & (1ULL << 12))
        return false;
    cr4 &= ~((1ULL << 7) | (1ULL << 16));
    __asm__ volatile ("mov %0, %%cr4" : : "r"(cr4) : "memory");
    __asm__ volatile ("rdmsr" : "=a"(a), "=d"(d) : "c"(0xc0000080));
    a = (a | (1u << 11)) & ~1u;
    __asm__ volatile ("wrmsr" : : "a"(a), "d"(d), "c"(0xc0000080) : "memory");
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= (1ULL << 16) | (1ULL << 3);
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0) : "memory");
    return true;
}

bool vm_init(void)
{
    if (!executable.response || !enable_protection())
        return false;
    root = table_alloc();
    if (!root)
        return false;

    struct memmap_response *map = memmap.response;
    for (uint64_t i = 0; i < map->count; i++) {
        struct memmap_entry *entry = map->entries[i];
        if (entry->type != 0)
            continue;
        if (!map_range(direct_offset + entry->base, entry->base,
                       entry->length, PTE_WRITE | PTE_NX, true))
            return false;
    }
    if (!map_kernel(requests_begin, requests_end_addr, PTE_NX) ||
        !map_kernel(text_begin, text_end, 0) ||
        !map_kernel(rodata_begin, rodata_end, PTE_NX) ||
        !map_kernel(data_begin, data_end, PTE_WRITE | PTE_NX))
        return false;

    uint64_t screen, size = screen_buffer(&screen);
    if (size) {
        uint64_t offset = screen % PAGE_SIZE;
        size = (offset + size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
        screen -= offset;
        if (!map_range(screen, screen - direct_offset, size,
                       PTE_WRITE | PTE_NX | PTE_COMBINE, false))
            return false;
    }
    uint64_t stacks = table_alloc();
    if (!stacks)
        return false;
    uint64_t *entries = phys_ptr(root);
    entries[(STACK_AREA >> 39) & 511] = stacks | PTE_PRESENT | PTE_WRITE;

    __asm__ volatile ("mov %0, %%cr3" : : "r"(root) : "memory");
    return true;
}

static bool dynamic_address(uint64_t va)
{
    return va >= PAGE_SIZE && va < LOWER_LIMIT && !(va % PAGE_SIZE);
}

void *stack_alloc(void)
{
    uint64_t pa = page_alloc();
    if (!pa)
        return NULL;
    uint64_t va = STACK_AREA + 2 * pa + PAGE_SIZE;
    uint64_t flags = irq_save();
    bool mapped = pa < STACK_PHYS_LIMIT && map_entry(root, 3, 0, va, pa, PTE_WRITE | PTE_NX);
    irq_restore(flags);
    if (mapped)
        return (void *)va;
    page_free(pa);
    return NULL;
}

void stack_free(void *stack)
{
    uint64_t va = (uintptr_t)stack;
    uint64_t table = root, *entry = NULL;
    uint64_t flags = irq_save();
    for (int level = 3; level >= 0; level--) {
        entry = (uint64_t *)phys_ptr(table) + ((va >> (12 + 9 * level)) & 511);
        table = *entry & PTE_ADDR;
    }
    *entry = 0;
    __asm__ volatile ("invlpg (%0)" : : "r"(va) : "memory");
    irq_restore(flags);
    page_free(table);
}

uint64_t vm_space_create(void)
{
    uint64_t space = table_alloc();
    if (space) {
        uint64_t *dst = phys_ptr(space);
        uint64_t *src = phys_ptr(root);
        for (unsigned i = 256; i < 512; i++)
            dst[i] = src[i];
    }
    return space;
}

static void space_free(uint64_t table, unsigned level, unsigned count)
{
    uint64_t *entries = phys_ptr(table);
    for (unsigned i = 0; i < count; i++) {
        if (!(entries[i] & PTE_PRESENT))
            continue;
        uint64_t pa = entries[i] & PTE_ADDR;
        if (level)
            space_free(pa, level - 1, 512);
        else
            page_free(pa);
    }
    page_free(table);
}

void vm_space_destroy(uint64_t space)
{
    if (space)
        space_free(space, 3, 256);
}

void vm_space_switch(uint64_t space)
{
    uint64_t next = space ? space : root;
    uint64_t active;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(active));
    if (active != next)
        __asm__ volatile ("mov %0, %%cr3" : : "r"(next) : "memory");
}

uint64_t vm_user_page(uint64_t space, uint64_t va, unsigned flags)
{
    if (!space || !dynamic_address(va) || (flags & ~(VM_WRITE | VM_EXEC)))
        return 0;
    uint64_t pa = table_alloc();
    if (!pa)
        return 0;
    uint64_t bits = PTE_USER | ((flags & VM_WRITE) ? PTE_WRITE : 0);
    if (!(flags & VM_EXEC))
        bits |= PTE_NX;
    if (!map_entry(space, 3, 0, va, pa, bits)) {
        page_free(pa);
        return 0;
    }
    return pa;
}

static uint64_t user_phys(uint64_t space, uint64_t va, bool write)
{
    for (int level = 3; level >= 0; level--) {
        uint64_t *entries = phys_ptr(space);
        uint64_t entry = entries[(va >> (12 + 9 * level)) & 511];
        if ((entry & (PTE_PRESENT | PTE_USER)) != (PTE_PRESENT | PTE_USER) ||
            (entry & PTE_LARGE) || (write && !(entry & PTE_WRITE)))
            return 0;
        space = entry & PTE_ADDR;
    }
    return space + va % PAGE_SIZE;
}

bool vm_user_read(uint64_t space, void *dst, uint64_t va, uint64_t size)
{
    if (!space || va >= LOWER_LIMIT || size > LOWER_LIMIT - va)
        return false;
    uint8_t *out = dst;
    while (size) {
        uint64_t pa = user_phys(space, va, false);
        if (!pa)
            return false;
        uint64_t n = PAGE_SIZE - va % PAGE_SIZE;
        if (n > size)
            n = size;
        const uint8_t *src = phys_ptr(pa);
        for (uint64_t i = 0; i < n; i++)
            *out++ = src[i];
        va += n;
        size -= n;
    }
    return true;
}

bool vm_user_writable(uint64_t space, uint64_t va, uint64_t size)
{
    if (!space || va >= LOWER_LIMIT || size > LOWER_LIMIT - va)
        return false;
    while (size) {
        if (!user_phys(space, va, true))
            return false;
        uint64_t n = PAGE_SIZE - va % PAGE_SIZE;
        if (n > size)
            n = size;
        va += n;
        size -= n;
    }
    return true;
}

bool vm_user_write(uint64_t space, uint64_t va, const void *src, uint64_t size)
{
    if (!vm_user_writable(space, va, size))
        return false;
    const uint8_t *in = src;
    while (size) {
        uint64_t pa = user_phys(space, va, true);
        uint64_t n = PAGE_SIZE - va % PAGE_SIZE;
        if (n > size)
            n = size;
        uint8_t *dst = phys_ptr(pa);
        for (uint64_t i = 0; i < n; i++)
            dst[i] = *in++;
        va += n;
        size -= n;
    }
    return true;
}
