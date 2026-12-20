#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "panel/tr_panel_internal.h"
#include "panel/tr_panel_view.h"
#include "panel/tr_panel_x11.h"
#include "util/tr_display_backend.h"
#include "util/tr_x11_abi.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void send_key(const tr_x11_libs_t *x11, Display *dpy, Window w,
                     KeySym sym, unsigned int state) {
    KeyCode kc = x11->XKeysymToKeycode(dpy, sym);
    CHECK(kc != 0);
    XEvent ke;
    memset(&ke, 0, sizeof(ke));
    ke.xkey.type = TR_X11_KEY_PRESS;
    ke.xkey.display = dpy;
    ke.xkey.window = w;
    ke.xkey.keycode = kc;
    ke.xkey.state = state;
    ke.xkey.same_screen = 1;
    CHECK(x11->XSendEvent(dpy, w, 0, TR_X11_KEY_PRESS_MASK, &ke) != 0);
}

static void test_argb_mask_conversion(void) {
    /* One pixel: Cairo ARGB32 LE bytes = [B=0x11, G=0x22, R=0x33, A=0xFF] */
    const uint8_t src[4] = { 0x11, 0x22, 0x33, 0xFF };
    uint8_t dst[4] = {0};

    /* BGRX LE 32bpp */
    CHECK(tr_panel_x11_convert_argb(src, 1, 1, 4, dst, 4, 32, TR_X11_LSB_FIRST,
                                    0x00FF0000UL, 0x0000FF00UL, 0x000000FFUL));
    CHECK(dst[0] == 0x11 && dst[1] == 0x22 && dst[2] == 0x33);

    /* RGBX LE 32bpp (swapped red/blue masks) */
    memset(dst, 0, sizeof(dst));
    CHECK(tr_panel_x11_convert_argb(src, 1, 1, 4, dst, 4, 32, TR_X11_LSB_FIRST,
                                    0x000000FFUL, 0x0000FF00UL, 0x00FF0000UL));
    CHECK(dst[0] == 0x33 && dst[1] == 0x22 && dst[2] == 0x11);

    /* XRGB MSB_FIRST 32bpp */
    memset(dst, 0, sizeof(dst));
    CHECK(tr_panel_x11_convert_argb(src, 1, 1, 4, dst, 4, 32, TR_X11_MSB_FIRST,
                                    0x00FF0000UL, 0x0000FF00UL, 0x000000FFUL));
    CHECK(dst[0] == 0x00 && dst[1] == 0x33 && dst[2] == 0x22 && dst[3] == 0x11);

    /* 24bpp packed LSB_FIRST */
    memset(dst, 0xAA, sizeof(dst));
    CHECK(tr_panel_x11_convert_argb(src, 1, 1, 4, dst, 3, 24, TR_X11_LSB_FIRST,
                                    0x00FF0000UL, 0x0000FF00UL, 0x000000FFUL));
    CHECK(dst[0] == 0x11 && dst[1] == 0x22 && dst[2] == 0x33 && dst[3] == 0xAA);

    /* Unsupported masks / bpp must fail closed */
    CHECK(!tr_panel_x11_convert_argb(src, 1, 1, 4, dst, 4, 16, TR_X11_LSB_FIRST,
                                     0xF800UL, 0x07E0UL, 0x001FUL));
    CHECK(!tr_panel_x11_convert_argb(src, 1, 1, 4, dst, 4, 32, TR_X11_LSB_FIRST,
                                     0x00FF0000UL, 0x00FF0000UL, 0x000000FFUL));
    CHECK(!tr_panel_x11_convert_argb(src, 1, 1, 4, dst, 4, 32, TR_X11_LSB_FIRST,
                                     0x000F0000UL, 0x0000FF00UL, 0x000000FFUL));
    /* 24bpp must reject shift=24 mask */
    CHECK(!tr_panel_x11_convert_argb(src, 1, 1, 4, dst, 3, 24, TR_X11_LSB_FIRST,
                                     0xFF000000UL, 0x0000FF00UL, 0x000000FFUL));
    /* Overflow width * 4 must fail cleanly without signed overflow UB */
    CHECK(!tr_panel_x11_convert_argb(src, 0x20000000, 1, 4, dst, 4, 32, TR_X11_LSB_FIRST,
                                     0x00FF0000UL, 0x0000FF00UL, 0x000000FFUL));
}

