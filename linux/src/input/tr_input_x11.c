#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "input/tr_input_x11.h"

#include "capture/tr_capture_x11.h"
#include "tr_input_keymap.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    TR_X11_MAX_DISPLAYS        = 16,
    TR_X11_MAX_WHEEL_TICKS     = 10,
    TR_X11_DISP_REFRESH_MS     = 1000,
    TR_X11_SAVER_RESET_MS      = 30000,
};

enum {
    TR_EVDEV_LEFTCTRL   = 29,
    TR_EVDEV_LEFTSHIFT  = 42,
    TR_EVDEV_RIGHTSHIFT = 54,
    TR_EVDEV_LEFTALT    = 56,
    TR_EVDEV_RIGHTCTRL  = 97,
    TR_EVDEV_RIGHTALT   = 100,
    TR_EVDEV_LEFTMETA   = 125,
    TR_EVDEV_RIGHTMETA  = 126,
};

struct tr_input_x11 {
    pthread_mutex_t lock;
    tr_x11_libs_t libs;
    Display *dpy;
    int screen;
    int min_keycode;
    int max_keycode;
    bool evdev_layout;

    char target_display_id[64];
    bool disp_dirty;
    int64_t last_disp_refresh_ms;
    tr_display_t cached_disp;
    int root_w;
    int root_h;

    uint32_t held_buttons;         /* bitmask by DOM button_index (0..4) */
    uint64_t pressed_evdev[4];     /* Linux evdev keycodes 0..255 */
    uint64_t pressed_x11_codes[4]; /* X11 keycodes 0..255 */
    double wheel_x_accum;
    double wheel_y_accum;
    bool magnify_active;
    bool magnify_synth_ctrl;
    uint32_t magnify_ctrl_kc;
    bool idle_inhibit;
    int64_t last_saver_reset_ms;
};

static int64_t monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static bool bitset_get(const uint64_t bits[4], uint32_t code) {
    if (!bits || code >= 256u) {
        return false;
    }
    return (bits[code >> 6] & (1ULL << (code & 63u))) != 0u;
}

static void bitset_set(uint64_t bits[4], uint32_t code, bool down) {
    if (!bits || code >= 256u) {
        return;
    }
    const uint64_t mask = 1ULL << (code & 63u);
    if (down) {
        bits[code >> 6] |= mask;
    } else {
        bits[code >> 6] &= ~mask;
    }
}

static bool is_modifier_evdev(uint32_t evdev) {
    return evdev == TR_EVDEV_LEFTSHIFT || evdev == TR_EVDEV_RIGHTSHIFT ||
           evdev == TR_EVDEV_LEFTCTRL  || evdev == TR_EVDEV_RIGHTCTRL  ||
           evdev == TR_EVDEV_LEFTALT   || evdev == TR_EVDEV_RIGHTALT   ||
           evdev == TR_EVDEV_LEFTMETA  || evdev == TR_EVDEV_RIGHTMETA;
}

uint32_t tr_x11_dom_button_to_x11(uint32_t button_index) {
    switch (button_index) {
    case 0: return TR_X11_BUTTON1;
    case 1: return TR_X11_BUTTON2;
    case 2: return TR_X11_BUTTON3;
    case 3: return TR_X11_BUTTON8;
    case 4: return TR_X11_BUTTON9;
    default: return 0u;
    }
}

