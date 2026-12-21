#include <assert.h>
#include <errno.h>
#include <setjmp.h>
#include "stubs.h"
#include "usb_rcp_transport.c"
static unsigned char bytes[16384];
static size_t used;
static bool driver_open;
static int opens, closes, resets, failures, tx_error, coding_error, host_error, free_error;
static unsigned delays[16], delay_count;
static uint64_t signals;
static int64_t clock_us;
static jmp_buf parked, rebooted;
static int restarts;
static cdc_acm_host_device_config_t callbacks;

/* Schedule one callback on either side of the final setup critical section.
 * Use the driver's real callback and never invoke it while the lock is held. */
enum injection { NONE, BEFORE_READY, AFTER_READY };
static enum injection inject_on_setup, armed;
static portMUX_TYPE *held;

static void disconnect(void)
{
    cdc_acm_host_dev_event_data_t e = {.type = CDC_ACM_HOST_DEVICE_DISCONNECTED};
    callbacks.event_cb(&e, NULL);
    usb_rcp_link_state_t link = usb_rcp_get_link_state();
    usb_rcp_stats_t snapshot;
    usb_rcp_get_stats(&snapshot);
    assert(!link.ready && link.fault && !snapshot.ready && snapshot.fault);
}

void portENTER_CRITICAL(portMUX_TYPE *lock)
{
    assert(!held);
    if (armed == BEFORE_READY && lock == &s_link_lock) {
        armed = NONE;
        disconnect();
    }
    held = lock;
}

void portEXIT_CRITICAL(portMUX_TYPE *lock)
{
    assert(held == lock);
    held = NULL;
    if (armed == AFTER_READY && lock == &s_link_lock) {
        armed = NONE;
        disconnect();
    }
}

StreamBufferHandle_t xStreamBufferCreate(size_t n, size_t trigger) { assert(n==sizeof(bytes)); (void)trigger; return bytes; }
size_t xStreamBufferSend(StreamBufferHandle_t h, const void *p, size_t n, unsigned t) {
    (void)h; (void)t; if(n>sizeof(bytes)-used)n=sizeof(bytes)-used; memcpy(bytes+used,p,n); used+=n; return n;
}
size_t xStreamBufferReceive(StreamBufferHandle_t h, void *p, size_t n, unsigned t) {
    (void)h; (void)t; if(n>used)n=used; memcpy(p,bytes,n); memmove(bytes,bytes+n,used-n); used-=n; return n;
}
size_t xStreamBufferBytesAvailable(StreamBufferHandle_t h) { (void)h; return used; }
int xStreamBufferReset(StreamBufferHandle_t h) { (void)h; assert(!driver_open); resets++; used=0; return 1; }
int xTaskCreate(void (*fn)(void *), const char *name, unsigned stack, void *arg, unsigned pri, void *out) {
    (void)fn;(void)name;(void)stack;(void)arg;(void)pri;(void)out; return pdPASS;
}
void vTaskDelay(unsigned ticks) {
    if (s_stats.halted) longjmp(parked,1);
    assert(delay_count<16); delays[delay_count++]=ticks;
}
int64_t esp_timer_get_time(void) { clock_us+=100; return clock_us; }
void esp_restart(void) { restarts++;longjmp(rebooted,1); }
int usb_host_install(const usb_host_config_t *c) { (void)c;return ESP_OK; }
int usb_host_lib_handle_events(unsigned t, uint32_t *f) { (void)t;*f=USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS;return host_error; }
int usb_host_device_free_all(void) { return free_error; }
int cdc_acm_host_install(const cdc_acm_host_driver_config_t *c) { (void)c;return ESP_OK; }
int cdc_acm_host_open(int vid, int pid, int iface, const cdc_acm_host_device_config_t *c, cdc_acm_dev_hdl_t *out) {
    assert(vid==0x303a && pid==0x831a && iface==0 && !driver_open);
    assert(c->in_buffer_size==0); opens++; callbacks=*c;
    if(failures){failures--; *out=NULL;return ESP_ERR_TIMEOUT;}
    driver_open=true;*out=(void *)1;return ESP_OK;
}
int cdc_acm_host_close(cdc_acm_dev_hdl_t d) { assert(!held && d && driver_open);driver_open=false;closes++;return ESP_OK; }
int cdc_acm_host_line_coding_set(cdc_acm_dev_hdl_t d, const cdc_acm_line_coding_t *c) {
    assert(d && c->dwDTERate==460800 && c->bDataBits==8);return coding_error;
}
int cdc_acm_host_set_control_line_state(cdc_acm_dev_hdl_t d, bool dtr, bool rts) {
    assert(!held && d && dtr && rts);
    armed = inject_on_setup;
    inject_on_setup = NONE;
    return ESP_OK;
}
int cdc_acm_host_data_tx_blocking(cdc_acm_dev_hdl_t d, const void *p, size_t n, unsigned t) {
    assert(d && driver_open && t==1000);(void)p;(void)n;return tx_error;
}
void esp_openthread_transport_notify_host_rx(void) { signals++; }