static bool wait_for_output(int read_fd, const char *needle, int timeout_ms) {
    char buf[256];
    size_t used = 0;
    int elapsed = 0;
    while (elapsed < timeout_ms && used + 1 < sizeof(buf)) {
        struct pollfd pfd = { .fd = read_fd, .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1, 100);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (pr == 0) {
            elapsed += 100;
            continue;
        }
        ssize_t n = read(read_fd, buf + used, sizeof(buf) - 1 - used);
        if (n <= 0) break;
        used += (size_t)n;
        buf[used] = '\0';
        if (strstr(buf, needle) != NULL) {
            return true;
        }
    }
    return false;
}

static bool wait_for_mapped(int read_fd, int timeout_ms) {
    return wait_for_output(read_fd, "[panel] mapped", timeout_ms);
}

static bool has_class_tailremote(const tr_x11_libs_t *x11, Display *dpy, Window w) {
    XClassHint hint;
    memset(&hint, 0, sizeof(hint));
    if (x11->XGetClassHint(dpy, w, &hint) == 0) {
        return false;
    }
    bool match = (hint.res_name && strcmp(hint.res_name, "tailremote") == 0);
    if (hint.res_name) x11->XFree(hint.res_name);
    if (hint.res_class) x11->XFree(hint.res_class);
    return match;
}

static Window find_tailremote_window(const tr_x11_libs_t *x11, Display *dpy, Window root) {
    Atom stack_atom = x11->XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", 0);
    Atom list_atom = x11->XInternAtom(dpy, "_NET_CLIENT_LIST", 0);
    for (int attempt = 0; attempt < 100; ++attempt) {
        Atom props[2] = { stack_atom, list_atom };
        for (int p = 0; p < 2; ++p) {
            Atom actual_type = TR_X11_NONE;
            int actual_format = 0;
            unsigned long nitems = 0, bytes_after = 0;
            unsigned char *prop = NULL;
            if (x11->XGetWindowProperty(dpy, root, props[p], 0, 256, 0,
                                        TR_X11_ANY_PROPERTY_TYPE, &actual_type,
                                        &actual_format, &nitems, &bytes_after, &prop) == TR_X11_SUCCESS &&
                prop && actual_format == 32) {
                const Window *list = (const Window *)prop;
                for (unsigned long i = nitems; i-- > 0; ) {
                    if (has_class_tailremote(x11, dpy, list[i])) {
                        Window found = list[i];
                        x11->XFree(prop);
                        return found;
                    }
                }
            }
            if (prop) x11->XFree(prop);
        }
        usleep(25000);
    }
    return TR_X11_NONE;
}

static uint64_t hash_window_image(const tr_x11_libs_t *x11, Display *dpy, Window w,
                                  int width, int height, size_t *distinct_out) {
    XImage *img = x11->XGetImage(dpy, w, 0, 0, (unsigned)width, (unsigned)height,
                                 TR_X11_ALL_PLANES, TR_X11_ZPIXMAP);
    CHECK(img != NULL && img->data != NULL);
    uint64_t h = 1469598103934665603ULL;
    uint32_t seen[16];
    size_t seen_n = 0;
    for (int y = 0; y < height; y += 2) {
        const uint8_t *row = (const uint8_t *)img->data + (size_t)y * (size_t)img->bytes_per_line;
        for (int x = 0; x < width; x += 2) {
            uint32_t px = 0;
            memcpy(&px, row + (size_t)x * 4, 4);
            px &= 0x00FFFFFFU;
            h ^= px;
            h *= 1099511628211ULL;
            if (seen_n < 16) {
                bool dup = false;
                for (size_t i = 0; i < seen_n; ++i) {
                    if (seen[i] == px) { dup = true; break; }
                }
                if (!dup) seen[seen_n++] = px;
            }
        }
    }
    x11->XDestroyImage(img);
    if (distinct_out) *distinct_out = seen_n;
    return h;
}

