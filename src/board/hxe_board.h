/* hxe_board.h -- a board: a chip, its firmware, and the parts wired to it,
 * built from a board file (docs/design.md, Machine description) and driven
 * over time by a stimulus file.
 *
 * A board file is INI, the way MicrogarbageOS's vm.cfg is:
 *
 *   [board]
 *   stimulus = demo.stim              ; optional; paths are relative to this file
 *   time     = 2s                     ; optional: stop after this much simulated time
 *
 *   [chip.u1]
 *   fqbn     = arduino:avr:nano       ; an Arduino board: chip, clock, fuses, bootloader and
 *                                     ; pin names straight from its installed core (optional)
 *   arduino  = ~/.arduino15           ; where that core is, if not in the usual places
 *   bootloader = yes                  ; with fqbn: its bootloader beside the sketch (default yes)
 *   type     = atmega328p             ; without fqbn (or to check it)
 *   clock    = 16MHz
 *   firmware = sketch.hex             ; .hex or .elf
 *   eeprom   = eeprom.bin             ; optional: kept between runs
 *   avcc     = 5.0                    ; optional; aref too
 *
 *   [device.temp]                     ; a BME280 on the TWI bus (or bus = u1.spi, cs = u1.PB2)
 *   type = bme280
 *   bus  = u1.twi
 *   addr = 0x76
 *   temperature = 21.5                ; C; pressure in Pa, humidity in %RH
 *
 * and the other types, their keys shown on one line here (one a line in the file):
 *
 *   led:     pin = u1.PB5, active = high (or low), trace = yes (print its changes)
 *   button:  pin = u1.PD2, to = gnd (or vcc), bounce = 1ms
 *   buzzer:  pin = u1.PB1, wav = out.wav
 *   analog:  pin = u1.A0, volts = 2.5
 *   pullup:  pin = u1.PC4  (a resistor to the supply; pulldown, to ground)
 *   probe:   pin = u1.PB5  (prints every change)
 *
 * Pins are named as the chip names them (PB5) or as Arduino does (D13, A0,
 * LED_BUILTIN, SDA): with fqbn, as that board's variant (pins_arduino.h)
 * names them; without, as the Uno does. The chip's name may go in front. Keys nobody reads are reported,
 * so a typo doesn't pass silently.
 *
 * A stimulus file is a list of timed events, one a line, in any order:
 *
 *   10ms    btn.press
 *   +50ms   btn.release                ; + is after the line before
 *   1s      temp.temperature = ramp(30, 5s)
 *   1s      pot.volts = sine(2.5, 1.0, 50Hz)
 *   2s      u1.PD3 = 0                 ; drive a pin: 0, 1, z (let go)
 *   2.5s    u1.uart0 = "hello\n"       ; type into USART0
 *   3s      u1.reset                   ; the reset button
 *   4s      stop                       ; end the run
 */
#ifndef HXE_BOARD_H
#define HXE_BOARD_H

#include "board/hxe_arduino.h"
#include "board/hxe_ini.h"
#include "core/hxe_param.h"
#include "dev/hxe_bme280.h"
#include "dev/hxe_button.h"
#include "dev/hxe_buzzer.h"
#include "dev/hxe_led.h"
#include "dev/hxe_term.h"
#include "dev/hxe_wav.h"
#include "mcu/hxe_m328p.h"

typedef enum { HXE_DEV_BME280, HXE_DEV_LED, HXE_DEV_BUTTON, HXE_DEV_BUZZER, HXE_DEV_ANALOG,
               HXE_DEV_PULLUP, HXE_DEV_PULLDOWN, HXE_DEV_PROBE } hxe_dev_type;

typedef struct hxe_board hxe_board;

