/* USB CDC-ACM byte transport for the ESP-IDF custom Spinel host. */
#include "usb_rcp_transport.h"
#include <errno.h>
#include <stdatomic.h>
#include <string.h>
#include <unistd.h>
#include "sdkconfig.h"
#include "esp_check.h"
#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_openthread_transport.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "usb/cdc_acm_host.h"

static const char *TAG = "usb_rcp";
static StreamBufferHandle_t s_rx;
/* CDC ownership, close/open and stream reset belong exclusively to the OT task.
 * Callbacks only enqueue bytes or latch faults; HTTP only reads snapshots. */
static cdc_acm_dev_hdl_t s_device;
/* Publish readiness and latch faults under the same lock. Never hold this
 * across driver calls, stream operations, logging or the stats lock. */
static portMUX_TYPE s_link_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_fault, s_ready, s_accept_rx;
static atomic_bool s_observe_only, s_host_failed;
static atomic_int s_host_error;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
static usb_rcp_stats_t s_stats;
/* OT-task-only sliding windows. Lifetime counters remain in s_stats. */
static uint64_t s_usb_episodes[USB_RCP_RECOVERY_LIMIT];
static uint64_t s_rcp_episodes[USB_RCP_RECOVERY_LIMIT];
static unsigned s_usb_count, s_rcp_count;
/* Health-task-only watchdog state; each boot gets a fresh full grace period. */
static bool s_unhealthy;
static uint64_t s_unhealthy_since_ms, s_last_healthy_ms;

static unsigned prune_window(uint64_t *episodes, unsigned count, uint64_t now)
{
    unsigned first = 0;
    while (first < count && now - episodes[first] >= USB_RCP_RECOVERY_WINDOW_SECONDS * 1000ULL) first++;
    memmove(episodes, episodes + first, (count - first) * sizeof(*episodes));
    return count - first;
}

static void admit_episode(bool rcp)
{
    uint64_t now = esp_timer_get_time() / 1000;
    uint64_t *episodes = rcp ? s_rcp_episodes : s_usb_episodes;
    unsigned *count = rcp ? &s_rcp_count : &s_usb_count;
    portENTER_CRITICAL(&s_stats_lock);
    *count = prune_window(episodes, *count, now);
    if (*count == USB_RCP_RECOVERY_LIMIT) {
        portEXIT_CRITICAL(&s_stats_lock);
        usb_rcp_halt(rcp ? "RCP restoration episode limit" : "USB recovery episode limit", ESP_FAIL);
    }
    episodes[(*count)++] = now;
    if (rcp) {
        s_stats.rcp_restorations++;
        s_stats.rcp_window_restorations = *count;
    } else {
        s_stats.recovery_episodes++;
        s_stats.recovery_window_episodes = *count;
    }
    portEXIT_CRITICAL(&s_stats_lock);
}

#define STAT_ADD(field, amount) do { \
    portENTER_CRITICAL(&s_stats_lock); s_stats.field += (amount); \
    portEXIT_CRITICAL(&s_stats_lock); \
} while (0)

/* Immutable boot-lifetime records, independent of ring rollover/merging. */
static void remember_fault(const char *reason, int code, bool halted)
{
    portENTER_CRITICAL(&s_stats_lock);
    usb_rcp_fault_t fault = {.valid = true, .uptime_ms = esp_timer_get_time() / 1000, .code = code};
    strlcpy(fault.reason, reason, sizeof(fault.reason));
    if (!s_stats.first_fault.valid) s_stats.first_fault = fault;
    if (halted) {
        if (!s_stats.halt_reason.valid) s_stats.halt_reason = fault;
        s_stats.halted = true;
    }
    portEXIT_CRITICAL(&s_stats_lock);
}

