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
FLAGS="--target=avr -mmcu=atmega328p -Os -std=c11 -Wall -Wextra -ffreestanding -fno-builtin -nostdlib"
mkdir -p fw/build tests/fw

"$CC" $FLAGS -c fw/crt0.S -o fw/build/crt0.o
names=()
for src in fw/*.c; do
    name=$(basename "$src" .c)
    "$CC" $FLAGS -c "$src" -o "fw/build/$name.o"
    "$CC" $FLAGS -fuse-ld=lld -Wl,-T,fw/avr5.ld -Wl,--gc-sections -Wl,-e,__vectors fw/build/crt0.o "fw/build/$name.o" -o "fw/build/$name.elf"
    python3 -I tools/elf2hex.py "fw/build/$name.elf" > "tests/fw/$name.hex"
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
echo "built: ${names[*]}"
