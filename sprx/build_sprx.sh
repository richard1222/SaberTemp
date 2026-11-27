#!/bin/bash
# build_sprx.sh - build sabertemp.sprx (the Game Temps logger plugin).
#
# Route: this PSL1GHT install has no PRX build rules, so the plugin
# is compiled and linked as a base-0 shared ELF with prx.ld, then
# sprx/make_sprx.py converts it to a real PRX (type 0xFFA4, SCE
# PPURELA relocations, patched 32-bit start/stop descriptors), the
# result is structurally verified, and finally wrapped with the
# SDK's fself into the boot-loadable sabertemp.sprx.
set -e
SDK=${PS3DEV:-/opt/ps3sdk}
PPU=$SDK/ppu/bin
cd "$(dirname "$0")"
mkdir -p build

CFLAGS="-O2 -std=gnu99 -Wall -Wextra -mcpu=cell \
        -fno-asynchronous-unwind-tables -fno-exceptions \
        -I$SDK/ppu/include"

echo "== compile =="
$PPU/ppu-gcc $CFLAGS -c sabertemp.c -o build/sabertemp.o
$PPU/ppu-gcc $CFLAGS -c prx_glue.S -o build/prx_glue.o

echo "== link (shared, base 0, prx.ld) =="
$PPU/ppu-ld -shared -Bsymbolic -T prx.ld -o build/sabertemp.elf \
    build/sabertemp.o build/prx_glue.o \
    $SDK/ppu/powerpc64-ps3-elf/lib/lv2-sprx.o \
    -L$SDK/ppu/lib -llv2

echo "== undefined symbol check =="
if $PPU/ppu-nm build/sabertemp.elf | grep -q " U "; then
    $PPU/ppu-nm build/sabertemp.elf | grep " U "
    echo "BUILD FAIL: undefined symbols in the PRX link"
    exit 1
fi
echo "none"

echo "== convert to PRX =="
python3 make_sprx.py build/sabertemp.elf build/sabertemp.prx.elf

echo "== structural verify =="
python3 make_sprx.py --verify build/sabertemp.prx.elf

echo "== fself wrap =="
$SDK/bin/fself build/sabertemp.prx.elf build/sabertemp.sprx
ls -l build/sabertemp.sprx
sha256sum build/sabertemp.sprx
head -c 4 build/sabertemp.sprx | od -c | head -1