static void record_event(const char *reason, int code)
{
    uint64_t ms = esp_timer_get_time() / 1000;
    portENTER_CRITICAL(&s_stats_lock);
    /* Merge retained reason/code pairs. Distinct pairs still roll over; the
     * immutable first_fault and halt_reason live outside this summary ring.
     * Merging loses occurrence order; use observer snapshots for sequence. */
    size_t retained = usb_rcp_retained_event_count(&s_stats);
    for (size_t i = 0; i < retained; i++) {
        usb_rcp_event_t *previous = &s_stats.events[i];
        if (previous->code == code && strcmp(previous->reason, reason) == 0) {
            previous->last_uptime_ms = ms;
            previous->count++;
            portEXIT_CRITICAL(&s_stats_lock);
            return;
        }
    }
    usb_rcp_event_t *event = &s_stats.events[s_stats.event_count % USB_RCP_EVENT_COUNT];
    event->last_uptime_ms = ms;
    event->count = 1;
    event->uptime_ms = ms;
    event->code = code;
    strlcpy(event->reason, reason, sizeof(event->reason));
    s_stats.event_count++;
    portEXIT_CRITICAL(&s_stats_lock);
}

static bool latch_fault(void)
{
    portENTER_CRITICAL(&s_link_lock);
    bool first = !s_fault;
    s_fault = true;
    s_ready = false;
    s_accept_rx = false;
    portEXIT_CRITICAL(&s_link_lock);
    return first;
}

static void fail_transport(const char *reason, int code)
{
    bool first = latch_fault();
    remember_fault(reason, code, false);
    if (first) {
        record_event(reason, code);
        ESP_LOGE(TAG, "%s code=%d; radio I/O stopped, NVS preserved", reason, code);
    }
    esp_openthread_transport_notify_host_rx();
}

static bool receive_bytes(const uint8_t *data, size_t length, void *context)
{
    (void)context;
    portENTER_CRITICAL(&s_link_lock);
    bool accept = s_accept_rx;
    portEXIT_CRITICAL(&s_link_lock);
    if (!accept) return true;
    size_t accepted = xStreamBufferSend(s_rx, data, length, 0);
    size_t occupied = xStreamBufferBytesAvailable(s_rx);
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.rx_bytes += accepted;
    if (occupied > s_stats.rx_peak) s_stats.rx_peak = occupied;
    portEXIT_CRITICAL(&s_stats_lock);
    if (accepted != length) {
        STAT_ADD(rx_overflows, 1);
        fail_transport("USB RX overflow", ENOBUFS);
    } else {
        esp_openthread_transport_notify_host_rx();
    }
    return true;
}

static void device_event(const cdc_acm_host_dev_event_data_t *event, void *context)
{
    (void)context;
    if (event->type == CDC_ACM_HOST_DEVICE_DISCONNECTED) {
        STAT_ADD(disconnects, 1);
        fail_transport("ZBT-2 disconnected", 0);
    } else if (event->type == CDC_ACM_HOST_ERROR) {
        STAT_ADD(usb_errors, 1);
        fail_transport("USB CDC error", event->data.error);
    }
}

static void usb_events(void *context)
{
    (void)context;
    for (;;) {
        uint32_t flags;
        esp_err_t err = usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (err == ESP_OK && (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS))
            err = usb_host_device_free_all();
        if (err != ESP_OK) {
            STAT_ADD(usb_errors, 1);
            atomic_store(&s_host_error, err);
            atomic_store(&s_host_failed, true);
            fail_transport("USB host event task failed", err);
            usb_rcp_halt("USB host task halted", err);
        }
    }
}

/* Close first: no driver callbacks may touch the stream while it is reset. */
static esp_err_t close_device(void)
{
    portENTER_CRITICAL(&s_link_lock);
    s_accept_rx = false;
    s_ready = false;
    portEXIT_CRITICAL(&s_link_lock);
    if (s_device) {
        esp_err_t err = cdc_acm_host_close(s_device);
        if (err != ESP_OK) return err;
        s_device = NULL;
    }
    xStreamBufferReset(s_rx);
    return ESP_OK;
}