static pid_t spawn_panel_child(int *stdout_fd_out) {
    int pfd[2];
    CHECK(pipe(pfd) == 0);
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        close(pfd[1]);
        setenv("TAILREMOTE_PANEL_NO_PEER_PROBE", "1", 1);
        setenv("TAILREMOTE_PANEL_TRACE_MAPPED", "1", 1);
        tr_display_backend_set_override(TR_BACKEND_X11);
        tr_panel_config_t cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.host_port = 17999; /* unused port: fast ECONNREFUSED */
        int rc = tr_panel_x11_run(&cfg);
        _exit(rc);
    }
    close(pfd[1]);
    *stdout_fd_out = pfd[0];
    return pid;
}

static int wait_child_exit(pid_t pid, int timeout_ms) {
    int elapsed = 0;
    while (elapsed < timeout_ms) {
        int st = 0;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            if (WIFEXITED(st)) return WEXITSTATUS(st);
            return -WTERMSIG(st);
        }
        usleep(25000);
        elapsed += 25;
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    return -999;
}

static void send_button(const tr_x11_libs_t *x11, Display *dpy, Window w,
                        int type, unsigned int button, int x, int y) {
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xbutton.type = type;
    ev.xbutton.display = dpy;
    ev.xbutton.window = w;
    ev.xbutton.x = x;
    ev.xbutton.y = y;
    ev.xbutton.button = button;
    ev.xbutton.same_screen = 1;
    long mask = (type == TR_X11_BUTTON_PRESS) ? TR_X11_BUTTON_PRESS_MASK : TR_X11_BUTTON_RELEASE_MASK;
    CHECK(x11->XSendEvent(dpy, w, 0, mask, &ev) != 0);
}

static void send_motion(const tr_x11_libs_t *x11, Display *dpy, Window w, int x, int y) {
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xmotion.type = TR_X11_MOTION_NOTIFY;
    ev.xmotion.display = dpy;
    ev.xmotion.window = w;
    ev.xmotion.x = x;
    ev.xmotion.y = y;
    ev.xmotion.same_screen = 1;
    CHECK(x11->XSendEvent(dpy, w, 0, TR_X11_POINTER_MOTION_MASK, &ev) != 0);
}

static void test_missing_display_fails_cleanly(void) {
    const char *orig = getenv("DISPLAY");
    char saved[256] = {0};
    if (orig) snprintf(saved, sizeof(saved), "%s", orig);

    unsetenv("DISPLAY");
    tr_panel_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    CHECK(tr_panel_x11_run(&cfg) != 0);

    if (saved[0]) {
        CHECK(setenv("DISPLAY", saved, 1) == 0);
    }
}

