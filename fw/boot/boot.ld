/* fw/boot/boot.ld -- the stand-in bootloader: its code in the 256-word boot
 * section and nothing else loaded (one program header of our own, without
 * FILEHDR or PHDRS, so the ELF headers aren't placed in flash). */
ENTRY(boot)
MEMORY {
    boot (rx) : ORIGIN = 0x7E00, LENGTH = 512
}
PHDRS {
    code PT_LOAD;
}
SECTIONS {
    .text : { *(.text) } > boot :code
}