static esp_err_t connect_once(void)
{
    const cdc_acm_host_device_config_t device = {
        .connection_timeout_ms = 1000, .out_buffer_size = 4096,
        /* Preserve prompt delivery of full endpoint packets. */
        .in_buffer_size = 0, .event_cb = device_event, .data_cb = receive_bytes,
    };
    portENTER_CRITICAL(&s_link_lock);
    if (atomic_load(&s_host_failed)) {
        portEXIT_CRITICAL(&s_link_lock);
        usb_rcp_halt("USB host unavailable", atomic_load(&s_host_error));
    }
    s_fault = false;
    s_ready = false;
    s_accept_rx = true;
    portEXIT_CRITICAL(&s_link_lock);
    esp_err_t err = cdc_acm_host_open(CONFIG_P4_ZBT2_USB_VID, CONFIG_P4_ZBT2_USB_PID,
                                    CONFIG_P4_ZBT2_CDC_INTERFACE, &device, &s_device);
    if (atomic_load(&s_host_failed)) usb_rcp_halt("USB host unavailable", atomic_load(&s_host_error));
    if (err != ESP_OK) {
        portENTER_CRITICAL(&s_link_lock);
        s_accept_rx = false;
        portEXIT_CRITICAL(&s_link_lock);
        return err;
    }
    const cdc_acm_line_coding_t coding = {
        .dwDTERate = CONFIG_P4_ZBT2_BAUDRATE, .bCharFormat = 0, .bParityType = 0, .bDataBits = 8,
    };
    err = cdc_acm_host_line_coding_set(s_device, &coding);
    if (err == ESP_OK) {
        /* Steady DTR/RTS, never reset or bootloader pulses. */
        err = cdc_acm_host_set_control_line_state(s_device, true, true);
    }
    if (err == ESP_OK) {
        /* A disconnect during setup wins. A later disconnect clears ready
         * through latch_fault(), even before the owner returns to Spinel. */
        portENTER_CRITICAL(&s_link_lock);
        if (s_fault || atomic_load(&s_host_failed)) err = ESP_FAIL;
        else s_ready = true;
        portEXIT_CRITICAL(&s_link_lock);
    }
    if (atomic_load(&s_host_failed)) usb_rcp_halt("USB host unavailable", atomic_load(&s_host_error));
    if (err != ESP_OK) {
        esp_err_t close_err = close_device();
        if (close_err != ESP_OK) usb_rcp_halt("CDC setup cleanup failed", close_err);
        record_event("CDC setup failed", err);
        return err;
    }
    record_event("USB connected", 0);
    ESP_LOGI(TAG, "USB connected at %d baud; byte transport ready", CONFIG_P4_ZBT2_BAUDRATE);
    return ESP_OK;
}

esp_err_t usb_rcp_start(void)
{
    s_rx = xStreamBufferCreate(16384, 1);
    ESP_RETURN_ON_FALSE(s_rx, ESP_ERR_NO_MEM, TAG, "RX buffer allocation failed");
    const usb_host_config_t host = {.intr_flags = ESP_INTR_FLAG_LEVEL1};
    ESP_RETURN_ON_ERROR(usb_host_install(&host), TAG, "USB host install failed");
    ESP_RETURN_ON_FALSE(xTaskCreate(usb_events, "usb_events", 4096, NULL, 6, NULL) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "USB event task creation failed");
    const cdc_acm_host_driver_config_t driver = {
        .driver_task_stack_size = 4096, .driver_task_priority = 5, .xCoreID = tskNO_AFFINITY,
    };
    return cdc_acm_host_install(&driver);
}