static void test_xvfb_panel_lifecycle(void) {
    const char *dpy_env = getenv("DISPLAY");
    const char *req_env = getenv("TR_REQUIRE_X11_TESTS");
    const bool require = (req_env && req_env[0] && strcmp(req_env, "0") != 0);
    if (!dpy_env || !dpy_env[0]) {
        if (require) {
            fprintf(stderr, "DISPLAY not set with TR_REQUIRE_X11_TESTS\n");
            exit(1);
        }
        return;
    }

    tr_x11_libs_t x11;
    if (!tr_x11_load(&x11)) {
        if (require) {
            fprintf(stderr, "libX11 unavailable\n");
            exit(1);
        }
        return;
    }
    tr_x11_install_error_handler(&x11);
    Display *dpy = x11.XOpenDisplay(NULL);
    if (!dpy) {
        tr_x11_unload(&x11);
        if (require) {
            fprintf(stderr, "XOpenDisplay failed\n");
            exit(1);
        }
        return;
    }
    int scr = x11.XDefaultScreen(dpy);
    Window root = x11.XRootWindow(dpy, scr);
    Atom wm_protocols = x11.XInternAtom(dpy, "WM_PROTOCOLS", 0);
    Atom wm_delete = x11.XInternAtom(dpy, "WM_DELETE_WINDOW", 0);

    /* Case 1: Map, verify WM_CLASS/size/pixels, click LAN/VPN tab, scroll, WM_DELETE_WINDOW exit 0 */
    int fd1 = -1;
    pid_t p1 = spawn_panel_child(&fd1);
    CHECK(wait_for_mapped(fd1, 5000));
    Window win = find_tailremote_window(&x11, dpy, root);
    CHECK(win != TR_X11_NONE);

    x11.XRaiseWindow(dpy, win);
    x11.XSync(dpy, 0);
    usleep(80000);

    XWindowAttributes attr;
    CHECK(x11.XGetWindowAttributes(dpy, win, &attr) != 0);
    CHECK(attr.map_state == TR_X11_IS_VIEWABLE);
    CHECK(attr.width >= TR_PANEL_MIN_W && attr.width <= TR_PANEL_MAX_W);
    CHECK(attr.height >= TR_PANEL_MIN_H && attr.height <= TR_PANEL_MAX_H);

    size_t distinct1 = 0;
    uint64_t h1 = hash_window_image(&x11, dpy, win, attr.width, attr.height, &distinct1);
    CHECK(distinct1 >= 4);

    /* Compute LAN/VPN tab center using layout helper and send real click + wheel events */
    tr_panel_state_t st;
    memset(&st, 0, sizeof(st));
    st.share_tab = TR_TAB_TAILSCALE;
    tr_layout_t layout;
    tr_panel_compute_layout(attr.width, attr.height, &st, &layout);
    int tx = (int)(layout.tab_direct.x + layout.tab_direct.w * 0.5);
    int ty = (int)(layout.tab_direct.y + layout.tab_direct.h * 0.5);

    send_motion(&x11, dpy, win, tx, ty);
    send_button(&x11, dpy, win, TR_X11_BUTTON_PRESS, TR_X11_BUTTON1, tx, ty);
    send_button(&x11, dpy, win, TR_X11_BUTTON_RELEASE, TR_X11_BUTTON1, tx, ty);
    send_button(&x11, dpy, win, TR_X11_BUTTON_PRESS, TR_X11_BUTTON5, tx, 300);
    send_button(&x11, dpy, win, TR_X11_BUTTON_PRESS, TR_X11_BUTTON4, tx, 300);
    x11.XFlush(dpy);
    usleep(120000);

    size_t distinct2 = 0;
    uint64_t h2 = hash_window_image(&x11, dpy, win, attr.width, attr.height, &distinct2);
    CHECK(distinct2 >= 4);
    CHECK(h2 != h1);

    /* Close cleanly via WM_DELETE_WINDOW */
    XEvent cm;
    memset(&cm, 0, sizeof(cm));
    cm.xclient.type = TR_X11_CLIENT_MESSAGE;
    cm.xclient.display = dpy;
    cm.xclient.window = win;
    cm.xclient.message_type = wm_protocols;
    cm.xclient.format = 32;
    cm.xclient.data.l[0] = (long)wm_delete;
    CHECK(x11.XSendEvent(dpy, win, 0, 0, &cm) != 0);
    x11.XFlush(dpy);
    CHECK(wait_child_exit(p1, 5000) == 0);
    close(fd1);

    /* Case 2: SIGTERM graceful exit 0 */
    int fd2 = -1;
    pid_t p2 = spawn_panel_child(&fd2);
    CHECK(wait_for_mapped(fd2, 5000));
    CHECK(kill(p2, SIGTERM) == 0);
    CHECK(wait_child_exit(p2, 5000) == 0);
    close(fd2);

    /* Case 3: Escape KeyPress closes cleanly with exit 0 */
    int fd3 = -1;
    pid_t p3 = spawn_panel_child(&fd3);
    CHECK(wait_for_mapped(fd3, 5000));
    Window win3 = find_tailremote_window(&x11, dpy, root);
    CHECK(win3 != TR_X11_NONE);
    KeyCode esc_kc = x11.XKeysymToKeycode(dpy, 0xff1bUL /* XK_Escape */);
    CHECK(esc_kc != 0);
    XEvent ke;
    memset(&ke, 0, sizeof(ke));
    ke.xkey.type = TR_X11_KEY_PRESS;
    ke.xkey.display = dpy;
    ke.xkey.window = win3;
    ke.xkey.keycode = esc_kc;
    ke.xkey.same_screen = 1;
    CHECK(x11.XSendEvent(dpy, win3, 0, TR_X11_KEY_PRESS_MASK, &ke) != 0);
    x11.XFlush(dpy);
    CHECK(wait_child_exit(p3, 5000) == 0);
    close(fd3);

    /* Case 4: port_editing blocks Ctrl+Q/Shift+1 and handles NumLock KP_1 cleanly */
    int fd4 = -1;
    pid_t p4 = spawn_panel_child(&fd4);
    CHECK(wait_for_mapped(fd4, 5000));
    Window win4 = find_tailremote_window(&x11, dpy, root);
    CHECK(win4 != TR_X11_NONE);
    x11.XRaiseWindow(dpy, win4);
    x11.XSync(dpy, 0);
    usleep(80000);

    XWindowAttributes a4;
    CHECK(x11.XGetWindowAttributes(dpy, win4, &a4) != 0);
    tr_panel_state_t st4;
    memset(&st4, 0, sizeof(st4));
    st4.share_tab = TR_TAB_DIRECT;
    st4.direct_port = 7444;
    tr_layout_t l4;
    tr_panel_compute_layout(a4.width, a4.height, &st4, &l4);

    /* Click LAN/VPN tab first, then click the ":7444" port pill near (x+190, card.y+26) */
    int tab_x = (int)(l4.tab_direct.x + l4.tab_direct.w * 0.5);
    int tab_y = (int)(l4.tab_direct.y + l4.tab_direct.h * 0.5);
    send_motion(&x11, dpy, win4, tab_x, tab_y);
    send_button(&x11, dpy, win4, TR_X11_BUTTON_PRESS, TR_X11_BUTTON1, tab_x, tab_y);
    send_button(&x11, dpy, win4, TR_X11_BUTTON_RELEASE, TR_X11_BUTTON1, tab_x, tab_y);
    x11.XFlush(dpy);
    usleep(80000);

    int pill_x = (int)(l4.share_card.x + 16.0 + 52.0 + 120.0);
    int pill_y = (int)(l4.share_card.y + 26.0);
    send_motion(&x11, dpy, win4, pill_x, pill_y);
    send_button(&x11, dpy, win4, TR_X11_BUTTON_PRESS, TR_X11_BUTTON1, pill_x, pill_y);
    send_button(&x11, dpy, win4, TR_X11_BUTTON_RELEASE, TR_X11_BUTTON1, pill_x, pill_y);
    x11.XFlush(dpy);
    usleep(80000);

    size_t d_before = 0;
    uint64_t h_before = hash_window_image(&x11, dpy, win4, a4.width, a4.height, &d_before);
    /* Shift+1 must NOT insert '1' */
    send_key(&x11, dpy, win4, '1', TR_X11_SHIFT_MASK);
    /* Ctrl+Q while editing must NOT close window */
    send_key(&x11, dpy, win4, 'q', TR_X11_CONTROL_MASK);
    x11.XFlush(dpy);
    usleep(100000);
    int alive_st = 0;
    CHECK(waitpid(p4, &alive_st, WNOHANG) == 0);
    uint64_t h_after_ignored = hash_window_image(&x11, dpy, win4, a4.width, a4.height, NULL);
    CHECK(h_after_ignored == h_before);

    /* NumLock KP_1 must insert '1' and change rendered image */
    send_key(&x11, dpy, win4, 0xffb1UL /* XK_KP_1 */, TR_X11_MOD2_MASK);
    x11.XFlush(dpy);
    usleep(100000);
    uint64_t h_after_kp1 = hash_window_image(&x11, dpy, win4, a4.width, a4.height, NULL);
    CHECK(h_after_kp1 != h_before);

    /* First Escape cancels port_editing (still alive); second Escape exits cleanly 0 */
    send_key(&x11, dpy, win4, 0xff1bUL, 0);
    x11.XFlush(dpy);
    usleep(100000);
    CHECK(waitpid(p4, &alive_st, WNOHANG) == 0);
    send_key(&x11, dpy, win4, 0xff1bUL, 0);
    x11.XFlush(dpy);
    CHECK(wait_child_exit(p4, 5000) == 0);
    close(fd4);

    /* Case 5: fuzz_steps > 0 terminates cleanly with [panel-fuzz] PASS */
    int ffd[2];
    CHECK(pipe(ffd) == 0);
    pid_t pf = fork();
    CHECK(pf >= 0);
    if (pf == 0) {
        close(ffd[0]);
        dup2(ffd[1], STDOUT_FILENO);
        close(ffd[1]);
        setenv("TAILREMOTE_PANEL_NO_PEER_PROBE", "1", 1);
        tr_display_backend_set_override(TR_BACKEND_X11);
        tr_panel_config_t fcfg;
        memset(&fcfg, 0, sizeof(fcfg));
        fcfg.host_port = 17999;
        fcfg.fuzz_seed = 123;
        fcfg.fuzz_steps = 2;
        _exit(tr_panel_x11_run(&fcfg));
    }
    close(ffd[1]);
    CHECK(wait_for_output(ffd[0], "[panel-fuzz] PASS seed=123 steps=2", 5000));
    CHECK(wait_child_exit(pf, 5000) == 0);
    close(ffd[0]);

    x11.XCloseDisplay(dpy);
    tr_x11_unload(&x11);
}

