.section .text
.global _start
.type _start, @function
_start:
    cli
    cld
    leaq boot_stack_top(%rip), %rsp
    call kmain
1:
    hlt
    jmp 1b
.size _start, . - _start

.section .bss
.align 16
boot_stack:
    .skip 16384
boot_stack_top:

.section .note.GNU-stack,"",@progbits
