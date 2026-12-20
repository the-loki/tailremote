#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "tr_clipboard_x11.h"
#include "tr_input.h"
#include "tr_omarchy.h"
#include "tr_proc.h"
#include "util/tr_display_backend.h"
#include "util/tr_x11_abi.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int g_checks = 0;

#define CHECK(cond)                                                                     \
    do {                                                                                \
        ++g_checks;                                                                     \
        if (!(cond)) {                                                                  \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
            exit(1);                                                                    \
        }                                                                               \
    } while (0)

static int count_open_fds(void) {
    DIR *d = opendir("/proc/self/fd");
    if (!d) return -1;
    int n = 0;
    while (readdir(d) != NULL) {
        ++n;
    }
    closedir(d);
    return n;
}

static int64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static void write_exec_script(const char *path, const char *body) {
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    CHECK(fputs(body, f) >= 0);
    CHECK(fclose(f) == 0);
    CHECK(chmod(path, 0755) == 0);
}

static void test_parse_targets_and_latin1(void) {
    char target[128];

    /* Password manager hint variants: case, leading/trailing ws, ;param, embedded NUL */
    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\ntext/plain;charset=utf-8\nx-kde-passwordManagerHint\r\n",
              "text/plain;charset=utf-8", target, sizeof(target)) == TR_CLIP_TARGET_BLOCKED);
    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\n \t X-KDE-PasswordManagerHint ;value=secret \t\r\nUTF8_STRING\n",
              "UTF8_STRING", target, sizeof(target)) == TR_CLIP_TARGET_BLOCKED);
    const char embedded_nul[] = "UTF8_STRING\n\0x-kde-passwordManagerHint\n";
    CHECK(tr_clipboard_x11_parse_targets_len(
              embedded_nul, sizeof(embedded_nul) - 1u, NULL, false,
              target, sizeof(target)) == TR_CLIP_TARGET_BLOCKED);

    /* Matching caller hint beats default priority (when allowed by text_only) */
    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\nUTF8_STRING\nimage/png\n",
              "image/png", target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "image/png") == 0);
    CHECK(tr_clipboard_x11_parse_targets_len(
              "TARGETS\nimage/png\n", strlen("TARGETS\nimage/png\n"),
              "image/png", true, target, sizeof(target)) == TR_CLIP_TARGET_NONE);

    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\r\nUTF8_STRING \r\ntext/html\r\n",
              "text/html", target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "text/html") == 0);

    /* Full priority order: UTF8_STRING > text/plain;charset=utf-8 > text/plain > STRING > image/png */
    CHECK(tr_clipboard_x11_parse_targets(
              "STRING\ntext/plain\ntext/plain;charset=utf-8\nUTF8_STRING\nimage/png\n",
              "text/html", target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "UTF8_STRING") == 0);
    CHECK(tr_clipboard_x11_parse_targets(
              "STRING\ntext/plain\ntext/plain;charset=utf-8\nimage/png\n",
              NULL, target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "text/plain;charset=utf-8") == 0);
    CHECK(tr_clipboard_x11_parse_targets(
              "STRING\ntext/plain\nimage/png\n",
              "", target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "text/plain") == 0);
    CHECK(tr_clipboard_x11_parse_targets(
              "STRING\nimage/png\n",
              NULL, target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "STRING") == 0);
    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\nimage/png\n",
              NULL, target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "image/png") == 0);
    CHECK(tr_clipboard_x11_parse_targets_len(
              "TARGETS\nimage/png\n", strlen("TARGETS\nimage/png\n"),
              NULL, true, target, sizeof(target)) == TR_CLIP_TARGET_NONE);

    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\nTIMESTAMP\nSAVE_TARGETS\n",
              NULL, target, sizeof(target)) == TR_CLIP_TARGET_NONE);
    CHECK(tr_clipboard_x11_parse_targets("", NULL, target, sizeof(target)) == TR_CLIP_TARGET_NONE);
    CHECK(tr_clipboard_x11_parse_targets(NULL, NULL, target, sizeof(target)) == TR_CLIP_TARGET_NONE);

    /* ISO-8859-1 -> UTF-8 */
    size_t ulen = 0;
    uint8_t *u = tr_clipboard_latin1_to_utf8((const uint8_t *)"\xe9", 1, &ulen);
    CHECK(u != NULL && ulen == 2 && u[0] == 0xc3 && u[1] == 0xa9 && u[2] == '\0');
    free(u);

    u = tr_clipboard_latin1_to_utf8((const uint8_t *)"caf\xe9", 4, &ulen);
    CHECK(u != NULL && ulen == 5 && memcmp(u, "caf\xc3\xa9", 5) == 0 && u[5] == '\0');
    free(u);

    u = tr_clipboard_latin1_to_utf8((const uint8_t *)"", 0, &ulen);
    CHECK(u != NULL && ulen == 0 && u[0] == '\0');
    free(u);
}

static volatile sig_atomic_t g_usr1_hits = 0;
static void usr1_noop(int sig) {
    (void)sig;
    ++g_usr1_hits;
}

static void *usr1_spammer(void *arg) {
    atomic_bool *stop = (atomic_bool *)arg;
    struct timespec nap = { .tv_sec = 0, .tv_nsec = 2 * 1000 * 1000 };
    while (!atomic_load(stop)) {
        (void)kill(getpid(), SIGUSR1);
        nanosleep(&nap, NULL);
    }
    return NULL;
}