uint32_t tr_x11_dom_code_to_keysym(const char *dom_code) {
    if (!dom_code || !dom_code[0]) {
        return 0u;
    }

    if (strncmp(dom_code, "Key", 3) == 0 &&
        dom_code[3] >= 'A' && dom_code[3] <= 'Z' && dom_code[4] == '\0') {
        return (uint32_t)('a' + (dom_code[3] - 'A'));
    }

    if (strncmp(dom_code, "Digit", 5) == 0 &&
        dom_code[5] >= '0' && dom_code[5] <= '9' && dom_code[6] == '\0') {
        return (uint32_t)dom_code[5];
    }

    if (strncmp(dom_code, "Numpad", 6) == 0 &&
        dom_code[6] >= '0' && dom_code[6] <= '9' && dom_code[7] == '\0') {
        return 0xffb0u + (uint32_t)(dom_code[6] - '0');
    }

    if (dom_code[0] == 'F' && dom_code[1] >= '1' && dom_code[1] <= '9') {
        int n = 0;
        if (dom_code[2] == '\0') {
            n = dom_code[1] - '0';
        } else if (dom_code[2] >= '0' && dom_code[2] <= '9' && dom_code[3] == '\0') {
            n = (dom_code[1] - '0') * 10 + (dom_code[2] - '0');
        }
        if (n >= 1 && n <= 24) {
            return 0xffbeu + (uint32_t)(n - 1);
        }
    }

    static const struct {
        const char *name;
        uint32_t keysym;
    } k_table[] = {
        { "Escape",             0xff1bu },
        { "Minus",              0x002du },
        { "Equal",              0x003du },
        { "Backspace",          0xff08u },
        { "Tab",                0xff09u },
        { "BracketLeft",        0x005bu },
        { "BracketRight",       0x005du },
        { "Enter",              0xff0du },
        { "ControlLeft",        0xffe3u },
        { "Semicolon",          0x003bu },
        { "Quote",              0x0027u },
        { "Backquote",          0x0060u },
        { "ShiftLeft",          0xffe1u },
        { "Backslash",          0x005cu },
        { "IntlHash",           0x0023u },
        { "Comma",              0x002cu },
        { "Period",             0x002eu },
        { "Slash",              0x002fu },
        { "ShiftRight",         0xffe2u },
        { "NumpadMultiply",     0xffaau },
        { "AltLeft",            0xffe9u },
        { "Space",              0x0020u },
        { "CapsLock",           0xffe5u },
        { "NumLock",            0xff7fu },
        { "ScrollLock",         0xff14u },
        { "NumpadSubtract",     0xffadu },
        { "NumpadAdd",          0xffabu },
        { "NumpadDecimal",      0xffaeu },
        { "IntlBackslash",      0x003cu },
        { "NumpadEnter",        0xff8du },
        { "ControlRight",       0xffe4u },
        { "NumpadDivide",       0xffafu },
        { "PrintScreen",        0xff61u },
        { "AltRight",           0xffeau },
        { "Home",               0xff50u },
        { "ArrowUp",            0xff52u },
        { "PageUp",             0xff55u },
        { "ArrowLeft",          0xff51u },
        { "ArrowRight",         0xff53u },
        { "End",                0xff57u },
        { "ArrowDown",          0xff54u },
        { "PageDown",           0xff56u },
        { "Insert",             0xff63u },
        { "Delete",             0xffffu },
        { "AudioVolumeMute",    0x1008ff12u },
        { "AudioVolumeDown",    0x1008ff11u },
        { "AudioVolumeUp",      0x1008ff13u },
        { "NumpadEqual",        0xffbdu },
        { "Pause",              0xff13u },
        { "NumpadComma",        0xffacu },
        { "MetaLeft",           0xffebu },
        { "MetaRight",          0xffecu },
        { "ContextMenu",        0xff67u },
        { "MediaTrackNext",     0x1008ff17u },
        { "MediaPlayPause",     0x1008ff14u },
        { "MediaTrackPrevious", 0x1008ff16u },
        { "MediaStop",          0x1008ff15u },
    };

    for (size_t i = 0; i < sizeof(k_table) / sizeof(k_table[0]); ++i) {
        if (strcmp(dom_code, k_table[i].name) == 0) {
            return k_table[i].keysym;
        }
    }
    return 0u;
}

static uint32_t lookup_keysym_keycode(const char *dom_code,
                                      const tr_x11_libs_t *libs,
                                      Display *dpy) {
    if (!libs || !dpy || !libs->XKeysymToKeycode) {
        return 0u;
    }
    const uint32_t ks = tr_x11_dom_code_to_keysym(dom_code);
    if (ks == 0u) {
        return 0u;
    }
    return (uint32_t)libs->XKeysymToKeycode(dpy, (KeySym)ks);
}

uint32_t tr_x11_dom_code_to_keycode(const char *dom_code,
                                    int min_keycode,
                                    int max_keycode,
                                    const tr_x11_libs_t *libs,
                                    Display *dpy) {
    if (!dom_code || !dom_code[0]) {
        return 0u;
    }

    const int eff_min = (min_keycode > 0 && min_keycode <= 255) ? min_keycode : 8;
    const int eff_max = (max_keycode >= eff_min && max_keycode <= 255) ? max_keycode : 255;

    const uint32_t evdev = tr_input_dom_code_to_evdev(dom_code);
    if (evdev > 0u) {
        const uint32_t kc = evdev + 8u;
        if (kc >= (uint32_t)eff_min && kc <= (uint32_t)eff_max) {
            return kc;
        }
    }

    return lookup_keysym_keycode(dom_code, libs, dpy);
}

