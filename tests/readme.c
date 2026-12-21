/* Compile the README's integration examples against a minimal host model. */
#include <assert.h>
#include "stubs.h"
#include "usb_rcp_transport.h"

typedef struct { size_t max_fds; } esp_vfs_eventfd_config_t;
typedef struct {
    esp_err_t (*transport_tx)(const void *, size_t);
    esp_err_t (*transport_rx)(void *, size_t, size_t *);
    uint32_t bus_speed;
} esp_openthread_transport_config_t;
enum { RADIO_MODE_TRANSPORT = 1 };
typedef struct {
    struct {
        struct {
            int radio_mode;
            esp_openthread_transport_config_t radio_transport_config;
        } radio_config;
    } platform_config;
} esp_openthread_config_t;

static int registrations, starts, waits;
static esp_err_t registration_result;

esp_err_t esp_vfs_eventfd_register(const esp_vfs_eventfd_config_t *config)
{
    assert(starts == 0 && waits == 0);
    assert(config->max_fds == (CONFIG_OPENTHREAD_RADIO_TREL ? 5 : 4));
    registrations++;
    return registration_result;
}

esp_err_t usb_rcp_start(void)
{
    assert(registrations == 1 && registration_result == ESP_OK);
    starts++;
    return ESP_OK;
}

esp_err_t usb_rcp_wait_ready(void)
{
    assert(starts == 1);
    waits++;
    return ESP_OK;
}

esp_err_t usb_rcp_transport_tx(const void *buf, size_t len)
{
    (void)buf;
    (void)len;
    return ESP_FAIL;
}

esp_err_t usb_rcp_transport_rx(void *buf, size_t len, size_t *received)
{
    (void)buf;
    (void)len;
    *received = 0;
    return ESP_ERR_TIMEOUT;
}

void usb_rcp_get_stats(usb_rcp_stats_t *out)
{
    *out = (usb_rcp_stats_t){.event_count = USB_RCP_EVENT_COUNT + 1};
    for (unsigned i = 0; i < out->event_count; ++i) {
        usb_rcp_event_t *event = &out->events[i % USB_RCP_EVENT_COUNT];
        snprintf(event->reason, sizeof(event->reason), "entry%u", i);
        event->count = 1;
    }
}

#include "readme.inc"

int main(void)
{
    esp_openthread_config_t config = {0};
    registration_result = ESP_ERR_NO_MEM;
    assert(prepare_usb_radio(&config) == ESP_ERR_NO_MEM);
    assert(registrations == 1 && !starts && !waits);

    registrations = 0;
    registration_result = ESP_OK;
    assert(prepare_usb_radio(&config) == ESP_OK);
    assert(registrations == 1 && starts == 1 && waits == 1);
    assert(config.platform_config.radio_config.radio_mode == RADIO_MODE_TRANSPORT);
    esp_openthread_transport_config_t radio = config.platform_config.radio_config.radio_transport_config;
    assert(radio.transport_tx == usb_rcp_transport_tx && radio.transport_rx == usb_rcp_transport_rx);
    assert(radio.bus_speed == 460800);
    print_usb_events();
    return 0;
}
