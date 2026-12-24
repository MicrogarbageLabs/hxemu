# hxemu

A peripheral-level microcontroller emulator: a CPU core, the chip's real
memory map, peripheral models whose registers behave like the silicon,
and models of the parts on the board (sensors, flash, displays, buttons)
wired to them. Unmodified firmware runs against those models, with
scripted faults, and is debugged from the IDE you already use over GDB
or an emulated CMSIS-DAP probe.

Pluggable CPU cores in the style of MAME: AVR first (ATmega328P), then
Cortex-M (M0 through M7) and RISC-V.

A window drawn with [hxui](https://github.com/MicrogarbageLabs/hxui)
shows the board, its displays, consoles, registers and wires, and
firmware audio (SAI, I2S, DAC, PWM) plays through
[hxmix](https://github.com/MicrogarbageLabs/hxmix), a buffer's worth
behind. `hxemu-run` is the same emulator with no window, for CI.

**Status: milestone 1 under way** ([docs/design.md](docs/design.md) has
the whole design and the roadmap). Working now:

- the framework: simulated time in femtoseconds, the event scheduler,
  address spaces, pins and UART wires;
- the AVR5 core, every instruction with megaAVR cycle counts and
  interrupts;
- the ATmega328P with ports B, C and D, Timer0 (all modes, compare
  outputs on their pins), USART0 and sleep. Its other peripherals'
  registers keep what's written and say on first use that they aren't
  modelled yet;
- `hxemu-run`: firmware (Intel HEX or ELF) on the command line, USART0
  on stdin and stdout, pin traces.

Not yet: Timer1 and Timer2, SPI, TWI, the ADC, the watchdog, the EEPROM,
external and pin-change interrupts, the GDB server, device models,
stimulus files, the window and sound.

```sh
ci/get-hxci.sh                                  # the tests' header, from hxci's release
hxide test -t lib                               # every suite
hxide build release -t hxemu-run
dist/hxemu-run/release/hxemu-run --trace D13 tests/fw/blink.hex
```

`fw/` holds the test firmware, built with clang's AVR target and a small
start-up of its own (`fw/build.sh`; there's no avr-libc in any release
yet). Its output is committed in `tests/fw/`.

Builds with [hxide](https://github.com/MicrogarbageLabs/hxide) from
`hxemu.hxproj`. Other Microgarbage tools (hxide, hxci, the MicrogarbageOS
dev kit, hxui v0.1.0, hxmix v0.1.0) come from their release packages, at
pinned versions.

Public domain ([CC0](LICENSE)), no warranty, and no third-party or
vendored code. A sibling project of
[MicrogarbageOS](https://github.com/MicrogarbageLabs/MicrogarbageOS).