int tr_x11_wheel_ticks(double delta, double *accum, int max_ticks) {
    if (!accum || max_ticks <= 0 || !isfinite(delta) || delta == 0.0) {
        return 0;
    }
    if (delta < -10000.0) delta = -10000.0;
    if (delta >  10000.0) delta =  10000.0;

    double total = *accum + delta;
    if (!isfinite(total)) {
        total = 0.0;
    }

    int ticks = (int)(total / 100.0);
    if (ticks > max_ticks) {
        ticks = max_ticks;
        *accum = 0.0;
    } else if (ticks < -max_ticks) {
        ticks = -max_ticks;
        *accum = 0.0;
    } else {
        *accum = total - (double)ticks * 100.0;
    }
    return ticks;
}

uint8_t tr_x11_missing_hint_mods(const uint64_t pressed_evdev[4],
                                 bool magnify_synth_ctrl,
                                 bool is_modifier,
                                 bool down,
                                 uint8_t hint_mods) {
    if (!down || is_modifier || hint_mods == 0u) {
        return 0u;
    }

    const bool shift_held = bitset_get(pressed_evdev, TR_EVDEV_LEFTSHIFT) ||
                            bitset_get(pressed_evdev, TR_EVDEV_RIGHTSHIFT);
    const bool ctrl_held  = bitset_get(pressed_evdev, TR_EVDEV_LEFTCTRL) ||
                            bitset_get(pressed_evdev, TR_EVDEV_RIGHTCTRL) ||
                            magnify_synth_ctrl;
    const bool ralt_held  = bitset_get(pressed_evdev, TR_EVDEV_RIGHTALT);
    const bool alt_held   = bitset_get(pressed_evdev, TR_EVDEV_LEFTALT) || ralt_held;
    const bool meta_held  = bitset_get(pressed_evdev, TR_EVDEV_LEFTMETA) ||
                            bitset_get(pressed_evdev, TR_EVDEV_RIGHTMETA);

    uint8_t synth = 0u;
    if ((hint_mods & TR_MOD_SHIFT) && !shift_held) synth |= TR_MOD_SHIFT;
    if ((hint_mods & TR_MOD_CTRL)  && !ctrl_held && !ralt_held) synth |= TR_MOD_CTRL;
    if ((hint_mods & TR_MOD_ALT)   && !alt_held) synth |= TR_MOD_ALT;
    if ((hint_mods & TR_MOD_META)  && !meta_held) synth |= TR_MOD_META;
    return synth;
}

static uint32_t resolve_keycode_locked(const tr_input_x11_t *in, const char *dom_code) {
    if (in->evdev_layout) {
        return tr_x11_dom_code_to_keycode(dom_code, in->min_keycode, in->max_keycode,
                                           &in->libs, in->dpy);
    }
    uint32_t kc = lookup_keysym_keycode(dom_code, &in->libs, in->dpy);
    if (kc != 0u) {
        return kc;
    }
    return tr_x11_dom_code_to_keycode(dom_code, in->min_keycode, in->max_keycode,
                                       &in->libs, in->dpy);
}

