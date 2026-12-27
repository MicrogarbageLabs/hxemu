#!/usr/bin/env bash
# fw/build.sh -- the test firmware for the ATmega328P, with clang and lld
# (--target=avr; no avr-gcc or avr-libc: fw/crt0.S, fw/avr5.ld and fw/m328p.h
# stand in). Each fw/*.c becomes fw/build/NAME.elf, tests/fw/NAME.hex, and a
# string in tests/fw_images.h, which the tests include. The outputs are
# committed, so building hxemu and its tests doesn't need an AVR compiler.
#
# CC picks the compiler (default clang; it must have the AVR target).
set -euo pipefail
cd "$(dirname "$0")/.."

CC=${CC:-clang}
FLAGS="--target=avr -mmcu=atmega328p -Os -g -ffile-prefix-map=$PWD=. -std=c11 -Wall -Wextra -ffreestanding -fno-builtin -nostdlib"
mkdir -p fw/build tests/fw

"$CC" $FLAGS -c fw/crt0.S -o fw/build/crt0.o
names=()
for src in fw/*.c; do
    name=$(basename "$src" .c)
    "$CC" $FLAGS -c "$src" -o "fw/build/$name.o"
    "$CC" $FLAGS -fuse-ld=lld -Wl,-T,fw/avr5.ld -Wl,--gc-sections -Wl,-e,__vectors fw/build/crt0.o "fw/build/$name.o" -o "fw/build/$name.elf"
    python3 -I tools/elf2hex.py "fw/build/$name.elf" > "tests/fw/$name.hex"
    cp "fw/build/$name.elf" "tests/fw/$name.elf"   # with DWARF (relative paths), for hxemu-dap
    names+=("$name")
done

{
    echo "/* tests/fw_images.h -- written by fw/build.sh from the fw/ sources: the test firmware as Intel HEX. */"
    for name in "${names[@]}"; do
        printf 'static const char fw_%s_hex[] =\n' "$name"
        sed 's/.*/    "&\\n"/' "tests/fw/$name.hex"
        echo "    ;"
    done
} > tests/fw_images.h
# tick.elf and hello.elf with their debug information, for the debugger's tests
python3 -I - fw/build/tick.elf fw/build/hello.elf > tests/fw_debug.h <<'PY'
import os, sys
print("/* tests/fw_debug.h -- written by fw/build.sh: test firmware ELFs, with their DWARF. */")
for path in sys.argv[1:]:
    data = open(path, "rb").read()
    name = os.path.basename(path).replace(".", "_")
    print("static const unsigned char fw_%s[%d] = {" % (name, len(data)))
    for i in range(0, len(data), 16):
        print("    " + ", ".join("0x%02X" % b for b in data[i:i + 16]) + ",")
    print("};")
PY
# the stand-in bootloader, at the boot section (byte 0x7E00), into the test Arduino core
boot_dir=tests/arduino/packages/arduino/hardware/avr/1.8.6/bootloaders/standin
mkdir -p "$boot_dir"
"$CC" $FLAGS -c fw/boot/boot.S -o fw/build/boot.o
"$CC" $FLAGS -fuse-ld=lld -Wl,-T,fw/boot/boot.ld fw/build/boot.o -o fw/build/boot.elf
python3 -I tools/elf2hex.py fw/build/boot.elf > "$boot_dir/boot_atmega328p.hex"
# where sleep_cpu() is, for the debugger test that stops inside it (inlined into main)
echo "#define FW_SLEEP_LINE $(grep -n 'void sleep_cpu' fw/m328p.h | cut -d: -f1)" >> tests/fw_debug.h
echo "built: ${names[*]}"