static void check_setup_race(bool recovery)
{
    if (recovery) {
        assert(usb_rcp_wait_ready() == ESP_OK);
        disconnect();
    }
    inject_on_setup = BEFORE_READY;
    if (recovery) usb_rcp_recover();
    else assert(usb_rcp_wait_ready() == ESP_OK);

    usb_rcp_stats_t stats;
    usb_rcp_get_stats(&stats);
    assert(!armed && !inject_on_setup && stats.ready && !stats.fault);
    assert(opens == (recovery ? 3 : 2) && closes == opens - 1 && resets == closes);
    assert(stats.disconnects == (recovery ? 2U : 1U));
    assert(stats.recovery_attempts == (recovery ? 2U : 0U));
    assert(stats.recoveries == (recovery ? 1U : 0U));
    assert(delay_count == (recovery ? 2U : 1U) && delays[0] == 1000);
    if (recovery) assert(delays[1] == 2000);
    unsigned char out;
    size_t n;
    assert(callbacks.data_cb((const uint8_t *)"r", 1, NULL));
    assert(usb_rcp_transport_rx(&out, 1, &n) == ESP_OK && n == 1 && out == 'r');
}

static void check_events(void)
{
    usb_rcp_stats_t stats;
    usb_rcp_get_stats(&stats);
    assert(usb_rcp_retained_event_count(&stats) == 0 && !usb_rcp_event_at(&stats, 0));
    for (unsigned i = 1; i <= 2 * USB_RCP_EVENT_COUNT + 3; ++i) {
        usb_rcp_note_hdlc_error((int)i);
        usb_rcp_get_stats(&stats);
        size_t n = i < USB_RCP_EVENT_COUNT ? i : USB_RCP_EVENT_COUNT;
        assert(stats.event_count == i && usb_rcp_retained_event_count(&stats) == n);
        for (size_t j = 0; j < n; ++j) {
            const usb_rcp_event_t *event = usb_rcp_event_at(&stats, j);
            assert(event && event->code == (int)(i - n + j + 1) && event->count == 1);
        }
        assert(!usb_rcp_event_at(&stats, n) && !usb_rcp_event_at(&stats, SIZE_MAX));
    }
    uint32_t total = stats.event_count;
    int oldest = usb_rcp_event_at(&stats, 0)->code;
    usb_rcp_note_hdlc_error(oldest);
    usb_rcp_get_stats(&stats);
    assert(stats.event_count == total && stats.first_fault.code == 1);
    assert(usb_rcp_event_at(&stats, 0)->code == oldest && usb_rcp_event_at(&stats, 0)->count == 2);
}

