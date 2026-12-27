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
- the ATmega328P with ports B, C and D, external and pin-change
  interrupts, Timer0, Timer1 and Timer2 (all their modes, compare outputs
  on their pins), USART0, SPI (master and slave), TWI (I2C master), the
  ADC (datasheet timing, auto triggers, the temperature sensor and
  bandgap), the watchdog (its timed sequence and the WDRF reset loop),
  the EEPROM (write timing and modes), resets that set MCUSR, and sleep. Its other peripherals' registers keep what's
  written and say on first use that they aren't modelled yet;
- SPI and I2C buses that device models attach to, and analog inputs a
  model can drive as a function of time;
- device models: a BME280 (I2C or SPI, its real register map and
  timing, readings that the datasheet's compensation turns back into the
  temperature, pressure and humidity you set), LEDs (lit, dimly lit
  through a pull-up, PWM brightness), buttons that bounce, and a buzzer
  whose sound goes out on the audio wire (to a WAV file for now);
- board files (a chip, its firmware and the parts on its pins and buses,
  as INI) that can name an Arduino board by its FQBN (`fqbn =
  arduino:avr:nano`): its chip, clock, fuses, bootloader and pin names
  (`D13`, `A6`, `LED_BUILTIN`, `SDA`) come straight from the installed
  Arduino core's `boards.txt` and `pins_arduino.h`, with no import step;
  and stimulus files (button presses, ramps and sine waves on
  sensors and ADC pins, pin drives, serial input, resets, at set times);
  see `boards/`;
- `hxemu`: the window (hxui on X11). The chip's pins lit by level, a
  card for each part (click a button, drag a slider, watch an LED's PWM
  brightness), USART0's console to type into, every register live, and
  the buzzer playing through the speakers by way of hxmix;
- `hxemu-run`: a board file or firmware (Intel HEX or ELF) on the command line, USART0
  on stdin and stdout, pin traces, fixed voltages on ADC inputs, the
  EEPROM kept in a file between runs, a BME280 on the TWI bus, a buzzer
  recorded to a WAV file;
- `hxemu-dap`: hxemu as a debug adapter (the Debug Adapter Protocol),
  so hxide's debugger (`HXIDE_LLDB_DAP=path/to/hxemu-dap`, the project's
  program the firmware ELF) or VS Code debugs the firmware: source-line
  breakpoints and stepping, exact backtraces through interrupts,
  registers, every I/O register by name, globals, and USART0 in the
  output pane. The launch's `args` (hxide: the project's `args =`) are
  the same board options as `hxemu-run`'s, so a sketch is debugged on
  its board: `--fqbn arduino:avr:uno` (its bootloader runs first;
  stop-on-entry stops where it hands over), `--board board.cfg` with its
  parts and stimulus. Locals need `.debug_info`, which isn't read yet.

Unmodified Arduino sketches run: `examples/sketches/` (Blink, Serial,
Wire with a BME280, analogRead, attachInterrupt, tone, EEPROM), compiled
by arduino-cli and run on an emulated Uno with the real Optiboot in front
of them, which flashes the LED and waits for an upload after the reset
button as on the board. `examples/sketches/check.sh` compiles and checks
them where arduino-cli and its AVR core are installed (hxemu doesn't ship
them; its own tests use a stand-in core in `tests/arduino/`).

Not yet: Arduino boards on chips other than the ATmega328P (the Mega's
and Leonardo's definitions read fine; their chips aren't modelled),
TWI slave mode, the analog comparator, the clock prescaler,
power-down and the other deep sleep modes, more device models,
several chips on one board, displays and the logic analyser in the
window, a Windows build of the window, a GDB server.

```sh
ci/get-hxci.sh                                  # the tests' header, from hxci's release
ci/get-hxui.sh; ci/get-hxmix.sh                 # the window's and the sound's libraries, from their releases
hxide test -t lib                               # every suite
hxide build release -t hxemu-run
dist/hxemu-run/release/hxemu-run --trace D13 tests/fw/blink.hex
dist/hxemu-run/release/hxemu-run --board boards/uno_button.cfg
hxide build release -t hxemu
dist/hxemu/release/hxemu --board boards/uno_button.cfg            # the window
arduino-cli compile --fqbn arduino:avr:uno --output-dir build/sketch examples/sketches/SerialEcho
dist/hxemu-run/release/hxemu-run --fqbn arduino:avr:uno build/sketch/SerialEcho.ino.hex
dist/hxemu-run/release/hxemu-run --analog A0=1.25 tests/fw/adc.hex
dist/hxemu-run/release/hxemu-run --bme280 21.5,100000,50 tests/fw/bme280.hex
dist/hxemu-run/release/hxemu-run --buzzer D9 --wav tone.wav tests/fw/tone.hex
hxide build release -t hxemu-dap
HXIDE_LLDB_DAP=$PWD/dist/hxemu-dap/release/hxemu-dap hxide   # then debug tests/fw/tick.elf
```

In hxide, the board goes in the firmware project's `args =`:

```ini
args = --fqbn arduino:avr:uno --trace LED_BUILTIN
```

hxide debugs only programs it builds itself, so a sketch built by
arduino-cli can't be opened there yet; any other DAP client can launch
`hxemu-dap` on its `.ino.elf` with the same `args`.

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
