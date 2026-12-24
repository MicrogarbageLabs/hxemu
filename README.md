# hxemu

A peripheral-level microcontroller emulator: a CPU core, the chip's real
memory map, peripheral models whose registers behave like the silicon,
and models of the parts on the board (sensors, flash, displays, buttons)
wired to them. Unmodified firmware runs against those models, with
scripted faults, and is debugged from the IDE you already use over GDB
or an emulated CMSIS-DAP probe.

Pluggable CPU cores in the style of MAME: AVR first (ATmega328P), then
Cortex-M (M0 through M7) and RISC-V.

**Status: design only.** See [docs/design.md](docs/design.md).

Builds with [hxide](https://github.com/MicrogarbageLabs/hxide) from
`hxemu.hxproj`. Other Microgarbage tools (hxide, hxci, the MicrogarbageOS
dev kit) come from their release packages, at pinned versions.

Public domain ([CC0](LICENSE)), no warranty, and no third-party or
vendored code. A sibling project of
[MicrogarbageOS](https://github.com/MicrogarbageLabs/MicrogarbageOS).
