#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define USB_RCP_EVENT_COUNT 12
#define USB_RCP_RECOVERY_LIMIT 3U
#define USB_RCP_RECOVERY_WINDOW_SECONDS 86400
#define USB_RCP_RESTART_GRACE_SECONDS 900U
typedef struct {
    uint64_t uptime_ms, last_uptime_ms;
    uint32_t count;
    int code;
    char reason[40];
} usb_rcp_event_t;
typedef struct {
    bool valid;
    uint64_t uptime_ms;
    int code;
    char reason[40];
} usb_rcp_fault_t;
typedef struct {
    bool ready, fault, halted, observe_only;
    usb_rcp_fault_t first_fault, halt_reason;
    uint32_t rx_bytes, tx_bytes, rx_peak, rx_overflows, usb_errors, disconnects;
    uint32_t tx_failures, tx_max_us, hdlc_errors, recoveries, recovery_attempts, rcp_restorations;
    uint32_t recovery_episodes, recovery_window_episodes, rcp_window_restorations;
    uint32_t recovery_limit, recovery_window_seconds;
    uint64_t restart_due_uptime_ms;
    uint32_t event_count;
    usb_rcp_event_t events[USB_RCP_EVENT_COUNT];
} usb_rcp_stats_t;

esp_err_t usb_rcp_start(void);
esp_err_t usb_rcp_wait_ready(void);
void usb_rcp_recover(void);
esp_err_t usb_rcp_transport_rx(void *buffer, size_t length, size_t *received);
esp_err_t usb_rcp_transport_tx(const void *buffer, size_t length);
void usb_rcp_note_hdlc_error(int error);
void usb_rcp_before_rcp_restore(void);
typedef struct {
    bool ready, fault;
} usb_rcp_link_state_t;
usb_rcp_link_state_t usb_rcp_get_link_state(void);
void usb_rcp_get_stats(usb_rcp_stats_t *out);
void usb_rcp_set_observe_only(bool enabled);
/* Called only by the independent health task, once per sample. */
typedef enum {
    USB_RCP_UNHEALTHY = 0,
    USB_RCP_HEALTHY = 1,
    USB_RCP_HEALTH_UNKNOWN = 2,
} usb_rcp_health_t;
void usb_rcp_supervise(usb_rcp_health_t health);
void usb_rcp_halt(const char *reason, esp_err_t code) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif
