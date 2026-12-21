#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp"/{freertos,usb}
for h in sdkconfig esp_err esp_check esp_intr_alloc esp_log esp_timer esp_system esp_openthread_transport freertos/FreeRTOS freertos/stream_buffer freertos/task usb/cdc_acm_host; do
    echo '#include "stubs.h"' > "$tmp/$h.h"
done
flags=(-D_DEFAULT_SOURCE -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I. -Itests -I"$tmp")
cc "${flags[@]}" tests/identity.c -o "$tmp/identity"
"$tmp/identity"
cc "${flags[@]}" tests/transport.c -o "$tmp/transport"
for scenario in rx tx observe observe-restore exhaust; do
    "$tmp/transport" "$scenario"
    echo "PASS  $scenario"
done
