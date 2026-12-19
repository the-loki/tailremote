#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "tr_panel_x11.h"
#include "tr_panel_internal.h"
#include "util/tr_x11_abi.h"

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <unistd.h>

enum {
    TR_XK_BACKSPACE = 0xff08UL,
    TR_XK_RETURN    = 0xff0dUL,
    TR_XK_ESCAPE    = 0xff1bUL,
    TR_XK_KP_ENTER  = 0xff8dUL,
    TR_XK_KP_0      = 0xffb0UL,
    TR_XK_KP_9      = 0xffb9UL,
    TR_XK_F5        = 0xffc2UL,
};

static volatile sig_atomic_t g_x11_panel_stop = 0;

static void on_x11_panel_signal(int sig) {
    (void)sig;
    g_x11_panel_stop = 1;
}

static bool hit_is_interactive(tr_hit_t h) {
    return h.kind != TR_HIT_NONE && h.kind != TR_HIT_HEADER_DRAG;
}

static bool hit_equal(tr_hit_t a, tr_hit_t b) {
    return a.kind == b.kind && a.peer_index == b.peer_index;
}

static void rearm_theme_watch(tr_wl_panel_t *p) {
    if (p->inotify_fd < 0 || !p->config_base[0]) return;
    if (p->wd_theme >= 0) {
        inotify_rm_watch(p->inotify_fd, p->wd_theme);
        p->wd_theme = -1;
    }
    char theme_dir[PATH_MAX];
    snprintf(theme_dir, sizeof(theme_dir), "%s/omarchy/current/theme", p->config_base);
    p->wd_theme = inotify_add_watch(
        p->inotify_fd, theme_dir,
        IN_MODIFY | IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE_SELF | IN_MOVE_SELF);
}

static void rearm_current_watch(tr_wl_panel_t *p) {
    if (p->inotify_fd < 0 || !p->config_base[0]) return;
    if (p->wd_current >= 0) {
        inotify_rm_watch(p->inotify_fd, p->wd_current);
        p->wd_current = -1;
    }
    char current_dir[PATH_MAX];
    snprintf(current_dir, sizeof(current_dir), "%s/omarchy/current", p->config_base);
    p->wd_current = inotify_add_watch(
        p->inotify_fd, current_dir,
        IN_CREATE | IN_MOVED_TO | IN_MODIFY | IN_ATTRIB | IN_DELETE);
}

static void init_omarchy_watch(tr_wl_panel_t *p) {
    p->inotify_fd = -1;
    p->wd_current = -1;
    p->wd_theme = -1;
    if (!tr_omarchy_resolve_base(p->config_base, sizeof(p->config_base))) {
        return;
    }
    p->inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (p->inotify_fd < 0) return;
    rearm_current_watch(p);
    rearm_theme_watch(p);
}

static void handle_omarchy_inotify(tr_wl_panel_t *p) {
    if (p->inotify_fd < 0) return;
    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    bool changed = false;
    for (;;) {
        ssize_t n = read(p->inotify_fd, buf, sizeof(buf));
        if (n <= 0) break;
        changed = true;
    }
    if (!changed) return;

    char resolved_base[PATH_MAX];
    if (tr_omarchy_resolve_base(resolved_base, sizeof(resolved_base)) &&
        strcmp(resolved_base, p->config_base) != 0) {
        snprintf(p->config_base, sizeof(p->config_base), "%s", resolved_base);
        rearm_current_watch(p);
    }
    rearm_theme_watch(p);
    tr_omarchy_theme_t next;
    memset(&next, 0, sizeof(next));
    if (p->cfg.theme_path && p->cfg.theme_path[0]) {
        (void)tr_omarchy_read_theme_file(p->cfg.theme_path, NULL, &next);
    } else {
        (void)tr_omarchy_read_theme(&next);
    }
    p->theme = next;
    tr_panel_build_palette(&p->theme, &p->pal);
    p->dirty = true;
}

