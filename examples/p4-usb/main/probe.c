// Enumerate only. No interface claims, serial control requests or radio commands.
#include <stdio.h>
#include "zbt2.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb/usb_host.h"

static usb_host_client_handle_t client;

static void inspect(const usb_host_client_event_msg_t *event, void *arg)
{
    if (event->event != USB_HOST_CLIENT_EVENT_NEW_DEV) return;
    usb_device_handle_t dev;
    esp_err_t err = usb_host_device_open(client, event->new_dev.address, &dev);
    if (err != ESP_OK) {
        printf("usb open=%s\n", esp_err_to_name(err));
        return;
    }
    const usb_device_desc_t *id;
    const usb_config_desc_t *config;
    err = usb_host_get_device_descriptor(dev, &id);
    if (err == ESP_OK) {
        printf("usb address=%u vid=%04x pid=%04x class=%02x\n",
               event->new_dev.address, id->idVendor, id->idProduct, id->bDeviceClass);
        usb_device_info_t info;
        if (usb_host_device_info(dev, &info) == ESP_OK && info.str_desc_product) {
            const usb_str_desc_t *product = info.str_desc_product;
            printf("zbt2_candidate=%d\n", zbt2_candidate(id->idVendor, id->idProduct,
                                                       (const uint8_t *)product, product->bLength));
        } else {
            puts("zbt2_candidate=unknown");
        }
        err = usb_host_get_active_config_descriptor(dev, &config);
    }
    if (err == ESP_OK) {
        const uint8_t *p = (const uint8_t *)config;
        size_t remaining = config->wTotalLength;
        while (remaining >= 2 && p[0] >= 2 && p[0] <= remaining) {
            if (p[1] == USB_B_DESCRIPTOR_TYPE_INTERFACE && p[0] >= sizeof(usb_intf_desc_t))
                printf("interface=%u alt=%u endpoints=%u class=%02x subclass=%02x protocol=%02x\n",
                       p[2], p[3], p[4], p[5], p[6], p[7]);
            remaining -= p[0];
            p += p[0];
        }
        if (remaining) puts("usb malformed descriptor");
    } else {
        printf("usb descriptor=%s\n", esp_err_to_name(err));
    }
    ESP_ERROR_CHECK_WITHOUT_ABORT(usb_host_device_close(client, dev));
}

static void daemon_task(void *arg)
{
    for (;;) {
        uint32_t flags;
        ESP_ERROR_CHECK(usb_host_lib_handle_events(portMAX_DELAY, &flags));
    }
}

void app_main(void)
{
    const usb_host_config_t host = {.intr_flags = ESP_INTR_FLAG_LEVEL1};
    ESP_ERROR_CHECK(usb_host_install(&host));
    const usb_host_client_config_t cfg = {
        .max_num_event_msg = 12,
        .async = {.client_event_callback = inspect},
    };
    ESP_ERROR_CHECK(usb_host_client_register(&cfg, &client));
    ESP_ERROR_CHECK(xTaskCreate(daemon_task, "usb_events", 4096, NULL, 5, NULL) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
    puts("P4 USB descriptor probe ready");
    for (;;) ESP_ERROR_CHECK(usb_host_client_handle_events(client, portMAX_DELAY));
}