esp_err_t usb_rcp_wait_ready(void)
{
    if (atomic_load(&s_host_failed)) usb_rcp_halt("USB host unavailable", atomic_load(&s_host_error));
    usb_rcp_link_state_t link = usb_rcp_get_link_state();
    if (link.fault) return ESP_ERR_INVALID_STATE;
    if (link.ready) return ESP_OK;
    unsigned delay_ms = 1000;
    for (;;) {
        esp_err_t err = connect_once();
        if (err == ESP_OK) return ESP_OK;
        record_event("Waiting for ZBT-2", err);
        vTaskDelay(pdMS_TO_TICKS(delay_ms));
        if (delay_ms < 4000) delay_ms *= 2;
    }
}

void usb_rcp_halt(const char *reason, esp_err_t code)
{
    latch_fault();
    remember_fault(reason, code, true);
    record_event(reason, code);
    ESP_LOGE(TAG, "Radio halted: %s code=%d; host supervision may restart the device", reason, code);
    /* Called by the radio owner or fatal USB event task, never CDC callbacks.
     * The event task wakes the owner, which also parks without closing USB. Keep independent
     * Ethernet/HTTP tasks alive. The independent supervisor can restart after
     * its grace period in production; observe mode remains parked. */
    for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}

void usb_rcp_recover(void)
{
    record_event("USB recovery requested", 0);
    if (atomic_load(&s_observe_only)) usb_rcp_halt("Recovery blocked in observe mode", ESP_FAIL);
    if (atomic_load(&s_host_failed)) usb_rcp_halt("USB host unavailable", atomic_load(&s_host_error));
    admit_episode(false);
    ESP_LOGW(TAG, "USB recovery episode %u/%u in 24 hours", s_usb_count, USB_RCP_RECOVERY_LIMIT);
    esp_err_t err = close_device();
    if (err != ESP_OK) usb_rcp_halt("CDC close failed", err);
    static const unsigned delays_ms[] = {1000, 2000, 4000, 8000, 12000};
    for (unsigned attempt = 0; attempt < sizeof(delays_ms) / sizeof(delays_ms[0]); attempt++) {
        vTaskDelay(pdMS_TO_TICKS(delays_ms[attempt]));
        if (atomic_load(&s_observe_only)) usb_rcp_halt("Recovery blocked in observe mode", ESP_FAIL);
        STAT_ADD(recovery_attempts, 1);
        record_event("USB recovery attempt", attempt + 1);
        err = connect_once();
        if (err == ESP_OK) {
            STAT_ADD(recoveries, 1);
            ESP_LOGW(TAG, "USB recovery connected; Spinel restoration still required");
            return;
        }
    }
    usb_rcp_halt("USB recovery exhausted", err);
}