typedef struct {
    tr_x11_libs_t x11;
    Display *dpy;
    Window win;
    Visual *vis;
    GC gc;
    int depth;
    Atom wm_delete;
    Cursor cur_default;
    Cursor cur_hand;
    uint8_t *pixels;
    size_t pixels_cap;
} x11_panel_ctx_t;

static void update_x11_cursor(x11_panel_ctx_t *xc, tr_wl_panel_t *p, bool want_hand) {
    if (p->cursor_is_pointer == want_hand) return;
    p->cursor_is_pointer = want_hand;
    Cursor cur = want_hand ? xc->cur_hand : xc->cur_default;
    if (cur != TR_X11_NONE) {
        xc->x11.XDefineCursor(xc->dpy, xc->win, cur);
    }
}

static bool draw_and_present_x11(x11_panel_ctx_t *xc, tr_wl_panel_t *p) {
    if (p->width <= 0 || p->height <= 0) return false;
    size_t stride = (size_t)p->width * 4;
    size_t need = stride * (size_t)p->height;
    if (need > xc->pixels_cap) {
        uint8_t *next = (uint8_t *)malloc(need);
        if (!next) return false;
        free(xc->pixels);
        xc->pixels = next;
        xc->pixels_cap = need;
    }

    /* shortcut: 1x X11 buffer scale (no Xft.dpi/GDK_SCALE scaling), add Xft.dpi scaling if HiDPI X11 is needed */
    cairo_surface_t *surf = p->gfx.image_surface_create_for_data(
        xc->pixels, TR_CAIRO_FORMAT_ARGB32, p->width, p->height, (int)stride);
    if (!surf) return false;
    cairo_t *cr = p->gfx.create(surf);
    if (!cr) {
        p->gfx.surface_destroy(surf);
        return false;
    }

    tr_panel_render(&p->gfx, cr, 1, &p->layout, &p->pal, &p->state,
                    p->scroll_y, p->hovered, p->pressed, tr_panel_monotonic_ms());
    p->gfx.surface_flush(surf);
    p->gfx.destroy(cr);
    p->gfx.surface_destroy(surf);

    XImage *img = xc->x11.XCreateImage(
        xc->dpy, xc->vis, (unsigned)xc->depth, TR_X11_ZPIXMAP, 0,
        (char *)xc->pixels, (unsigned)p->width, (unsigned)p->height, 32, (int)stride);
    if (!img) return false;
    if (xc->x11.XInitImage(img) == 0) {
        img->data = NULL;
        xc->x11.XDestroyImage(img);
        return false;
    }
    xc->x11.XPutImage(xc->dpy, xc->win, xc->gc, img, 0, 0, 0, 0,
                      (unsigned)p->width, (unsigned)p->height);
    img->data = NULL;
    xc->x11.XDestroyImage(img);
    xc->x11.XFlush(xc->dpy);
    p->dirty = false;
    return true;
}

static int keysym_to_digit(KeySym sym) {
    if (sym >= '0' && sym <= '9') return (int)(sym - '0');
    if (sym >= TR_XK_KP_0 && sym <= TR_XK_KP_9) return (int)(sym - TR_XK_KP_0);
    return -1;
}

