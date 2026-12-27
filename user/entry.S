.section .text.entry
.global _start
.type _start, @function
_start:
    call user_main
    ud2
.size _start, . - _start

.section .note.GNU-stack,"",@progbits
