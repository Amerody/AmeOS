/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Amerody
 */

ENTRY(_start)

SECTIONS
{
    . = 0x80000; /* Kernel load address for RPi 4 (64-bit) */
    __kernel_start = .; /* First byte of the kernel image (page-aligned) */

    /* .text : { KEEP(*(.text.boot)) *(.text .text.*) } */

    .text : {
        KEEP(*(.text.boot))
        . = ALIGN(0x800);
        KEEP(*(.text.vectors))
        *(.text .text.*)
    }

    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data .data.*) }

    .bss (NOLOAD) : {
        . = ALIGN(16);
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(16);
        __bss_end = .;
    }
    
    . = ALIGN(16);
    . += 0x4000; /* 16KB Stack */
    __stack_top = .;

    /* One past the last byte the kernel owns (image, .bss and boot stack), rounded
       up to the 4 KiB page size so the physical allocator can exclude whole pages */
    . = ALIGN(0x1000);
    __kernel_end = .;
}