static void handle_x11_key(x11_panel_ctx_t *xc, tr_wl_panel_t *p, XKeyEvent *kev) {
    KeySym sym = xc->x11.XLookupKeysym(kev, 0);
    if (p->state.port_editing) {
        if (sym == TR_XK_ESCAPE) {
            p->state.port_editing = false;
            p->state.port_err = false;
            p->dirty = true;
            return;
        }
        if (sym == TR_XK_RETURN || sym == TR_XK_KP_ENTER) {
            tr_panel_action_commit_port_edit(p);
            return;
        }
        if (sym == TR_XK_BACKSPACE) {
            size_t len = strlen(p->state.port_buf);
            if (len > 0) {
                p->state.port_buf[len - 1] = '\0';
                p->state.port_err = false;
                p->dirty = true;
            }
            return;
        }
        int digit = keysym_to_digit(sym);
        if (digit >= 0) {
            size_t len = strlen(p->state.port_buf);
            if (len < 5) {
                p->state.port_buf[len] = (char)('0' + digit);
                p->state.port_buf[len + 1] = '\0';
                p->state.port_err = false;
                p->dirty = true;
            }
            return;
        }
    }

    bool ctrl_or_super = (kev->state & (TR_X11_CONTROL_MASK | TR_X11_MOD4_MASK)) != 0;
    if (sym == TR_XK_ESCAPE) {
        p->running = false;
    } else if ((sym == 'c' || sym == 'C') && ctrl_or_super) {
        if (p->state.share_tab == TR_TAB_DIRECT) {
            tr_panel_action_copy_direct_url(p);
        } else {
            tr_panel_action_copy_url(p);
        }
    } else if ((sym == 'q' || sym == 'Q') && ctrl_or_super) {
        p->running = false;
    } else if (sym == TR_XK_F5 || ((sym == 'r' || sym == 'R') && ctrl_or_super)) {
        tr_panel_start_refresh_async(p);
        tr_panel_start_peer_probe_async(p);
        p->last_refresh_ms = tr_panel_monotonic_ms();
        tr_panel_show_toast(p, "Devices refreshed", 1400);
    }
}

static void handle_x11_event(x11_panel_ctx_t *xc, tr_wl_panel_t *p, XEvent *ev) {
    switch (ev->type) {
    case TR_X11_EXPOSE:
        if (ev->xexpose.count == 0) p->dirty = true;
        break;
    case TR_X11_CONFIGURE_NOTIFY: {
        int nw = ev->xconfigure.width;
        int nh = ev->xconfigure.height;
        if (nw < TR_PANEL_MIN_W) nw = TR_PANEL_MIN_W;
        if (nw > TR_PANEL_MAX_W) nw = TR_PANEL_MAX_W;
        if (nh < TR_PANEL_MIN_H) nh = TR_PANEL_MIN_H;
        if (nh > TR_PANEL_MAX_H) nh = TR_PANEL_MAX_H;
        if (nw != p->width || nh != p->height) {
            p->width = nw;
            p->height = nh;
            tr_panel_relayout(p);
        }
        break;
    }
    case TR_X11_CLIENT_MESSAGE:
        if (ev->xclient.format == 32 && (Atom)ev->xclient.data.l[0] == xc->wm_delete) {
            p->running = false;
        }
        break;
    case TR_X11_ENTER_NOTIFY:
        p->ptr_inside = true;
        p->ptr_x = (double)ev->xcrossing.x;
        p->ptr_y = (double)ev->xcrossing.y;
        p->hovered = tr_panel_hit_test(&p->layout, &p->state, p->scroll_y, p->ptr_x, p->ptr_y);
        update_x11_cursor(xc, p, hit_is_interactive(p->hovered));
        p->dirty = true;
        break;
    case TR_X11_LEAVE_NOTIFY:
        p->ptr_inside = false;
        p->hovered = (tr_hit_t){ TR_HIT_NONE, -1 };
        p->pressed = (tr_hit_t){ TR_HIT_NONE, -1 };
        update_x11_cursor(xc, p, false);
        p->dirty = true;
        break;
    case TR_X11_MOTION_NOTIFY: {
        p->ptr_x = (double)ev->xmotion.x;
        p->ptr_y = (double)ev->xmotion.y;
        tr_hit_t nh = tr_panel_hit_test(&p->layout, &p->state, p->scroll_y, p->ptr_x, p->ptr_y);
        if (!hit_equal(nh, p->hovered)) {
            p->hovered = nh;
            update_x11_cursor(xc, p, hit_is_interactive(nh));
            p->dirty = true;
        }
        break;
    }
    case TR_X11_BUTTON_PRESS: {
        p->ptr_x = (double)ev->xbutton.x;
        p->ptr_y = (double)ev->xbutton.y;
        if (ev->xbutton.button == TR_X11_BUTTON1) {
            /* shortcut: relies on WM titlebar/Alt-drag instead of _NET_WM_MOVERESIZE for header drag */
            p->pressed = tr_panel_hit_test(&p->layout, &p->state, p->scroll_y, p->ptr_x, p->ptr_y);
            p->dirty = true;
        } else if (ev->xbutton.button == TR_X11_BUTTON4 || ev->xbutton.button == TR_X11_BUTTON5) {
            double delta = (ev->xbutton.button == TR_X11_BUTTON4) ? -36.0 : 36.0;
            double max_sc = tr_panel_max_peers_scroll(&p->layout, p->state.peer_count);
            double ns = p->scroll_y + delta;
            if (ns < 0.0) ns = 0.0;
            if (ns > max_sc) ns = max_sc;
            if (fabs(ns - p->scroll_y) > 0.25) {
                p->scroll_y = ns;
                p->hovered = tr_panel_hit_test(&p->layout, &p->state, p->scroll_y, p->ptr_x, p->ptr_y);
                p->dirty = true;
            }
        }
        break;
    }
    case TR_X11_BUTTON_RELEASE:
        if (ev->xbutton.button == TR_X11_BUTTON1) {
            p->ptr_x = (double)ev->xbutton.x;
            p->ptr_y = (double)ev->xbutton.y;
            tr_hit_t h = tr_panel_hit_test(&p->layout, &p->state, p->scroll_y, p->ptr_x, p->ptr_y);
            tr_hit_t was = p->pressed;
            p->pressed = (tr_hit_t){ TR_HIT_NONE, -1 };
            if (hit_equal(h, was) && h.kind != TR_HIT_NONE) {
                tr_panel_handle_click(p, h);
            }
            p->dirty = true;
        }
        break;
    case TR_X11_KEY_PRESS:
        handle_x11_key(xc, p, &ev->xkey);
        break;
    default:
        break;
    }
}

