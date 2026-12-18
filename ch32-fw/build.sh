#!/bin/bash
# Usage: ./build.sh <name> [extra compiler flags]   (compiles <name>.c -> build/<name>.bin for CH32V203C8T6)
#   ./build.sh probe          ./build.sh wave -DFW_FAST
set -e
N=$1; shift; EXTRA="$@"
HERE="$(cd "$(dirname "$0")" && pwd)"
FUN="$HERE/../tools/ch32fun/ch32fun"
TC="$HERE/../tools/pio-home/packages/toolchain-riscv32-esp/bin/riscv32-esp-elf"   # GCC 15 from the pioarduino install
ARCH="-march=rv32imac_zicsr_zifencei -mabi=ilp32 -DCH32V20x=1 -DCH32V20x_D6"
LD="$HERE/build/ch32v203c8.ld"
"$TC-gcc" -E -P -x c -DTARGET_MCU=CH32V203 -DMCU_PACKAGE=1 -DTARGET_MCU_LD=2 "$FUN/ch32fun.ld" > "$LD"
"$TC-gcc" -o "$HERE/build/$N.elf" "$FUN/ch32fun.c" "$HERE/$N.c" \
  -g -Os -flto -ffunction-sections -fdata-sections -fmessage-length=0 -msmall-data-limit=8 \
  $ARCH $EXTRA -static-libgcc -I"$FUN/../extralibs" -I"$FUN" -I"$HERE" -nostdlib -Wall \
  -T "$LD" -Wl,--gc-sections -Wl,-Map="$HERE/build/$N.map" -lgcc
"$TC-objcopy" -O binary "$HERE/build/$N.elf" "$HERE/build/$N.bin"
"$TC-size" "$HERE/build/$N.elf"
