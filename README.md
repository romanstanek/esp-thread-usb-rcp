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

Enable `CONFIG_OPENTHREAD_RADIO_SPINEL_CUSTOM`. Disable
`CONFIG_OPENTHREAD_RX_ON_WHEN_IDLE` for the MG24 profile. Reserve a USB
host port for the adapter and a separate UART for console output.
Defaults are VID 303a, PID 831a, interface 0, 460800 baud, 8N1, with
DTR and RTS asserted. Verify the actual device before overriding these
values in menuconfig. USB identification alone cannot confirm Thread firmware.

Initialize once from the radio owner task, before starting OpenThread.

```c
#include "esp_openthread.h"
#include "usb_rcp_transport.h"

esp_err_t prepare_usb_radio(esp_openthread_config_t *config)
{
    esp_err_t err = usb_rcp_start();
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

On transport failure the callbacks return ESP_FAIL. Recovery requires an
explicit call to `usb_rcp_recover()` from the serialized radio owner and
subsequent Spinel restoration by the host. Reopening CDC alone does not
restore radio state. Five retries use delays of 1, 2, 4, 8 and 12 seconds.
Repeated failures or observe-only mode can park the calling task.
Only opt into `usb_rcp_supervise()` if your application permits a host
restart after sustained loss of health. See [the API](usb_rcp_transport.h).

## Tests

Run `tests/run.sh` with Bash and a C compiler supporting ASan and UBSan.
These tests use simulated USB callbacks and time. They cover identity,
I/O failure, recovery limits, observation mode and retry exhaustion.
Physical radio and network qualification belong to the consuming firmware.

## License

[MIT](LICENSE). ESP-IDF, OpenThread and USB driver dependencies retain
their respective licenses.

The [standalone P4 USB probe](examples/p4-usb/) checks USB discovery
without starting Thread or Ethernet.
