# ESP Thread USB RCP

An experimental ESP-IDF component for connecting an ESP32-P4 or ESP32-S3
USB host to a Thread radio over CDC-ACM. The first profile targets a
Home Assistant Connect ZBT-2 with OpenThread RCP firmware. The radio and
its USB bridge must already be programmed.

ESP-IDF's custom Spinel interface handles HDLC and Spinel framing. This
component supplies the byte stream, fault counters and bounded CDC reopen
logic. It has no Ethernet, network provisioning or border-router archive
dependency. No radio firmware or SDK sources are included.

## Integration

Use the tested ESP-IDF 6.2 beta custom transport API. In your application's
`main/idf_component.yml`, pin the component to the full Git commit you
have tested.

```yaml
dependencies:
  esp_thread_usb_rcp:
    git: https://github.com/romanstanek/esp-thread-usb-rcp.git
    version: "<40-character commit>"
```

Enable `CONFIG_OPENTHREAD_ENABLED` and `CONFIG_OPENTHREAD_RADIO_SPINEL_CUSTOM`. Disable
`CONFIG_OPENTHREAD_RX_ON_WHEN_IDLE` for the MG24 profile. Reserve a USB
host port for the adapter and a separate UART for console output.
Defaults are VID 303a, PID 831a, interface 0, 460800 baud, 8N1, with
DTR and RTS asserted. Verify the actual device before overriding these
values in menuconfig. USB identification alone cannot confirm Thread firmware.

### Reserve event descriptors before startup

Custom Spinel needs **one additional eventfd** for RX notifications. The
ESP-IDF 6.2 beta basic Thread border router uses three for the network
interface, task queue and border-router discovery. Reserve **four** with
custom Spinel, or **five** with TREL as well. Include any other eventfds
used by your application. An undersized pool can prevent OpenThread from
starting even after CDC setup succeeds.

Register the eventfd VFS once. If the application already calls
`esp_vfs_eventfd_register()`, update its existing budget and omit the
registration block below. Keep any existing allowances for other services.
The application owns the pool. The SDK opens the custom Spinel descriptor.

The following example assumes the basic border-router profile and no
previous registration. Call it from the radio owner task once, after
normal platform initialization and before `esp_openthread_start()`.
Pass an otherwise initialized host configuration.

```c
#include "esp_openthread.h"
#include "esp_vfs_eventfd.h"
#include "usb_rcp_transport.h"

esp_err_t prepare_usb_radio(esp_openthread_config_t *config)
{
    esp_vfs_eventfd_config_t eventfds = {.max_fds = 4};
#if CONFIG_OPENTHREAD_RADIO_TREL
    eventfds.max_fds++;
#endif
    esp_err_t err = esp_vfs_eventfd_register(&eventfds);
    if (err != ESP_OK) return err;

    err = usb_rcp_start();
    if (err != ESP_OK) return err;
    err = usb_rcp_wait_ready();
    if (err != ESP_OK) return err;
    config->platform_config.radio_config.radio_mode = RADIO_MODE_TRANSPORT;
    config->platform_config.radio_config.radio_transport_config =
        (esp_openthread_transport_config_t) {
            .transport_tx = usb_rcp_transport_tx,
            .transport_rx = usb_rcp_transport_rx,
            .bus_speed = CONFIG_P4_ZBT2_BAUDRATE,
        };
    return ESP_OK;
}
```

Initial discovery waits indefinitely. A missing radio must not block a
system task needed for diagnostics. The driver owns the USB host for the
life of the process. Do not start it twice.

### Link state and recovery

The radio owner publishes readiness under the same short lock that CDC
callbacks use to latch a fault. A disconnect before publication fails
that setup attempt. The owner closes the handle, resets the stream and
retries according to the current startup or recovery policy. A disconnect
after publication immediately clears readiness. Both
`usb_rcp_get_link_state()` and `usb_rcp_get_stats()` sample `ready` and
`fault` together. Neither snapshot guarantees that later I/O will succeed.

On transport failure the callbacks return ESP_FAIL. Recovery requires an
explicit call to `usb_rcp_recover()` from the serialized radio owner and
subsequent Spinel restoration by the host. Reopening CDC alone does not
restore radio state. Five retries use delays of 1, 2, 4, 8 and 12 seconds.
Repeated failures or observe-only mode can park the calling task.
Only opt into `usb_rcp_supervise()` if your application permits a host
restart after sustained loss of health. See [the API](usb_rcp_transport.h).

### Read the event history

`usb_rcp_stats_t.event_count` counts ring insertions since boot. It can
exceed the 12 retained slots. Repeated reason/code pairs update the
retained entry's `count` and `last_uptime_ms` in place. This means
insertion order can differ from most recent occurrence order.
`first_fault` and `halt_reason` survive ring rollover.

Use the bounded helpers on one snapshot. The existing stats layout and
lifetime counter are unchanged. `usb_rcp_event_at()` returns a pointer
into the caller's snapshot, or `NULL` for an out-of-range index.

```c
#include <stdio.h>
#include "usb_rcp_transport.h"

void print_usb_events(void)
{
    usb_rcp_stats_t stats;
    usb_rcp_get_stats(&stats);
    size_t retained = usb_rcp_retained_event_count(&stats);
    for (size_t i = 0; i < retained; ++i) {
        const usb_rcp_event_t *event = usb_rcp_event_at(&stats, i);
        printf("%s (%d) x%lu\n", event->reason, event->code, (unsigned long)event->count);
    }
}
```

## Tests

Run `tests/run.sh` with Bash and a C compiler supporting ASan and UBSan.
These tests use simulated USB callbacks and time. They cover identity,
I/O failure, recovery limits, observation mode and retry exhaustion.
The host tests inject disconnects immediately before and after readiness
publication and during a reopen. They check cleanup, retry counts, subsequent
I/O, ring rollover, merged events and invalid indices. The runner also
compiles the C examples above and checks registration order, error handling
and the eventfd budget with TREL disabled and enabled.
Physical radio and network qualification belong to the consuming firmware.

## Upgrading an existing application

Update the Git pin and refresh the application's dependency lock together.
No configuration migration is needed for hosts that already reserve the
custom Spinel descriptor. Existing recovery and supervision hooks remain
opt-in. Replace direct indexing by `event_count` with the snapshot helpers
above. The component does not update a radio or a running host.

Before qualifying a new pin on hardware, verify cold startup with the
radio attached, startup with late insertion and a disconnect during
recovery. Check the actual RCP version, Thread attachment and resumed
peer traffic. A successful CDC reopen alone is insufficient.

## License

[MIT](LICENSE). ESP-IDF, OpenThread and USB driver dependencies retain
their respective licenses.

The [standalone P4 USB probe](examples/p4-usb/) checks USB discovery
without starting Thread or Ethernet.
