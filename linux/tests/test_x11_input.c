#include "capture/tr_capture_x11.h"
#include "input/tr_input_x11.h"
#include "tr_input_keymap.h"
#include "util/tr_x11_abi.h"

#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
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

/* Optional standalone stubs so this test can compile before tr_capture_x11.c lands. */
#ifdef TR_TEST_MOCK_DISPLAYS
static int g_mock_disp_count = 0;
static tr_display_t g_mock_disps[4];

int tr_capture_x11_list_displays(tr_display_t *out, int max_out) {
    if (!out || max_out <= 0) return 0;
    int n = g_mock_disp_count < max_out ? g_mock_disp_count : max_out;
    for (int i = 0; i < n; ++i) out[i] = g_mock_disps[i];
    return n;
}

int tr_capture_x11_list_displays_on_dpy(const tr_x11_libs_t *x11, Display *dpy,
                                         tr_display_t *out, int max_out) {
    if (!x11 || !dpy) return -1;
    return tr_capture_x11_list_displays(out, max_out);
}

bool tr_x11_clip_rect_to_root(tr_x11_rect_t rect, int32_t root_w, int32_t root_h,
                              tr_x11_rect_t *out) {
    if (!out || root_w <= 0 || root_h <= 0 || rect.width <= 0 || rect.height <= 0) {
        return false;
    }
    int64_t x0 = rect.x < 0 ? 0 : rect.x;
    int64_t y0 = rect.y < 0 ? 0 : rect.y;
    int64_t x1 = (int64_t)rect.x + rect.width;
    int64_t y1 = (int64_t)rect.y + rect.height;
    if (x1 > root_w) x1 = root_w;
    if (y1 > root_h) y1 = root_h;
    if (x1 <= x0 || y1 <= y0) return false;
    out->x = (int32_t)x0;
    out->y = (int32_t)y0;
    out->width = (int32_t)(x1 - x0);
    out->height = (int32_t)(y1 - y0);
    return true;
}

int tr_x11_select_display(const tr_display_t *displays, int count, const char *display_id) {
    if (!displays || count <= 0) return -1;
    if (display_id && display_id[0]) {
        for (int i = 0; i < count; ++i) {
            if (strcmp(displays[i].id, display_id) == 0) return i;
        }
    }
    for (int i = 0; i < count; ++i) {
        if (displays[i].primary) return i;
    }
    return 0;
}

void tr_x11_norm_to_screen_pos(const tr_display_t *disp, double nx, double ny,
                               int *out_x, int *out_y) {
    if (!disp || disp->width <= 0 || disp->height <= 0) {
        if (out_x) *out_x = 0;
        if (out_y) *out_y = 0;
        return;
    }
    if (!isfinite(nx)) nx = 0.5;
    if (!isfinite(ny)) ny = 0.5;
    if (nx < 0.0) nx = 0.0;
    if (nx > 1.0) nx = 1.0;
    if (ny < 0.0) ny = 0.0;
    if (ny > 1.0) ny = 1.0;
    if (out_x) *out_x = disp->x + (int)(nx * (double)(disp->width - 1) + 0.5);
    if (out_y) *out_y = disp->y + (int)(ny * (double)(disp->height - 1) + 0.5);
}
#endif

static KeySym g_stub_last_keysym = 0;
static KeyCode stub_keysym_to_keycode(Display *dpy, KeySym ks) {
    (void)dpy;
    g_stub_last_keysym = ks;
    if (ks == 'a') return 142;
    if (ks == 0xff8d) return 88; /* KP_Enter */
    if (ks == 0xffe3) return 105; /* Control_L */
    return 0;
}

static void evdev_set(uint64_t bits[4], uint32_t kc, bool down) {
    uint64_t mask = 1ULL << (kc & 63u);
    if (down) bits[kc >> 6] |= mask;
    else bits[kc >> 6] &= ~mask;
}

