#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "host/tr_host_internal.h"
#include "tr_wayland_dnd.h"
#include "util/tr_display_backend.h"

#include <math.h>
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
    tr_display_backend_t backend;

    int probe_rc;
    tr_drop_target_t probe_out;

    int resolve_rc;
    double resolved_nx;
    double resolved_ny;
    char resolved_disp[64];

    int can_paste_calls;
    bool can_paste_ret;
    double can_paste_nx;
    double can_paste_ny;
    char can_paste_disp[64];

    int dnd_calls;
    tr_wl_dnd_result_t dnd_rc;
    double dnd_nx;
    double dnd_ny;
    char dnd_disp[64];

    int clip_calls;
    char clip_mime[64];
    char clip_data[256];
    int clip_write_ret;

    int note_calls;
    bool note_is_rich;
    char note_data[256];
    size_t note_len;

    int set_text_ret;
    int set_html_ret;
    bool set_html_wrote_html;
    int set_files_ret;

    char input_disp[64];
    int move_calls;
    double move_nx;
    double move_ny;

    int key_count;
    char key_codes[8][32];
    bool key_downs[8];
    uint8_t key_mods[8];

    int resp_status;
    char resp_body[256];
} fake_state_t;

static fake_state_t g_st;

static void reset_state(void) {
    memset(&g_st, 0, sizeof(g_st));
    g_st.backend = TR_BACKEND_X11;
    g_st.probe_rc = -1;
    g_st.can_paste_ret = true;
    g_st.set_html_wrote_html = true;
    g_st.dnd_rc = TR_WL_DND_UNAVAILABLE;
}

tr_display_backend_t tr_display_backend_get(void) {
    return g_st.backend;
}

bool tr_drop_target_x11_window_can_paste(const char *window_id, double norm_x, double norm_y,
                                         const char *display_id) {
    CHECK(window_id && strcmp(window_id, "0x1234") == 0);
    g_st.can_paste_calls++;
    g_st.can_paste_nx = norm_x;
    g_st.can_paste_ny = norm_y;
    snprintf(g_st.can_paste_disp, sizeof(g_st.can_paste_disp), "%s", display_id ? display_id : "");
    return g_st.can_paste_ret;
}

int tr_drop_target_resolve_tracked_window(const char *window_id,
                                          int rel_x, int rel_y,
                                          int orig_w, int orig_h,
                                          double *out_nx, double *out_ny,
                                          char *out_display, size_t out_display_cap) {
    CHECK(window_id && strcmp(window_id, "0x1234") == 0);
    CHECK(rel_x == 10 && rel_y == 20 && orig_w == 400 && orig_h == 300);
    if (g_st.resolve_rc != 0) return g_st.resolve_rc;
    *out_nx = g_st.resolved_nx;
    *out_ny = g_st.resolved_ny;
    snprintf(out_display, out_display_cap, "%s", g_st.resolved_disp);
    return 0;
}

int tr_drop_target_probe(double norm_x, double norm_y, const char *display_id,
                         tr_drop_target_t *out) {
    (void)norm_x; (void)norm_y; (void)display_id;
    if (g_st.probe_rc != 0) return g_st.probe_rc;
    *out = g_st.probe_out;
    return 0;
}

tr_wl_dnd_result_t tr_wayland_dnd_drop(double norm_x, double norm_y,
                                       const char *display_id,
                                       const char *uri_list, size_t uri_len) {
    (void)uri_list; (void)uri_len;
    g_st.dnd_calls++;
    g_st.dnd_nx = norm_x;
    g_st.dnd_ny = norm_y;
    snprintf(g_st.dnd_disp, sizeof(g_st.dnd_disp), "%s", display_id ? display_id : "");
    return g_st.dnd_rc;
}

int tr_clipboard_write(const char *mime, const uint8_t *data, size_t len) {
    g_st.clip_calls++;
    snprintf(g_st.clip_mime, sizeof(g_st.clip_mime), "%s", mime ? mime : "");
    if (len >= sizeof(g_st.clip_data)) len = sizeof(g_st.clip_data) - 1;
    memcpy(g_st.clip_data, data, len);
    g_st.clip_data[len] = '\0';
    return g_st.clip_write_ret;
}