static void test_clipboard_missing_toast_by_backend(void) {
    const char *orig_path = getenv("PATH");
    char saved_path[4096] = {0};
    if (orig_path) snprintf(saved_path, sizeof(saved_path), "%s", orig_path);
    CHECK(setenv("PATH", "/nonexistent", 1) == 0);

    tr_wl_panel_t p;
    memset(&p, 0, sizeof(p));
    snprintf(p.state.url, sizeof(p.state.url), "https://host.ts.net:7443");
    snprintf(p.state.direct_url, sizeof(p.state.direct_url), "http://192.168.1.2:7444/t/ABC123");

    tr_display_backend_set_override(TR_BACKEND_X11);
    tr_panel_action_copy_url(&p);
    CHECK(strcmp(p.state.toast_text, "Install xclip or xsel to copy") == 0);
    p.state.toast_text[0] = '\0';
    tr_panel_action_copy_direct_url(&p);
    CHECK(strcmp(p.state.toast_text, "Install xclip or xsel to copy") == 0);

    tr_display_backend_set_override(TR_BACKEND_WAYLAND);
    p.state.toast_text[0] = '\0';
    tr_panel_action_copy_url(&p);
    CHECK(strcmp(p.state.toast_text, "Install wl-clipboard to copy") == 0);
    p.state.toast_text[0] = '\0';
    tr_panel_action_copy_direct_url(&p);
    CHECK(strcmp(p.state.toast_text, "Install wl-clipboard to copy") == 0);

    tr_display_backend_set_override(TR_BACKEND_NONE);
    if (saved_path[0]) {
        CHECK(setenv("PATH", saved_path, 1) == 0);
    } else {
        unsetenv("PATH");
    }
}

int main(void) {
    test_argb_mask_conversion();
    test_clipboard_missing_toast_by_backend();
    test_missing_display_fails_cleanly();
    test_xvfb_panel_lifecycle();
    printf("test_x11_panel: PASS\n");
    return 0;
}
