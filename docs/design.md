# hxemu: a peripheral-level microcontroller emulator (design)

> Status: **design only**; nothing here is built yet.

An emulator for whole microcontroller boards: a CPU core, the chip's
real memory map, peripheral models whose registers behave like the
silicon, and models of the parts on the board (sensors, flash, displays,
buttons) wired to those peripherals. Firmware is the same binary you
would flash, unmodified. You debug it from the IDE you already use,
through a software debug probe.

The point is to test against *models*: a sensor that ramps, a bus that
NACKs, a card that is pulled mid-write. These are faults that are hard
or slow to produce on a bench, and here they are scripted, repeatable
and runnable in CI.

Public domain (CC0), like [MicrogarbageOS](https://github.com/MicrogarbageLabs/MicrogarbageOS):
no third-party or vendored code. Other
emulators are studied for ideas, never copied (see [Prior art](#prior-art)).

## Goals

- **Unmodified firmware.** Vendor HALs (CubeMX, Arduino core, ASF,
  nRF SDK) run as built, at their real addresses.
- **Pluggable CPU cores, MAME-style.** One framework hosts several CPU
  families. Each family supports its variants through data, not forks.
  Harvard and von Neumann machines are the same mechanism (address
  spaces).
- **Peripheral fidelity where firmware notices.** Register side effects,
  flag ordering, clock gating, interrupt timing and DMA. Where the model
  is incomplete, it says so instead of returning 0.
- **Devices independent of peripherals.** A BME280 model attaches to "an
  I2C bus". It works unchanged behind an AVR TWI, an STM32 I2C or
  bit-banged GPIO.
- **Standard debug links.** The Debug Adapter Protocol first, so it
  works with hxide's debugger and VS Code with no new code on their
  side. Then the GDB remote serial protocol (gdb, CLion, Ozone) and a
  CMSIS-DAP probe (Keil, IAR, pyOCD, OpenOCD).
- **Deterministic.** The same inputs give the same run, bit for bit.
  Save states, rewind and reproducible CI failures all depend on this.

## Non-goals

- Analog or SPICE-level electrical simulation. Pins are digital levels
  with edges, and ADC inputs are numbers.
- Cycle-exact pipelines for superscalar cores such as the Cortex-M7.
  Timing there is approximate (see [Time](#time-and-scheduling)).
- A GUI inside the simulation core. The window ([hxui](#the-window-hxui))
  and any other front end sit on top of the core's C API.

## Layers

```
 hxemu window (hxui) · hxemu-run (headless) · hxide / VS Code / gdb · test scripts
        │ DAP (stdio)   GDB RSP (TCP)   CMSIS-DAP (USB bridge)   control API (C / socket)
 ───────▼─────────────────────────────────────────────────────────────
 debug        breakpoints, watchpoints, step, register/memory access,
              CoreSight model (DHCSR, DCRSR, FPB, DWT, ITM) for Cortex-M
 ─────────────────────────────────────────────────────────────────────
 machine      board description → device tree, clock tree, wiring
 scheduler    virtual time, event queue, multi-CPU quantum interleave
 ─────────────────────────────────────────────────────────────────────
 cpu cores    avr (AVRe..AVRxt) · armv6m/v7m/v7em/v8m · rv32 (I/E/M/C)
 irq ctrl     avr vector table · NVIC · PLIC/CLIC        (devices, not core)
 ─────────────────────────────────────────────────────────────────────
 address      named spaces (PROGRAM, DATA, IO, XDATA, …), page tables,
 spaces       RAM/ROM fast path, MMIO dispatch, aliasing
 ─────────────────────────────────────────────────────────────────────
 peripherals  GPIO, timers, USART, SPI, I2C/TWI, ADC, DMA, RCC, NVM, WDT
              register maps generated from SVD / ATDF; behaviour by hand
 ─────────────────────────────────────────────────────────────────────
 wires        pin (level+edge), I2C, SPI, UART, CAN, 1-Wire, analog, audio
 ─────────────────────────────────────────────────────────────────────
 devices      sensors, EEPROM/flash, SD card, LEDs, buttons, displays,
              codecs, speakers (→ hxmix), host pty, scripted models,
              fault injection
```

## Everything is a device

CPU cores, interrupt controllers, peripherals and external parts share
one object model. Each device has a type, a clock input, a reset
behaviour, save/restore support, and named **ports** that the board
description connects.

```c
typedef struct DeviceType {
    const char *name;                 /* "avr.atmega328p.twi", "bosch.bme280" */
    size_t      state_size;           /* all mutable state lives here */
    int  (*init)(Device *d, const DevConfig *cfg);
    void (*reset)(Device *d, ResetKind kind);   /* power-on, pin, watchdog, brown-out */
    void (*save)(const Device *d, StateWriter *w);
    int  (*load)(Device *d, StateReader *r);
    const PortDesc *ports;            /* irq out, pins, bus endpoints, clock in */
} DeviceType;
```

Rules:

- **All mutable state lives in `state_size`.** There are no statics.
  Save, load and multiple instances follow from this.
- **No host time, threads or randomness inside the simulation.** A
  device that needs noise takes a seeded PRNG from the machine.
- Device types are registered in a table at build time. Which ones are
  compiled in is a build option, like MicrogarbageOS's hxFAT formats.

## Address spaces

This is the mechanism that makes Harvard and von Neumann machines the
same problem. A CPU core declares the spaces it uses. The chip
description fills each space with a map. The core never knows what is
at an address: it calls `space_read8(DATA, addr)`, and the map routes
the access.

| Core | Spaces |
|---|---|
| AVR | `PROGRAM` (16-bit words), `DATA` (registers, I/O, SRAM), `IO` (the 64 `IN`/`OUT` registers, aliased into `DATA` at 0x20), `EEPROM` (reached through the NVM controller) |
| 8051 (possible later) | `PROGRAM`, `DATA` (internal), `XDATA`, `SFR` |
| Cortex-M, RISC-V | `PROGRAM` only. Fetches and data share one map, which is all von Neumann means here. |

```c
typedef struct MapEntry {
    uint32_t base, size;
    enum { MAP_RAM, MAP_ROM, MAP_MMIO, MAP_UNMAPPED, MAP_RESERVED } kind;
    union {
        uint8_t *mem;                                   /* RAM / ROM */
        struct { Device *dev; const MmioOps *ops; } io; /* peripherals */
    };
    uint8_t  widths;        /* accesses allowed: bit0 = 8, bit1 = 16, bit2 = 32 */
} MapEntry;

typedef struct MmioOps {
    uint32_t (*read)(Device *d, uint32_t off, unsigned width, AccessCtx *ctx);
    void     (*write)(Device *d, uint32_t off, uint32_t val, unsigned width, AccessCtx *ctx);
} MmioOps;
```

- Addresses are always 32-bit and accesses carry a width, even on AVR.
  The API does not assume an 8-bit bus.
- **Aliasing**: one handler mapped into two spaces, or at two bases
  (AVR's I/O window, STM32 bit-band regions, the H7's AXI and AHB views
  of the same SRAM).
- **Fast path**: each space has a page table (256-byte pages). RAM and
  ROM pages hold direct pointers. Only MMIO pages dispatch through a
  handler. Instruction fetch keeps a cached pointer to the current page.
- **`AccessCtx`** says who is accessing: which CPU, fetch or data, DMA,
  or the debugger. Peripherals use it to tell debugger reads (no side
  effects: reading a UART data register from gdb must not pop the FIFO)
  from real ones.
- `MAP_UNMAPPED` raises the bus fault the core would raise (HardFault or
  BusFault on Cortex-M, ignored on AVR). `MAP_RESERVED` also logs a
  warning.

## CPU cores

```c
typedef struct CpuCoreType {
    DeviceType       base;
    const SpaceDesc *spaces;                         /* what must be mapped */
    int  (*execute)(Cpu *c, int64_t cycle_budget);   /* returns cycles used */
    void (*set_irq)(Cpu *c, int line, int level);    /* from the irq controller */
    /* the debugger contract: one DAP adapter (and later GDB server) serves every core */
    const RegDesc *regs;                             /* also generates GDB target XML */
    int  (*reg_read)(Cpu *c, int reg, uint64_t *val);
    int  (*reg_write)(Cpu *c, int reg, uint64_t val);
    int  (*disasm)(Cpu *c, uint32_t pc, char *buf, size_t n);
    void (*set_debug)(Cpu *c, const DebugHooks *h);  /* bkpt / step / watch callbacks */
} CpuCoreType;
```

### Variants are data

A family is one core whose behaviour is chosen by a variant record:

```c
static const AvrVariant avr_atmega328p = {
    .isa         = AVR_ISA_AVR5,       /* MUL, MOVW, JMP/CALL; no EIJMP, no SPM.Z+ */
    .pc_bits     = 14,
    .timing      = &avr_classic_cycles,/* AVRxt changes PUSH, LD, CALL… */
    .sp_width    = 16,
};
```

- **AVR**: AVR1, AVR2, AVR25, AVR3, AVR4, AVR5, AVR51, AVR6, XMEGA,
  AVRxt, AVRrc. These differ in instruction subset, PC width, RAMPx and
  EIND registers, and cycle tables.
- **ARM**: ARMv6-M (M0/M0+), v7-M (M3), v7E-M (M4/M7: DSP, optional FPU),
  v8-M baseline and mainline (M23/M33: TrustZone later). They differ in
  instruction subset, FPU, number of MPU regions, and priority bits.
- **RISC-V**: RV32I/E with M, C, A and Zicsr as flags, with interrupt
  controllers as separate devices. MicrogarbageOS's RV32IMC
  interpreter is the reference for decoding and semantics. hxemu's core
  is its own code, because a core plug-in needs cycle tables, address
  spaces and debug hooks that a sandboxing VM doesn't have.

Instructions that a variant does not have trap the way that variant's
silicon does. Firmware built for the wrong core then fails as it would
on the bench.

Cycle timing is a **table owned by the variant**, not code in the
decoder. This lets exact AVR timing and approximate Cortex-M7 timing
share a scheduler.

### Interrupt controllers are devices

The core exposes IRQ input lines and an "exception entry" hook.
Priority, pending, masking and vector lookup live in a separate device:
the AVR fixed-priority vector table, the NVIC, or the PLIC/CLIC. This
keeps the AVR core from knowing about the NVIC, and the reverse.

## Time and scheduling

- **One virtual clock** counted in femtoseconds (64-bit, about 5 hours of
  simulated time before wrap). Each device converts using its own
  clock frequency.
- **Clock tree as devices.** Oscillators, PLLs, prescalers and gates
  form a graph described with the chip. Changing a prescaler in RCC
  retimes every device downstream. A gated peripheral ignores register
  writes and reads back 0, just as the silicon does.
- **Event queue.** Peripherals schedule what they know is coming ("TX
  shift complete in 86.8 µs", "TIM2 overflow at t") instead of ticking
  every cycle. Cancelling and rescheduling is cheap.
- **CPU execution.** Each CPU runs `execute()` up to the earlier of the
  next event and the end of the quantum, then the scheduler handles
  events and moves to the next CPU. MMIO writes that change timing
  (enabling a timer, say) end the current batch early so the event
  lands at the right cycle.
- **Multiple CPUs** (H745 M7 + M4, or several boards on one wire)
  interleave by quantum. A smaller quantum gives tighter cross-core
  ordering and runs slower. The quantum is configurable per machine.
- **Sleep.** `WFI` and `SLEEP` jump time to the next event. Idle
  firmware then costs nothing, and low-power designs run far faster
  than real time.
- **Accuracy levels**: *exact* (AVR, Cortex-M0: the datasheet cycle
  counts), *approximate* (M3/M4/M7: nominal cycles plus flash wait
  states, no pipeline or cache model), *fast* (one instruction = one
  tick, for functional tests).

## Peripherals

### Registers from vendor descriptions

Register layout comes from the vendor's machine-readable files: CMSIS
**SVD** for ARM parts, Microchip **ATDF** for AVR. A generator turns
them into C tables holding addresses, fields, reset values and access
types (read-only, write-1-to-clear, read-to-clear, write-only).
Behaviour is written by hand, against those tables:

```c
/* generated */
static const RegDesc stm32_usart_v2_regs[] = {
    { "SR",  0x00, 0x00C0, ACC_RC_W0 }, { "DR", 0x04, 0, ACC_RW }, …
};
/* hand-written */
static void usart_write(Device *d, uint32_t off, uint32_t v, unsigned w, AccessCtx *c);
```

Behaviour is shared across a family. One STM32 USART "v2" model covers
F1 through F4, and a v3 model covers L4, G4 and H7. Chips differ in
which instances exist and where they are mapped, which is chip data.

The generated files are output from vendor data, not copies of vendor
code. Check each vendor's licence terms before shipping them in the
tree; the generator can also run at build time from a user-supplied
file.

### What fidelity means here

Firmware notices these, so the models must get them right:

- Status-flag ordering and clearing sequences, such as TXE vs TC, and
  STM32 I2C's "read SR1 then SR2 to clear ADDR".
- 16-bit registers on 8-bit buses (the AVR TEMP latch: write high byte
  first, read low byte first).
- Interrupt flag timing relative to the event, and flags that set even
  when the interrupt is masked.
- DMA requests, transfer counts, half and complete flags, and
  circular mode.
- Clock gating and reset of peripherals through RCC/PRR.
- Errata, optionally, per chip revision.

### Honesty mode

A register or field with no behaviour model is marked `UNIMPL` in the
tables. Accessing it logs once with the PC and peripheral name, and
`--strict` turns that into a halt. A model's gaps are then visible
instead of showing up as silently wrong firmware.

## Wires

Peripherals do not talk to devices. They talk to **wires**, which carry
a protocol's transactions. Devices attach to the other end.

| Wire | Carries |
|---|---|
| pin | level (0/1/Z, pull-up or pull-down), edge events with timestamps |
| analog | a value in volts, sampled by ADCs |
| uart | bytes with baud rate, framing and parity; break; framing errors |
| i2c | start, address+R/W, data byte, ACK/NACK, repeated start, stop; clock stretching |
| spi | CS assert/deassert, full-duplex byte or word exchange, mode |
| audio | sample frames with rate, format and channels; see [Audio](#audio-hxmix) |
| can, 1-wire | frames / slots (later) |

A bit-banged I2C driver toggling GPIO pins drives an **i2c-over-pins
adapter**, which decodes edges into the same transactions. Devices
cannot tell the difference.

Built so far (milestone 1): pin, analog, uart, spi and i2c.
`core/hxe_spi.h` exchanges whole bytes with every device whose chip
select is low, each told the mode, bit order and clock period;
`core/hxe_i2c.h` carries start, address, data, ACK/NACK and stop to the
device at that address. An ADC channel takes a function of time from a
device model (a thermistor, a waveform), a fixed voltage, or falls back
to the pin's digital level. SPI and I2C pins don't toggle bit by bit, so
a pin trace shows only their port levels; the edge-level view and the
bit-banging adapter come with the logic analyser.

Wires carry timing, so a device can stretch the clock or answer late,
and a logic-analyser device can record any wire to a VCD file for
PulseView or GTKWave.

## Devices

- **Built-in models in C**: common sensors (BME280, MPU-6050, SHT3x,
  DS18B20), SPI NOR flash, I2C EEPROM, SD card over SPI (backed by an
  image file; hxFAT can format and check it), SSD1306 display, LEDs,
  buttons, rotary encoders.
  Built so far (`src/dev/`): the BME280 on I2C and SPI, LEDs,
  bouncing buttons, a buzzer on the audio wire, and a WAV sink. The
  BME280's raw readings come from inverting the datasheet's integer
  compensation for the calibration in its NVM, and the tests read them
  back through the datasheet's floating-point formulas, a different
  computation.
- **Host bridges**: UART to a pty or TCP socket, a framebuffer device
  to a window or the existing TUI.
- **Scripted behaviour**: a model's *inputs* (temperature over time, a
  button press at t = 2 s, a NACK on the 5th transaction) come from a
  stimulus file of timed events:

  ```
  1.0s   temp.temperature = 20.0
  10.0s  temp.temperature = ramp(80.0, 5s)
  12.5s  i2c0.fault = nack_next(3)
  15.0s  sd0.remove
  ```

- **External models** for anything richer: a device can be proxied over
  a socket protocol to a process in any language (Python, a real
  sensor's recorded data, a co-simulation). This keeps third-party
  scripting runtimes out of the tree. The protocol is synchronous, at
  the device's own transaction boundaries, so determinism holds.

### Fault injection

Faults are first-class, because they are hard to produce on hardware:
stuck SDA, NACK on a given address or count, bit flips on a wire, a UART
framing error, sensor out-of-range or frozen, flash write failures and
wear-out, SD card removal mid-write, brown-out (a reset of kind
`BROWN_OUT` at a chosen time), watchdog expiry and clock failure (the
HSE fails and the clock security system kicks in).

## The window (hxui)

hxemu's front end is a window drawn with
[hxui](https://github.com/MicrogarbageLabs/hxui), the same library hxide
is drawn with. The simulation core stays a library with a C API and no
UI code in it, and there are two programs on top:

- `hxemu`: the window, for working with a board interactively.
- `hxemu-run`: headless, for CI and scripts. Same core, same board
  descriptions, no display needed.

What the window shows, all built from the board description and the
generated register tables:

- **The board**: LEDs, 7-segment digits, buttons and switches you
  click, potentiometers as sliders driving analog wires, rotary
  encoders.
- **Displays**: framebuffer devices (SSD1306, ST7735, ILI9341,
  a parallel-RGB LTDC panel) drawn as textures at their real
  resolution, updated as the firmware writes them.
- **Consoles**: one terminal per UART wire.
- **Registers**: each peripheral's registers, with fields named from
  the SVD/ATDF tables. They update live, and reads are tagged as
  debugger reads so they have no side effects.
- **Wires**: a logic analyser on pins, I2C, SPI and UART (decoded
  transactions, not just edges), and a scope on analog and audio wires.
- **Time**: run, pause, step, a speed control (real time, a multiple
  of it, or as fast as possible), and the stimulus timeline.

Built in milestone 1 (`tools/hxemu.c`): the chip with every pin lit by
its level, a card per part (LEDs glowing with their PWM brightness,
buttons pressed with the pointer, a BME280 with its readings and a
temperature you nudge, an analog input as a slider, a buzzer with its
pitch, pull-ups, probes), each card's colour on the pin it's wired to;
USART0's console, typed into when focused; the CPU and every named I/O
register, a changed value lit for a moment; run, pause, reset, real time
or full speed. Buzzers play through hxmix (one stream lane each), and in
real time the sound card's clock leads, keeping the streams about 80 ms
ahead. `--selftest` and `--screenshot` run it with no one at the
keyboard (a build on hxui's null platform runs the self-test in CI). Not
yet: displays, the logic analyser and scope, stepping, the stimulus
timeline, and the simulation on a thread of its own: for now it runs on
the UI's thread, at most 12 ms of wall time a frame.

Rules that keep this from breaking the simulation:

- **The UI runs on its own thread and never blocks the simulation.**
  At quantum boundaries the core publishes what the UI needs (display
  framebuffers, pin states, register snapshots, trace tails), and the
  UI draws the latest copy. A slow GPU costs frames, never simulated
  time.
- **Input from the window is host I/O, like the pty.** Every click,
  slider move and key goes in with its simulated timestamp and can be
  saved as a stimulus file. A session you drove by hand then replays
  exactly in `hxemu-run`.
- hxui's headless and null platforms let CI run the window's code with
  no display, including checking displays' contents against golden
  images.

Because hxide is also drawn with hxui, the same panels can later be
embedded in hxide beside the source and the debugger.

## Audio (hxmix)

Firmware that makes sound (SAI and I2S to a codec, a DAC driven by a
timer and DMA, PWM into an RC filter, a buzzer on a pin) is heard
through the host's speakers, mixed by
[hxmix](https://github.com/MicrogarbageLabs/hxmix). Audio is delayed
by a buffer's worth, and that's the only difference from the real
board.

### The audio wire

A new wire type carries sample frames with their rate, format and
channel count, timestamped in simulated time. Producers turn their own
peripheral's behaviour into frames:

| Producer | How frames are made |
|---|---|
| SAI / I2S | frames shifted out at the frame-sync rate the clock tree produces; DMA feeds the data register as on the chip |
| DAC | the output holds each written value until the next write, so a timer-triggered DMA sets the sample rate |
| PWM pin | duty cycle averaged through a configurable RC low-pass model |
| buzzer / speaker on a pin | pin edges become a square wave |
| codec device (WM8994, CS43L22, …) | configured by the firmware over I2C like the real part; its I2S input goes to its outputs at its volume and mute settings |

Sinks are devices at the end of the wire: headphones, a speaker, a line
out. A sink hands its frames to an hxmix **stream**. hxmix resamples
from any source rate to the host's, so the sample rate is exactly what
the firmware's clock configuration produced. A PLL set up to give
47,991 Hz instead of 48,000 really does play slightly flat.

Several sinks mix as separate streams with their own volume and pan,
so two boards, or a speaker and a buzzer, can sit left and right.
hxmix's optional output stage has a limiter, and it is on by default
here: firmware bugs that write full-scale noise shouldn't hurt.

### Two clocks

Simulated time and the sound card's time run separately, and only the
stream's ring buffer connects them:

- **Faster than real time**: when the ring is above its high-water
  mark, the scheduler sleeps the host until there is room. The
  emulation is then paced by the audio clock. The ring's depth is the
  delay you hear, about 40–100 ms and configurable.
- **Slower than real time** (a heavy M7 image on a slow host): the
  ring underruns. hxmix holds the stream's place rather than skipping,
  so the sound has gaps but stays in order, and the window reports
  that the emulation fell behind. Simulated time is unaffected.
- **Offline** (`hxemu-run`, CI): there is no sound card. Sinks write
  WAV files instead, and a test compares the output with a golden file
  sample for sample.

Audio is an output only, and throttling changes wall-clock time, not
simulated time. So determinism holds with sound on.

**Audio in** works the other way: SAI or I2S receive, ADC inputs and
PDM microphones are fed from WAV files at simulated time, which is
deterministic. A live host microphone would be host I/O like the pty,
recordable to a stimulus file. That comes later.

## Machine description

Chips and boards are **data**, not code, so users can describe their
own boards without rebuilding. The format follows MicrogarbageOS's `vm.cfg`
style, read by a native parser (no third-party config library).

A **chip** is a core variant, its address spaces, clock tree and
peripheral instances:

```toml
# chips/atmega328p.cfg
[core]
type    = "avr"
variant = "avr5"

[space.PROGRAM]
flash = { base = 0x0000, size = "32K", words = 16 }

[space.DATA]
regs  = { base = 0x0000, size = 0x20, map = "core.regs" }
io    = { base = 0x0020, size = 0xE0, alias = "IO" }
sram  = { base = 0x0100, size = "2K" }

[[peripheral]]
name = "twi0"
type = "avr.twi"
base = { DATA = 0xB8 }
irq  = 24
clock = "clkIO"
```

A **board** places a chip and the parts wired to it. Built in milestone 1
(`src/board/`), as INI the way `vm.cfg` is:

```ini
# boards/uno_bme280.cfg
[board]
stimulus = uno_bme280.stim        ; optional; paths are relative to this file
time     = 2s                     ; optional: stop after this much simulated time

[chip.uno]
type     = atmega328p
clock    = 16MHz
firmware = ../build/sketch.hex
eeprom   = eeprom.bin             ; optional: kept between runs

[device.sensor]
type        = bme280
bus         = uno.twi             ; or uno.spi, with cs = uno.PB2
addr        = 0x76
temperature = 21.5

[device.L]
type  = led
pin   = uno.D13
trace = yes
```

An **Arduino board** is named by its FQBN in the chip's section
(`fqbn = arduino:avr:nano:cpu=atmega328old`), and hxemu reads the
installed core directly each time, with no import step: from
`boards.txt`, the chip, the clock, the fuses (`BOOTRST` and `BOOTSZ`
start reset in the boot section, `WDTON` keeps the watchdog on) and the
bootloader, which is loaded beside the sketch, so a power-on goes
straight to the sketch and the reset button waits in the bootloader
first, as on the board; from the variant's `pins_arduino.h`, the pin
names. The core is found where arduino-cli puts it (`~/.arduino15`,
`$ARDUINO_DIRECTORIES_DATA`) or where `arduino =` says. The parts stay
in hxemu's file: Arduino's files say what the board is, not what is
wired to it.

Device types so far: `bme280`, `led`, `button`, `buzzer` (with a `wav`
file), `analog` (a voltage on an ADC pin), `pullup`, `pulldown`, and
`probe` (prints a pin's changes). A key nothing reads is an error with its
file and line, so typos don't pass silently. `hxemu-run`'s options are
turned into sections added after the board file, so the command line wins
over the file and both go through the same builder.

A **stimulus** file is timed events, one a line, in any order:

```
10ms    btn.press
+50ms   btn.release                    ; + is after the line before
1s      sensor.temperature = ramp(30, 5s)
1s      pot.volts = sine(2.5, 1.0, 50Hz)
2s      uno.PD3 = 0                    ; drive a pin: 0, 1 or z
2.5s    uno.uart0 = "hello\n"          ; type into USART0
3s      uno.reset
4s      stop
```

Still to come: chips as data files (the chip example above is a sketch;
the ATmega328P's map is C for now), several chips on one board with wires
between them, fault injection (`nack_next`), and recording a session
driven by hand into a stimulus file.

## Debug

### The Debug Adapter Protocol (first: hxide)

hxide's debugger is a DAP client: it starts an adapter (lldb-dap, or
the program `HXIDE_LLDB_DAP` names) and speaks the Debug Adapter
Protocol to it. So hxemu is an adapter itself, `hxemu-dap`, and hxide
debugs firmware in hxemu the way it debugs a host program, with no
change to hxide. VS Code and other DAP clients work the same way. This
is also how hxide plans to reach real boards (probe-rs is a DAP
adapter), so one hxide project can switch between the two.

lldb behind a GDB server would have been the other way in, but lldb has
no AVR support, and the emulator knows more than a GDB server can say.

What `hxemu-dap` gives (built, milestone 1):

- **launch** takes the firmware ELF as `program`; its DWARF line tables
  give the source lines and its symbols the names. `args` are the board
  options `hxemu-run` takes (`--board`, `--fqbn`, `--stimulus`,
  `--mcu`, `--clock`, the quick parts), relative paths against `cwd`,
  and the board is built the same way; `program` replaces the board's
  firmware key. hxide sends the project's `args =` there, so a project
  names its board with no change to hxide. USART0's output arrives as
  output events, in hxide's output pane, and part traces as console
  lines. The stimulus's `stop`, or the board's `time`, ends the session.
- **Behind a bootloader** (an FQBN whose core has one), reset starts in
  the bootloader, as on the board; stop-on-entry runs it and stops where
  it jumps to the sketch at address 0.
- **Breakpoints** on source lines (a line with no code slides to the
  next one that has some), set as the core's breakpoint bitmap.
- **Backtraces from a shadow call stack.** AVR compilers emit no unwind
  tables, so instead the core records every call and interrupt entry
  and drops them as the stack unwinds (by SP, so longjmp is handled).
  The backtrace is exact, interrupts included.
- **Stepping** by source line: next (over calls and interrupts), step
  in (into calls, not interrupt handlers), step out. A per-instruction
  check in the core decides when to stop, so a step runs at full speed.
- **Scopes:** the registers (with SREG's flags, PC as function+offset,
  the cycle count and simulated time); every I/O register by name, read
  with debugger access so reading UDR0 doesn't take the byte; the ELF's
  globals.
- **evaluate**: registers, I/O registers, globals, `*ADDRESS`.
- Returning from main (the test runtime's BREAK) ends the session with
  main's return value as the exit code.

Not yet: locals and types, and inlined functions shown as their callers'
lines (these need `.debug_info`), watchpoints, and changing values.

### GDB remote serial protocol (later)

One server serves every core. It is built on the core's `RegDesc`
table, which also generates the target-description XML, so gdb learns
the register set without per-core code. It supports breakpoints
(software and hardware, with the number of hardware slots set by the
variant), watchpoints, single step, memory access (debugger-tagged, so
no side effects), `monitor` commands for the machine (reset kinds,
fault injection, save/load state), and reverse execution through
snapshots.

This covers gdb, VS Code (cortex-debug, native-debug), CLion, Ozone,
and avr-gdb with Microchip's tools.

### CMSIS-DAP (for Keil and IAR)

Keil µVision, IAR, pyOCD and OpenOCD all drive CMSIS-DAP probes
natively. Emulating one avoids any IDE-side driver. The emulator
implements the DAP command set (DAP_Info, SWJ, transfer and transfer
block, SWO) against a modelled SWD DP and MEM-AP, behind which sit the
CoreSight registers: DHCSR, DCRSR, DCRDR and DEMCR for halt and register
access, the FPB for breakpoints, DWT for watchpoints and the cycle
counter, and ITM for SWO printf. Modelling these registers means
firmware that uses DWT or ITM itself also works.

The IDE needs to see a USB device. Two ways to provide one:

1. **USB/IP** (Linux and Windows): the emulator exports a virtual
   CMSIS-DAP v2 (bulk) device. Software only.
2. **Bridge dongle**: a cheap USB microcontroller (an RP2040 board, for
   instance) enumerates as a CMSIS-DAP probe and forwards packets to the
   emulator over a serial port. To the IDE it is indistinguishable from
   a real probe.

**Rejected: Keil AGDI driver DLL.** It is Windows-only, loosely
documented, and works with one IDE only.

CMSIS-DAP and CoreSight are ARM-only. Keil does not target AVR at all
(its 8-bit product, C51, is for the 8051). AVR's own debug links
(debugWIRE, JTAG, UPDI) are a possible later addition. Until then, AVR
debugging is through DAP (hxide, VS Code) and, later, GDB.

## Determinism, snapshots, trace

- A run is a function of (machine description, firmware, stimulus,
  seed). Host I/O devices (pty, socket models) are the only exception,
  and they can record their input to a stimulus file for exact replay.
- **Snapshots**: every device serialises its state, and memories are
  saved copy-on-write by page. Periodic snapshots give reverse
  step/continue in gdb.
- **Trace**: instruction trace (PC, symbol, cycles), MMIO trace (who
  touched which register, with field names from the tables), interrupt
  entry and exit, and wire traces to VCD.

## Build and dependencies

hxemu is an [hxide](https://github.com/MicrogarbageLabs/hxide) project:
`hxemu.hxproj` at the root, set up the way MicrogarbageOS's
`microgarbage.hxproj` is.

```sh
hxide build                           # the default target: linux, debug
hxide build release --all-targets     # Linux, and Windows with MinGW-w64
hxide test --all-targets              # every suite; Windows ones under wine
hxide test san -t linux               # the address and UB sanitizers, as CI
hxide dist                            # dist/packages/: hxemu, chips, boards, devices, docs
```

Targets are `linux` and `windows`, and configs are `debug`, `release`
and `san`. Whether a device type or core family is compiled in is a
target's `defines`.

### Ecosystem tools come from their releases

Other Microgarbage projects are used through their **published release
packages**, at a pinned version and checked against the release's
sha256 list, by small fetch scripts under `ci/` in the style of
MicrogarbageOS's `ci/get-hxide.sh`. They are not copied, added as git
submodules, or taken from a sibling checkout. If hxemu needs something
that isn't in a release yet, the fix is to add it to that project's
release.

| Tool | From its release | Used for |
|---|---|---|
| hxide | the IDE, plus clang, lld and MinGW-w64; its clang also builds Cortex-M (with newlib) and RISC-V firmware | building hxemu and the test firmware it runs; debugging, below |
| hxci | the test runner | running the suites as one dependency graph, with JUnit output for CI |
| MicrogarbageOS | the dev kit and platform packages | ecosystem tests: real firmware booted on emulated boards |
| hxui (v0.1.0) | `hxui-linux-x86_64.tar.gz`, `hxui-windows-x86_64.zip`: a static library per platform (core included), `libhxui-audio.a`, headers | the `hxemu` window |
| hxmix (v0.1.0) | `hxmix-linux-x86_64.tar.gz`, `hxmix-windows-x86_64.zip`: `libhxmix.a`, a library per sound device, headers | audio sinks, resampling, mixing, WAV output |

These gaps need changes in the other projects, not workarounds here:

- **hxci's releases carry no assets** (as of v0.8). hxemu needs a
  package with the `hxci` binary and `include/hxtests.h`. Until that
  exists, CI pins hxci's release tag and builds it from that tag's
  source archive, still not from a sibling checkout.
- **MicrogarbageOS's releases have no board images.** The Nucleo-H745ZI-Q
  test (below) needs the CM7 and CM4 ELFs published in its release.
- **hxds has no release.** hxemu doesn't depend on it until it has one.
- **AVR firmware has no toolchain in a release.** LLVM's clang can
  generate AVR code, but hxide's release has no AVR C library or
  runtime (avr-libc). Milestone 1's test sketches need one. Either
  hxide's release gains it, or the test firmware is built once and
  published as an hxemu test-asset release.

### Linking hxui and hxmix

Each release publishes a Linux `.tar.gz`, a Windows `.zip` and a
`*-sha256.txt` file listing both. `ci/get-hxui.sh` and `ci/get-hxmix.sh`
(the same shape as `get-hxide.sh`, with `HXUI_VERSION` and
`HXMIX_VERSION` defaulting to the pinned versions) unpack them under
`deps/`, which git ignores:

```sh
ci/get-hxui.sh  deps    # deps/hxui-linux-x86_64/, deps/hxui-windows-x86_64/
ci/get-hxmix.sh deps    # deps/hxmix-linux-x86_64/, deps/hxmix-windows-x86_64/
```

`hxemu.hxproj` then links the libraries like any others. hxui's
platform libraries contain its core, so each program links exactly one
of them. The audio and device libraries come before the libraries they
use:

```ini
[target hxemu]                       # the window, X11 + ALSA
kind    = exe
incdir  = deps/hxui-linux-x86_64/include deps/hxmix-linux-x86_64/include
ldflags = -Ldeps/hxui-linux-x86_64 -Ldeps/hxmix-linux-x86_64
libs    = hxui-audio hxui-x11 hxmix-out-alsa hxmix dl pthread m

[target hxemu-win]                   # the window, Win32 + WASAPI
name    = hxemu
kind    = exe
cc      = x86_64-w64-mingw32-gcc
incdir  = deps/hxui-windows-x86_64/include deps/hxmix-windows-x86_64/include
ldflags = -static -Ldeps/hxui-windows-x86_64 -Ldeps/hxmix-windows-x86_64
libs    = hxui-audio hxui-win32 hxmix-out-wasapi hxmix ole32 gdi32 user32 m

[target hxemu-run]                   # headless: no hxui and no sound device
kind    = exe
incdir  = deps/hxmix-linux-x86_64/include
ldflags = -Ldeps/hxmix-linux-x86_64
libs    = hxmix pthread m            # hxm_wav and resampling for the WAV sinks
```

The window's tests link `libhxui-headless.a` (offscreen GLES2, so CI
needs no display) or `libhxui-null.a` in place of the X11 library.
Moving to a new hxui or hxmix version means changing the pinned
version and re-running the fetch scripts.

### hxide as the debugger

hxide's debugger speaks DAP, and `hxemu-dap` is a DAP adapter (see
[Debug](#debug)), so setting `HXIDE_LLDB_DAP` to `hxemu-dap` debugs
firmware in hxemu from hxide with no new code on either side. Checked
with hxide's own client code (`src/debug.c`): a line breakpoint, the
backtrace, a watch and a step. hxide's STM32CubeMX import (v0.2.4)
then gives the whole loop on one machine once Cortex-M is in: import a
CubeMX project, build it with hxide's Cortex-M clang, run it on an
emulated board, and step it in the same window, with no hardware.

hxide plans to reach real microcontrollers over SWD through probe-rs.
If hxemu also answers as a probe there, one hxide project can switch
between a board on the desk and an emulated one.

The board description goes in the project's `args =` (`--fqbn
arduino:avr:uno`, `--board board.cfg`), which hxide already sends in
the launch request. The adapter was checked on an unmodified Blink built
by arduino-cli, driven over a pipe with hxide's requests: a breakpoint
on `Blink.ino:10` stopped at 0.500 s and again at 1.500 s,
`timer0_millis` read 499 and 1499, and next, step in (into `delay` in
`wiring.c`) and step out behaved, behind the real Optiboot.

Two hxide features would finish this, using hxemu's release: debugging
a program hxide didn't build (arduino-cli's `.ino.elf`; today only cargo
projects can), and an hxide "run on hxemu" target kind that picks
`hxemu-dap` per project (today the adapter is one setting for all of
hxide).

### hxemu's own releases

Same shape as the rest of the ecosystem:
`hxemu-vX.Y.Z-linux-x86_64.tar.xz`, a Windows archive and a sha256 list,
plus a `nightly` built from the latest commit that passed the tests.
Each holds the `hxemu` binary, the chip, board and device descriptions,
the stimulus examples and the docs.

## Testing

Tests are hxci programs, built and run with `hxide test` like
MicrogarbageOS's.

- **Core conformance**: per-instruction tests generated from the ISA
  description (flags, edge cases, cycle counts). Comparing against real
  silicon traces where possible: an Uno for AVR, the Nucleo-H745ZI-Q
  for Cortex-M7.
- **Peripheral tests**: small firmware images that exercise one
  peripheral and report over a semihosting or test-UART channel.
- **Ecosystem tests**: unmodified Arduino sketches and CubeMX example
  projects. Their serial output and wire traces must match golden files.
- **MicrogarbageOS itself**: boot the Nucleo-H745ZI-Q image from a
  MicrogarbageOS release (both cores, intercore service channels) in CI
  with no hardware.

## Roadmap

1. **Framework + AVR (ATmega328P).** Device model, address spaces,
   scheduler with exact timing, AVR5 core, interrupt vector controller,
   GPIO, Timer0/1/2, USART, SPI, TWI, ADC, watchdog, the DAP adapter
   for hxide, pin, UART and I2C wires, BME280 and LED models, stimulus
   files. Done when unmodified Arduino sketches (`Blink`, `Serial`,
   `Wire` reading a BME280, `tone()` on a buzzer) run and single-step in
   hxide. `hxemu.hxproj`, the `ci/` fetch scripts for hxide, hxci,
   hxui and hxmix, and CI from the start. A first `hxemu` window
   (board, LEDs, console, registers) and the audio wire with a buzzer
   sink.
2. **Second family early: Cortex-M0 (ARMv6-M)** on an STM32F0 or
   RP2040, with NVIC, SysTick, and the SVD generator. Done when the
   *same* BME280 model works unchanged behind STM32 I2C. This is the
   test of the abstractions, and it comes before they harden.
3. **ARMv7-M / v7E-M** (M3, M4, M7 with FPU), RCC clock tree, DMA,
   STM32H745 dual core, SAI, DAC and a codec model. Done when the
   MicrogarbageOS board image boots and its audio plays through hxmix.
4. **CMSIS-DAP and CoreSight**, USB/IP export, then the bridge dongle.
   Done when Keil µVision flashes, halts and steps an emulated board.
5. **RISC-V** (CH32V003, GD32VF103), using MicrogarbageOS's RV32
   interpreter as the reference.
6. Snapshots and reverse debugging, VCD, external-model protocol, more
   device models.

## Prior art

Studied for ideas only. Each one's licence is different from CC0, so
no code is taken from any of them.

- **MAME**: device tree, address spaces, machine configs, and a
  scheduler across multiple CPUs. This is the model for the framework's
  structure. Its machine configs are C++, where ours are data.
- **Renode** (Antmicro): the closest existing tool. It has peripheral
  and sensor models, multi-node simulation, GDB and test scripting. It
  is written in C#/.NET and is heavy, and its peripheral depth varies
  by part. It has no CMSIS-DAP front end.
- **simavr**: AVR peripheral modelling, a GDB stub and VCD output. It
  is AVR-only, with peripheral-to-device coupling.
- **QEMU / Unicorn**: fast CPU emulation, thin microcontroller
  peripherals.
- **Wokwi**: good device models, browser-based, closed source.
- **Keil µVision simulator**: what Keil users know. Its peripheral
  coverage is limited, and that gap is what this project targets.

## Open questions

- Which MicrogarbageOS pieces hxemu wants from its release: hxFAT (to
  format and check SD-card images; the dev kit's library and headers
  may already be enough) and the `vm.cfg` parser (it currently lives
  in an example host, not the library, so either it moves into the
  library or hxemu has its own).- How to distribute SVD/ATDF-derived tables given vendor licence terms:
  ship generated files, or generate at build time from the user's copy?
- Granularity of the external-model protocol: per transaction (simple,
  slow) or per batch with timestamps (fast, more complex).
- Whether to model AVR debug links (debugWIRE, UPDI) so Microchip
  Studio and MPLAB X can attach, or leave AVR to GDB.
- Instruction-cache and flash-accelerator timing (ART on STM32): how
  much to model in "approximate" mode before it stops being worth it.
