#!/usr/bin/env bash
# Fetch the ATWINC1500 host driver (Arduino WiFi101) into vendor/.
# The build expects it at vendor/WiFi101/src (see build.sh VEND).
set -e
cd "$(dirname "$0")/.."
mkdir -p vendor
if [ ! -d vendor/WiFi101/src ]; then
	git clone --depth 1 https://github.com/arduino-libraries/WiFi101 vendor/WiFi101
fi
echo "ATWINC host driver ready at vendor/WiFi101/src"
