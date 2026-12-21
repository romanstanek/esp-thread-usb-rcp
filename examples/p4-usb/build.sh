#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
case "${1-}" in
    early|rev3) variant=$1 ;;
    *) echo "Usage: examples/p4-usb/build.sh early|rev3" >&2; exit 2 ;;
esac
if [[ -n ${P4_USB_COMPONENT:-} ]]; then
    export IDF_COMPONENT_MANAGER=0
fi
src="$PWD/examples/p4-usb"
out="$PWD/build-p4-usb-direct-$variant"
idf.py -C "$src" -B "$out" -DIDF_TARGET=esp32p4 -DSDKCONFIG="$out/sdkconfig" \
    -DSDKCONFIG_DEFAULTS="$src/sdkconfig.defaults;$src/$variant.defaults" build
grep -qx '# CONFIG_USB_HOST_HUBS_SUPPORTED is not set' "$out/sdkconfig"
if [[ $variant == early ]]; then
    grep -qx 'CONFIG_ESP32P4_SELECTS_REV_LESS_V3=y' "$out/sdkconfig"
else
    grep -qx 'CONFIG_ESP32P4_REV_MIN_FULL=300' "$out/sdkconfig"
fi
echo "PASS  ESP32-P4 USB probe ($variant), direct USB port 1"
