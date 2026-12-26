#!/usr/bin/env bash
# Build the custom SAMW25 firmware (flash-resident, app @0x2000, after the bootloader).
set -e
cd "$(dirname "$0")"
VEND=vendor/WiFi101/src
OUT=build
ORIGIN=${1:-0x00002000}          # flash run/link address
rm -rf "$OUT"; mkdir -p "$OUT"

# Generate linker script with the requested FLASH origin.
sed "s/@ORIGIN@/$ORIGIN/" app/flash.ld.in > "$OUT/link.ld"

CC=arm-none-eabi-gcc
CFLAGS="-mcpu=cortex-m0plus -mthumb -Os -g -ffreestanding -fno-common \
 -ffunction-sections -fdata-sections -Wall -Wno-unused \
 -DCONF_WINC_USE_SPI \
 -I$VEND -I$VEND/driver/source -I$VEND/socket/source -I$VEND/spi_flash/source \
 -Iapp ${EXTRA:-}"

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
 app/scanlog.c
 app/endpoints.c
 app/dpname.c
 app/otapw.c
 app/linkcheck.c
 app/wifi_join.c
 app/wifilog.c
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
  $CC $CFLAGS -c "$s" -o "$o"
  OBJS="$OBJS $o"
done

$CC $CFLAGS -nostartfiles -Wl,--gc-sections -Wl,--allow-multiple-definition \
  -Wl,-Map,"$OUT/fw.map" -T "$OUT/link.ld" $OBJS -o "$OUT/fw.elf"

arm-none-eabi-objcopy -O binary "$OUT/fw.elf" "$OUT/fw.bin"
echo "=== ORIGIN=$ORIGIN size ==="; arm-none-eabi-size "$OUT/fw.elf"
echo "=== layout symbols ==="
arm-none-eabi-nm "$OUT/fw.elf" | grep -iE '__data_(load|start|end)|__bss_(start|end)|__stack_top|Reset_Handler' | sort
echo "bin bytes: $(wc -c < "$OUT/fw.bin")"