static void test_write_xsel_argv_timeout_and_eintr(void) {
    char tmpdir[] = "/tmp/tr-clip-test-XXXXXX";
    CHECK(mkdtemp(tmpdir) != NULL);

    char *orig_path = getenv("PATH");
    char saved_path[4096];
    snprintf(saved_path, sizeof(saved_path), "%s", orig_path ? orig_path : "");

    char xclip_path[64];
    char xsel_path[64];
    char trace_path[64];
    char pwn_path[64];
    char store_path[64];
    snprintf(xclip_path, sizeof(xclip_path), "%s/xclip", tmpdir);
    snprintf(xsel_path, sizeof(xsel_path), "%s/xsel", tmpdir);
    snprintf(trace_path, sizeof(trace_path), "%s/trace.log", tmpdir);
    snprintf(pwn_path, sizeof(pwn_path), "%s/pwned", tmpdir);
    snprintf(store_path, sizeof(store_path), "%s/xsel.buf", tmpdir);

    CHECK(setenv("PATH", tmpdir, 1) == 0);
    const int fd_before = count_open_fds();

    /* 1. Zero shell interpretation of MIME or payload */
    write_exec_script(xclip_path, "#!/bin/sh\nPATH=/usr/bin:/bin\ncat >/dev/null\nexit 0\n");
    char evil_mime[128];
    snprintf(evil_mime, sizeof(evil_mime), "text/plain;$(touch %s)", pwn_path);
    const char *evil_payload = "$(touch /tmp/should-not-exist); `id`";
    CHECK(tr_clipboard_x11_write(evil_mime, (const uint8_t *)evil_payload,
                                 strlen(evil_payload)) == 0);
    CHECK(access(pwn_path, F_OK) != 0);

    /* 2. Timeout kills hanging xclip without zombie or FD leak */
    write_exec_script(xclip_path, "#!/bin/sh\nPATH=/usr/bin:/bin\nexec sleep 10\n");
    int64_t t0 = now_ms();
    CHECK(tr_clipboard_x11_write("text/plain;charset=utf-8",
                                 (const uint8_t *)"x", 1) == -1);
    int64_t elapsed = now_ms() - t0;
    CHECK(elapsed >= 1000 && elapsed < 3500);
    CHECK(count_open_fds() == fd_before);

    /* 3. sigtimedwait EINTR must not leak pending SIGPIPE and kill caller */
    write_exec_script(xclip_path, "#!/bin/sh\nexit 1\n");
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        signal(SIGPIPE, SIG_DFL);
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = usr1_noop;
        sigaction(SIGUSR1, &sa, NULL);

        atomic_bool stop;
        atomic_init(&stop, false);
        pthread_t thr;
        if (pthread_create(&thr, NULL, usr1_spammer, &stop) != 0) _exit(2);

        size_t big_len = 256 * 1024;
        uint8_t *big = (uint8_t *)malloc(big_len);
        if (!big) _exit(3);
        memset(big, 'A', big_len);
        int rc = tr_clipboard_x11_write("text/plain;charset=utf-8", big, big_len);
        free(big);

        atomic_store(&stop, true);
        pthread_join(thr, NULL);
        _exit(rc == -1 ? 0 : 4);
    }
    int st = 0;
    CHECK(waitpid(pid, &st, 0) == pid);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);

    /* 4. xsel-only PATH: read MUST fail closed (never invoke xsel --output); write plain text works */
    CHECK(unlink(xclip_path) == 0);
    char script[1024];
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "PATH=/usr/bin:/bin\n"
             "echo \"$*\" >> '%s'\n"
             "for a in \"$@\"; do\n"
             "  if [ \"$a\" = \"--input\" ]; then cat > '%s'; exit 0; fi\n"
             "  if [ \"$a\" = \"--output\" ]; then printf 'SECRET_VIA_XSEL'; exit 0; fi\n"
             "done\n"
             "exit 1\n",
             trace_path, store_path);
    write_exec_script(xsel_path, script);

    const char *msg = "xsel-utf8-你好";
    CHECK(tr_clipboard_x11_write("text/plain;charset=utf-8",
                                 (const uint8_t *)msg, strlen(msg)) == 0);
    FILE *sf = fopen(store_path, "r");
    CHECK(sf != NULL);
    char stored[64] = {0};
    size_t sn = fread(stored, 1, sizeof(stored) - 1, sf);
    fclose(sf);
    CHECK(sn == strlen(msg) && memcmp(stored, msg, sn) == 0);

    CHECK(tr_clipboard_x11_write("image/png", (const uint8_t *)"PNG", 3) == -1);

    char mime[128] = {0};
    uint8_t *data = NULL;
    size_t len = 0;
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL && len == 0);

    FILE *tf = fopen(trace_path, "r");
    CHECK(tf != NULL);
    char trace[512] = {0};
    size_t tn = fread(trace, 1, sizeof(trace) - 1, tf);
    CHECK(!ferror(tf) && tn > 0);
    fclose(tf);
    CHECK(strstr(trace, "--output") == NULL);

    /* tr_omarchy_copy_text falls back to xsel under TR_BACKEND_X11 */
    tr_display_backend_set_override(TR_BACKEND_X11);
    CHECK(tr_omarchy_copy_text("omarchy-xsel-ok"));
    tr_display_backend_set_override(TR_BACKEND_NONE);

    CHECK(count_open_fds() == fd_before);
    CHECK(setenv("PATH", saved_path, 1) == 0);

    unlink(store_path);
    unlink(xsel_path);
    unlink(trace_path);
    unlink(pwn_path);
    rmdir(tmpdir);
}

static void test_wayland_fail_closed_and_parsing(void) {
    char tmpdir[] = "/tmp/tr-wlclip-test-XXXXXX";
    CHECK(mkdtemp(tmpdir) != NULL);

    char *orig_path = getenv("PATH");
    char saved_path[4096];
    snprintf(saved_path, sizeof(saved_path), "%s", orig_path ? orig_path : "");

    char wl_path[64];
    char trace_path[64];
    snprintf(wl_path, sizeof(wl_path), "%s/wl-paste", tmpdir);
    snprintf(trace_path, sizeof(trace_path), "%s/trace.log", tmpdir);
    CHECK(setenv("PATH", tmpdir, 1) == 0);
    tr_display_backend_set_override(TR_BACKEND_WAYLAND);

    char mime[128] = {0};
    uint8_t *data = NULL;
    size_t len = 0;
    char script[1024];

    /* 1. --list-types exit 1 fails closed (no blind read) */
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "PATH=/usr/bin:/bin\n"
             "echo \"$*\" >> '%s'\n"
             "if [ \"$1\" = \"--list-types\" ]; then exit 1; fi\n"
             "printf 'LEAK'\n",
             trace_path);
    write_exec_script(wl_path, script);
    CHECK(tr_clipboard_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL);
    FILE *tf = fopen(trace_path, "r");
    CHECK(tf != NULL);
    char trace[512] = {0};
    size_t tn = fread(trace, 1, sizeof(trace) - 1, tf);
    fclose(tf);
    CHECK(tn > 0 && strstr(trace, "--no-newline") == NULL);
    unlink(trace_path);

    /* 2. --list-types >8KiB with password hint blocked cleanly (cap raised to 64KiB) */
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "PATH=/usr/bin:/bin\n"
             "echo \"$*\" >> '%s'\n"
             "if [ \"$1\" = \"--list-types\" ]; then\n"
             "  printf 'text/plain;charset=utf-8\\n'\n"
             "  seq -f 'application/x-pad-%%05g' 1 500\n"
             "  printf 'x-kde-passwordManagerHint\\n'\n"
             "  exit 0\n"
             "fi\n"
             "printf 'LEAK'\n",
             trace_path);
    write_exec_script(wl_path, script);
    CHECK(tr_clipboard_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL);
    tf = fopen(trace_path, "r");
    CHECK(tf != NULL);
    memset(trace, 0, sizeof(trace));
    tn = fread(trace, 1, sizeof(trace) - 1, tf);
    fclose(tf);
    CHECK(tn > 0 && strstr(trace, "--no-newline") == NULL);
    unlink(trace_path);

    /* 3. Leading ws + uppercase + ;param hint blocked */
    write_exec_script(wl_path,
                      "#!/bin/sh\n"
                      "if [ \"$1\" = \"--list-types\" ]; then\n"
                      "  printf 'text/plain\\n \\t X-KDE-PasswordManagerHint;v=1 \\t\\n'\n"
                      "  exit 0\n"
                      "fi\n"
                      "printf 'LEAK'\n");
    CHECK(tr_clipboard_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL);

    /* 4. Embedded NUL in --list-types fails closed */
    write_exec_script(wl_path,
                      "#!/bin/sh\n"
                      "if [ \"$1\" = \"--list-types\" ]; then\n"
                      "  printf 'text/plain\\n\\0x-kde-passwordManagerHint\\n'\n"
                      "  exit 0\n"
                      "fi\n"
                      "printf 'LEAK'\n");
    CHECK(tr_clipboard_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL);

    /* 5. tr_clipboard_read_text skips image/png-only clipboard */
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "PATH=/usr/bin:/bin\n"
             "echo \"$*\" >> '%s'\n"
             "if [ \"$1\" = \"--list-types\" ]; then printf 'image/png\\n'; exit 0; fi\n"
             "printf 'PNG_BYTES'\n",
             trace_path);
    write_exec_script(wl_path, script);
    mime[0] = '\0';
    CHECK(tr_clipboard_read_text(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL);
    tf = fopen(trace_path, "r");
    CHECK(tf != NULL);
    memset(trace, 0, sizeof(trace));
    tn = fread(trace, 1, sizeof(trace) - 1, tf);
    fclose(tf);
    CHECK(tn > 0 && strstr(trace, "image/png") == NULL);
    unlink(trace_path);

    /* 6. Normal UTF-8 read succeeds */
    write_exec_script(wl_path,
                      "#!/bin/sh\n"
                      "if [ \"$1\" = \"--list-types\" ]; then printf 'text/plain;charset=utf-8\\n'; exit 0; fi\n"
                      "printf 'wl-ok'\n");
    mime[0] = '\0';
    CHECK(tr_clipboard_read_text(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == 5 && memcmp(data, "wl-ok", 5) == 0);
    free(data);

    tr_display_backend_set_override(TR_BACKEND_NONE);
    CHECK(setenv("PATH", saved_path, 1) == 0);
    unlink(wl_path);
    rmdir(tmpdir);
}

/* ---------- In-process X11 selection owner fixture for native libX11 tests ---------- */

enum {
    TEST_SELECTION_REQUEST = 30,
    TEST_SELECTION_NOTIFY  = 31,
    TEST_PROPERTY_NOTIFY   = 28,
    TEST_XA_ATOM           = 4,
    TEST_XA_INTEGER        = 19,
    TEST_XA_STRING         = 31,
};

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window owner;
    Window requestor;
    Atom selection;
    Atom target;
    Atom property;
    Time time;
} test_sel_req_t;

