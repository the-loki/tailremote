#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "host/tr_host_internal.h"
#include "tr_clipboard_x11.h"
#include "tr_settings.h"
#include "util/tr_display_backend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

typedef struct {
    int send_calls;
    char msgs[8][256];
    uintptr_t rtcs[8];
    uintptr_t fail_inline_rtc;
} dc_log_t;

static dc_log_t g_dc;

static void reset_dc(void) {
    memset(&g_dc, 0, sizeof(g_dc));
}

int tailrtc_send_datachannel(tailrtc_t *rtc, const char *utf8, size_t len) {
    uintptr_t id = (uintptr_t)rtc;
    if (g_dc.fail_inline_rtc && id == g_dc.fail_inline_rtc &&
        strstr(utf8, "\"fetch\":true") == NULL) {
        return -1;
    }
    if (g_dc.send_calls < 8) {
        size_t cp = len < sizeof(g_dc.msgs[0]) - 1 ? len : sizeof(g_dc.msgs[0]) - 1;
        memcpy(g_dc.msgs[g_dc.send_calls], utf8, cp);
        g_dc.msgs[g_dc.send_calls][cp] = '\0';
        g_dc.rtcs[g_dc.send_calls] = id;
    }
    g_dc.send_calls++;
    return 0;
}

/* Minimal stubs for tr_host.c dependencies */
uint64_t tr_clipboard_x11_text_hash(const uint8_t *data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)data[i];
        h *= 1099511628211ULL;
    }
    return h;
}
tr_display_backend_t tr_display_backend_get(void) { return TR_BACKEND_NONE; }
tr_clip_x11_watch_t *tr_clip_x11_watch_open(void) { return NULL; }
void tr_clip_x11_watch_close(tr_clip_x11_watch_t *w) { (void)w; }
void tr_clip_x11_watch_note_written(tr_clip_x11_watch_t *w, uint64_t hash, size_t len, bool is_rich) {
    (void)w; (void)hash; (void)len; (void)is_rich;
}
tr_clip_evt_kind_t tr_clip_x11_watch_poll(tr_clip_x11_watch_t *w, uint8_t **text_out,
                                          size_t *text_len_out, bool *fetch_only_out,
                                          const atomic_bool *stop_flag) {
    (void)w; (void)stop_flag;
    if (text_out) *text_out = NULL;
    if (text_len_out) *text_len_out = 0;
    if (fetch_only_out) *fetch_only_out = false;
    return TR_CLIP_EVT_NONE;
}
bool tailhttp_const_time_eq(const char *a, const char *b) {
    return a && b && strcmp(a, b) == 0;
}
uint16_t tailhttp_port(const tailhttp_server_t *srv) { (void)srv; return 0; }
void tailhttp_stop(tailhttp_server_t *srv) { (void)srv; }
void tailhttp_destroy(tailhttp_server_t *srv) { (void)srv; }
void tr_input_set_idle_inhibit(tr_input_t *in, bool active) { (void)in; (void)active; }
tr_input_t *tr_input_create(void) { return NULL; }
void tr_input_destroy(tr_input_t *in) { (void)in; }
void tr_sleep_inhibit_init(tr_sleep_inhibit_t *s) { (void)s; }
void tr_sleep_inhibit_set(tr_sleep_inhibit_t *s, bool active) { (void)s; (void)active; }
void tr_host_teardown_session_resources(tr_session_t *s) { (void)s; }
int tr_tailscale_query(tr_ts_status_t *out, uint16_t https_port) {
    (void)https_port; memset(out, 0, sizeof(*out)); return -1;
}
int tr_tailscale_serve_start(uint16_t http_port, uint16_t https_port, char *err, size_t err_cap) {
    (void)http_port; (void)https_port; (void)err; (void)err_cap; return -1;
}
int tr_tailscale_serve_stop(uint16_t https_port) { (void)https_port; return 0; }
size_t tr_tailscale_local_ipv4s(char out[][64], size_t max_out) { (void)out; (void)max_out; return 0; }
bool tr_omarchy_read_theme(tr_omarchy_theme_t *out) { memset(out, 0, sizeof(*out)); return false; }
int tr_omarchy_notify(const char *title, const char *body) { (void)title; (void)body; return 0; }
void tr_settings_load_direct(tr_direct_settings_t *out) { memset(out, 0, sizeof(*out)); }
bool tr_settings_is_valid_direct_port(int port, uint16_t host_port) { (void)port; (void)host_port; return false; }
bool tr_settings_write_local_key(const char *key) { (void)key; return true; }
void tr_settings_remove_local_key(const char *expected_key) { (void)expected_key; }
tr_transfer_t *tr_transfer_create(void) { return NULL; }
void tr_transfer_destroy(tr_transfer_t *t) { (void)t; }
int tr_capture_list_displays(tr_display_t *out, int max_out) { (void)out; (void)max_out; return 0; }
int tr_capture_ensure_headless(int w, int h, int fps, float scale, char *out, size_t cap, bool *created) {
    (void)w; (void)h; (void)fps; (void)scale; (void)out; (void)cap; (void)created; return -1;
}
int tr_capture_remove_headless(const char *name) { (void)name; return -1; }
int tr_host_start_http(tr_host_t *host) { (void)host; return -1; }
tailhttp_server_t *tr_host_start_direct_listener(tr_host_t *host, uint16_t port) {
    (void)host; (void)port; return NULL;
}
bool tr_update_fetch(const char *current_version, const atomic_bool *stop, tr_update_info_t *out) {
    (void)current_version; (void)stop; memset(out, 0, sizeof(*out)); return false;
}

