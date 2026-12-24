/* Direct boot at the beginning of internal flash. Reserve only the first
   512 KiB. CCM is intentionally outside the linker memory regions. */
ENTRY(Reset_Handler)
MEMORY
{
    FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 512K
    RAM (rwx)  : ORIGIN = 0x20000000, LENGTH = 124K
    MSP (rw)  : ORIGIN = 0x2001F000, LENGTH = 4K
}
_estack = ORIGIN(MSP) + LENGTH(MSP);

SECTIONS
{
    .isr_vector : { KEEP(*(.isr_vector)) } > FLASH
    .text : {
        *(.text .text.* .rodata .rodata.*)
        KEEP(*(.init)) KEEP(*(.fini))
        . = ALIGN(4);
    } > FLASH
    .ARM.extab : { *(.ARM.extab*) } > FLASH
    .ARM.exidx : {
        __exidx_start = .;
        *(.ARM.exidx*)
        __exidx_end = .;
    } > FLASH
    .preinit_array : {
        __preinit_array_start = .;
        KEEP(*(.preinit_array*))
        __preinit_array_end = .;
    } > FLASH
    .init_array : {
        __init_array_start = .;
        KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array))
        __init_array_end = .;
    } > FLASH
    .fini_array : {
        __fini_array_start = .;
        KEEP(*(SORT(.fini_array.*))) KEEP(*(.fini_array))
        __fini_array_end = .;
    } > FLASH
    .data : {
        . = ALIGN(4);
        _sdata = .;
        *(.data .data.*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT> FLASH
    _sidata = LOADADDR(.data);
    .bss (NOLOAD) : {
        . = ALIGN(8);
        _sbss = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(8);
        _ebss = .;
    } > RAM
    _end = .;
    end = .;
    .msp (NOLOAD) : { . += LENGTH(MSP); } > MSP
}