static bool tick_transient_timers(tr_wl_panel_t *p, int64_t now) {
    bool any = false;
    if (p->state.copied_until_ms > 0) {
        if (now >= p->state.copied_until_ms) { p->state.copied_until_ms = 0; p->dirty = true; }
        else any = true;
    }
    if (p->state.direct_copied_until_ms > 0) {
        if (now >= p->state.direct_copied_until_ms) { p->state.direct_copied_until_ms = 0; p->dirty = true; }
        else any = true;
    }
    if (p->state.toast_until_ms > 0) {
        if (now >= p->state.toast_until_ms) { p->state.toast_until_ms = 0; p->state.toast_text[0] = '\0'; p->dirty = true; }
        else any = true;
    }
    for (size_t i = 0; i < p->state.peer_count; ++i) {
        tr_panel_peer_t *peer = &p->state.peers[i];
        if (peer->connecting_until_ms > 0) {
            if (now >= peer->connecting_until_ms) { peer->connecting_until_ms = 0; p->dirty = true; }
            else any = true;
        }
        if (peer->waking_until_ms > 0) {
            if (now >= peer->waking_until_ms) {
                peer->waking_until_ms = 0;
                snprintf(peer->wake_feedback, sizeof(peer->wake_feedback), "%s",
                         peer->pending_wake_feedback[0] ? peer->pending_wake_feedback : "Wake signal sent");
                peer->wake_feedback_is_err = peer->pending_wake_is_err;
                peer->wake_feedback_until_ms = now + 4000;
                p->dirty = true;
            }
            any = true;
        }
        if (peer->copied_until_ms > 0) {
            if (now >= peer->copied_until_ms) { peer->copied_until_ms = 0; p->dirty = true; }
            else any = true;
        }
        if (peer->wake_feedback_until_ms > 0) {
            if (now >= peer->wake_feedback_until_ms) {
                peer->wake_feedback_until_ms = 0;
                peer->wake_feedback[0] = '\0';
                p->dirty = true;
            } else {
                any = true;
            }
        }
    }
    return any;
}

