#!/usr/bin/env bash
# Build the custom SAMW25 firmware (app @0x2000 after the bootloader, or in the second slot).
set -e
cd "$(dirname "$0")"
VEND=vendor/WiFi101/src
OUT=build
python3 "$(dirname "$0")/tools/mkpages.py"   # app/www -> app/pages.h (gzip)
rm -rf "$OUT"; mkdir -p "$OUT"

CC=arm-none-eabi-gcc
# --specs=nano.specs: newlib's nano profile (libg_nano.a) — the same string/memory
# functions in smaller bodies. The image links no stdio, malloc or locale, so
# nothing the nano profile leaves out is referenced.
CFLAGS="-mcpu=cortex-m0plus -mthumb -Os -g -ffreestanding -fno-common \
 --specs=nano.specs \
 -ffunction-sections -fdata-sections -Wall -Wno-unused \
 -DCONF_WINC_USE_SPI \
 -I$VEND -I$VEND/driver/source -I$VEND/socket/source -I$VEND/spi_flash/source \
 -Iapp ${EXTRA:-}"   # EXTRA=-DNO_RESEARCH: without probe and listen (fits 95 KiB slots of an old bootloader)

SRCS="
 app/startup.c
 app/main.c
 app/nm_bsp.c
 app/nm_bus_wrapper.c
 app/nvm.c
 app/cfg.c
 app/portal.c
 app/esphome_api.c
 app/wdt.c
 app/stove.c
 app/stove_link.c
 app/led.c
 app/dpinfo.c
 app/ota.c
 app/slot.c
 app/sha256.c
 app/scanlog.c app/pagebuf.c app/textlog.c app/probe.c app/auth.c
 app/noise.c app/monocypher.c app/apikey.c
 app/dpname.c
 app/otapw.c
 app/linkcheck.c
 app/srvcheck.c
 app/wifi_join.c
 app/wifilog.c app/wififind.c
 app/winc_socket.c
 $VEND/common/source/nm_common.c
 $VEND/driver/source/nmasic.c
 $VEND/driver/source/nmbus.c
 $VEND/driver/source/nmspi.c
 $VEND/driver/source/nmdrv.c
 $VEND/driver/source/m2m_hif.c
 $VEND/driver/source/m2m_wifi.c
 $VEND/spi_flash/source/spi_flash.c
"

OBJS=""
for s in $SRCS; do
  o="$OUT/$(echo "$s" | tr /. _).o"
  # link-time optimisation for every file (about 2.7 KB); the RAM sections the
  # bootloader and the debug tools use (.noinit, .wifilog, mailbox) are fixed in the linker script
  $CC $CFLAGS -flto -c "$s" -o "$o"
  OBJS="$OBJS $o"
done

# The same objects linked for both slots; mkota.py packs BOOT0's image and the differences.
link() {   # address, name
  sed "s/@ORIGIN@/$1/" app/flash.ld.in > "$OUT/$2.ld"
  $CC $CFLAGS -flto -nostartfiles -Wl,--gc-sections -Wl,--allow-multiple-definition \
    -Wl,-Map,"$OUT/$2.map" -T "$OUT/$2.ld" $OBJS -o "$OUT/$2.elf"
  arm-none-eabi-objcopy -O binary "$OUT/$2.elf" "$OUT/$2.bin"
}
link 0x00002000 fw
link 0x0001F000 fw_b
mv "$OUT/fw.bin" "$OUT/fw_a.bin"

arm-none-eabi-size "$OUT/fw.elf"
echo "=== layout symbols ==="
arm-none-eabi-nm "$OUT/fw.elf" | grep -iE '__data_(load|start|end)|__bss_(start|end)|__stack_top|Reset_Handler' | sort
python3 tools/mkota.py "$OUT/fw_a.bin" "$OUT/fw_b.bin" "$OUT/fw.bin"
