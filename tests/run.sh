#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp"/{freertos,usb}
for h in sdkconfig esp_err esp_check esp_intr_alloc esp_log esp_timer esp_system esp_openthread esp_openthread_transport esp_vfs_eventfd freertos/FreeRTOS freertos/stream_buffer freertos/task usb/cdc_acm_host; do
    echo '#include "stubs.h"' > "$tmp/$h.h"
done

flags=(-D_DEFAULT_SOURCE -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I. -Itests -I"$tmp")
# Exercise the published C snippets directly so the example cannot drift.
awk '/^```c$/ {show=1; next} /^```$/ {show=0} show' README.md > "$tmp/readme.inc"
for trel in 0 1; do
    cc "${flags[@]}" -DCONFIG_OPENTHREAD_RADIO_TREL="$trel" tests/readme.c -o "$tmp/readme"
    "$tmp/readme" > "$tmp/events"
    # Thirteen insertions leave entries 1 through 12, oldest first.
    awk '$1 != ("entry" NR) {exit 1} END {if (NR != 12) exit 1}' "$tmp/events"
    echo "PASS  README examples (TREL=$trel)"
done

cc "${flags[@]}" tests/identity.c -o "$tmp/identity"
"$tmp/identity"
cc "${flags[@]}" tests/transport.c -o "$tmp/transport"
for scenario in rx tx observe observe-restore exhaust startup-race reopen-race after-ready events; do
    "$tmp/transport" "$scenario"
    echo "PASS  $scenario"
done