static void test_pure_mappings(void) {
    /* DOM button index -> X11 button */
    CHECK(tr_x11_dom_button_to_x11(0) == 1u);
    CHECK(tr_x11_dom_button_to_x11(1) == 2u);
    CHECK(tr_x11_dom_button_to_x11(2) == 3u);
    CHECK(tr_x11_dom_button_to_x11(3) == 8u);
    CHECK(tr_x11_dom_button_to_x11(4) == 9u);
    CHECK(tr_x11_dom_button_to_x11(5) == 0u);
    CHECK(tr_x11_dom_button_to_x11(99) == 0u);

    /* Exported evdev lookup */
    CHECK(tr_input_dom_code_to_evdev("KeyA") == 30u);
    CHECK(tr_input_dom_code_to_evdev("Digit0") == 11u);
    CHECK(tr_input_dom_code_to_evdev("F1") == 59u);
    CHECK(tr_input_dom_code_to_evdev("F24") == 194u);
    CHECK(tr_input_dom_code_to_evdev("ControlLeft") == 29u);
    CHECK(tr_input_dom_code_to_evdev("AltRight") == 100u);
    CHECK(tr_input_dom_code_to_evdev("ArrowUp") == 103u);
    CHECK(tr_input_dom_code_to_evdev("") == 0u);
    CHECK(tr_input_dom_code_to_evdev(NULL) == 0u);
    CHECK(tr_input_dom_code_to_evdev("NoSuchKey") == 0u);

    /* evdev + 8 fast path */
    CHECK(tr_x11_dom_code_to_keycode("KeyA", 8, 255, NULL, NULL) == 38u);
    CHECK(tr_x11_dom_code_to_keycode("Enter", 8, 255, NULL, NULL) == 36u);
    CHECK(tr_x11_dom_code_to_keycode("ShiftLeft", 8, 255, NULL, NULL) == 50u);
    CHECK(tr_x11_dom_code_to_keycode("AltRight", 8, 255, NULL, NULL) == 108u);
    CHECK(tr_x11_dom_code_to_keycode("F12", 8, 255, NULL, NULL) == 96u);
    CHECK(tr_x11_dom_code_to_keycode("NoSuchKey", 8, 255, NULL, NULL) == 0u);

    /* Keysym fallback when evdev+8 is outside [min_keycode, max_keycode] */
    tr_x11_libs_t stub_libs;
    memset(&stub_libs, 0, sizeof(stub_libs));
    stub_libs.XKeysymToKeycode = stub_keysym_to_keycode;
    Display *dummy_dpy = (Display *)0x1;

    g_stub_last_keysym = 0;
    CHECK(tr_x11_dom_code_to_keycode("KeyA", 100, 200, &stub_libs, dummy_dpy) == 142u);
    CHECK(g_stub_last_keysym == 'a');

    g_stub_last_keysym = 0;
    CHECK(tr_x11_dom_code_to_keycode("NumpadEnter", 8, 90, &stub_libs, dummy_dpy) == 88u);
    CHECK(g_stub_last_keysym == 0xff8d);

    CHECK(tr_x11_dom_code_to_keysym("KeyZ") == 'z');
    CHECK(tr_x11_dom_code_to_keysym("Digit5") == '5');
    CHECK(tr_x11_dom_code_to_keysym("Escape") == 0xff1b);
    CHECK(tr_x11_dom_code_to_keysym("Space") == 0x0020);
    CHECK(tr_x11_dom_code_to_keysym("ArrowLeft") == 0xff51);
    CHECK(tr_x11_dom_code_to_keysym("ControlLeft") == 0xffe3);
    CHECK(tr_x11_dom_code_to_keysym("AltRight") == 0xffea);
    CHECK(tr_x11_dom_code_to_keysym("NoSuchKey") == 0u);
}

static void test_wheel_ticks(void) {
    double acc = 0.0;
    CHECK(tr_x11_wheel_ticks(40.0, &acc, 10) == 0);
    CHECK(fabs(acc - 40.0) < 1e-6);
    CHECK(tr_x11_wheel_ticks(40.0, &acc, 10) == 0);
    CHECK(tr_x11_wheel_ticks(40.0, &acc, 10) == 1);
    CHECK(fabs(acc - 20.0) < 1e-6);

    acc = 0.0;
    CHECK(tr_x11_wheel_ticks(-45.0, &acc, 10) == 0);
    CHECK(tr_x11_wheel_ticks(-60.0, &acc, 10) == -1);
    CHECK(fabs(acc - (-5.0)) < 1e-6);

    /* Sign reversal */
    acc = 60.0;
    CHECK(tr_x11_wheel_ticks(-100.0, &acc, 10) == 0);
    CHECK(fabs(acc - (-40.0)) < 1e-6);

    /* Per-call cap at 10 drops excess backlog */
    acc = 0.0;
    CHECK(tr_x11_wheel_ticks(5000.0, &acc, 10) == 10);
    CHECK(fabs(acc) < 1e-6);
    CHECK(tr_x11_wheel_ticks(-5000.0, &acc, 10) == -10);
    CHECK(fabs(acc) < 1e-6);

    /* Non-finite and zero leave accumulator intact */
    acc = 25.0;
    CHECK(tr_x11_wheel_ticks(NAN, &acc, 10) == 0);
    CHECK(tr_x11_wheel_ticks(INFINITY, &acc, 10) == 0);
    CHECK(tr_x11_wheel_ticks(0.0, &acc, 10) == 0);
    CHECK(fabs(acc - 25.0) < 1e-6);
}