enum {
    OWNER_MODE_NORMAL = 0,
    OWNER_MODE_HINT_VARIANT,
    OWNER_MODE_REJECT_TARGETS,
    OWNER_MODE_TIMEOUT_TARGETS,
    OWNER_MODE_SWITCH_OWNER_TOCTOU,
    OWNER_MODE_POST_READ_HINT_SWAP,
    OWNER_MODE_LATIN1_STRING,
    OWNER_MODE_PNG_ONLY,
    OWNER_MODE_INCR_UTF8,
    OWNER_MODE_INCR_STALE_NOTIFY,
    OWNER_MODE_MANY_ATOMS,
    OWNER_MODE_WATCH_DYNAMIC,
};

struct sel_fixture {
    tr_x11_libs_t libs;
    int (*set_owner)(Display *, Atom, Window, Time);
    Display *dpy;
    Window win;
    Window win2;
    Atom clipboard;
    Atom targets;
    Atom timestamp_atom;
    Atom utf8;
    Atom html_atom;
    Atom uri_atom;
    Atom string_atom;
    Atom png_atom;
    Atom hint_atom;
    Atom incr_atom;
    int mode;
    const uint8_t *payload;
    size_t payload_len;
    pthread_mutex_t mu;
    /* dyn_kind:
     * 0=utf8, 1=hint, 2=latin1, 3=png, 4=post_swap_hint,
     * 5=utf8+html, 6=utf8+png, 7=html_only, 8=uri_only,
     * 9=hang_targets_save, 10=hint_replay_saved, 11=drop_first_targets */
    int dyn_kind;
    unsigned long dyn_ts;
    bool dyn_has_ts;
    int dyn_targets_count;
    bool dyn_drop_once;
    bool has_saved_req;
    test_sel_req_t saved_req;
    uint8_t *dyn_payload;
    size_t dyn_payload_len;
    bool dyn_use_win2;
    bool dyn_clear;
    bool dyn_cmd_pending;
    atomic_bool ready;
    atomic_bool stop;
    atomic_int payload_served;
    atomic_int targets_served;
    pthread_t thr;
};

static void send_sel_notify(struct sel_fixture *fx, const test_sel_req_t *req, Atom prop) {
    XEvent resp;
    memset(&resp, 0, sizeof(resp));
    resp.xselection.type = TEST_SELECTION_NOTIFY;
    resp.xselection.display = req->display;
    resp.xselection.requestor = req->requestor;
    resp.xselection.selection = req->selection;
    resp.xselection.target = req->target;
    resp.xselection.property = prop;
    resp.xselection.time = req->time;
    (void)fx->libs.XSendEvent(fx->dpy, req->requestor, 0, 0L, &resp);
    (void)fx->libs.XFlush(fx->dpy);
}

static void handle_incr_send(struct sel_fixture *fx, const test_sel_req_t *req) {
    (void)fx->libs.XSelectInput(fx->dpy, req->requestor, TR_X11_PROPERTY_CHANGE_MASK);
    unsigned long sz = (unsigned long)fx->payload_len;
    (void)fx->libs.XChangeProperty(fx->dpy, req->requestor, req->property,
                                   fx->incr_atom, 32, TR_X11_PROP_MODE_REPLACE,
                                   (const unsigned char *)&sz, 1);
    send_sel_notify(fx, req, req->property);

    size_t off = 0;
    bool sent_eof = false;
    bool sent_stale = false;
    int64_t deadline = now_ms() + 3000;
    while (!atomic_load(&fx->stop) && !sent_eof && now_ms() < deadline) {
        if (fx->libs.XPending(fx->dpy) == 0) {
            struct pollfd pfd = { .fd = fx->libs.XConnectionNumber(fx->dpy), .events = POLLIN, .revents = 0 };
            if (poll(&pfd, 1, 20) <= 0) continue;
        }
        XEvent ev;
        fx->libs.XNextEvent(fx->dpy, &ev);
        if (ev.type == TEST_PROPERTY_NOTIFY &&
            ev.xproperty.window == req->requestor &&
            ev.xproperty.atom == req->property &&
            ev.xproperty.state == 1 /* PropertyDelete */) {
            if (fx->mode == OWNER_MODE_INCR_STALE_NOTIFY && !sent_stale) {
                sent_stale = true;
                XEvent stale;
                memset(&stale, 0, sizeof(stale));
                stale.xproperty.type = TEST_PROPERTY_NOTIFY;
                stale.xproperty.display = req->display;
                stale.xproperty.window = req->requestor;
                stale.xproperty.atom = req->property;
                stale.xproperty.state = TR_X11_PROPERTY_NEW_VALUE;
                (void)fx->libs.XSendEvent(fx->dpy, req->requestor, 0,
                                          TR_X11_PROPERTY_CHANGE_MASK, &stale);
                (void)fx->libs.XFlush(fx->dpy);
                struct timespec nap = { .tv_sec = 0, .tv_nsec = 20 * 1000 * 1000 };
                nanosleep(&nap, NULL);
            }
            size_t chunk = fx->payload_len - off;
            if (chunk > 5) chunk = 5;
            (void)fx->libs.XChangeProperty(fx->dpy, req->requestor, req->property,
                                           fx->utf8, 8, TR_X11_PROP_MODE_REPLACE,
                                           chunk > 0 ? fx->payload + off : (const unsigned char *)"",
                                           (int)chunk);
            (void)fx->libs.XFlush(fx->dpy);
            off += chunk;
            if (chunk == 0) sent_eof = true;
        }
    }
    atomic_fetch_add(&fx->payload_served, 1);
}