static void refresh_display_rect_locked(tr_input_x11_t *in) {
    int rw = in->libs.XDisplayWidth(in->dpy, in->screen);
    int rh = in->libs.XDisplayHeight(in->dpy, in->screen);
    const Window root = in->libs.XRootWindow(in->dpy, in->screen);
    XWindowAttributes rattr;
    memset(&rattr, 0, sizeof(rattr));
    if (root != TR_X11_NONE &&
        in->libs.XGetWindowAttributes(in->dpy, root, &rattr) &&
        rattr.width > 0 && rattr.height > 0) {
        rw = rattr.width;
        rh = rattr.height;
    }
    in->root_w = rw;
    in->root_h = rh;
    in->disp_dirty = false;
    in->last_disp_refresh_ms = monotonic_ms();

    memset(&in->cached_disp, 0, sizeof(in->cached_disp));
    in->cached_disp.x = 0;
    in->cached_disp.y = 0;
    in->cached_disp.width = rw > 0 ? rw : 1;
    in->cached_disp.height = rh > 0 ? rh : 1;

    tr_display_t disps[TR_X11_MAX_DISPLAYS];
    const int count = tr_capture_x11_list_displays_on_dpy(&in->libs, in->dpy,
                                                         disps, TR_X11_MAX_DISPLAYS);
    if (count > 0) {
        const int idx = tr_x11_select_display(disps, count, in->target_display_id);
        if (idx >= 0) {
            tr_x11_rect_t raw = {
                .x = disps[idx].x,
                .y = disps[idx].y,
                .width = disps[idx].width,
                .height = disps[idx].height,
            };
            tr_x11_rect_t clipped;
            if (tr_x11_clip_rect_to_root(raw, rw, rh, &clipped)) {
                in->cached_disp = disps[idx];
                in->cached_disp.x = clipped.x;
                in->cached_disp.y = clipped.y;
                in->cached_disp.width = clipped.width;
                in->cached_disp.height = clipped.height;
            }
        }
    }
}

static void maybe_reset_saver_locked(tr_input_x11_t *in) {
    if (!in->idle_inhibit || !in->dpy || !in->libs.XResetScreenSaver) {
        return;
    }
    const int64_t now = monotonic_ms();
    if (now - in->last_saver_reset_ms >= TR_X11_SAVER_RESET_MS) {
        in->last_saver_reset_ms = now;
        (void)in->libs.XResetScreenSaver(in->dpy);
    }
}

static void move_pointer_locked(tr_input_x11_t *in, double norm_x, double norm_y) {
    /* shortcut: poll RandR on existing Display at most once per second; upgrade to XRRSelectInput for instant hotplug. */
    const int64_t now = monotonic_ms();
    if (in->disp_dirty || now - in->last_disp_refresh_ms >= TR_X11_DISP_REFRESH_MS) {
        refresh_display_rect_locked(in);
    }

    int px = 0;
    int py = 0;
    tr_x11_norm_to_screen_pos(&in->cached_disp, norm_x, norm_y, &px, &py);
    if (in->root_w > 0) {
        if (px < 0) px = 0;
        if (px >= in->root_w) px = in->root_w - 1;
    }
    if (in->root_h > 0) {
        if (py < 0) py = 0;
        if (py >= in->root_h) py = in->root_h - 1;
    }
    (void)in->libs.XTestFakeMotionEvent(in->dpy, in->screen, px, py, 0UL);
}

static void emit_wheel_ticks_locked(tr_input_x11_t *in, int ticks,
                                    unsigned int pos_btn, unsigned int neg_btn) {
    if (ticks == 0) {
        return;
    }
    const unsigned int btn = ticks > 0 ? pos_btn : neg_btn;
    const int count = ticks > 0 ? ticks : -ticks;
    for (int i = 0; i < count; ++i) {
        (void)in->libs.XTestFakeButtonEvent(in->dpy, btn, 1, 0UL);
        (void)in->libs.XTestFakeButtonEvent(in->dpy, btn, 0, 0UL);
    }
}

static void set_magnify_ctrl_locked(tr_input_x11_t *in, bool active) {
    const bool phys_ctrl = bitset_get(in->pressed_evdev, TR_EVDEV_LEFTCTRL);
    if (active) {
        if (in->magnify_synth_ctrl || phys_ctrl) {
            return;
        }
        const uint32_t kc = resolve_keycode_locked(in, "ControlLeft");
        if (kc == 0u || kc >= 256u) {
            return;
        }
        in->magnify_ctrl_kc = kc;
        in->magnify_synth_ctrl = true;
        (void)in->libs.XTestFakeKeyEvent(in->dpy, kc, 1, 0UL);
    } else {
        if (!in->magnify_synth_ctrl) {
            return;
        }
        const uint32_t kc = in->magnify_ctrl_kc;
        in->magnify_synth_ctrl = false;
        in->magnify_ctrl_kc = 0u;
        if (!phys_ctrl && kc > 0u && kc < 256u && !bitset_get(in->pressed_x11_codes, kc)) {
            (void)in->libs.XTestFakeKeyEvent(in->dpy, kc, 0, 0UL);
        }
    }
}

