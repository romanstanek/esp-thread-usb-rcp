#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 2
#define ESP_ERR_INVALID_STATE 3
#define ESP_ERR_INVALID_ARG 4
#define ESP_ERR_TIMEOUT 5
#define ESP_ERR_NOT_FOUND 6
#define ESP_INTR_FLAG_LEVEL1 1
#define ESP_LOGE(tag, ...) ((void)(tag))
#define ESP_LOGW(tag, ...) ((void)(tag))
#define ESP_LOGI(tag, ...) ((void)(tag))
#define ESP_ERROR_CHECK(x) do { assert((x) == ESP_OK); } while (0)
#define ESP_RETURN_ON_FALSE(x, e, ...) do { if (!(x)) return (e); } while (0)
#define ESP_RETURN_ON_ERROR(x, ...) do { esp_err_t e_=(x); if(e_) return e_; } while(0)
#define CONFIG_P4_ZBT2_USB_VID 0x303a
#define CONFIG_P4_ZBT2_USB_PID 0x831a
#define CONFIG_P4_ZBT2_CDC_INTERFACE 0
#define CONFIG_P4_ZBT2_BAUDRATE 460800
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
#define portMAX_DELAY UINT32_MAX
#define tskNO_AFFINITY -1
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
void portENTER_CRITICAL(portMUX_TYPE *lock);
void portEXIT_CRITICAL(portMUX_TYPE *lock);
typedef void *StreamBufferHandle_t;
StreamBufferHandle_t xStreamBufferCreate(size_t, size_t);
size_t xStreamBufferSend(StreamBufferHandle_t, const void *, size_t, unsigned);
size_t xStreamBufferReceive(StreamBufferHandle_t, void *, size_t, unsigned);
size_t xStreamBufferBytesAvailable(StreamBufferHandle_t);
int xStreamBufferReset(StreamBufferHandle_t);
int xTaskCreate(void (*)(void *), const char *, unsigned, void *, unsigned, void *);
void vTaskDelay(unsigned);
int64_t esp_timer_get_time(void);
void esp_restart(void);
void esp_openthread_transport_notify_host_rx(void);
typedef struct { int intr_flags; } usb_host_config_t;
#define USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS 1
int usb_host_install(const usb_host_config_t *);
int usb_host_lib_handle_events(unsigned, uint32_t *);
int usb_host_device_free_all(void);
typedef void *cdc_acm_dev_hdl_t;
enum { CDC_ACM_HOST_DEVICE_DISCONNECTED, CDC_ACM_HOST_ERROR };
typedef struct { int type; union {int error;} data; } cdc_acm_host_dev_event_data_t;
typedef struct {size_t driver_task_stack_size; unsigned driver_task_priority; int xCoreID;} cdc_acm_host_driver_config_t;
typedef struct {
    unsigned connection_timeout_ms; size_t out_buffer_size, in_buffer_size;
    void (*event_cb)(const cdc_acm_host_dev_event_data_t *, void *);
    bool (*data_cb)(const uint8_t *, size_t, void *);
} cdc_acm_host_device_config_t;
typedef struct {unsigned dwDTERate; int bCharFormat, bParityType, bDataBits;} cdc_acm_line_coding_t;
int cdc_acm_host_install(const cdc_acm_host_driver_config_t *);
int cdc_acm_host_open(int, int, int, const cdc_acm_host_device_config_t *, cdc_acm_dev_hdl_t *);
int cdc_acm_host_close(cdc_acm_dev_hdl_t);
int cdc_acm_host_line_coding_set(cdc_acm_dev_hdl_t, const cdc_acm_line_coding_t *);
int cdc_acm_host_set_control_line_state(cdc_acm_dev_hdl_t, bool, bool);
int cdc_acm_host_data_tx_blocking(cdc_acm_dev_hdl_t, const void *, size_t, unsigned);