static void *sel_fixture_thread(void *arg) {
    struct sel_fixture *fx = (struct sel_fixture *)arg;
    fx->set_owner(fx->dpy, fx->clipboard, fx->win, TR_X11_CURRENT_TIME);
    fx->libs.XSync(fx->dpy, 0);
    atomic_store(&fx->ready, true);

    while (!atomic_load(&fx->stop)) {
        if (fx->mode == OWNER_MODE_WATCH_DYNAMIC) {
            pthread_mutex_lock(&fx->mu);
            if (fx->dyn_cmd_pending) {
                fx->dyn_cmd_pending = false;
                Window target_win = fx->dyn_clear ? TR_X11_NONE : (fx->dyn_use_win2 ? fx->win2 : fx->win);
                fx->set_owner(fx->dpy, fx->clipboard, target_win, TR_X11_CURRENT_TIME);
                fx->libs.XSync(fx->dpy, 0);
            }
            pthread_mutex_unlock(&fx->mu);
        }
        if (fx->libs.XPending(fx->dpy) == 0) {
            struct pollfd pfd = { .fd = fx->libs.XConnectionNumber(fx->dpy), .events = POLLIN, .revents = 0 };
            if (poll(&pfd, 1, 10) <= 0) continue;
        }
        XEvent ev;
        fx->libs.XNextEvent(fx->dpy, &ev);
        if (ev.type != TEST_SELECTION_REQUEST) continue;
        const test_sel_req_t *req = (const test_sel_req_t *)&ev;
        if (req->property == TR_X11_NONE) {
            send_sel_notify(fx, req, TR_X11_NONE);
            continue;
        }

        if (fx->mode == OWNER_MODE_WATCH_DYNAMIC) {
            pthread_mutex_lock(&fx->mu);
            int kind = fx->dyn_kind;
            bool has_ts = fx->dyn_has_ts;
            unsigned long ts = fx->dyn_ts;
            int tc = fx->dyn_targets_count;
            bool drop_now = false;
            bool replay_stale = false;
            test_sel_req_t stale_req;
            memset(&stale_req, 0, sizeof(stale_req));
            if (req->target == fx->targets) {
                fx->dyn_targets_count++;
                if (kind == 9) {
                    fx->saved_req = *req;
                    fx->has_saved_req = true;
                    drop_now = true;
                } else if (kind == 10 && fx->has_saved_req) {
                    stale_req = fx->saved_req;
                    fx->has_saved_req = false;
                    replay_stale = true;
                } else if (kind == 11 && fx->dyn_drop_once) {
                    fx->dyn_drop_once = false;
                    drop_now = true;
                }
            }
            uint8_t *dp = fx->dyn_payload;
            size_t dlen = fx->dyn_payload_len;
            uint8_t *copy = NULL;
            if ((req->target == fx->utf8 || req->target == fx->string_atom ||
                 req->target == fx->png_atom || req->target == fx->html_atom ||
                 req->target == fx->uri_atom) &&
                dp && dlen > 0) {
                copy = (uint8_t *)malloc(dlen);
                if (copy) memcpy(copy, dp, dlen);
            }
            pthread_mutex_unlock(&fx->mu);

            if (drop_now) {
                free(copy);
                continue;
            }
            if (replay_stale) {
                unsigned long fake_list[2] = { (unsigned long)fx->targets, (unsigned long)fx->utf8 };
                (void)fx->libs.XChangeProperty(fx->dpy, stale_req.requestor, stale_req.property,
                                               (Atom)TEST_XA_ATOM, 32, TR_X11_PROP_MODE_REPLACE,
                                               (const unsigned char *)fake_list, 2);
                send_sel_notify(fx, &stale_req, stale_req.property);
            }

            if (req->target == fx->timestamp_atom) {
                if (has_ts) {
                    (void)fx->libs.XChangeProperty(fx->dpy, req->requestor, req->property,
                                                   (Atom)TEST_XA_INTEGER, 32, TR_X11_PROP_MODE_REPLACE,
                                                   (const unsigned char *)&ts, 1);
                    send_sel_notify(fx, req, req->property);
                } else {
                    send_sel_notify(fx, req, TR_X11_NONE);
                }
            } else if (req->target == fx->targets) {
                unsigned long list[5];
                int n = 0;
                list[n++] = (unsigned long)fx->targets;
                if (has_ts) list[n++] = (unsigned long)fx->timestamp_atom;
                if (kind == 1 || kind == 10 || (kind == 4 && tc >= 1)) {
                    list[n++] = (unsigned long)fx->utf8;
                    list[n++] = (unsigned long)fx->hint_atom;
                } else if (kind == 2) {
                    list[n++] = (unsigned long)fx->string_atom;
                } else if (kind == 3) {
                    list[n++] = (unsigned long)fx->png_atom;
                } else if (kind == 5) {
                    list[n++] = (unsigned long)fx->utf8;
                    list[n++] = (unsigned long)fx->html_atom;
                } else if (kind == 6) {
                    list[n++] = (unsigned long)fx->utf8;
                    list[n++] = (unsigned long)fx->png_atom;
                } else if (kind == 7) {
                    list[n++] = (unsigned long)fx->html_atom;
                } else if (kind == 8) {
                    list[n++] = (unsigned long)fx->uri_atom;
                } else {
                    list[n++] = (unsigned long)fx->utf8;
                }
                (void)fx->libs.XChangeProperty(fx->dpy, req->requestor, req->property,
                                               (Atom)TEST_XA_ATOM, 32, TR_X11_PROP_MODE_REPLACE,
                                               (const unsigned char *)list, n);
                send_sel_notify(fx, req, req->property);
            } else if (req->target == fx->utf8 || req->target == fx->string_atom ||
                       req->target == fx->png_atom || req->target == fx->html_atom ||
                       req->target == fx->uri_atom) {
                (void)fx->libs.XChangeProperty(fx->dpy, req->requestor, req->property,
                                               req->target, 8, TR_X11_PROP_MODE_REPLACE,
                                               copy ? copy : (const unsigned char *)"", (int)dlen);
                atomic_fetch_add(&fx->payload_served, 1);
                send_sel_notify(fx, req, req->property);
            } else {
                send_sel_notify(fx, req, TR_X11_NONE);
            }
            free(copy);
            continue;
        }

        if (req->target == fx->targets) {
            int tc = atomic_fetch_add(&fx->targets_served, 1);
            if (fx->mode == OWNER_MODE_TIMEOUT_TARGETS) {
                continue;
            }
            if (fx->mode == OWNER_MODE_REJECT_TARGETS) {
                send_sel_notify(fx, req, TR_X11_NONE);
                continue;
            }
            if (fx->mode == OWNER_MODE_MANY_ATOMS) {
                unsigned long many[2048];
                many[0] = (unsigned long)fx->targets;
                for (int i = 1; i < 2047; ++i) {
                    many[i] = (unsigned long)fx->png_atom;
                }
                many[2047] = (unsigned long)fx->utf8;
                (void)fx->libs.XChangeProperty(fx->dpy, req->requestor, req->property,
                                               (Atom)TEST_XA_ATOM, 32, TR_X11_PROP_MODE_REPLACE,
                                               (const unsigned char *)many, 2048);
                send_sel_notify(fx, req, req->property);
                continue;
            }
            unsigned long list[4];
            int n = 0;
            list[n++] = (unsigned long)fx->targets;
            if (fx->mode == OWNER_MODE_HINT_VARIANT) {
                list[n++] = (unsigned long)fx->utf8;
                list[n++] = (unsigned long)fx->hint_atom;
            } else if (fx->mode == OWNER_MODE_POST_READ_HINT_SWAP && tc >= 1) {
                list[n++] = (unsigned long)fx->utf8;
                list[n++] = (unsigned long)fx->hint_atom;
            } else if (fx->mode == OWNER_MODE_LATIN1_STRING) {
                list[n++] = (unsigned long)fx->string_atom;
            } else if (fx->mode == OWNER_MODE_PNG_ONLY) {
                list[n++] = (unsigned long)fx->png_atom;
            } else {
                list[n++] = (unsigned long)fx->utf8;
            }
            (void)fx->libs.XChangeProperty(fx->dpy, req->requestor, req->property,
                                           (Atom)TEST_XA_ATOM, 32, TR_X11_PROP_MODE_REPLACE,
                                           (const unsigned char *)list, n);
            if (fx->mode == OWNER_MODE_SWITCH_OWNER_TOCTOU) {
                fx->set_owner(fx->dpy, fx->clipboard, fx->win2, TR_X11_CURRENT_TIME);
                (void)fx->libs.XFlush(fx->dpy);
            }
            send_sel_notify(fx, req, req->property);
        } else if (req->target == fx->utf8 || req->target == fx->string_atom ||
                   req->target == fx->png_atom) {
            if (fx->mode == OWNER_MODE_INCR_UTF8 || fx->mode == OWNER_MODE_INCR_STALE_NOTIFY) {
                handle_incr_send(fx, req);
                continue;
            }
            Atom out_type = req->target;
            (void)fx->libs.XChangeProperty(fx->dpy, req->requestor, req->property,
                                           out_type, 8, TR_X11_PROP_MODE_REPLACE,
                                           fx->payload, (int)fx->payload_len);
            atomic_fetch_add(&fx->payload_served, 1);
            send_sel_notify(fx, req, req->property);
        } else {
            send_sel_notify(fx, req, TR_X11_NONE);
        }
    }
    return NULL;
}