tr_input_x11_t *tr_input_x11_create(const char *display_id) {
    tr_input_x11_t *in = (tr_input_x11_t *)calloc(1, sizeof(*in));
    if (!in) {
        return NULL;
    }
    if (pthread_mutex_init(&in->lock, NULL) != 0) {
        free(in);
        return NULL;
    }
    if (display_id && display_id[0]) {
        snprintf(in->target_display_id, sizeof(in->target_display_id), "%s", display_id);
    }
    if (!tr_x11_load(&in->libs)) {
        fprintf(stderr, "tr_input_x11: libX11.so.6 unavailable\n");
        pthread_mutex_destroy(&in->lock);
        free(in);
        return NULL;
    }
    if (!in->libs.has_xtst) {
        fprintf(stderr, "tr_input_x11: libXtst.so.6 unavailable\n");
        tr_x11_unload(&in->libs);
        pthread_mutex_destroy(&in->lock);
        free(in);
        return NULL;
    }
    tr_x11_install_error_handler(&in->libs);

    in->dpy = in->libs.XOpenDisplay(NULL);
    if (!in->dpy) {
        fprintf(stderr, "tr_input_x11: XOpenDisplay failed\n");
        tr_x11_unload(&in->libs);
        pthread_mutex_destroy(&in->lock);
        free(in);
        return NULL;
    }

    int ev_base = 0, err_base = 0, maj = 0, min = 0;
    if (!in->libs.XTestQueryExtension(in->dpy, &ev_base, &err_base, &maj, &min)) {
        fprintf(stderr, "tr_input_x11: XTest extension unavailable\n");
        in->libs.XCloseDisplay(in->dpy);
        tr_x11_unload(&in->libs);
        pthread_mutex_destroy(&in->lock);
        free(in);
        return NULL;
    }

    in->screen = in->libs.XDefaultScreen(in->dpy);
    in->min_keycode = 8;
    in->max_keycode = 255;
    (void)in->libs.XDisplayKeycodes(in->dpy, &in->min_keycode, &in->max_keycode);
    if (in->min_keycode <= 0 || in->min_keycode > 255) in->min_keycode = 8;
    if (in->max_keycode < in->min_keycode || in->max_keycode > 255) in->max_keycode = 255;

    in->evdev_layout = (in->libs.XKeysymToKeycode(in->dpy, (KeySym)'a') == 38u &&
                        in->libs.XKeysymToKeycode(in->dpy, (KeySym)0xff0du) == 36u);
    in->disp_dirty = true;
    refresh_display_rect_locked(in);
    return in;
}

void tr_input_x11_set_output(tr_input_x11_t *in, const char *display_id) {
    if (!in) {
        return;
    }
    pthread_mutex_lock(&in->lock);
    if (display_id && display_id[0]) {
        snprintf(in->target_display_id, sizeof(in->target_display_id), "%s", display_id);
    } else {
        in->target_display_id[0] = '\0';
    }
    in->disp_dirty = true;
    if (in->dpy) {
        refresh_display_rect_locked(in);
    }
    pthread_mutex_unlock(&in->lock);
}

void tr_input_x11_destroy(tr_input_x11_t *in) {
    if (!in) {
        return;
    }
    tr_input_x11_release_all(in);
    pthread_mutex_lock(&in->lock);
    if (in->dpy) {
        (void)in->libs.XFlush(in->dpy);
        (void)in->libs.XCloseDisplay(in->dpy);
        in->dpy = NULL;
    }
    tr_x11_unload(&in->libs);
    pthread_mutex_unlock(&in->lock);
    pthread_mutex_destroy(&in->lock);
    free(in);
}

void tr_input_x11_mouse_move(tr_input_x11_t *in, double norm_x, double norm_y) {
    if (!in) {
        return;
    }
    pthread_mutex_lock(&in->lock);
    if (in->dpy) {
        move_pointer_locked(in, norm_x, norm_y);
        maybe_reset_saver_locked(in);
        (void)in->libs.XFlush(in->dpy);
    }
    pthread_mutex_unlock(&in->lock);
}

