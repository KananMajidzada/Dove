.section .rodata
.align 8
.global object_image_start, object_image_end
object_image_start:
    .incbin "build/object.bin"
object_image_end:

.align 8
.global dsh_image_start, dsh_image_end
dsh_image_start:
    .incbin "build/dsh.bin"
dsh_image_end:

.section .note.GNU-stack,"",@progbits
