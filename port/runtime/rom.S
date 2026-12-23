    .section .rodata
    .global tw_rom
    .balign 16
tw_rom:
    .incbin "rom.bin"
    .balign 16
#ifdef __ELF__
    .section .note.GNU-stack,"",%progbits
#endif