int tr_panel_x11_run(const tr_panel_config_t *cfg) {
    tr_wl_panel_t p;
    x11_panel_ctx_t xc;
    memset(&p, 0, sizeof(p));
    memset(&xc, 0, sizeof(xc));
    if (cfg) p.cfg = *cfg;
    p.width = TR_PANEL_DEFAULT_W;
    p.height = TR_PANEL_DEFAULT_H;
    p.scale = 1;
    p.running = true;
    p.inotify_fd = -1;
    p.wake_evfd = -1;
    p.wd_current = -1;
    p.wd_theme = -1;

    int exit_code = 1;
    bool sig_installed = false;
    struct sigaction prev_int, prev_term;

    if (!tr_panel_gfx_load(&p.gfx)) {
        fprintf(stderr, "TailRemote Hub UI requires libcairo.so.2 (install cairo + pango).\n");
        return 1;
    }

    if (!tr_x11_load(&xc.x11)) {
        fprintf(stderr, "TailRemote Hub UI requires libX11.so.6 on X11.\n");
        tr_panel_gfx_unload(&p.gfx);
        return 1;
    }
    tr_x11_install_error_handler(&xc.x11);

    xc.dpy = xc.x11.XOpenDisplay(NULL);
    if (!xc.dpy) {
        fprintf(stderr, "Could not connect to X11 display (is DISPLAY set?).\n");
        tr_x11_unload(&xc.x11);
        tr_panel_gfx_unload(&p.gfx);
        return 1;
    }

    int scr = xc.x11.XDefaultScreen(xc.dpy);
    Window root = xc.x11.XRootWindow(xc.dpy, scr);
    xc.depth = xc.x11.XDefaultDepth(xc.dpy, scr);
    xc.vis = xc.x11.XDefaultVisual(xc.dpy, scr);
    Colormap cmap = xc.x11.XDefaultColormap(xc.dpy, scr);
    if ((xc.depth != 24 && xc.depth != 32) || !xc.vis || xc.vis->class != TR_X11_TRUE_COLOR) {
        fprintf(stderr, "TailRemote Hub UI requires a 24-bit or 32-bit TrueColor X11 visual.\n");
        goto cleanup;
    }

    if (p.cfg.theme_path && p.cfg.theme_path[0]) {
        (void)tr_omarchy_read_theme_file(p.cfg.theme_path, NULL, &p.theme);
    } else {
        (void)tr_omarchy_read_theme(&p.theme);
    }
    tr_panel_build_palette(&p.theme, &p.pal);
    p.state.has_ai_cli = tr_omarchy_detect_ai_cli(p.state.ai_cli_name, sizeof(p.state.ai_cli_name));
    if (p.cfg.fuzz_steps == 0 && tr_settings_load_share_tab_is_direct()) {
        p.state.share_tab = TR_TAB_DIRECT;
    }

    p.wake_evfd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (pthread_mutex_init(&p.wake_mu, NULL) == 0) p.wake_mu_init = true;
    if (pthread_mutex_init(&p.update_mu, NULL) == 0) p.update_mu_init = true;
    if (pthread_mutex_init(&p.refresh_mu, NULL) == 0) p.refresh_mu_init = true;

    const char *no_probe_env = getenv("TAILREMOTE_PANEL_NO_PEER_PROBE");
    bool enable_peer_probe = (p.cfg.fuzz_steps == 0) && (!no_probe_env || no_probe_env[0] == '\0');
    if (enable_peer_probe) {
        if (pthread_mutex_init(&p.probe_mu, NULL) == 0) p.probe_mu_init = true;
        atomic_init(&p.probe_stop, false);
        p.state.peers_scanning = true;
        p.next_probe_ms = tr_panel_monotonic_ms();
    }

    tr_panel_init_state_defaults(&p.state);
    tr_panel_compute_layout(p.width, p.height, &p.state, &p.layout);
    p.last_refresh_ms = tr_panel_monotonic_ms();
    if (p.cfg.fuzz_steps == 0) {
        tr_panel_start_refresh_async(&p);
    }
    init_omarchy_watch(&p);

    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.colormap = cmap;
    swa.event_mask = TR_X11_EXPOSURE_MASK |
                     TR_X11_STRUCTURE_NOTIFY_MASK |
                     TR_X11_POINTER_MOTION_MASK |
                     TR_X11_BUTTON_PRESS_MASK |
                     TR_X11_BUTTON_RELEASE_MASK |
                     TR_X11_ENTER_WINDOW_MASK |
                     TR_X11_LEAVE_WINDOW_MASK |
                     TR_X11_KEY_PRESS_MASK |
                     TR_X11_KEY_RELEASE_MASK |
                     TR_X11_FOCUS_CHANGE_MASK;

    xc.win = xc.x11.XCreateWindow(
        xc.dpy, root, 0, 0, (unsigned)p.width, (unsigned)p.height, 0,
        xc.depth, TR_X11_INPUT_OUTPUT, xc.vis,
        TR_X11_CW_BACK_PIXEL | TR_X11_CW_BORDER_PIXEL | TR_X11_CW_EVENT_MASK | TR_X11_CW_COLORMAP,
        &swa);
    if (xc.win == TR_X11_NONE) {
        fprintf(stderr, "Failed to create X11 panel window.\n");
        goto cleanup;
    }

    xc.x11.XStoreName(xc.dpy, xc.win, "TailRemote");
    XClassHint *ch = xc.x11.XAllocClassHint();
    if (ch) {
        ch->res_name = "tailremote";
        ch->res_class = "tailremote";
        xc.x11.XSetClassHint(xc.dpy, xc.win, ch);
        xc.x11.XFree(ch);
    }
    XSizeHints *sh = xc.x11.XAllocSizeHints();
    if (sh) {
        sh->flags = TR_X11_P_SIZE | TR_X11_P_MIN_SIZE | TR_X11_P_MAX_SIZE;
        sh->width = TR_PANEL_DEFAULT_W;
        sh->height = TR_PANEL_DEFAULT_H;
        sh->min_width = TR_PANEL_MIN_W;
        sh->min_height = TR_PANEL_MIN_H;
        sh->max_width = TR_PANEL_MAX_W;
        sh->max_height = TR_PANEL_MAX_H;
        xc.x11.XSetWMNormalHints(xc.dpy, xc.win, sh);
        xc.x11.XFree(sh);
    }
    xc.wm_delete = xc.x11.XInternAtom(xc.dpy, "WM_DELETE_WINDOW", 0);
    if (xc.wm_delete != TR_X11_NONE) {
        xc.x11.XSetWMProtocols(xc.dpy, xc.win, &xc.wm_delete, 1);
    }

    xc.gc = xc.x11.XCreateGC(xc.dpy, xc.win, 0, NULL);
    if (!xc.gc) {
        fprintf(stderr, "Failed to create X11 graphics context.\n");
        goto cleanup;
    }
    xc.cur_default = xc.x11.XCreateFontCursor(xc.dpy, TR_X11_XC_LEFT_PTR);
    xc.cur_hand = xc.x11.XCreateFontCursor(xc.dpy, TR_X11_XC_HAND2);
    if (xc.cur_default != TR_X11_NONE) {
        xc.x11.XDefineCursor(xc.dpy, xc.win, xc.cur_default);
    }

    xc.x11.XMapWindow(xc.dpy, xc.win);
    xc.x11.XFlush(xc.dpy);
    p.configured = true;
    p.dirty = true;

    g_x11_panel_stop = 0;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_x11_panel_signal;
    sigaction(SIGINT, &sa, &prev_int);
    sigaction(SIGTERM, &sa, &prev_term);
    sig_installed = true;

    int x_fd = xc.x11.XConnectionNumber(xc.dpy);
    const char *trace_env = getenv("TAILREMOTE_PANEL_TRACE_MAPPED");
    bool trace_mapped = (trace_env && trace_env[0] != '\0');
    exit_code = 0;

    while (p.running && !g_x11_panel_stop) {
        while (p.running && xc.x11.XPending(xc.dpy) > 0) {
            XEvent ev;
            xc.x11.XNextEvent(xc.dpy, &ev);
            handle_x11_event(&xc, &p, &ev);
        }
        if (!p.running || g_x11_panel_stop) break;

        int64_t now = tr_panel_monotonic_ms();
        bool any_active_timer = tick_transient_timers(&p, now);
        bool any_clip_pending = false;
        tr_panel_poll_pending_clips(&p, now, &any_clip_pending);
        tr_panel_poll_wake_result(&p, now);
        tr_panel_poll_update_result(&p);
        tr_panel_poll_peer_probe_result(&p);
        if (p.cfg.fuzz_steps == 0 && p.configured && !p.probe_thread_active &&
            p.next_probe_ms > 0 && now >= p.next_probe_ms) {
            tr_panel_start_peer_probe_async(&p);
        }
        tr_panel_poll_refresh_result(&p);
        if (now - p.last_refresh_ms >= 4000) {
            if (!p.refresh_thread_active) {
                tr_panel_start_refresh_async(&p);
            }
            p.last_refresh_ms = now;
        }

        if (p.dirty && p.configured) {
            if (draw_and_present_x11(&xc, &p) && trace_mapped) {
                xc.x11.XSync(xc.dpy, 0);
                printf("[panel] mapped\n");
                fflush(stdout);
                trace_mapped = false;
            }
        }

        xc.x11.XFlush(xc.dpy);
        if (xc.x11.XPending(xc.dpy) > 0) {
            continue;
        }

        int timeout_ms = any_clip_pending ? 20
                       : (any_active_timer || p.probe_thread_active || p.wake_thread_active ||
                          p.update_thread_active || p.refresh_thread_active ? 80 : 500);

        struct pollfd pfds[3];
        nfds_t nfds = 0;
        int wake_idx = -1;
        int inotify_idx = -1;

        pfds[nfds].fd = x_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;

        if (p.wake_evfd >= 0) {
            wake_idx = (int)nfds;
            pfds[nfds].fd = p.wake_evfd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }
        if (p.inotify_fd >= 0) {
            inotify_idx = (int)nfds;
            pfds[nfds].fd = p.inotify_fd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds++;
        }

        int pr = poll(pfds, nfds, timeout_ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            break;
        }
        if (wake_idx >= 0 && (pfds[wake_idx].revents & POLLIN)) {
            uint64_t val = 0;
            ssize_t rr = read(p.wake_evfd, &val, sizeof(val));
            (void)rr;
        }
        if (inotify_idx >= 0 && (pfds[inotify_idx].revents & POLLIN)) {
            handle_omarchy_inotify(&p);
        }
    }

cleanup:
    if (sig_installed) {
        sigaction(SIGINT, &prev_int, NULL);
        sigaction(SIGTERM, &prev_term, NULL);
    }
    tr_panel_cleanup_pending_clips(&p);
    tr_panel_cleanup_refresh(&p);
    tr_panel_cleanup_update(&p);
    tr_panel_cleanup_wake(&p);
    if (p.probe_thread_active) {
        atomic_store(&p.probe_stop, true);
        pthread_join(p.probe_thread, NULL);
        p.probe_thread_active = false;
    }
    if (p.probe_mu_init) {
        pthread_mutex_destroy(&p.probe_mu);
        p.probe_mu_init = false;
    }
    if (p.inotify_fd >= 0) {
        close(p.inotify_fd);
        p.inotify_fd = -1;
    }
    free(xc.pixels);
    if (xc.cur_hand != TR_X11_NONE) xc.x11.XFreeCursor(xc.dpy, xc.cur_hand);
    if (xc.cur_default != TR_X11_NONE) xc.x11.XFreeCursor(xc.dpy, xc.cur_default);
    if (xc.gc) xc.x11.XFreeGC(xc.dpy, xc.gc);
    if (xc.win != TR_X11_NONE) xc.x11.XDestroyWindow(xc.dpy, xc.win);
    if (xc.dpy) xc.x11.XCloseDisplay(xc.dpy);
    tr_x11_unload(&xc.x11);
    tr_panel_gfx_unload(&p.gfx);
    return exit_code;
}
