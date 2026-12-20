/* ps4os linker script: kernel is loaded at physical 1 MiB by Multiboot (QEMU -kernel) */
ENTRY(_start32)

SECTIONS
{
    . = 0x100000;
    _kernel_start = .;

    .boot : {
        *(.boot)
    }

    .text : ALIGN(16) {
        *(.text .text.*)
    }

    .rodata : ALIGN(16) {
        *(.rodata .rodata.*)
    }

    .data : ALIGN(8) {
        *(.data .data.*)
        *(.data.rel.ro .data.rel.ro.*)
        *(.got .got.*)
    }

    /* End of the bytes that are loaded from the file by the bootloader. */
    _load_end = .;

    .bss : ALIGN(4096) {
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(16);
        _stack_bottom = .;
        . += 0x10000;
        _stack_top = .;
    }

    . = ALIGN(4096);
    _bss_end = .;

    /DISCARD/ : {
        *(.comment)
        *(.eh_frame .eh_frame_hdr)
        *(.note .note.*)
        *(.gcc_except_table*)
    }
}