static void fixture_start(struct sel_fixture *fx, int mode,
                          const uint8_t *payload, size_t payload_len) {
    memset(fx, 0, sizeof(*fx));
    CHECK(tr_x11_load(&fx->libs));
    tr_x11_install_error_handler(&fx->libs);
    void *sym = dlsym(fx->libs.x11_so, "XSetSelectionOwner");
    CHECK(sym != NULL);
    memcpy(&fx->set_owner, &sym, sizeof(fx->set_owner));

    fx->dpy = fx->libs.XOpenDisplay(NULL);
    CHECK(fx->dpy != NULL);
    const Window root = fx->libs.XRootWindow(fx->dpy, fx->libs.XDefaultScreen(fx->dpy));
    fx->win = fx->libs.XCreateSimpleWindow(fx->dpy, root, -10, -10, 1, 1, 0, 0, 0);
    fx->win2 = fx->libs.XCreateSimpleWindow(fx->dpy, root, -10, -10, 1, 1, 0, 0, 0);
    CHECK(fx->win != 0 && fx->win2 != 0);

    fx->clipboard = fx->libs.XInternAtom(fx->dpy, "CLIPBOARD", 0);
    fx->targets = fx->libs.XInternAtom(fx->dpy, "TARGETS", 0);
    fx->timestamp_atom = fx->libs.XInternAtom(fx->dpy, "TIMESTAMP", 0);
    fx->utf8 = fx->libs.XInternAtom(fx->dpy, "UTF8_STRING", 0);
    fx->html_atom = fx->libs.XInternAtom(fx->dpy, "text/html", 0);
    fx->uri_atom = fx->libs.XInternAtom(fx->dpy, "text/uri-list", 0);
    fx->string_atom = (Atom)TEST_XA_STRING;
    fx->png_atom = fx->libs.XInternAtom(fx->dpy, "image/png", 0);
    fx->hint_atom = fx->libs.XInternAtom(fx->dpy, " \t X-KDE-PasswordManagerHint;v=1 ", 0);
    fx->incr_atom = fx->libs.XInternAtom(fx->dpy, "INCR", 0);
    fx->mode = mode;
    fx->payload = payload;
    fx->payload_len = payload_len;
    CHECK(pthread_mutex_init(&fx->mu, NULL) == 0);
    if (mode == OWNER_MODE_WATCH_DYNAMIC && payload && payload_len > 0) {
        fx->dyn_payload = (uint8_t *)malloc(payload_len);
        CHECK(fx->dyn_payload != NULL);
        memcpy(fx->dyn_payload, payload, payload_len);
        fx->dyn_payload_len = payload_len;
        fx->dyn_has_ts = true;
        fx->dyn_ts = 100UL;
    }
    atomic_init(&fx->ready, false);
    atomic_init(&fx->stop, false);
    atomic_init(&fx->payload_served, 0);
    atomic_init(&fx->targets_served, 0);

    CHECK(pthread_create(&fx->thr, NULL, sel_fixture_thread, fx) == 0);
    while (!atomic_load(&fx->ready)) {
        struct timespec nap = { .tv_sec = 0, .tv_nsec = 1000000L };
        nanosleep(&nap, NULL);
    }
}

