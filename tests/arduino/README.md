# tests/arduino

A stand-in Arduino data directory for hxemu's tests, laid out as
arduino-cli installs a core (`packages/arduino/hardware/avr/VERSION/`). The
files are written for these tests in the formats of an Arduino AVR core's
`boards.txt` and `variants/*/pins_arduino.h`; they are not copies of
Arduino's. `bootloaders/standin/boot_atmega328p.hex` is built by
`fw/build.sh` from `fw/boot/boot.S`. Version 1.8.2 is a decoy: the reader
must take the newest installed version.
