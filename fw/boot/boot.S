; fw/boot/boot.S -- a stand-in bootloader for the tests (not Optiboot), at
; the 256-word boot section (byte 0x7E00) that BOOTSZ = 11 gives. It does
; what matters to a board's start-up the way Optiboot does: it clears MCUSR;
; after a power-on or watchdog reset it turns the watchdog off and jumps to
; the sketch at 0 at once; after the reset button (EXTRF) it sends 'B' on
; the USART (1 Mbaud) and waits for a 64 ms watchdog reset, where Optiboot
; would be listening for an upload, and then the sketch starts.
#define MCUSR_IO 0x34
#define WDTCSR   0x60
#define UCSR0A   0xC0
#define UCSR0B   0xC1
#define UBRR0L   0xC4
#define UBRR0H   0xC5
#define UDR0     0xC6

    .section .text
    .global boot
boot:
    clr  r1
    in   r16, MCUSR_IO
    out  MCUSR_IO, r1          ; MCUSR = 0
    sbrs r16, 1                ; EXTRF: the reset button
    rjmp app
    ldi  r17, 1
    sts  UBRR0L, r17
    sts  UBRR0H, r1
    ldi  r17, 0x02             ; U2X0
    sts  UCSR0A, r17
    ldi  r17, 0x08             ; TXEN0
    sts  UCSR0B, r17
    ldi  r17, 'B'
    sts  UDR0, r17
    ldi  r17, 0x18             ; WDCE | WDE
    ldi  r18, 0x0A             ; WDE | WDP1: 64 ms, reset
    sts  WDTCSR, r17
    sts  WDTCSR, r18
1:  rjmp 1b
app:
    ldi  r17, 0x18
    sts  WDTCSR, r17
    sts  WDTCSR, r1            ; the watchdog off
    jmp  0
