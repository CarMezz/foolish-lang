/* Foolish OS Hello — ELF64 linker script for x86_64 bare-metal kernel */

ENTRY(kernel_main)
OUTPUT_FORMAT(elf64-x86-64)

SECTIONS
{
    . = 0x00100000; /* Load kernel at 1 MiB */

    .text ALIGN(4096) : {
        KEEP(*(.text.boot))
        *(.text .text.*)
    }

    .rodata ALIGN(4096) : {
        *(.rodata .rodata.*)
    }

    .data ALIGN(4096) : {
        *(.data .data.*)
    }

    .bss ALIGN(4096) : {
        __bss_start = .;
        *(COMMON)
        *(.bss .bss.*)
        __bss_end = .;
    }

    /DISCARD/ : {
        *(.eh_frame .eh_frame.*)
        *(.comment)
        *(.note .note.*)
    }
}