int main(int argc, char **argv) {
    unsigned char out[16];
    size_t n = 1;
    assert(argc == 2 && usb_rcp_start() == ESP_OK);
    if (!strcmp(argv[1], "events")) {
        check_events();
        return 0;
    }
    if (!strcmp(argv[1], "startup-race") || !strcmp(argv[1], "reopen-race")) {
        check_setup_race(!strcmp(argv[1], "reopen-race"));
        return 0;
    }
    if (!strcmp(argv[1], "after-ready")) {
        inject_on_setup = AFTER_READY;
        assert(usb_rcp_wait_ready() == ESP_OK && !armed);
        assert(usb_rcp_wait_ready() == ESP_ERR_INVALID_STATE && opens == 1);
        assert(usb_rcp_transport_rx(out, sizeof out, &n) == ESP_FAIL && !n);
        assert(usb_rcp_transport_tx(out, 1) == ESP_FAIL);
        return 0;
    }
    assert(usb_rcp_wait_ready() == ESP_OK && opens == 1);
    assert(usb_rcp_transport_rx(out, sizeof(out), &n) == ESP_ERR_TIMEOUT && n == 0);
    assert(!s_stats.recovery_attempts && !signals);
    assert(callbacks.data_cb((const uint8_t *)"abc", 3, NULL) && signals == 1);
    assert(usb_rcp_transport_rx(out, 2, &n) == ESP_OK && n == 2 && !memcmp(out,"ab",2));
    if (!strcmp(argv[1], "tx")) {
        assert(usb_rcp_transport_tx(out, 2) == ESP_OK);
        tx_error = ESP_ERR_TIMEOUT;
        assert(usb_rcp_transport_tx(out, 2) == ESP_FAIL && s_stats.tx_failures == 1);
    } else {
        cdc_acm_host_dev_event_data_t e = {.type=CDC_ACM_HOST_DEVICE_DISCONNECTED};
        callbacks.event_cb(&e, NULL);
    }
    assert(signals == 2 && !s_ready);
    assert(usb_rcp_transport_rx(out, sizeof(out), &n) == ESP_FAIL && n == 0);
    if (!strcmp(argv[1], "observe") || !strcmp(argv[1], "observe-restore")) {
        usb_rcp_set_observe_only(true);
        if (!setjmp(parked)) {
            if (!strcmp(argv[1], "observe")) usb_rcp_recover();
            else usb_rcp_before_rcp_restore();
            assert(false);
        }
        assert(s_stats.halted && opens == 1 && !closes);
        assert(!s_stats.rcp_restorations && !s_stats.recovery_attempts);
        usb_rcp_supervise(USB_RCP_UNHEALTHY);
        clock_us += 1800000000;
        usb_rcp_supervise(USB_RCP_UNHEALTHY);
        assert(!restarts && !s_stats.restart_due_uptime_ms);
        return 0;
    }
    failures = !strcmp(argv[1],"exhaust") ? 5 : 4;
    if (!setjmp(parked)) usb_rcp_recover();
    unsigned expected[] = {1000,2000,4000,8000,12000};
    assert(delay_count == 5 && !memcmp(delays,expected,sizeof(expected)));
    assert(s_stats.recovery_episodes == 1 && s_stats.recovery_attempts == 5);
    assert(!used && closes == 1 && opens == 6);
    if (!strcmp(argv[1],"exhaust")) {
        assert(s_stats.halted && !strcmp(s_stats.halt_reason.reason,"USB recovery exhausted"));
        usb_rcp_supervise(USB_RCP_UNHEALTHY);
        clock_us += 900000000;
        if (!setjmp(rebooted)) { usb_rcp_supervise(USB_RCP_UNHEALTHY); assert(false); }
        assert(restarts == 1);
    } else {
        assert(s_ready && !s_fault && s_stats.recoveries == 1 && !s_stats.rcp_restorations);
        assert(usb_rcp_transport_rx(out, sizeof(out), &n) == ESP_ERR_TIMEOUT && n == 0);
        usb_rcp_before_rcp_restore();
        assert(s_stats.rcp_restorations == 1);
        usb_rcp_recover();
        usb_rcp_recover();
        if (!setjmp(parked)) { usb_rcp_recover(); assert(false); }
        assert(!strcmp(s_stats.halt_reason.reason,"USB recovery episode limit"));
    }
}