void tr_host_note_clipboard_write(tr_host_t *host, const uint8_t *data, size_t len, bool is_rich) {
    (void)host;
    g_st.note_calls++;
    g_st.note_is_rich = is_rich;
    g_st.note_len = len;
    if (data && len > 0) {
        size_t cp = len < sizeof(g_st.note_data) - 1 ? len : sizeof(g_st.note_data) - 1;
        memcpy(g_st.note_data, data, cp);
        g_st.note_data[cp] = '\0';
    } else {
        g_st.note_data[0] = '\0';
    }
}

void tr_input_set_output(tr_input_t *in, const char *display_id) {
    (void)in;
    snprintf(g_st.input_disp, sizeof(g_st.input_disp), "%s", display_id ? display_id : "");
}

void tr_input_mouse_move(tr_input_t *in, double norm_x, double norm_y) {
    (void)in;
    CHECK(g_st.key_count == 0); /* mouse_move must happen before Ctrl+V */
    g_st.move_calls++;
    g_st.move_nx = norm_x;
    g_st.move_ny = norm_y;
}

void tr_input_key(tr_input_t *in, const char *dom_code, bool down, uint8_t mods) {
    (void)in;
    CHECK(g_st.move_calls == 1); /* Ctrl+V must only follow mouse_move */
    if (g_st.key_count < 8) {
        snprintf(g_st.key_codes[g_st.key_count], 32, "%s", dom_code);
        g_st.key_downs[g_st.key_count] = down;
        g_st.key_mods[g_st.key_count] = mods;
    }
    g_st.key_count++;
}

int tr_transfer_build_uri_list(tr_transfer_t *t, const char *const *rel_paths, size_t count,
                               char **uris_out, size_t *len_out,
                               char *err_out, size_t err_cap) {
    (void)t; (void)rel_paths; (void)count; (void)err_out; (void)err_cap;
    static const char kUri[] = "file:///tmp/demo.txt\r\n";
    *uris_out = strdup(kUri);
    *len_out = strlen(kUri);
    return 0;
}

bool tr_transfer_register_probed_folder(tr_transfer_t *t, const char *raw_path) {
    (void)t; (void)raw_path; return false;
}
char *tr_transfer_clipboard_get_text(tr_transfer_t *t) { (void)t; return NULL; }
int tr_transfer_clipboard_set_text(tr_transfer_t *t, const char *text, size_t len) {
    (void)t; (void)text; (void)len; return g_st.set_text_ret;
}
int tr_transfer_clipboard_set_html(tr_transfer_t *t, const char *html, size_t html_len,
                                   const char *fallback_text, size_t text_len,
                                   bool *wrote_html_out) {
    (void)t; (void)html; (void)html_len; (void)fallback_text; (void)text_len;
    if (wrote_html_out) *wrote_html_out = (g_st.set_html_ret == 0 && g_st.set_html_wrote_html);
    return g_st.set_html_ret;
}
int tr_transfer_clipboard_set_files(tr_transfer_t *t, const char *const *rel_paths, size_t count,
                                    char *err_out, size_t err_cap) {
    (void)t; (void)rel_paths; (void)count; (void)err_out; (void)err_cap; return g_st.set_files_ret;
}
int tr_transfer_move_staged_to_downloads(tr_transfer_t *t, const char *const *rel_paths, size_t count) {
    (void)t; (void)rel_paths; (void)count; return 0;
}
int tr_transfer_begin_upload(tr_transfer_t *t, const char *raw_filename, const char *destination,
                             const char *raw_rel_path, const char *transfer_id,
                             const char *raw_dest_path, bool is_dir,
                             tr_upload_handle_t *out, int *http_status,
                             char *err_out, size_t err_cap) {
    (void)t; (void)raw_filename; (void)destination; (void)raw_rel_path; (void)transfer_id;
    (void)raw_dest_path; (void)is_dir; (void)out; (void)http_status; (void)err_out; (void)err_cap;
    return -1;
}
void tr_transfer_abort_upload(tr_transfer_t *t, tr_upload_handle_t *h) { (void)t; (void)h; }
int tr_transfer_finish_upload(tr_transfer_t *t, tr_upload_handle_t *h) { (void)t; (void)h; return -1; }