int main(void) {
    /* 1. Escape quotes, backslashes, newline, control char, Chinese/emoji */
    const char *raw = "a\"b\\c\nd\x01" "世界🚀";
    size_t len = 0;
    char *msg = tr_host_format_clipboard_msg(false, (const uint8_t *)raw, strlen(raw), false, &len);
    CHECK(msg != NULL);
    CHECK(len == strlen(msg));
    tr_jv_t *parsed = tr_json_parse(msg, len);
    CHECK(tr_jv_is_obj(parsed));
    CHECK(strcmp(tr_jv_str(tr_jv_get(parsed, "type"), ""), "clipboard-text") == 0);
    CHECK(strcmp(tr_jv_str(tr_jv_get(parsed, "text"), ""), raw) == 0);
    tr_json_free(parsed);
    free(msg);

    /* 2. Oversize escaped JSON (>65536 bytes) falls back to fetch:true */
    size_t big_len = 20000; /* 20000 quotes -> >40000; 35000 quotes -> >70000 */
    char *big = (char *)malloc(35000);
    CHECK(big != NULL);
    memset(big, '"', 35000);
    big_len = 35000;
    msg = tr_host_format_clipboard_msg(false, (const uint8_t *)big, big_len, false, &len);
    CHECK(msg != NULL && strcmp(msg, "{\"type\":\"clipboard-text\",\"fetch\":true}") == 0);
    free(msg);
    free(big);

    /* 3. Explicit fetch_only and clipboard-rich */
    msg = tr_host_format_clipboard_msg(false, NULL, 0, true, &len);
    CHECK(msg != NULL && strcmp(msg, "{\"type\":\"clipboard-text\",\"fetch\":true}") == 0);
    free(msg);

    msg = tr_host_format_clipboard_msg(true, NULL, 0, false, &len);
    CHECK(msg != NULL && strcmp(msg, "{\"type\":\"clipboard-rich\"}") == 0);
    free(msg);

    /* 4. Broadcast: only connected sessions receive; failing peer falls back to fetch:true */
    tr_host_t host;
    memset(&host, 0, sizeof(host));
    pthread_mutex_init(&host.mu, NULL);
    pthread_mutex_init(&host.clip_watch_mu, NULL);

    tr_session_t s_ok, s_small, s_disc;
    memset(&s_ok, 0, sizeof(s_ok));
    memset(&s_small, 0, sizeof(s_small));
    memset(&s_disc, 0, sizeof(s_disc));
    s_ok.rtc = (tailrtc_t *)(uintptr_t)0x111;
    atomic_init(&s_ok.connected, true);
    s_small.rtc = (tailrtc_t *)(uintptr_t)0x222;
    atomic_init(&s_small.connected, true);
    s_disc.rtc = (tailrtc_t *)(uintptr_t)0x333;
    atomic_init(&s_disc.connected, false);
    host.sessions[0] = &s_ok;
    host.sessions[1] = &s_small;
    host.sessions[2] = &s_disc;

    reset_dc();
    g_dc.fail_inline_rtc = 0x222;
    tr_host_broadcast_clip_event(&host, false, (const uint8_t *)"hi", 2, false);
    CHECK(g_dc.send_calls == 2);
    CHECK(g_dc.rtcs[0] == 0x111 && strcmp(g_dc.msgs[0], "{\"type\":\"clipboard-text\",\"text\":\"hi\"}") == 0);
    CHECK(g_dc.rtcs[1] == 0x222 && strcmp(g_dc.msgs[1], "{\"type\":\"clipboard-text\",\"fetch\":true}") == 0);

    reset_dc();
    tr_host_broadcast_clip_event(&host, true, NULL, 0, false);
    CHECK(g_dc.send_calls == 2);
    CHECK(strcmp(g_dc.msgs[0], "{\"type\":\"clipboard-rich\"}") == 0);
    CHECK(strcmp(g_dc.msgs[1], "{\"type\":\"clipboard-rich\"}") == 0);

    /* 5. Suppress queue: empty text skipped, >64 KiB hashed (not is_rich), 8-slot FIFO */
    atomic_init(&host.reaper_started, false);
    tr_host_note_clipboard_write(&host, (const uint8_t *)"", 0, false);
    CHECK(host.clip_suppress_count == 0);

    size_t huge_len = 70000;
    uint8_t *huge = (uint8_t *)malloc(huge_len);
    CHECK(huge != NULL);
    memset(huge, 'A', huge_len);
    tr_host_note_clipboard_write(&host, huge, huge_len, false);
    CHECK(host.clip_suppress_count == 1);
    CHECK(!host.clip_suppress[0].is_rich);
    CHECK(host.clip_suppress[0].len == huge_len);
    CHECK(host.clip_suppress[0].hash == tr_clipboard_x11_text_hash(huge, huge_len));
    free(huge);

    tr_host_note_clipboard_write(&host, NULL, 0, true);
    CHECK(host.clip_suppress_count == 2);
    CHECK(host.clip_suppress[1].is_rich && host.clip_suppress[1].len == 0);

    /* Fill past TR_CLIP_SUPPRESS_MAX and confirm FIFO drops oldest entries */
    host.clip_suppress_count = 0;
    for (int i = 0; i < TR_CLIP_SUPPRESS_MAX + 2; ++i) {
        char tok[16];
        int n = snprintf(tok, sizeof(tok), "msg-%d", i);
        tr_host_note_clipboard_write(&host, (const uint8_t *)tok, (size_t)n, false);
    }
    CHECK(host.clip_suppress_count == TR_CLIP_SUPPRESS_MAX);
    CHECK(host.clip_suppress[0].hash == tr_clipboard_x11_text_hash((const uint8_t *)"msg-2", 5));
    CHECK(host.clip_suppress[TR_CLIP_SUPPRESS_MAX - 1].hash ==
          tr_clipboard_x11_text_hash((const uint8_t *)"msg-9", 5));
    pthread_mutex_destroy(&host.clip_watch_mu);
    pthread_mutex_destroy(&host.mu);

    printf("test_host_clip_watch: PASS\n");
    return 0;
}
