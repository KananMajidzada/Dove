OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)

PHDRS {
    header PT_LOAD FLAGS(4);
    text PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS {
    . = 0x3ffff8;
    .header : { QUAD(SIZEOF(.bss)) } :header
    . = 0x400000;
    .text : { KEEP(*(.text.entry)) *(.text .text.*) } :text
    .rodata : { *(.rodata .rodata.*) } :text
    . = ALIGN(0x1000);
    .data : { *(.data .data.*) } :data
    .bss (NOLOAD) : { *(.bss .bss.*) *(COMMON) } :data
    ASSERT(SIZEOF(.data) == 0, "Initialized writable data is unsupported")
    /DISCARD/ : { *(.eh_frame*) *(.note*) *(.comment) }
}