void tr_input_x11_mouse_button(tr_input_x11_t *in, uint32_t button_index, bool down) {
    if (!in || button_index > 4u) {
        return;
    }
    const uint32_t btn = tr_x11_dom_button_to_x11(button_index);
    if (btn == 0u) {
        return;
    }
    pthread_mutex_lock(&in->lock);
    if (in->dpy) {
        const uint32_t bit = 1u << button_index;
        if (down) {
            in->held_buttons |= bit;
        } else {
            in->held_buttons &= ~bit;
        }
        (void)in->libs.XTestFakeButtonEvent(in->dpy, btn, down ? 1 : 0, 0UL);
        maybe_reset_saver_locked(in);
        (void)in->libs.XFlush(in->dpy);
    }
    pthread_mutex_unlock(&in->lock);
}

void tr_input_x11_mouse_wheel(tr_input_x11_t *in, double dx, double dy) {
    if (!in) {
        return;
    }
    pthread_mutex_lock(&in->lock);
    if (in->dpy) {
        const int ty = tr_x11_wheel_ticks(dy, &in->wheel_y_accum, TR_X11_MAX_WHEEL_TICKS);
        const int tx = tr_x11_wheel_ticks(dx, &in->wheel_x_accum, TR_X11_MAX_WHEEL_TICKS);
        emit_wheel_ticks_locked(in, ty, TR_X11_BUTTON5, TR_X11_BUTTON4);
        emit_wheel_ticks_locked(in, tx, TR_X11_BUTTON7, TR_X11_BUTTON6);
        if (ty != 0 || tx != 0) {
            maybe_reset_saver_locked(in);
            (void)in->libs.XFlush(in->dpy);
        }
    }
    pthread_mutex_unlock(&in->lock);
}

void tr_input_x11_magnify(tr_input_x11_t *in, tr_magnify_phase_t phase,
                          bool has_pos, double norm_x, double norm_y, double amount) {
    if (!in) {
        return;
    }
    pthread_mutex_lock(&in->lock);
    if (in->dpy) {
        if (phase == TR_MAGNIFY_END) {
            set_magnify_ctrl_locked(in, false);
            in->magnify_active = false;
            in->wheel_y_accum = 0.0;
            (void)in->libs.XFlush(in->dpy);
        } else if (phase == TR_MAGNIFY_BEGIN || phase == TR_MAGNIFY_CHANGE) {
            if (phase == TR_MAGNIFY_BEGIN) {
                in->wheel_y_accum = 0.0;
            }
            if (has_pos && isfinite(norm_x) && isfinite(norm_y)) {
                move_pointer_locked(in, norm_x, norm_y);
            }
            in->magnify_active = true;
            set_magnify_ctrl_locked(in, true);
            if (isfinite(amount) && amount != 0.0) {
                if (amount < -4.0) amount = -4.0;
                if (amount >  4.0) amount =  4.0;
                const int ticks = tr_x11_wheel_ticks(-amount * 100.0, &in->wheel_y_accum,
                                                     TR_X11_MAX_WHEEL_TICKS);
                emit_wheel_ticks_locked(in, ticks, TR_X11_BUTTON5, TR_X11_BUTTON4);
            }
            maybe_reset_saver_locked(in);
            (void)in->libs.XFlush(in->dpy);
        }
    }
    pthread_mutex_unlock(&in->lock);
}