int tailhttp_send_json(tailhttp_conn_t *conn, int status, const char *json, size_t len,
                       const char *extra_headers) {
    (void)conn; (void)extra_headers;
    g_st.resp_status = status;
    if (len >= sizeof(g_st.resp_body)) len = sizeof(g_st.resp_body) - 1;
    memcpy(g_st.resp_body, json, len);
    g_st.resp_body[len] = '\0';
    return 0;
}

int tailhttp_send_error(tailhttp_conn_t *conn, int status, const char *message,
                        const char *code, bool auth_required) {
    (void)conn; (void)code; (void)auth_required;
    g_st.resp_status = status;
    snprintf(g_st.resp_body, sizeof(g_st.resp_body), "%s", message ? message : "");
    return 0;
}

const char *tailhttp_header(const tailhttp_req_t *req, const char *name) {
    (void)req; (void)name; return NULL;
}
bool tailhttp_query_param(const tailhttp_req_t *req, const char *key, char *out, size_t out_cap) {
    (void)req; (void)key; (void)out; (void)out_cap; return false;
}
int tailhttp_stream_body(tailhttp_conn_t *conn, tailhttp_body_chunk_cb cb, void *userdata) {
    (void)conn; (void)cb; (void)userdata; return -1;
}
void tailhttp_pacer_pace(tailhttp_conn_t *conn, size_t bytes, bool check_rdhup) {
    (void)conn; (void)bytes; (void)check_rdhup;
}

static void invoke_paste_tracked(const char *display) {
    char body[512];
    snprintf(body, sizeof(body),
             "{\"files\":[\"demo.txt\"],\"paste\":true,\"x\":0.1,\"y\":0.2,"
             "\"display\":\"%s\",\"windowId\":\"0x1234\","
             "\"relX\":10,\"relY\":20,\"winW\":400,\"winH\":300}",
             display ? display : "");
    tailhttp_req_t req;
    memset(&req, 0, sizeof(req));
    strcpy(req.method, "POST");
    req.body = body;
    req.body_len = strlen(body);

    tr_host_t host;
    memset(&host, 0, sizeof(host));
    host.input = (tr_input_t *)(uintptr_t)0x1;
    tr_host_handle_clipboard(&host, NULL, &req);
}

static void invoke_paste_untracked(const char *display) {
    char body[512];
    snprintf(body, sizeof(body),
             "{\"files\":[\"demo.txt\"],\"paste\":true,\"x\":0.35,\"y\":0.65,\"display\":\"%s\"}",
             display ? display : "");
    tailhttp_req_t req;
    memset(&req, 0, sizeof(req));
    strcpy(req.method, "POST");
    req.body = body;
    req.body_len = strlen(body);

    tr_host_t host;
    memset(&host, 0, sizeof(host));
    host.input = (tr_input_t *)(uintptr_t)0x1;
    tr_host_handle_clipboard(&host, NULL, &req);
}

static void invoke_clipboard_json(const char *json_body) {
    char *copy = strdup(json_body);
    tailhttp_req_t req;
    memset(&req, 0, sizeof(req));
    strcpy(req.method, "POST");
    req.body = copy;
    req.body_len = strlen(copy);

    tr_host_t host;
    memset(&host, 0, sizeof(host));
    host.input = (tr_input_t *)(uintptr_t)0x1;
    tr_host_handle_clipboard(&host, NULL, &req);
    free(copy);
}

static void assert_ctrl_v_sequence(void) {
    CHECK(g_st.key_count == 4);
    CHECK(strcmp(g_st.key_codes[0], "ControlLeft") == 0 && g_st.key_downs[0] && g_st.key_mods[0] == TR_MOD_CTRL);
    CHECK(strcmp(g_st.key_codes[1], "KeyV") == 0 && g_st.key_downs[1] && g_st.key_mods[1] == TR_MOD_CTRL);
    CHECK(strcmp(g_st.key_codes[2], "KeyV") == 0 && !g_st.key_downs[2] && g_st.key_mods[2] == TR_MOD_CTRL);
    CHECK(strcmp(g_st.key_codes[3], "ControlLeft") == 0 && !g_st.key_downs[3] && g_st.key_mods[3] == 0);
}

