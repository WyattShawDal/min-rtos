/*
 * zynq7000.ld - Bare-metal linker script for Zynq-7000 PS (Cortex-A9)
 *
 * Places the image at 0x00100000 (standard Zynq-7000 DDR base after FSBL /
 * ps7_init.tcl, and directly loadable via qemu-system-arm -M xilinx-zynq-a9).
 * arch_a9.S programs VBAR = _vectors at startup so exception vectors work
 * at any 32-byte aligned base address.
 */

ENTRY(_start)

MEMORY
{
    DDR (rwx) : ORIGIN = 0x00100000, LENGTH = 511M
}

SECTIONS
{
    .vectors : ALIGN(32)
    {
        KEEP(*(.vectors))
    } > DDR

    .text : ALIGN(4)
    {
        *(.text .text.*)
    } > DDR

    .rodata : ALIGN(4)
    {
        *(.rodata .rodata.*)
    } > DDR

    .data : ALIGN(4)
    {
        __data_start = .;
        *(.data .data.*)
        __data_end = .;
    } > DDR

    .bss (NOLOAD) : ALIGN(8)
    {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(8);
        __bss_end = .;
    } > DDR

    /DISCARD/ :
    {
        *(.ARM.exidx*)
        *(.ARM.extab*)
        *(.comment)
        *(.note*)
    }
}