void tr_input_x11_key(tr_input_x11_t *in, const char *dom_code, bool down, uint8_t mods) {
    if (!in || !dom_code || !dom_code[0]) {
        return;
    }
    const uint32_t evdev = tr_input_dom_code_to_evdev(dom_code);
    const bool is_mod = is_modifier_evdev(evdev);

    pthread_mutex_lock(&in->lock);
    if (in->dpy) {
        const uint32_t kc = resolve_keycode_locked(in, dom_code);
        if (kc == 0u || kc >= 256u) {
            pthread_mutex_unlock(&in->lock);
            return;
        }

        if (down && evdev == TR_EVDEV_LEFTCTRL && in->magnify_synth_ctrl) {
            in->magnify_synth_ctrl = false;
            in->magnify_ctrl_kc = 0u;
            bitset_set(in->pressed_evdev, evdev, true);
            bitset_set(in->pressed_x11_codes, kc, true);
            pthread_mutex_unlock(&in->lock);
            return;
        }

        uint32_t synth_kcs[4] = {0};
        int synth_count = 0;
        if (down) {
            const uint8_t missing = tr_x11_missing_hint_mods(
                in->pressed_evdev, in->magnify_synth_ctrl, is_mod, true, mods);
            static const struct {
                uint8_t bit;
                const char *code;
            } k_mods[4] = {
                { TR_MOD_SHIFT, "ShiftLeft" },
                { TR_MOD_CTRL,  "ControlLeft" },
                { TR_MOD_ALT,   "AltLeft" },
                { TR_MOD_META,  "MetaLeft" },
            };
            for (int i = 0; i < 4; ++i) {
                if (missing & k_mods[i].bit) {
                    const uint32_t skc = resolve_keycode_locked(in, k_mods[i].code);
                    if (skc > 0u && skc < 256u && !bitset_get(in->pressed_x11_codes, skc)) {
                        (void)in->libs.XTestFakeKeyEvent(in->dpy, skc, 1, 0UL);
                        synth_kcs[synth_count++] = skc;
                    }
                }
            }
        }

        (void)in->libs.XTestFakeKeyEvent(in->dpy, kc, down ? 1 : 0, 0UL);
        if (evdev > 0u) {
            bitset_set(in->pressed_evdev, evdev, down);
        }
        bitset_set(in->pressed_x11_codes, kc, down);

        for (int i = synth_count - 1; i >= 0; --i) {
            (void)in->libs.XTestFakeKeyEvent(in->dpy, synth_kcs[i], 0, 0UL);
        }

        maybe_reset_saver_locked(in);
        (void)in->libs.XFlush(in->dpy);
    }
    pthread_mutex_unlock(&in->lock);
}

void tr_input_x11_release_all(tr_input_x11_t *in) {
    if (!in) {
        return;
    }
    pthread_mutex_lock(&in->lock);
    if (in->dpy) {
        bool dirty = false;
        if (in->held_buttons != 0u) {
            for (uint32_t idx = 0; idx <= 4u; ++idx) {
                if (in->held_buttons & (1u << idx)) {
                    const uint32_t btn = tr_x11_dom_button_to_x11(idx);
                    if (btn != 0u) {
                        (void)in->libs.XTestFakeButtonEvent(in->dpy, btn, 0, 0UL);
                        dirty = true;
                    }
                }
            }
            in->held_buttons = 0u;
        }
        if (in->magnify_synth_ctrl) {
            const uint32_t kc = in->magnify_ctrl_kc;
            if (kc > 0u && kc < 256u && !bitset_get(in->pressed_x11_codes, kc)) {
                (void)in->libs.XTestFakeKeyEvent(in->dpy, kc, 0, 0UL);
                dirty = true;
            }
            in->magnify_synth_ctrl = false;
            in->magnify_ctrl_kc = 0u;
        }
        for (uint32_t kc = 0; kc < 256u; ++kc) {
            if (bitset_get(in->pressed_x11_codes, kc)) {
                (void)in->libs.XTestFakeKeyEvent(in->dpy, kc, 0, 0UL);
                bitset_set(in->pressed_x11_codes, kc, false);
                dirty = true;
            }
        }
        if (dirty) {
            (void)in->libs.XFlush(in->dpy);
        }
    }
    memset(in->pressed_evdev, 0, sizeof(in->pressed_evdev));
    memset(in->pressed_x11_codes, 0, sizeof(in->pressed_x11_codes));
    in->held_buttons = 0u;
    in->wheel_x_accum = 0.0;
    in->wheel_y_accum = 0.0;
    in->magnify_active = false;
    in->magnify_synth_ctrl = false;
    in->magnify_ctrl_kc = 0u;
    pthread_mutex_unlock(&in->lock);
}

void tr_input_x11_set_idle_inhibit(tr_input_x11_t *in, bool active) {
    if (!in) {
        return;
    }
    pthread_mutex_lock(&in->lock);
    in->idle_inhibit = active;
    if (active && in->dpy && in->libs.XResetScreenSaver) {
        /* shortcut: XResetScreenSaver throttled to 30s on active input; upgrade to XScreenSaverSuspend or D-Bus if idle viewers need continuous inhibit. */
        in->last_saver_reset_ms = monotonic_ms();
        (void)in->libs.XResetScreenSaver(in->dpy);
        (void)in->libs.XFlush(in->dpy);
    }
    pthread_mutex_unlock(&in->lock);
}