int main(void) {
    /* 1. X11, tracked window resolves + active/unoccluded, DnD unavailable -> move then Ctrl+V */
    reset_state();
    g_st.backend = TR_BACKEND_X11;
    g_st.resolve_rc = 0;
    g_st.resolved_nx = 0.42;
    g_st.resolved_ny = 0.73;
    strcpy(g_st.resolved_disp, "SCREEN-0");
    g_st.can_paste_ret = true;
    g_st.dnd_rc = TR_WL_DND_UNAVAILABLE;
    invoke_paste_tracked("HDMI-1");
    CHECK(g_st.resp_status == 200);
    CHECK(strcmp(g_st.resp_body, "{\"pasted\":true}") == 0);
    CHECK(g_st.dnd_calls == 1);
    CHECK(strcmp(g_st.dnd_disp, "SCREEN-0") == 0);
    CHECK(g_st.can_paste_calls == 1);
    CHECK(fabs(g_st.can_paste_nx - 0.42) < 1e-9 && fabs(g_st.can_paste_ny - 0.73) < 1e-9);
    CHECK(strcmp(g_st.can_paste_disp, "SCREEN-0") == 0);
    CHECK(g_st.clip_calls == 1);
    CHECK(strcmp(g_st.clip_mime, "text/uri-list") == 0);
    CHECK(strcmp(g_st.input_disp, "SCREEN-0") == 0);
    CHECK(g_st.move_calls == 1);
    CHECK(fabs(g_st.move_nx - 0.42) < 1e-9 && fabs(g_st.move_ny - 0.73) < 1e-9);
    assert_ctrl_v_sequence();

    /* 2. X11, tracked window resolves but unfocused/occluded -> clipboard only, zero keys */
    reset_state();
    g_st.backend = TR_BACKEND_X11;
    g_st.resolve_rc = 0;
    g_st.resolved_nx = 0.42;
    g_st.resolved_ny = 0.73;
    strcpy(g_st.resolved_disp, "SCREEN-0");
    g_st.can_paste_ret = false;
    g_st.dnd_rc = TR_WL_DND_UNAVAILABLE;
    invoke_paste_tracked("HDMI-1");
    CHECK(g_st.resp_status == 200);
    CHECK(strcmp(g_st.resp_body, "{\"pasted\":false}") == 0);
    CHECK(g_st.can_paste_calls == 1);
    CHECK(g_st.clip_calls == 1);
    CHECK(g_st.move_calls == 0);
    CHECK(g_st.key_count == 0);

    /* 3. Wayland, tracked window resolves, DnD fails -> fail closed, clipboard only, zero keys */
    reset_state();
    g_st.backend = TR_BACKEND_WAYLAND;
    g_st.resolve_rc = 0;
    g_st.resolved_nx = 0.42;
    g_st.resolved_ny = 0.73;
    strcpy(g_st.resolved_disp, "DP-1");
    g_st.can_paste_ret = true;
    g_st.dnd_rc = TR_WL_DND_UNAVAILABLE;
    invoke_paste_tracked("DP-1");
    CHECK(g_st.resp_status == 200);
    CHECK(strcmp(g_st.resp_body, "{\"pasted\":false}") == 0);
    CHECK(g_st.dnd_calls == 1);
    CHECK(g_st.can_paste_calls == 0);
    CHECK(g_st.clip_calls == 1);
    CHECK(g_st.move_calls == 0);
    CHECK(g_st.key_count == 0);

    /* 4. X11, tracked window fails to resolve -> clipboard only, NO dnd/can_paste/mouse/Ctrl+V */
    reset_state();
    g_st.backend = TR_BACKEND_X11;
    g_st.resolve_rc = -1;
    invoke_paste_tracked("HDMI-1");
    CHECK(g_st.resp_status == 200);
    CHECK(strcmp(g_st.resp_body, "{\"pasted\":false}") == 0);
    CHECK(g_st.dnd_calls == 0);
    CHECK(g_st.can_paste_calls == 0);
    CHECK(g_st.clip_calls == 1);
    CHECK(g_st.move_calls == 0);
    CHECK(g_st.key_count == 0);

    /* 5. X11, tracked window resolves, DnD succeeds -> no can_paste, no clipboard, no Ctrl+V */
    reset_state();
    g_st.backend = TR_BACKEND_X11;
    g_st.resolve_rc = 0;
    g_st.resolved_nx = 0.30;
    g_st.resolved_ny = 0.50;
    strcpy(g_st.resolved_disp, "DP-1");
    g_st.dnd_rc = TR_WL_DND_OK;
    invoke_paste_tracked("HDMI-1");
    CHECK(g_st.resp_status == 200);
    CHECK(strcmp(g_st.resp_body, "{\"pasted\":true,\"dropped\":true}") == 0);
    CHECK(g_st.dnd_calls == 1);
    CHECK(g_st.can_paste_calls == 0);
    CHECK(g_st.clip_calls == 0);
    CHECK(g_st.move_calls == 0);
    CHECK(g_st.key_count == 0);

    /* 6. X11, empty resolved_disp falls back to request display */
    reset_state();
    g_st.backend = TR_BACKEND_X11;
    g_st.resolve_rc = 0;
    g_st.resolved_nx = 0.55;
    g_st.resolved_ny = 0.25;
    g_st.resolved_disp[0] = '\0';
    g_st.can_paste_ret = true;
    g_st.dnd_rc = TR_WL_DND_UNAVAILABLE;
    invoke_paste_tracked("HDMI-1");
    CHECK(g_st.resp_status == 200);
    CHECK(strcmp(g_st.resp_body, "{\"pasted\":true}") == 0);
    CHECK(strcmp(g_st.can_paste_disp, "HDMI-1") == 0);
    CHECK(strcmp(g_st.input_disp, "HDMI-1") == 0);
    assert_ctrl_v_sequence();

    /* 7. X11 untracked: probe failed -> clipboard only, zero keys */
    reset_state();
    g_st.backend = TR_BACKEND_X11;
    g_st.probe_rc = -1;
    g_st.dnd_rc = TR_WL_DND_UNAVAILABLE;
    invoke_paste_untracked("SCREEN-0");
    CHECK(g_st.resp_status == 200);
    CHECK(strcmp(g_st.resp_body, "{\"pasted\":false}") == 0);
    CHECK(g_st.can_paste_calls == 0);
    CHECK(g_st.clip_calls == 1);
    CHECK(g_st.move_calls == 0);
    CHECK(g_st.key_count == 0);

    /* 8. X11 untracked: probe succeeded with empty window_id -> clipboard only, zero keys */
    reset_state();
    g_st.backend = TR_BACKEND_X11;
    g_st.probe_rc = 0;
    g_st.probe_out.kind = TR_DROP_KIND_APP;
    g_st.probe_out.window_id[0] = '\0';
    g_st.dnd_rc = TR_WL_DND_UNAVAILABLE;
    invoke_paste_untracked("SCREEN-0");
    CHECK(g_st.resp_status == 200);
    CHECK(strcmp(g_st.resp_body, "{\"pasted\":false}") == 0);
    CHECK(g_st.can_paste_calls == 0);
    CHECK(g_st.clip_calls == 1);
    CHECK(g_st.move_calls == 0);
    CHECK(g_st.key_count == 0);

    /* 9. X11 untracked: probe succeeded but unfocused/occluded -> clipboard only, zero keys */
    reset_state();
    g_st.backend = TR_BACKEND_X11;
    g_st.probe_rc = 0;
    g_st.probe_out.kind = TR_DROP_KIND_APP;
    strcpy(g_st.probe_out.window_id, "0x1234");
    g_st.can_paste_ret = false;
    g_st.dnd_rc = TR_WL_DND_UNAVAILABLE;
    invoke_paste_untracked("SCREEN-0");
    CHECK(g_st.resp_status == 200);
    CHECK(strcmp(g_st.resp_body, "{\"pasted\":false}") == 0);
    CHECK(g_st.can_paste_calls == 1);
    CHECK(g_st.clip_calls == 1);
    CHECK(g_st.move_calls == 0);
    CHECK(g_st.key_count == 0);

    /* 10. X11 untracked: probe succeeded + active/unoccluded -> move then Ctrl+V */
    reset_state();
    g_st.backend = TR_BACKEND_X11;
    g_st.probe_rc = 0;
    g_st.probe_out.kind = TR_DROP_KIND_FOLDER;
    strcpy(g_st.probe_out.window_id, "0x1234");
    g_st.can_paste_ret = true;
    g_st.dnd_rc = TR_WL_DND_UNAVAILABLE;
    invoke_paste_untracked("SCREEN-0");
    CHECK(g_st.resp_status == 200);
    CHECK(strcmp(g_st.resp_body, "{\"pasted\":true}") == 0);
    CHECK(g_st.can_paste_calls == 1);
    CHECK(fabs(g_st.can_paste_nx - 0.35) < 1e-9 && fabs(g_st.can_paste_ny - 0.65) < 1e-9);
    CHECK(strcmp(g_st.can_paste_disp, "SCREEN-0") == 0);
    CHECK(g_st.clip_calls == 1);
    CHECK(g_st.move_calls == 1);
    CHECK(g_st.note_calls == 1 && g_st.note_is_rich);
    assert_ctrl_v_sequence();

    /* 11. POST /api/clipboard text success -> note_write(text, is_rich=false) */
    reset_state();
    invoke_clipboard_json("{\"text\":\"hello\\n世界\"}");
    CHECK(g_st.resp_status == 200);
    CHECK(g_st.note_calls == 1 && !g_st.note_is_rich);
    CHECK(strcmp(g_st.note_data, "hello\n世界") == 0);

    /* 12. POST /api/clipboard text failure -> note_write NOT called */
    reset_state();
    g_st.set_text_ret = -1;
    invoke_clipboard_json("{\"text\":\"fail\"}");
    CHECK(g_st.resp_status == 400);
    CHECK(g_st.note_calls == 0);

    /* 13. POST /api/clipboard html success -> note_write(is_rich=true) */
    reset_state();
    invoke_clipboard_json("{\"html\":\"<b>hi</b>\",\"text\":\"hi\"}");
    CHECK(g_st.resp_status == 200);
    CHECK(g_st.note_calls == 1 && g_st.note_is_rich);

    /* 13b. POST /api/clipboard html fallback to plain text -> note_write(fallback_text, is_rich=false) */
    reset_state();
    g_st.set_html_wrote_html = false;
    invoke_clipboard_json("{\"html\":\"<b>hi</b>\",\"text\":\"plain fallback\"}");
    CHECK(g_st.resp_status == 200);
    CHECK(g_st.note_calls == 1 && !g_st.note_is_rich);
    CHECK(strcmp(g_st.note_data, "plain fallback") == 0);
    CHECK(g_st.note_len == strlen("plain fallback"));

    /* 14. POST /api/clipboard html failure -> note_write NOT called */
    reset_state();
    g_st.set_html_ret = -1;
    invoke_clipboard_json("{\"html\":\"<b>hi</b>\",\"text\":\"hi\"}");
    CHECK(g_st.resp_status == 400);
    CHECK(g_st.note_calls == 0);

    /* 15. POST /api/clipboard files (non-paste) success -> note_write(is_rich=true) */
    reset_state();
    invoke_clipboard_json("{\"files\":[\"demo.txt\"]}");
    CHECK(g_st.resp_status == 200);
    CHECK(g_st.note_calls == 1 && g_st.note_is_rich);

    /* 16. POST /api/clipboard files (non-paste) failure -> note_write NOT called */
    reset_state();
    g_st.set_files_ret = -1;
    invoke_clipboard_json("{\"files\":[\"demo.txt\"]}");
    CHECK(g_st.resp_status == 400);
    CHECK(g_st.note_calls == 0);

    /* 17. POST /api/clipboard files (paste fallback) failure -> note_write NOT called */
    reset_state();
    g_st.clip_write_ret = -1;
    g_st.resolve_rc = -1;
    invoke_paste_tracked("HDMI-1");
    CHECK(g_st.resp_status == 400);
    CHECK(g_st.note_calls == 0);

    /* 18. POST /api/clipboard files (paste DnD OK) -> note_write NOT called */
    reset_state();
    g_st.resolve_rc = 0;
    g_st.dnd_rc = TR_WL_DND_OK;
    invoke_paste_tracked("HDMI-1");
    CHECK(g_st.resp_status == 200);
    CHECK(g_st.note_calls == 0);

    printf("test_host_transfer_x11: PASS\n");
    return 0;
}
