#ifndef DOVE_MEMORY_H
#define DOVE_MEMORY_H

#include <stdbool.h>
#include <stdint.h>

#define PAGE_SIZE 4096ULL

bool memory_init(void);
uint64_t page_alloc(void);
bool page_free(uint64_t addr);
void *phys_ptr(uint64_t addr);

#define VM_WRITE 1u
#define VM_EXEC  2u

bool vm_init(void);

void *stack_alloc(void);
void stack_free(void *stack);

uint64_t vm_space_create(void);
void vm_space_destroy(uint64_t space);
void vm_space_switch(uint64_t space);
uint64_t vm_user_page(uint64_t space, uint64_t va, unsigned flags);
bool vm_user_read(uint64_t space, void *dst, uint64_t va, uint64_t size);

bool vm_user_writable(uint64_t space, uint64_t va, uint64_t size);
bool vm_user_write(uint64_t space, uint64_t va, const void *src, uint64_t size);

#endif