static void fixture_dyn_set(struct sel_fixture *fx, int kind,
                            const uint8_t *data, size_t len,
                            unsigned long ts, bool use_win2, bool clear_owner) {
    pthread_mutex_lock(&fx->mu);
    free(fx->dyn_payload);
    fx->dyn_payload = NULL;
    fx->dyn_payload_len = 0;
    if (data && len > 0) {
        fx->dyn_payload = (uint8_t *)malloc(len);
        CHECK(fx->dyn_payload != NULL);
        memcpy(fx->dyn_payload, data, len);
        fx->dyn_payload_len = len;
    }
    fx->dyn_kind = kind;
    fx->dyn_has_ts = true;
    fx->dyn_ts = ts;
    fx->dyn_targets_count = 0;
    fx->dyn_drop_once = (kind == 11);
    fx->dyn_use_win2 = use_win2;
    fx->dyn_clear = clear_owner;
    fx->dyn_cmd_pending = true;
    pthread_mutex_unlock(&fx->mu);
    for (int i = 0; i < 100; ++i) {
        pthread_mutex_lock(&fx->mu);
        bool done = !fx->dyn_cmd_pending;
        pthread_mutex_unlock(&fx->mu);
        if (done) break;
        struct timespec nap = { .tv_sec = 0, .tv_nsec = 2 * 1000 * 1000 };
        nanosleep(&nap, NULL);
    }
}

static void fixture_stop(struct sel_fixture *fx) {
    atomic_store(&fx->stop, true);
    pthread_join(fx->thr, NULL);
    free(fx->dyn_payload);
    fx->dyn_payload = NULL;
    pthread_mutex_destroy(&fx->mu);
    fx->libs.XDestroyWindow(fx->dpy, fx->win);
    fx->libs.XDestroyWindow(fx->dpy, fx->win2);
    fx->libs.XCloseDisplay(fx->dpy);
    tr_x11_unload(&fx->libs);
}

static bool can_open_x11_display(void) {
    tr_x11_libs_t libs;
    if (!tr_x11_load(&libs)) return false;
    Display *dpy = libs.XOpenDisplay(NULL);
    bool ok = (dpy != NULL);
    if (dpy) libs.XCloseDisplay(dpy);
    tr_x11_unload(&libs);
    return ok;
}

static void test_xvfb_native_and_xclip(void) {
    const char *env_dpy = getenv("DISPLAY");
    const char *req_env = getenv("TR_REQUIRE_X11_TESTS");
    const bool require = (req_env && req_env[0] && strcmp(req_env, "0") != 0);
    if (!env_dpy || !env_dpy[0] || !tr_proc_find_in_path("xclip")) {
        if (require) {
            fprintf(stderr, "DISPLAY or xclip missing with TR_REQUIRE_X11_TESTS\n");
            exit(1);
        }
        return;
    }
    if (!can_open_x11_display()) {
        if (require) {
            fprintf(stderr, "XOpenDisplay failed with TR_REQUIRE_X11_TESTS\n");
            exit(1);
        }
        return;
    }

    const int fd_before = count_open_fds();
    char mime[128];
    uint8_t *data = NULL;
    size_t len = 0;
    struct sel_fixture fx;

    /* 1. Hint variant (ws + uppercase + ;param) blocks without serving payload */
    fixture_start(&fx, OWNER_MODE_HINT_VARIANT, (const uint8_t *)"TOP_SECRET", 10);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL && atomic_load(&fx.payload_served) == 0);
    fixture_stop(&fx);

    /* 2. TARGETS rejected -> fail closed, payload not served */
    fixture_start(&fx, OWNER_MODE_REJECT_TARGETS, (const uint8_t *)"TOP_SECRET", 10);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL && atomic_load(&fx.payload_served) == 0);
    fixture_stop(&fx);

    /* 3. TARGETS timeout -> fail closed within bounded time */
    fixture_start(&fx, OWNER_MODE_TIMEOUT_TARGETS, (const uint8_t *)"TOP_SECRET", 10);
    int64_t t0 = now_ms();
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(now_ms() - t0 < 3500);
    CHECK(data == NULL && atomic_load(&fx.payload_served) == 0);
    fixture_stop(&fx);

    /* 4. Owner switch TOCTOU -> fail closed */
    fixture_start(&fx, OWNER_MODE_SWITCH_OWNER_TOCTOU, (const uint8_t *)"TOP_SECRET", 10);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL && atomic_load(&fx.payload_served) == 0);
    fixture_stop(&fx);

    /* 5. Post-read TARGETS swap to password hint -> discards payload and returns -1 */
    fixture_start(&fx, OWNER_MODE_POST_READ_HINT_SWAP, (const uint8_t *)"TOP_SECRET", 10);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL && atomic_load(&fx.payload_served) == 1);
    fixture_stop(&fx);

    /* 6. Latin-1 STRING \xe9 -> UTF-8 \xc3\xa9 */
    fixture_start(&fx, OWNER_MODE_LATIN1_STRING, (const uint8_t *)"\xe9", 1);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == 2 && data[0] == 0xc3 && data[1] == 0xa9 && data[2] == '\0');
    CHECK(strcmp(mime, "text/plain;charset=utf-8") == 0);
    free(data);
    data = NULL;
    fixture_stop(&fx);

    /* 7. image/png-only: read_text skips without fetching; read returns binary with NUL */
    const uint8_t png_bytes[] = { 0x89, 'P', 'N', 'G', 0x00, 0x01, 0x02 };
    fixture_start(&fx, OWNER_MODE_PNG_ONLY, png_bytes, sizeof(png_bytes));
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read_text(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL && atomic_load(&fx.payload_served) == 0);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == sizeof(png_bytes) && memcmp(data, png_bytes, len) == 0);
    CHECK(strcmp(mime, "image/png") == 0);
    free(data);
    data = NULL;
    fixture_stop(&fx);

    /* 8. Bounded INCR multi-chunk UTF-8 transfer */
    const char *incr_msg = "Hello-INCR-世界-chunked";
    fixture_start(&fx, OWNER_MODE_INCR_UTF8, (const uint8_t *)incr_msg, strlen(incr_msg));
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == strlen(incr_msg) && memcmp(data, incr_msg, len) == 0);
    CHECK(strcmp(mime, "text/plain;charset=utf-8") == 0);
    free(data);
    data = NULL;
    fixture_stop(&fx);

    /* 8b. Stale PropertyNotify(NEW_VALUE) on deleted prop must NOT terminate INCR early (#69-2) */
    fixture_start(&fx, OWNER_MODE_INCR_STALE_NOTIFY, (const uint8_t *)"hello", 5);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == 5 && memcmp(data, "hello", 5) == 0);
    free(data);
    data = NULL;
    fixture_stop(&fx);

    /* 8c. Large TARGETS list (2048 atoms) completes cleanly with deadline guard (#68-3) */
    fixture_start(&fx, OWNER_MODE_MANY_ATOMS, (const uint8_t *)"many-ok", 7);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == 7 && memcmp(data, "many-ok", 7) == 0);
    free(data);
    data = NULL;
    fixture_stop(&fx);

    /* 9. Real xclip write -> native libX11 read roundtrips */
    tr_display_backend_set_override(TR_BACKEND_X11);
    const char *text = "Hello 世界 🚀\nLine 2";
    CHECK(tr_clipboard_write("text/plain;charset=utf-8",
                             (const uint8_t *)text, strlen(text)) == 0);
    mime[0] = '\0';
    CHECK(tr_clipboard_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == strlen(text) && memcmp(data, text, len) == 0);
    CHECK(strcmp(mime, "text/plain;charset=utf-8") == 0);
    free(data);
    data = NULL;

    const char *html = "<p><strong>TailRemote</strong> X11</p>";
    CHECK(tr_clipboard_x11_write("text/html", (const uint8_t *)html, strlen(html)) == 0);
    snprintf(mime, sizeof(mime), "text/html");
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == strlen(html) && memcmp(data, html, len) == 0);
    CHECK(strcmp(mime, "text/html") == 0);
    free(data);
    data = NULL;

    const char *uris = "file:///tmp/demo%20file.txt\r\n";
    CHECK(tr_clipboard_x11_write("text/uri-list", (const uint8_t *)uris, strlen(uris)) == 0);
    snprintf(mime, sizeof(mime), "text/uri-list");
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == strlen(uris) && memcmp(data, uris, len) == 0);
    CHECK(strcmp(mime, "text/uri-list") == 0);
    free(data);
    data = NULL;

    const char *url = "https://host.ts.net/?k=世界";
    CHECK(tr_omarchy_copy_text(url));
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == strlen(url) && memcmp(data, url, len) == 0);
    free(data);
    data = NULL;

    CHECK(tr_clipboard_x11_write("x-kde-passwordManagerHint",
                                 (const uint8_t *)"secret", 6) == 0);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL);

    tr_display_backend_set_override(TR_BACKEND_NONE);
    CHECK(count_open_fds() == fd_before);
}