typedef struct hxe_board_dev {
    char         name[32];
    hxe_dev_type type;
    hxe_board   *board;
    hxe_net     *net;            /* the pin it's on, if one */
    hxe_net_drv  drv;            /* pullup, pulldown */
    hxe_net_listener lis;        /* probe */
    bool         trace;
    int          channel;        /* analog: the ADC channel */
    hxe_param    p[3];           /* bme280: temperature, pressure, humidity; analog: volts */
    hxe_bme280   bme;
    hxe_led      led;
    hxe_button   btn;
    hxe_buzzer   bz;
    hxe_wav      wav;
    char        *wav_path;
} hxe_board_dev;

typedef enum { HXE_STIM_SET, HXE_STIM_PRESS, HXE_STIM_RELEASE, HXE_STIM_PIN, HXE_STIM_UART,
               HXE_STIM_RESET, HXE_STIM_STOP } hxe_stim_kind;

typedef struct hxe_stim {
    hxe_time       t;
    hxe_stim_kind  kind;
    hxe_board_dev *dev;
    int            prop;         /* SET: which of dev->p */
    hxe_param      value;        /* SET: t0, t1 relative to the event (filled in when it fires) */
    hxe_time       ramp;         /* SET with a ramp: its length */
    hxe_drive      drive;        /* PIN */
    hxe_net       *net;
    char          *text;         /* UART */
    size_t         len;
    int            line;         /* in its file, for messages */
    int            seq;          /* the order it was added: ties at one time go in this order */
} hxe_stim;

struct hxe_board {
    hxe_ini        ini;
    hxe_sched      sched;
    hxe_m328p     *chip;
    char           chip_name[32];
    hxe_arduino   *ard;          /* the Arduino board definition (fqbn), or NULL */
    bool           bootloader;   /* its bootloader was loaded */
    hxe_runner     runner;
    hxe_term       console;      /* on USART0: set console.out to see its output */
    hxe_board_dev **devs;
    int            ndevs;
    char          *eeprom_path;
    hxe_time       limit;        /* [board] time; HXE_NEVER if none */
    hxe_stim      *stim;
    int            nstim, next_stim;
    hxe_event      stim_ev;
    struct { hxe_net *net; hxe_net_drv drv; } pins[32];   /* pins the stimulus drives */
    int            npins;
    bool           stopped;      /* a stimulus stop */
    void         (*print)(void *ctx, const char *line);   /* LED and probe traces */
    void          *print_ctx;
};

/* start a board: add text (a board file, or the command line's sections) with
 * hxe_board_add, as many times as wanted; later keys win. Then build it. */
hxe_board *hxe_board_new(void);
int  hxe_board_add(hxe_board *b, const char *text, const char *file, const char *dir, char *err, size_t errlen);
int  hxe_board_add_file(hxe_board *b, const char *path, char *err, size_t errlen);
/* creates the chip and devices, loads the firmware and the [board] stimulus */
int  hxe_board_build(hxe_board *b, char *err, size_t errlen);
/* more stimulus, after build (a file's text; name for messages) */
int  hxe_board_stimulus(hxe_board *b, const char *text, const char *name, char *err, size_t errlen);
int  hxe_board_stimulus_file(hxe_board *b, const char *path, char *err, size_t errlen);
hxe_board_dev *hxe_board_dev_get(hxe_board *b, const char *name);
hxe_net *hxe_board_pin(hxe_board *b, const char *name);
/* the Arduino name for a chip pin ("PB5" -> "D13"): the variant's, else the
 * Uno's; "" if it has none */
const char *hxe_board_pin_alias(hxe_board *b, const char *chip_pin);
/* run until t, a stimulus stop, or the firmware's BREAK; returns the time reached */
hxe_time hxe_board_run(hxe_board *b, hxe_time t);
/* the end: WAV files closed, the EEPROM saved if it changed; 0, or -1 with err */
int  hxe_board_close(hxe_board *b, char *err, size_t errlen);
void hxe_board_free(hxe_board *b);

/* "2.5s", "100ms", "20us", "300ns", "16MHz", "1.5" (seconds or Hz): 0 on success */
int hxe_parse_time(const char *s, hxe_time *out);
int hxe_parse_hz(const char *s, uint64_t *out);

#endif
