.section .text
.global gdt_load
.type gdt_load, @function
gdt_load:
    lgdt (%rdi)
    pushq $8
    leaq 1f(%rip), %rax
    pushq %rax
    lretq
1:
    movw $16, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    xorw %ax, %ax
    movw %ax, %fs
    movw %ax, %gs
    movw $24, %ax
    ltr %ax
    ret
.size gdt_load, . - gdt_load

.macro exception n
.type exception_\n, @function
exception_\n:
    .if (\n != 8) && (\n != 10) && (\n != 11) && (\n != 12) && (\n != 13) && (\n != 14) && (\n != 17) && (\n != 21) && (\n != 29) && (\n != 30)
    pushq $0
    .endif
    pushq $\n
    jmp exception_common
.size exception_\n, . - exception_\n
.endm

.irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    exception \n
.endr

.type exception_common, @function
exception_common:
    cld
    movq %rsp, %rdi
    andq $-16, %rsp
    call exception_handler
    ud2
.size exception_common, . - exception_common

.macro irq n
.type irq_\n, @function
irq_\n:
    pushq $\n
    jmp irq_common
.size irq_\n, . - irq_\n
.endm

.irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17
    irq \n
.endr

.type irq_common, @function
irq_common:
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rbp
    pushq %rsi
    pushq %rdi
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    cld
    movq %rsp, %rdi
    andq $-16, %rsp
    call interrupt_handler
    movq %rax, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rdi
    popq %rsi
    popq %rbp
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
    addq $8, %rsp
    iretq
.size irq_common, . - irq_common

.section .rodata
.align 8
.global exception_stubs
.type exception_stubs, @object
exception_stubs:
.irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    .quad exception_\n
.endr
.size exception_stubs, . - exception_stubs

.align 8
.global irq_stubs
.type irq_stubs, @object
irq_stubs:
.irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17
    .quad irq_\n
.endr
.size irq_stubs, . - irq_stubs

.section .note.GNU-stack,"",@progbits