static void test_xvfb_watch_lifecycle(void) {
    const char *env_dpy = getenv("DISPLAY");
    const char *req_env = getenv("TR_REQUIRE_X11_TESTS");
    const bool require = (req_env && req_env[0] && strcmp(req_env, "0") != 0);
    if (!env_dpy || !env_dpy[0] || !tr_proc_find_in_path("xclip")) {
        if (require) exit(1);
        return;
    }
    if (!can_open_x11_display()) {
        if (require) exit(1);
        return;
    }

    const int fd_before = count_open_fds();
    struct sel_fixture fx;
    fixture_start(&fx, OWNER_MODE_WATCH_DYNAMIC, (const uint8_t *)"baseline", 8);

    tr_clip_x11_watch_t *w = tr_clip_x11_watch_open();
    CHECK(w != NULL);

    uint8_t *text = NULL;
    size_t tlen = 0;
    bool fetch_only = false;

    /* 1. First poll builds silent baseline (must NOT emit "baseline") */
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
    CHECK(text == NULL && tlen == 0 && !fetch_only);

    /* 2. Repeat poll with no change -> NONE */
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);

    /* 3. Switch owner with new text -> TR_CLIP_EVT_TEXT */
    fixture_dyn_set(&fx, 0, (const uint8_t *)"owner2-text", 11, 200UL, true, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_TEXT);
    CHECK(text != NULL && tlen == 11 && memcmp(text, "owner2-text", 11) == 0 && !fetch_only);
    free(text);
    text = NULL;

    /* 4. Same owner changes TIMESTAMP with new text -> TR_CLIP_EVT_TEXT */
    fixture_dyn_set(&fx, 0, (const uint8_t *)"ts-update", 9, 300UL, true, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_TEXT);
    CHECK(text != NULL && tlen == 9 && memcmp(text, "ts-update", 9) == 0 && !fetch_only);
    free(text);
    text = NULL;

    /* 5. Repeat poll with same TIMESTAMP -> NONE */
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);

    /* 6. x-kde-passwordManagerHint variant -> NONE (never emits TEXT/RICH/fetch_only) */
    atomic_store(&fx.payload_served, 0);
    fixture_dyn_set(&fx, 1, (const uint8_t *)"TOP_SECRET", 10, 400UL, false, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
    CHECK(text == NULL && !fetch_only && atomic_load(&fx.payload_served) == 0);

    /* 7. Post-read TARGETS swap to password hint -> NONE */
    fixture_dyn_set(&fx, 4, (const uint8_t *)"SWAP_SECRET", 11, 500UL, true, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
    CHECK(text == NULL && !fetch_only);

    /* 8. Latin-1 STRING \xe9 -> UTF-8 \xc3\xa9 */
    fixture_dyn_set(&fx, 2, (const uint8_t *)"\xe9", 1, 600UL, false, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_TEXT);
    CHECK(text != NULL && tlen == 2 && text[0] == 0xc3 && text[1] == 0xa9 && !fetch_only);
    free(text);
    text = NULL;

    /* 9. >64 KiB text -> TR_CLIP_EVT_TEXT with fetch_only=true and text=NULL */
    const size_t big_len = 70000u;
    uint8_t *big = (uint8_t *)malloc(big_len);
    CHECK(big != NULL);
    memset(big, 'Z', big_len);
    const uint64_t big_hash = tr_clipboard_x11_text_hash(big, big_len);
    fixture_dyn_set(&fx, 0, big, big_len, 700UL, true, false);
    free(big);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_TEXT);
    CHECK(text == NULL && tlen == 0 && fetch_only);

    /* 9b. >64 KiB text note_written(hash, len, false) suppresses fetch_only echo (#112-1) */
    tr_clip_x11_watch_note_written(w, big_hash, big_len, false);
    big = (uint8_t *)malloc(big_len);
    CHECK(big != NULL);
    memset(big, 'Z', big_len);
    fixture_dyn_set(&fx, 0, big, big_len, 750UL, false, false);
    free(big);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
    CHECK(text == NULL && !fetch_only);

    /* 10. image/png only -> TR_CLIP_EVT_RICH */
    const uint8_t png_bytes[] = { 0x89, 'P', 'N', 'G', 0x00, 0x01 };
    fixture_dyn_set(&fx, 3, png_bytes, sizeof(png_bytes), 800UL, false, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_RICH);
    CHECK(text == NULL && !fetch_only);

    /* 10b. Coexistence & pure rich targets (#112-7) */
    fixture_dyn_set(&fx, 5, (const uint8_t *)"html-plus-text", 14, 810UL, true, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_TEXT);
    CHECK(text != NULL && tlen == 14 && memcmp(text, "html-plus-text", 14) == 0);
    free(text); text = NULL;

    fixture_dyn_set(&fx, 6, (const uint8_t *)"png-plus-text", 13, 820UL, false, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_TEXT);
    CHECK(text != NULL && tlen == 13 && memcmp(text, "png-plus-text", 13) == 0);
    free(text); text = NULL;

    fixture_dyn_set(&fx, 7, (const uint8_t *)"<b>only</b>", 11, 830UL, true, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_RICH);

    fixture_dyn_set(&fx, 8, (const uint8_t *)"file:///tmp/a\r\n", 15, 840UL, false, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_RICH);

    /* 11. Multi-slot note_written echo suppression (A->B and A->rich, #112-3) */
    const char *echo_a = "echo-slot-A";
    const char *echo_b = "echo-slot-B";
    tr_clip_x11_watch_note_written(w, tr_clipboard_x11_text_hash((const uint8_t *)echo_a, strlen(echo_a)),
                                   strlen(echo_a), false);
    tr_clip_x11_watch_note_written(w, tr_clipboard_x11_text_hash((const uint8_t *)echo_b, strlen(echo_b)),
                                   strlen(echo_b), false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
    fixture_dyn_set(&fx, 0, (const uint8_t *)echo_a, strlen(echo_a), 900UL, true, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
    fixture_dyn_set(&fx, 0, (const uint8_t *)echo_b, strlen(echo_b), 910UL, false, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);

    tr_clip_x11_watch_note_written(w, tr_clipboard_x11_text_hash((const uint8_t *)"echo-ar", 7), 7, false);
    tr_clip_x11_watch_note_written(w, 0, 0, true);
    fixture_dyn_set(&fx, 0, (const uint8_t *)"echo-ar", 7, 920UL, true, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
    fixture_dyn_set(&fx, 3, png_bytes, sizeof(png_bytes), 930UL, false, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);

    /* Delayed xclip claim via real tr_clipboard_x11_write */
    const char *xclip_echo = "xclip-echo-世界";
    tr_clip_x11_watch_note_written(w, tr_clipboard_x11_text_hash((const uint8_t *)xclip_echo, strlen(xclip_echo)),
                                   strlen(xclip_echo), false);
    CHECK(tr_clipboard_x11_write("text/plain;charset=utf-8",
                                 (const uint8_t *)xclip_echo, strlen(xclip_echo)) == 0);
    bool saw_evt = false;
    for (int i = 0; i < 5; ++i) {
        if (tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) != TR_CLIP_EVT_NONE) {
            saw_evt = true;
            free(text);
            text = NULL;
        }
        struct timespec nap = { .tv_sec = 0, .tv_nsec = 20 * 1000 * 1000 };
        nanosleep(&nap, NULL);
    }
    CHECK(!saw_evt);

    /* 12. Clear owner to None, then copy new content -> fires normally */
    fixture_dyn_set(&fx, 0, NULL, 0, 1000UL, false, true);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
    fixture_dyn_set(&fx, 0, (const uint8_t *)"after-clear", 11, 1100UL, false, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_TEXT);
    CHECK(text != NULL && tlen == 11 && memcmp(text, "after-clear", 11) == 0 && !fetch_only);
    free(text);
    text = NULL;

    /* 13. Rich echo suppression */
    tr_clip_x11_watch_note_written(w, 0, 0, true);
    fixture_dyn_set(&fx, 3, png_bytes, sizeof(png_bytes), 1200UL, true, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);

    /* 14. UTF-8 2/3/4-byte, C0 control, truncated, overlong, surrogate, embedded NUL (#112-7) */
    const uint8_t utf8_ok[] = "\x01\t\n\xc3\xa9\xe4\xb8\xad\xf0\x9f\x9a\x80";
    fixture_dyn_set(&fx, 0, utf8_ok, sizeof(utf8_ok) - 1u, 1300UL, false, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_TEXT);
    CHECK(text != NULL && tlen == sizeof(utf8_ok) - 1u && memcmp(text, utf8_ok, tlen) == 0);
    free(text); text = NULL;

    static const struct { const uint8_t *b; size_t n; } k_bad_utf8[] = {
        { (const uint8_t *)"\xc3", 1 },
        { (const uint8_t *)"\xe4\xb8", 2 },
        { (const uint8_t *)"\xf0\x9f\x9a", 3 },
        { (const uint8_t *)"\xc0\xaf", 2 },
        { (const uint8_t *)"\xed\xa0\x80", 3 },
        { (const uint8_t *)"a\x00""b", 3 },
    };
    for (size_t i = 0; i < sizeof(k_bad_utf8) / sizeof(k_bad_utf8[0]); ++i) {
        fixture_dyn_set(&fx, 0, k_bad_utf8[i].b, k_bad_utf8[i].n, 1310UL + (unsigned long)i, (i & 1) != 0, false);
        CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
        CHECK(text == NULL && !fetch_only);
    }

    /* 15. Slow owner A times out -> switch to password owner B with stale replay -> zero payload fetch (#110-1) */
    fixture_dyn_set(&fx, 9, (const uint8_t *)"SLOW_A", 6, 1400UL, false, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
    atomic_store(&fx.payload_served, 0);
    fixture_dyn_set(&fx, 10, (const uint8_t *)"PWD_B_SECRET", 12, 1500UL, true, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
    CHECK(text == NULL && !fetch_only && atomic_load(&fx.payload_served) == 0);

    /* 16. Transient non-blocked timeout retries once and succeeds (#112-6) */
    fixture_dyn_set(&fx, 11, (const uint8_t *)"retry-ok", 8, 1600UL, false, false);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_NONE);
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, NULL) == TR_CLIP_EVT_TEXT);
    CHECK(text != NULL && tlen == 8 && memcmp(text, "retry-ok", 8) == 0);
    free(text); text = NULL;

    /* 17. stop_flag=true returns NONE immediately even with hanging owner (#110-4) */
    atomic_bool stop_now;
    atomic_init(&stop_now, true);
    fixture_dyn_set(&fx, 9, (const uint8_t *)"HANG", 4, 1700UL, true, false);
    int64_t ts0 = now_ms();
    CHECK(tr_clip_x11_watch_poll(w, &text, &tlen, &fetch_only, &stop_now) == TR_CLIP_EVT_NONE);
    CHECK(now_ms() - ts0 < 100);

    tr_clip_x11_watch_close(w);
    fixture_stop(&fx);
    CHECK(count_open_fds() == fd_before);
}

int main(void) {
    test_parse_targets_and_latin1();
    test_write_xsel_argv_timeout_and_eintr();
    test_wayland_fail_closed_and_parsing();
    test_xvfb_native_and_xclip();
    test_xvfb_watch_lifecycle();
    printf("test_x11_clipboard: %d checks passed\n", g_checks);
    return 0;
}
