/* hxe_arduino.h -- an Arduino board definition, read straight from an
 * installed Arduino core (no import step): its boards.txt entry for an FQBN
 * (arduino:avr:nano:cpu=atmega328old) and its variant's pins_arduino.h.
 *
 * From boards.txt: the chip (build.mcu), the clock (build.f_cpu), the fuses
 * (bootloader.low_fuses, high_fuses, extended_fuses), the bootloader's file
 * and the room left for sketches (upload.maximum_size). Menu options come
 * from the FQBN; a menu it doesn't name takes its first option, as the
 * Arduino IDE does. Values with {placeholders} are filled from the board's
 * own keys.
 *
 * From pins_arduino.h: Arduino's pin numbers (digital_pin_to_port_PGM and
 * digital_pin_to_bit_mask_PGM give D0, D1... their port and bit), the analog
 * pins (PIN_A0...: A6 and A7 on a Nano are analog only), LED_BUILTIN, and the
 * bus pins (SDA, SCL, SS, MOSI, MISO, SCK).
 *
 * Where it looks, in order: the directory given, $ARDUINO_DIRECTORIES_DATA
 * (arduino-cli's), ~/.arduino15, ~/Library/Arduino15, %LOCALAPPDATA%/Arduino15,
 * the sketchbook's ~/Arduino/hardware, and /usr/share/arduino (the old IDE).
 * Under a data directory, packages/VENDOR/hardware/ARCH/VERSION/, the newest
 * version installed; under the others, hardware/VENDOR/ARCH/. */
#ifndef HXE_ARDUINO_H
#define HXE_ARDUINO_H

#include <stddef.h>
#include <stdint.h>

#define HXE_ARDUINO_PATH 1024

typedef struct hxe_arduino_pin {
    char   name[16];       /* "D13", "A0", "LED_BUILTIN", "SDA" */
    char   port;           /* 'B', 'C', 'D'; 0 for an analog-only pin */
    int8_t bit;
    int8_t adc;            /* the ADC channel, or -1 */
} hxe_arduino_pin;

typedef struct hxe_arduino {
    char     fqbn[128];
    char     name[96];                     /* "Arduino Uno" */
    char     dir[HXE_ARDUINO_PATH];        /* the core: .../hardware/avr/1.8.6 */
    char     mcu[32];                      /* "atmega328p" */
    uint64_t f_cpu;                        /* 0 if not given */
    int      lfuse, hfuse, efuse;          /* -1 if not given */
    long     max_size;                     /* upload.maximum_size, 0 if not given */
    char     bootloader[HXE_ARDUINO_PATH]; /* the bootloader's .hex, "" if none */
    char     variant[HXE_ARDUINO_PATH];    /* its pins_arduino.h */
    hxe_arduino_pin pins[160];
    int      npins;
    char     variant_err[400];             /* why the variant couldn't be read; "" if it was */
} hxe_arduino;

/* 0, or -1 with why in err. A variant that can't be read isn't an error here
 * (the chip may be the bigger problem): variant_err says why, and pins is empty. */
int hxe_arduino_load(hxe_arduino *a, const char *fqbn, const char *data_dir, char *err, size_t errlen);
const hxe_arduino_pin *hxe_arduino_pin_get(const hxe_arduino *a, const char *name);
/* the Arduino name of port pin (port, bit): "D13", "A0"; NULL if it has none */
const char *hxe_arduino_pin_name(const hxe_arduino *a, char port, int bit);

#endif
