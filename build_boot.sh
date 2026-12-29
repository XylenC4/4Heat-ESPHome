#!/usr/bin/env bash
# Build the bootloader (flash @0x0000) with OTA-apply.
set -e
cd "$(dirname "$0")"
OUT=build
mkdir -p "$OUT" images
CC=arm-none-eabi-gcc
CFLAGS="-mcpu=cortex-m0plus -mthumb -Os -g -ffreestanding -fno-common \
 -ffunction-sections -fdata-sections -Wall -Iapp -DBOOTLOADER"
SRCS="boot/boot.c app/cfg.c app/nvm.c app/slot.c"
OBJS=""
for s in $SRCS; do
  o="$OUT/boot_$(echo "$s" | tr /. _).o"
  $CC $CFLAGS -c "$s" -o "$o"; OBJS="$OBJS $o"
done
$CC $CFLAGS -nostartfiles -Wl,--gc-sections -Wl,--allow-multiple-definition \
  -Wl,-Map,"$OUT/boot.map" -T boot/boot.ld $OBJS -o "$OUT/boot.elf"
arm-none-eabi-objcopy -O binary "$OUT/boot.elf" "$OUT/boot.bin"
cp "$OUT/boot.bin" images/boot.bin
echo "=== bootloader size ==="; arm-none-eabi-size "$OUT/boot.elf"
echo "boot.bin bytes: $(wc -c < "$OUT/boot.bin")"
