; fw/crt0.S -- the test firmware's start-up for the ATmega328P (no avr-libc):
; the vector table, SP at RAMEND, .data copied from flash, .bss cleared, main.
; When main returns, BREAK: hxemu stops there, so a test knows the firmware
; finished. An interrupt with no handler restarts the program, as avr-libc's
; default does.

    .section .vectors,"ax",@progbits
    .global __vectors
__vectors:
    jmp __init
    .irp n,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25
    jmp __vector_\n
    .weak __vector_\n
    .set __vector_\n, __bad_interrupt
    .endr

    .section .init,"ax",@progbits
    .global __init
__init:
    clr r1
    out 0x3f, r1                ; SREG
    ldi r28, 0xff
    ldi r29, 0x08
    out 0x3e, r29               ; SPH:SPL = RAMEND (0x08FF)
    out 0x3d, r28

    ldi r26, lo8(__data_start)  ; copy .data from its load address in flash
    ldi r27, hi8(__data_start)
    ldi r30, lo8(__data_load_start)
    ldi r31, hi8(__data_load_start)
    ldi r17, hi8(__data_end)
    rjmp 2f
1:  lpm r0, Z+
    st X+, r0
2:  cpi r26, lo8(__data_end)
    cpc r27, r17
    brne 1b

    ldi r26, lo8(__bss_start)   ; clear .bss
    ldi r27, hi8(__bss_start)
    ldi r18, hi8(__bss_end)
    rjmp 4f
3:  st X+, r1
4:  cpi r26, lo8(__bss_end)
    cpc r27, r18
    brne 3b

    call main
    cli
    break
5:  rjmp 5b

    .global __bad_interrupt
__bad_interrupt:
    jmp __vectors
