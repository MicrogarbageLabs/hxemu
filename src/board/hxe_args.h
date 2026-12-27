/* hxe_args.h -- the command-line options every hxemu program shares for
 * describing a board (hxemu-run, the hxemu window): --board, --stimulus, the
 * chip's settings and the quick parts (--bme280, --buzzer...). They become
 * INI sections added after the board file, so the command line wins over the
 * file and one builder (hxe_board) does both. */
#ifndef HXE_ARGS_H
#define HXE_ARGS_H

#include "hxe_board.h"

typedef struct hxe_args {
    const char *board, *stimulus;
    char        ini[16384];       /* the options' own sections */
    size_t      n;
    int         nanalog;
    const char *buzzer, *wav;
    const char *dir;              /* relative paths on the command line are against this (NULL: the working directory) */
    char        err[256];
} hxe_args;

/* the options, for a usage message */
#define HXE_ARGS_USAGE \
    "  --board FILE      the board file\n" \
    "  --stimulus FILE   timed events: button presses, voltages, serial input\n" \
    "  --fqbn FQBN       an Arduino board (arduino:avr:uno), from its installed core\n" \
    "  --arduino DIR     where that core is (else ~/.arduino15 and the usual places)\n" \
    "  --mcu NAME        the chip (atmega328p)\n" \
    "  --clock HZ        its clock (16MHz)\n" \
    "  --trace PIN       print each change on PIN; repeatable\n" \
    "  --analog CH=V     a voltage on an ADC input (A0=2.5); repeatable\n" \
    "  --avcc V, --aref V  the ADC's references\n" \
    "  --bme280 T,P,H    a BME280 at 0x76 on the TWI bus: C, Pa, %RH\n" \
    "  --buzzer PIN      a buzzer on PIN; --wav FILE records it\n" \
    "  --eeprom FILE     the EEPROM's contents, kept between runs\n" \
    "  FIRMWARE          .hex or .elf (or the board's firmware key)\n"

void hxe_args_init(hxe_args *a);
/* argv[*i] (and its value, which moves *i): 1 taken, 0 not one of these, -1 bad (a->err says why) */
int  hxe_args_take(hxe_args *a, int argc, char **argv, int *i);
/* the board from the options: built, with its stimulus; NULL with err */
hxe_board *hxe_args_board(hxe_args *a, char *err, size_t errlen);

#endif
