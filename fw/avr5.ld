/* fw/avr5.ld -- the test firmware's layout on the ATmega328P: code and the
 * initial values of .data in flash; .data and .bss in SRAM, which the linker
 * sees at 0x800100 (AVR's data space is told apart from flash by that offset). */
MEMORY {
    text (rx)  : ORIGIN = 0x000000, LENGTH = 32K
    data (rw)  : ORIGIN = 0x800100, LENGTH = 2K
}

SECTIONS {
    .text : {
        KEEP(*(.vectors))
        KEEP(*(.init))
        *(.text .text.*)
        *(.progmem .progmem.*)
        . = ALIGN(2);
    } > text

    .data : {
        __data_start = .;
        *(.data .data.*)
        *(.rodata .rodata.*)
        . = ALIGN(2);
        __data_end = .;
    } > data AT > text
    __data_load_start = LOADADDR(.data);

    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __bss_end = .;
    } > data
}