static void test_hint_mods_and_altgr_suppression(void) {
    uint64_t pressed[4] = {0};

    /* Ignored on key up or modifier keys */
    CHECK(tr_x11_missing_hint_mods(pressed, false, false, false, TR_MOD_CTRL) == 0u);
    CHECK(tr_x11_missing_hint_mods(pressed, false, true, true, TR_MOD_CTRL) == 0u);

    /* Synthesizes missing modifiers */
    CHECK(tr_x11_missing_hint_mods(pressed, false, false, true,
                                   TR_MOD_SHIFT | TR_MOD_CTRL) == (TR_MOD_SHIFT | TR_MOD_CTRL));

    /* Suppressed when physical or magnify_synth_ctrl is already held */
    evdev_set(pressed, 29, true);
    CHECK(tr_x11_missing_hint_mods(pressed, false, false, true, TR_MOD_CTRL) == 0u);
    evdev_set(pressed, 29, false);
    CHECK(tr_x11_missing_hint_mods(pressed, true, false, true, TR_MOD_CTRL) == 0u);

    /* AltRight (evdev 100) suppresses BOTH CTRL and ALT hints (AltGr safety) */
    evdev_set(pressed, 100, true);
    CHECK(tr_x11_missing_hint_mods(pressed, false, false, true,
                                   TR_MOD_CTRL | TR_MOD_ALT | TR_MOD_SHIFT) == TR_MOD_SHIFT);
    evdev_set(pressed, 100, false);

    /* AltLeft (evdev 56) does NOT suppress CTRL hint */
    evdev_set(pressed, 56, true);
    CHECK(tr_x11_missing_hint_mods(pressed, false, false, true,
                                   TR_MOD_CTRL | TR_MOD_ALT) == TR_MOD_CTRL);
}

static bool keymap_has_keycode(const char keys[32], uint32_t kc) {
    if (kc >= 256u) return false;
    return (keys[kc >> 3] & (1 << (kc & 7u))) != 0;
}