esp_err_t usb_rcp_transport_rx(void *buffer, size_t length, size_t *received)
{
    *received = 0;
    if (!usb_rcp_get_link_state().ready) return ESP_FAIL;
    *received = xStreamBufferReceive(s_rx, buffer, length, 0);
    return *received ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t usb_rcp_transport_tx(const void *buffer, size_t length)
{
    if (!usb_rcp_get_link_state().ready) return ESP_FAIL;
    int64_t start = esp_timer_get_time();
    esp_err_t err = cdc_acm_host_data_tx_blocking(s_device, buffer, length, 1000);
    uint32_t elapsed = (uint32_t)(esp_timer_get_time() - start);
    portENTER_CRITICAL(&s_stats_lock);
    if (elapsed > s_stats.tx_max_us) s_stats.tx_max_us = elapsed;
    if (err == ESP_OK) s_stats.tx_bytes += length;
    else s_stats.tx_failures++;
    portEXIT_CRITICAL(&s_stats_lock);
    if (err != ESP_OK) {
        fail_transport("USB TX failed or timed out", err);
        return ESP_FAIL;
    }
    return ESP_OK;
}

void usb_rcp_note_hdlc_error(int error)
{
    remember_fault("HDLC decode error", error, false);
    STAT_ADD(hdlc_errors, 1);
    record_event("HDLC decode error", error);
}

void usb_rcp_before_rcp_restore(void)
{
    record_event("RCP restoration requested", 0);
    if (atomic_load(&s_observe_only)) usb_rcp_halt("RCP restoration blocked in observe mode", ESP_FAIL);
    if (atomic_load(&s_host_failed)) usb_rcp_halt("USB host unavailable", atomic_load(&s_host_error));
    admit_episode(true);
    ESP_LOGW(TAG, "RCP restoration requested; native Spinel restoration follows");
}

void usb_rcp_set_observe_only(bool enabled)
{
    atomic_store(&s_observe_only, enabled);
    record_event(enabled ? "Observe mode enabled" : "Recovery mode enabled", 0);
}

/* No NVS writes or permanent give-up counter: retry at most once per full
 * grace period, including after every boot. Never depend on HA or the OT lock. */
void usb_rcp_supervise(usb_rcp_health_t health)
{
    uint64_t now = esp_timer_get_time() / 1000;
    bool observing = atomic_load(&s_observe_only);
    uint64_t due = 0;
    if (health == USB_RCP_HEALTHY || observing) {
        s_unhealthy = false;
        s_last_healthy_ms = now;
    } else if (health == USB_RCP_HEALTH_UNKNOWN) {
        /* A missed lock neither resets nor starts a known-fault countdown.
         * Bound missing samples separately, from the last healthy sample (or
         * boot), so a stuck OT owner still restarts after the same grace. */
        due = (s_unhealthy ? s_unhealthy_since_ms : s_last_healthy_ms) +
              USB_RCP_RESTART_GRACE_SECONDS * 1000ULL;
    } else {
        if (!s_unhealthy) {
            s_unhealthy = true;
            s_unhealthy_since_ms = now;
        }
        due = s_unhealthy_since_ms + USB_RCP_RESTART_GRACE_SECONDS * 1000ULL;
    }
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.restart_due_uptime_ms = due;
    portEXIT_CRITICAL(&s_stats_lock);
    if (due && now >= due && !atomic_load(&s_observe_only)) {
        record_event("Unhealthy watchdog restart", 0);
        ESP_LOGE(TAG, "Radio unhealthy or unsampled for %u seconds; restarting host, dataset preserved",
                 USB_RCP_RESTART_GRACE_SECONDS);
        esp_restart();
    }
}

/* Lightweight coherent snapshot, independent of the event-ring lock. */
usb_rcp_link_state_t usb_rcp_get_link_state(void)
{
    portENTER_CRITICAL(&s_link_lock);
    usb_rcp_link_state_t link = {.ready = s_ready, .fault = s_fault};
    portEXIT_CRITICAL(&s_link_lock);
    return link;
}

void usb_rcp_get_stats(usb_rcp_stats_t *out)
{
    portENTER_CRITICAL(&s_stats_lock);
    *out = s_stats;
    uint64_t usb_window[USB_RCP_RECOVERY_LIMIT], rcp_window[USB_RCP_RECOVERY_LIMIT];
    memcpy(usb_window, s_usb_episodes, sizeof(usb_window));
    memcpy(rcp_window, s_rcp_episodes, sizeof(rcp_window));
    unsigned usb_count = s_usb_count, rcp_count = s_rcp_count;
    portEXIT_CRITICAL(&s_stats_lock);
    uint64_t now = esp_timer_get_time() / 1000;
    out->recovery_window_episodes = prune_window(usb_window, usb_count, now);
    out->rcp_window_restorations = prune_window(rcp_window, rcp_count, now);
    out->recovery_limit = USB_RCP_RECOVERY_LIMIT;
    out->recovery_window_seconds = USB_RCP_RECOVERY_WINDOW_SECONDS;
    usb_rcp_link_state_t link = usb_rcp_get_link_state();
    out->ready = link.ready;
    out->fault = link.fault;
    out->observe_only = atomic_load(&s_observe_only);
}