static void sleep_ms(int ms) {
    struct timespec ts = { .tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

/* Wait across two independent X11 connections (in->dpy and test dpy). */
static bool wait_for_pointer(const tr_x11_libs_t *libs, Display *dpy, Window root,
                             int *rx, int *ry, unsigned int *mask,
                             int want_x, int want_y, int tol,
                             unsigned int mask_bits, unsigned int mask_val) {
    Window rr = 0, cr = 0;
    int wx = 0, wy = 0;
    for (int i = 0; i < 100; ++i) {
        libs->XSync(dpy, 0);
        if (libs->XQueryPointer(dpy, root, &rr, &cr, rx, ry, &wx, &wy, mask)) {
            bool pos_ok = (want_x < 0) ||
                          (abs(*rx - want_x) <= tol && abs(*ry - want_y) <= tol);
            bool mask_ok = ((*mask & mask_bits) == mask_val);
            if (pos_ok && mask_ok) return true;
        }
        sleep_ms(2);
    }
    return false;
}

static bool wait_for_keymap(const tr_x11_libs_t *libs, Display *dpy, char keys[32],
                            uint32_t kc, bool want_down) {
    for (int i = 0; i < 100; ++i) {
        libs->XSync(dpy, 0);
        libs->XQueryKeymap(dpy, keys);
        if (keymap_has_keycode(keys, kc) == want_down) return true;
        sleep_ms(2);
    }
    return false;
}

static int drain_events_count_button(const tr_x11_libs_t *libs, Display *dpy,
                                     unsigned int want_button, int want_count,
                                     unsigned int *last_state) {
    int count = 0;
    XEvent ev;
    for (int i = 0; i < 100; ++i) {
        libs->XSync(dpy, 0);
        while (libs->XPending(dpy) > 0) {
            libs->XNextEvent(dpy, &ev);
            if (ev.type == TR_X11_BUTTON_PRESS && ev.xbutton.button == want_button) {
                ++count;
                if (last_state) *last_state = ev.xbutton.state;
            }
        }
        if (count >= want_count) {
            /* Brief settle to catch any unexpected extra events */
            sleep_ms(5);
            libs->XSync(dpy, 0);
            while (libs->XPending(dpy) > 0) {
                libs->XNextEvent(dpy, &ev);
                if (ev.type == TR_X11_BUTTON_PRESS && ev.xbutton.button == want_button) {
                    ++count;
                    if (last_state) *last_state = ev.xbutton.state;
                }
            }
            break;
        }
        sleep_ms(2);
    }
    return count;
}

static bool drain_events_find_keypress(const tr_x11_libs_t *libs, Display *dpy,
                                       unsigned int want_kc, unsigned int *out_state) {
    XEvent ev;
    for (int i = 0; i < 100; ++i) {
        libs->XSync(dpy, 0);
        while (libs->XPending(dpy) > 0) {
            libs->XNextEvent(dpy, &ev);
            if (ev.type == TR_X11_KEY_PRESS && ev.xkey.keycode == want_kc) {
                if (out_state) *out_state = ev.xkey.state;
                return true;
            }
        }
        sleep_ms(2);
    }
    return false;
}

static void test_xvfb_xtest_roundtrip(void) {
    const char *env_dpy = getenv("DISPLAY");
    const char *req_env = getenv("TR_REQUIRE_X11_TESTS");
    const bool require = (req_env && req_env[0] && strcmp(req_env, "0") != 0);
    if (!env_dpy || !env_dpy[0]) {
        if (require) {
            fprintf(stderr, "DISPLAY not set with TR_REQUIRE_X11_TESTS\n");
            exit(1);
        }
        return;
    }

    tr_x11_libs_t libs;
    if (!tr_x11_load(&libs) || !libs.has_xtst) {
        tr_x11_unload(&libs);
        if (require) {
            fprintf(stderr, "libX11/libXtst unavailable\n");
            exit(1);
        }
        return;
    }
    tr_x11_install_error_handler(&libs);
    Display *dpy = libs.XOpenDisplay(NULL);
    if (!dpy) {
        tr_x11_unload(&libs);
        if (require) {
            fprintf(stderr, "XOpenDisplay failed\n");
            exit(1);
        }
        return;
    }

    const int screen = libs.XDefaultScreen(dpy);
    const Window root = libs.XRootWindow(dpy, screen);
    const int rw = libs.XDisplayWidth(dpy, screen);
    const int rh = libs.XDisplayHeight(dpy, screen);
    const uint64_t err_before = tr_x11_error_count();

#ifdef TR_TEST_MOCK_DISPLAYS
    /* Simulate #9 oversized RandR output (1280x1024 on a 1280x720 root) */
    g_mock_disp_count = 1;
    memset(&g_mock_disps[0], 0, sizeof(g_mock_disps[0]));
    snprintf(g_mock_disps[0].id, sizeof(g_mock_disps[0].id), "DISP-0");
    g_mock_disps[0].x = 0;
    g_mock_disps[0].y = 0;
    g_mock_disps[0].width = rw;
    g_mock_disps[0].height = rh + 304;
    g_mock_disps[0].primary = true;
#endif

    tr_input_x11_t *in = tr_input_x11_create(NULL);
    CHECK(in != NULL);

    /* Pointer motion clipped to root bounds */
    int rx = 0, ry = 0;
    unsigned int mask = 0;
    const int want_x1 = (int)(0.25 * (double)(rw - 1) + 0.5);
    const int want_y1 = (int)(0.50 * (double)(rh - 1) + 0.5);
    tr_input_x11_mouse_move(in, 0.25, 0.50);
    CHECK(wait_for_pointer(&libs, dpy, root, &rx, &ry, &mask, want_x1, want_y1, 1, 0u, 0u));

    tr_input_x11_mouse_move(in, 1.0, 1.0);
    CHECK(wait_for_pointer(&libs, dpy, root, &rx, &ry, &mask, rw - 1, rh - 1, 0, 0u, 0u));

    /* Create an override-redirect input window raised above WM/panel chrome */
    enum { TEST_CW_OVERRIDE_REDIRECT = 1L << 9 };
    XSetWindowAttributes attrs;
    memset(&attrs, 0, sizeof(attrs));
    attrs.override_redirect = 1;
    attrs.event_mask = TR_X11_KEY_PRESS_MASK | TR_X11_KEY_RELEASE_MASK |
                       TR_X11_BUTTON_PRESS_MASK | TR_X11_BUTTON_RELEASE_MASK;
    Window win = libs.XCreateWindow(dpy, root, 0, 0, (unsigned)rw, (unsigned)rh,
                                    0, 0, TR_X11_INPUT_OUTPUT,
                                    libs.XDefaultVisual(dpy, screen),
                                    TEST_CW_OVERRIDE_REDIRECT | TR_X11_CW_EVENT_MASK, &attrs);
    CHECK(win != 0);
    libs.XMapWindow(dpy, win);
    libs.XRaiseWindow(dpy, win);
    libs.XSync(dpy, 0);
    libs.XSelectInput(dpy, win, attrs.event_mask);
    libs.XSync(dpy, 0);

    /* Focus our override-redirect window while reading KeyPress under a running WM */
    int (*get_focus)(Display *, Window *, int *) = NULL;
    int (*set_focus)(Display *, Window, int, Time) = NULL;
    void *s_get_focus = dlsym(libs.x11_so, "XGetInputFocus");
    void *s_set_focus = dlsym(libs.x11_so, "XSetInputFocus");
    Window orig_focus = 0;
    int orig_revert = 0;
    if (s_get_focus && s_set_focus) {
        memcpy(&get_focus, &s_get_focus, sizeof(get_focus));
        memcpy(&set_focus, &s_set_focus, sizeof(set_focus));
        get_focus(dpy, &orig_focus, &orig_revert);
        set_focus(dpy, win, 2 /* RevertToParent */, TR_X11_CURRENT_TIME);
        libs.XSync(dpy, 0);
    }

    tr_input_x11_mouse_move(in, 0.5, 0.5);
    CHECK(wait_for_pointer(&libs, dpy, root, &rx, &ry, &mask,
                           (int)(0.5 * (double)(rw - 1) + 0.5),
                           (int)(0.5 * (double)(rh - 1) + 0.5), 1, 0u, 0u));
    while (libs.XPending(dpy) > 0) {
        XEvent discard;
        libs.XNextEvent(dpy, &discard);
    }

    /* Held mouse buttons + release_all */
    const unsigned int both_btns = (1u << 8) | (1u << 10); /* Button1Mask | Button3Mask */
    tr_input_x11_mouse_button(in, 0, true);
    tr_input_x11_mouse_button(in, 2, true);
    CHECK(wait_for_pointer(&libs, dpy, root, &rx, &ry, &mask, -1, -1, 0, both_btns, both_btns));
    tr_input_x11_release_all(in);
    CHECK(wait_for_pointer(&libs, dpy, root, &rx, &ry, &mask, -1, -1, 0, both_btns, 0u));

    /* Clear queue */
    while (libs.XPending(dpy) > 0) {
        XEvent discard;
        libs.XNextEvent(dpy, &discard);
    }

    /* Wheel fractional accumulation + directions + per-call cap of 10 */
    tr_input_x11_mouse_wheel(in, 0.0, 40.0);
    tr_input_x11_mouse_wheel(in, 0.0, 40.0);
    tr_input_x11_mouse_wheel(in, 0.0, 40.0);
    CHECK(drain_events_count_button(&libs, dpy, TR_X11_BUTTON5, 1, NULL) == 1);

    tr_input_x11_mouse_wheel(in, 0.0, -120.0);
    CHECK(drain_events_count_button(&libs, dpy, TR_X11_BUTTON4, 1, NULL) == 1);

    tr_input_x11_mouse_wheel(in, 150.0, 0.0);
    CHECK(drain_events_count_button(&libs, dpy, TR_X11_BUTTON7, 1, NULL) == 1);

    tr_input_x11_mouse_wheel(in, -150.0, 0.0);
    CHECK(drain_events_count_button(&libs, dpy, TR_X11_BUTTON6, 1, NULL) == 1);

    tr_input_x11_mouse_wheel(in, 0.0, 5000.0);
    CHECK(drain_events_count_button(&libs, dpy, TR_X11_BUTTON5, 10, NULL) == 10);

    /* Held keys + release_all */
    tr_input_x11_key(in, "ShiftLeft", true, 0);
    tr_input_x11_key(in, "KeyA", true, 0);
    char keys[32] = {0};
    CHECK(wait_for_keymap(&libs, dpy, keys, 50, true));
    CHECK(wait_for_keymap(&libs, dpy, keys, 38, true));
    tr_input_x11_release_all(in);
    CHECK(wait_for_keymap(&libs, dpy, keys, 50, false));
    CHECK(wait_for_keymap(&libs, dpy, keys, 38, false));

    while (libs.XPending(dpy) > 0) {
        XEvent discard;
        libs.XNextEvent(dpy, &discard);
    }

    /* Hint modifier synthesis (Ctrl+B without physical ControlLeft) */
    tr_input_x11_key(in, "KeyB", true, TR_MOD_CTRL);
    tr_input_x11_key(in, "KeyB", false, 0);
    unsigned int kstate = 0;
    CHECK(drain_events_find_keypress(&libs, dpy, 56u /* KeyB = 48+8 */, &kstate));
    CHECK((kstate & TR_X11_CONTROL_MASK) != 0u);
    CHECK(wait_for_keymap(&libs, dpy, keys, 37, false)); /* synthetic ControlLeft not stuck */

    /* AltRight held suppresses Ctrl hint in real XTest stream */
    tr_input_x11_key(in, "AltRight", true, 0);
    tr_input_x11_key(in, "KeyC", true, TR_MOD_CTRL | TR_MOD_ALT);
    tr_input_x11_key(in, "KeyC", false, 0);
    tr_input_x11_key(in, "AltRight", false, 0);
    kstate = 0;
    CHECK(drain_events_find_keypress(&libs, dpy, 54u /* KeyC = 46+8 */, &kstate));
    CHECK((kstate & TR_X11_CONTROL_MASK) == 0u);

    /* Magnify synthetic Ctrl + wheel + release_all */
    tr_input_x11_magnify(in, TR_MAGNIFY_BEGIN, true, 0.5, 0.5, 1.0);
    CHECK(wait_for_keymap(&libs, dpy, keys, 37, true));
    unsigned int bstate = 0;
    CHECK(drain_events_count_button(&libs, dpy, TR_X11_BUTTON4, 1, &bstate) == 1);
    CHECK((bstate & TR_X11_CONTROL_MASK) != 0u);
    tr_input_x11_release_all(in);
    CHECK(wait_for_keymap(&libs, dpy, keys, 37, false));

    /* TR_MAGNIFY_BEGIN clears stale wheel_y_accum so no spurious tick fires */
    while (libs.XPending(dpy) > 0) {
        XEvent discard;
        libs.XNextEvent(dpy, &discard);
    }
    tr_input_x11_mouse_wheel(in, 0.0, 50.0);
    tr_input_x11_magnify(in, TR_MAGNIFY_BEGIN, true, 0.5, 0.5, -0.6);
    tr_input_x11_magnify(in, TR_MAGNIFY_END, false, 0.0, 0.0, 0.0);
    sleep_ms(30);
    libs.XSync(dpy, 0);
    int spurious_b5 = 0;
    while (libs.XPending(dpy) > 0) {
        XEvent ev;
        libs.XNextEvent(dpy, &ev);
        if (ev.type == TR_X11_BUTTON_PRESS && ev.xbutton.button == TR_X11_BUTTON5) {
            ++spurious_b5;
        }
    }
    CHECK(spurious_b5 == 0);

    /* Idle inhibit toggle executes cleanly */
    tr_input_x11_set_idle_inhibit(in, true);
    tr_input_x11_set_idle_inhibit(in, false);
    libs.XSync(dpy, 0);

    tr_input_x11_destroy(in);
    if (set_focus && orig_focus != 0) {
        set_focus(dpy, orig_focus, orig_revert, TR_X11_CURRENT_TIME);
    }
    libs.XDestroyWindow(dpy, win);
    libs.XSync(dpy, 0);
    CHECK(tr_x11_error_count() == err_before);
    libs.XCloseDisplay(dpy);
    tr_x11_unload(&libs);
}

struct x11_spy_proxy {
    int listen_fd;
    char target_unix_path[108];
    atomic_bool stop;
    atomic_int accepts;
};

struct x11_spy_conn {
    int a_fd;
    int b_fd;
    atomic_bool *stop;
};

static void *x11_spy_relay_thread(void *arg) {
    struct x11_spy_conn *c = (struct x11_spy_conn *)arg;
    uint8_t buf[8192];
    struct pollfd pfds[2] = {
        { .fd = c->a_fd, .events = POLLIN, .revents = 0 },
        { .fd = c->b_fd, .events = POLLIN, .revents = 0 },
    };
    while (!atomic_load(c->stop)) {
        int pr = poll(pfds, 2, 20);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) continue;
        bool done = false;
        for (int i = 0; i < 2; ++i) {
            if (pfds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
                ssize_t n = read(pfds[i].fd, buf, sizeof(buf));
                if (n <= 0) {
                    done = true;
                    break;
                }
                int dst = (i == 0) ? c->b_fd : c->a_fd;
                ssize_t off = 0;
                while (off < n) {
                    ssize_t w = send(dst, buf + off, (size_t)(n - off), MSG_NOSIGNAL);
                    if (w < 0) {
                        if (errno == EINTR) continue;
                        done = true;
                        break;
                    }
                    off += w;
                }
                if (done) break;
            }
        }
        if (done) break;
    }
    close(c->a_fd);
    close(c->b_fd);
    free(c);
    return NULL;
}

static void *x11_spy_accept_thread(void *arg) {
    struct x11_spy_proxy *p = (struct x11_spy_proxy *)arg;
    pthread_t workers[16];
    int nworkers = 0;
    while (!atomic_load(&p->stop)) {
        struct pollfd pfd = { .fd = p->listen_fd, .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1, 20);
        if (pr <= 0 || !(pfd.revents & POLLIN)) continue;
        int client = accept(p->listen_fd, NULL, NULL);
        if (client < 0) continue;
        atomic_fetch_add(&p->accepts, 1);

        int upstream = socket(AF_UNIX, SOCK_STREAM, 0);
        if (upstream < 0) {
            close(client);
            continue;
        }
        struct sockaddr_un un;
        memset(&un, 0, sizeof(un));
        un.sun_family = AF_UNIX;
        snprintf(un.sun_path, sizeof(un.sun_path), "%s", p->target_unix_path);
        if (connect(upstream, (struct sockaddr *)&un, sizeof(un)) != 0) {
            close(upstream);
            close(client);
            continue;
        }
        struct x11_spy_conn *c = (struct x11_spy_conn *)calloc(1, sizeof(*c));
        if (!c || nworkers >= 16) {
            free(c);
            close(upstream);
            close(client);
            continue;
        }
        c->a_fd = client;
        c->b_fd = upstream;
        c->stop = &p->stop;
        if (pthread_create(&workers[nworkers], NULL, x11_spy_relay_thread, c) == 0) {
            ++nworkers;
        } else {
            close(upstream);
            close(client);
            free(c);
        }
    }
    for (int i = 0; i < nworkers; ++i) {
        pthread_join(workers[i], NULL);
    }
    return NULL;
}

static bool read_be16(FILE *f, uint16_t *out) {
    int hi = fgetc(f);
    int lo = fgetc(f);
    if (hi == EOF || lo == EOF) return false;
    *out = (uint16_t)(((unsigned)hi << 8) | (unsigned)lo);
    return true;
}

static bool write_be16(FILE *f, uint16_t v) {
    uint8_t b[2] = { (uint8_t)(v >> 8), (uint8_t)(v & 0xFFu) };
    return fwrite(b, 1, 2, f) == 2;
}

/* Copy the Xauthority entry for :<orig_disp> to 127.0.0.1:<proxy_disp> (mode 0600). */
static bool copy_xauth_for_loopback_proxy(const char *orig_auth, int orig_disp, int proxy_disp,
                                          char *out_path, size_t out_cap) {
    if (!orig_auth || !orig_auth[0] || !out_path || out_cap < 32) return false;
    FILE *in = fopen(orig_auth, "rb");
    if (!in) return false;

    char orig_num[16];
    char proxy_num[16];
    snprintf(orig_num, sizeof(orig_num), "%d", orig_disp);
    snprintf(proxy_num, sizeof(proxy_num), "%d", proxy_disp);
    const size_t orig_nlen = strlen(orig_num);
    const size_t proxy_nlen = strlen(proxy_num);

    bool found = false;
    uint16_t matched_family = 0, addr_len = 0, name_len = 0, data_len = 0;
    uint8_t addr_buf[1024];
    uint8_t name_buf[128];
    uint8_t data_buf[256];

    while (!found) {
        uint16_t nlen = 0;
        if (!read_be16(in, &matched_family) || !read_be16(in, &addr_len)) break;
        if (addr_len > sizeof(addr_buf)) break;
        if (addr_len > 0 && fread(addr_buf, 1, addr_len, in) != addr_len) break;
        if (!read_be16(in, &nlen) || nlen > 64) break;
        uint8_t nbuf[64];
        if (nlen > 0 && fread(nbuf, 1, nlen, in) != nlen) break;
        if (!read_be16(in, &name_len) || name_len > sizeof(name_buf)) break;
        if (name_len > 0 && fread(name_buf, 1, name_len, in) != name_len) break;
        if (!read_be16(in, &data_len) || data_len > sizeof(data_buf)) break;
        if (data_len > 0 && fread(data_buf, 1, data_len, in) != data_len) break;

        if (nlen == orig_nlen && memcmp(nbuf, orig_num, nlen) == 0 && name_len > 0 && data_len > 0) {
            found = true;
        }
    }
    fclose(in);
    if (!found) return false;

    snprintf(out_path, out_cap, "/tmp/tr-x11-auth-XXXXXX");
    int fd = mkstemp(out_path);
    if (fd < 0) return false;
    FILE *out = fdopen(fd, "wb");
    if (!out) {
        close(fd);
        unlink(out_path);
        return false;
    }
    const uint8_t loopback[4] = { 127, 0, 0, 1 };
    /* Emit both the original family/addr (libxcb maps 127.0.0.1 to FamilyLocal) and FamilyInternet. */
    bool ok = write_be16(out, matched_family) &&
              write_be16(out, addr_len) && (addr_len == 0 || fwrite(addr_buf, 1, addr_len, out) == addr_len) &&
              write_be16(out, (uint16_t)proxy_nlen) && fwrite(proxy_num, 1, proxy_nlen, out) == proxy_nlen &&
              write_be16(out, name_len) && fwrite(name_buf, 1, name_len, out) == name_len &&
              write_be16(out, data_len) && fwrite(data_buf, 1, data_len, out) == data_len;
    if (ok && matched_family != 0u) {
        ok = write_be16(out, 0u /* FamilyInternet */) &&
             write_be16(out, 4u) && fwrite(loopback, 1, 4, out) == 4 &&
             write_be16(out, (uint16_t)proxy_nlen) && fwrite(proxy_num, 1, proxy_nlen, out) == proxy_nlen &&
             write_be16(out, name_len) && fwrite(name_buf, 1, name_len, out) == name_len &&
             write_be16(out, data_len) && fwrite(data_buf, 1, data_len, out) == data_len;
    }
    if (fclose(out) != 0 || !ok) {
        unlink(out_path);
        out_path[0] = '\0';
        return false;
    }
    return true;
}

static void test_no_reconnect_on_display_refresh(void) {
    const char *env_dpy = getenv("DISPLAY");
    if (!env_dpy || env_dpy[0] != ':') {
        return;
    }
    int disp_num = atoi(env_dpy + 1);
    if (disp_num < 0) {
        return;
    }
    struct x11_spy_proxy proxy;
    memset(&proxy, 0, sizeof(proxy));
    snprintf(proxy.target_unix_path, sizeof(proxy.target_unix_path),
             "/tmp/.X11-unix/X%d", disp_num);
    if (access(proxy.target_unix_path, F_OK) != 0) {
        return;
    }

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) return;
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    int proxy_disp = -1;
    for (int cand = 90; cand <= 120; ++cand) {
        struct sockaddr_in sa;
        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sa.sin_port = htons((uint16_t)(6000 + cand));
        if (bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
            proxy_disp = cand;
            break;
        }
    }
    if (proxy_disp < 0 || listen(lfd, 8) != 0) {
        close(lfd);
        return;
    }
    proxy.listen_fd = lfd;
    atomic_init(&proxy.stop, false);
    atomic_init(&proxy.accepts, 0);

    pthread_t thr;
    CHECK(pthread_create(&thr, NULL, x11_spy_accept_thread, &proxy) == 0);

    char saved_dpy[64];
    snprintf(saved_dpy, sizeof(saved_dpy), "%s", env_dpy);
    const char *orig_auth = getenv("XAUTHORITY");
    char saved_auth[512] = {0};
    bool had_auth = (orig_auth && orig_auth[0]);
    if (had_auth) {
        snprintf(saved_auth, sizeof(saved_auth), "%s", orig_auth);
    }
    char tmp_auth[64] = {0};
    bool created_tmp_auth = had_auth &&
        copy_xauth_for_loopback_proxy(saved_auth, disp_num, proxy_disp,
                                      tmp_auth, sizeof(tmp_auth));
    if (created_tmp_auth) {
        CHECK(setenv("XAUTHORITY", tmp_auth, 1) == 0);
    }

    char proxy_dpy[32];
    snprintf(proxy_dpy, sizeof(proxy_dpy), "127.0.0.1:%d", proxy_disp);
    CHECK(setenv("DISPLAY", proxy_dpy, 1) == 0);

    tr_input_x11_t *in = tr_input_x11_create(NULL);
    CHECK(in != NULL);
    CHECK(atomic_load(&proxy.accepts) == 1);

    /* Repeated set_output and cross-second pointer moves must reuse in->dpy */
    tr_input_x11_set_output(in, NULL);
    tr_input_x11_set_output(in, "NONEXISTENT");
    tr_input_x11_mouse_move(in, 0.3, 0.4);
    sleep_ms(1050);
    tr_input_x11_mouse_move(in, 0.6, 0.7);
    CHECK(atomic_load(&proxy.accepts) == 1);

    tr_input_x11_destroy(in);
    CHECK(setenv("DISPLAY", saved_dpy, 1) == 0);
    if (created_tmp_auth) {
        if (had_auth) {
            CHECK(setenv("XAUTHORITY", saved_auth, 1) == 0);
        } else {
            CHECK(unsetenv("XAUTHORITY") == 0);
        }
        unlink(tmp_auth);
    }
    atomic_store(&proxy.stop, true);
    pthread_join(thr, NULL);
    close(lfd);
}

int main(void) {
    test_pure_mappings();
    test_wheel_ticks();
    test_hint_mods_and_altgr_suppression();
    test_xvfb_xtest_roundtrip();
    test_no_reconnect_on_display_refresh();
    printf("test_x11_input: %d checks passed\n", g_checks);
    return 0;
}
