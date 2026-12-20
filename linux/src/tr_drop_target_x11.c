#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "tr_drop_target_internal.h"
#include "tr_drop_target_x11.h"
#include "util/tr_x11_abi.h"

#include <dlfcn.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const unsigned long TR_X11_ALL_DESKTOPS = 0xFFFFFFFFUL;

enum {
    TR_X11_MAX_MONITORS     = 16,
    TR_X11_MAX_STACK        = 512,
    TR_X11_MAX_TREE_HOPS    = 16,
    TR_XRES_CLIENT_ID_PID_M = 1U << 1,
};

typedef struct {
    XID client;
    unsigned int mask;
} tr_xres_client_id_spec_t;

typedef struct {
    tr_xres_client_id_spec_t spec;
    long length;
    void *value;
} tr_xres_client_id_value_t;

typedef struct {
    char id[64];
    int x;
    int y;
    int w;
    int h;
    bool primary;
} x11_mon_t;

typedef struct {
    Atom stacking;
    Atom client_list;
    Atom active_window;
    Atom cur_desktop;
    Atom wm_desktop;
    Atom wm_state;
    Atom wm_state_hidden;
    Atom wm_window_type;
    Atom wm_window_type_desktop;
    Atom wm_pid;
    Atom net_wm_name;
    Atom utf8_string;
} x11_drop_atoms_t;

/* ---------- Pure Stacking & Visibility Helpers ---------- */

bool tr_drop_target_x11_win_visible(const tr_x11_win_info_t *win,
                                    unsigned long current_desktop) {
    if (!win || !win->viewable || win->hidden || win->is_desktop_type) {
        return false;
    }
    if (win->w <= 0 || win->h <= 0) {
        return false;
    }
    if (current_desktop != TR_X11_ALL_DESKTOPS &&
        win->desktop != TR_X11_ALL_DESKTOPS &&
        win->desktop != current_desktop) {
        return false;
    }
    return true;
}

static bool point_in_win(const tr_x11_win_info_t *w, double px, double py) {
    int64_t x1 = (int64_t)w->x + (int64_t)w->w;
    int64_t y1 = (int64_t)w->y + (int64_t)w->h;
    return px >= (double)w->x && px < (double)x1 &&
           py >= (double)w->y && py < (double)y1;
}

int tr_drop_target_x11_hit_test(const tr_x11_win_info_t *stack_bottom_to_top,
                                size_t count,
                                unsigned long current_desktop,
                                double px, double py) {
    if (!stack_bottom_to_top || count == 0) {
        return -1;
    }
    for (size_t i = count; i-- > 0; ) {
        const tr_x11_win_info_t *w = &stack_bottom_to_top[i];
        if (tr_drop_target_x11_win_visible(w, current_desktop) && point_in_win(w, px, py)) {
            return (int)i;
        }
    }
    return -1;
}

bool tr_drop_target_x11_has_occluder(const tr_x11_win_info_t *stack_bottom_to_top,
                                     size_t count,
                                     unsigned long current_desktop,
                                     unsigned long target_window_id,
                                     double px, double py) {
    if (!stack_bottom_to_top || count == 0 || target_window_id == 0) {
        return true;
    }
    for (size_t i = count; i-- > 0; ) {
        const tr_x11_win_info_t *w = &stack_bottom_to_top[i];
        if (!tr_drop_target_x11_win_visible(w, current_desktop)) {
            continue;
        }
        if (w->window_id == target_window_id) {
            return false;
        }
        if (point_in_win(w, px, py)) {
            return true;
        }
    }
    return true;
}

/* ---------- X11 Query Helpers ---------- */

static void intern_drop_atoms(const tr_x11_libs_t *x11, Display *dpy, x11_drop_atoms_t *a) {
    a->stacking               = x11->XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", 0);
    a->client_list            = x11->XInternAtom(dpy, "_NET_CLIENT_LIST", 0);
    a->active_window          = x11->XInternAtom(dpy, "_NET_ACTIVE_WINDOW", 0);
    a->cur_desktop            = x11->XInternAtom(dpy, "_NET_CURRENT_DESKTOP", 0);
    a->wm_desktop             = x11->XInternAtom(dpy, "_NET_WM_DESKTOP", 0);
    a->wm_state               = x11->XInternAtom(dpy, "_NET_WM_STATE", 0);
    a->wm_state_hidden        = x11->XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", 0);
    a->wm_window_type         = x11->XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", 0);
    a->wm_window_type_desktop = x11->XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", 0);
    a->wm_pid                 = x11->XInternAtom(dpy, "_NET_WM_PID", 0);
    a->net_wm_name            = x11->XInternAtom(dpy, "_NET_WM_NAME", 0);
    a->utf8_string            = x11->XInternAtom(dpy, "UTF8_STRING", 0);
}

static bool read_cardinal32(const tr_x11_libs_t *x11, Display *dpy, Window w,
                            Atom prop_atom, unsigned long *out) {
    Atom actual_type = TR_X11_NONE;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *prop = NULL;
    int rc = x11->XGetWindowProperty(dpy, w, prop_atom, 0, 1, 0,
                                     TR_X11_ANY_PROPERTY_TYPE, &actual_type,
                                     &actual_format, &nitems, &bytes_after, &prop);
    bool ok = (rc == TR_X11_SUCCESS && prop && actual_format == 32 && nitems >= 1);
    if (ok) {
        *out = *(const unsigned long *)prop;
    }
    if (prop) x11->XFree(prop);
    return ok;
}

static bool window_has_atom(const tr_x11_libs_t *x11, Display *dpy, Window w,
                            Atom list_prop, Atom needle) {
    Atom actual_type = TR_X11_NONE;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *prop = NULL;
    int rc = x11->XGetWindowProperty(dpy, w, list_prop, 0, 64, 0,
                                     TR_X11_ANY_PROPERTY_TYPE, &actual_type,
                                     &actual_format, &nitems, &bytes_after, &prop);
    bool found = false;
    if (rc == TR_X11_SUCCESS && prop && actual_format == 32) {
        const Atom *atoms = (const Atom *)prop;
        for (unsigned long i = 0; i < nitems; ++i) {
            if (atoms[i] == needle) {
                found = true;
                break;
            }
        }
    }
    if (prop) x11->XFree(prop);
    return found;
}

static void copy_utf8_trunc(char *dst, size_t cap, const unsigned char *src, size_t src_len) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src || src_len == 0) return;

    size_t max_copy = cap - 1;
    size_t copy = src_len < max_copy ? src_len : max_copy;
    for (size_t i = 0; i < copy; ++i) {
        if (src[i] == '\0') {
            copy = i;
            break;
        }
    }
    if (copy < src_len && copy > 0 && (src[copy] & 0xC0U) == 0x80U) {
        size_t start = copy;
        while (start > 0 && (src[start - 1] & 0xC0U) == 0x80U) {
            start--;
        }
        if (start > 0) {
            unsigned char lead = src[start - 1];
            size_t seq_len = (lead < 0x80U) ? 1
                           : ((lead & 0xE0U) == 0xC0U) ? 2
                           : ((lead & 0xF0U) == 0xE0U) ? 3
                           : ((lead & 0xF8U) == 0xF0U) ? 4
                           : 0;
            if (seq_len == 0 || (start - 1) + seq_len > copy) {
                copy = start - 1;
            }
        } else {
            copy = 0;
        }
    }
    memcpy(dst, src, copy);
    dst[copy] = '\0';
}

static void read_window_title(const tr_x11_libs_t *x11, Display *dpy, Window w,
                              const x11_drop_atoms_t *a, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';

    Atom actual_type = TR_X11_NONE;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *prop = NULL;
    if (a->net_wm_name && a->utf8_string &&
        x11->XGetWindowProperty(dpy, w, a->net_wm_name, 0, (long)(cap / 4 + 1), 0,
                                a->utf8_string, &actual_type, &actual_format,
                                &nitems, &bytes_after, &prop) == TR_X11_SUCCESS &&
        prop && actual_format == 8 && nitems > 0) {
        copy_utf8_trunc(out, cap, prop, (size_t)nitems);
        x11->XFree(prop);
        return;
    }
    if (prop) x11->XFree(prop);

    XTextProperty tp;
    memset(&tp, 0, sizeof(tp));
    if (x11->XGetWMName(dpy, w, &tp) != 0 && tp.value && tp.format == 8 && tp.nitems > 0) {
        copy_utf8_trunc(out, cap, tp.value, (size_t)tp.nitems);
    }
    if (tp.value) x11->XFree(tp.value);
}

static bool query_window_info(const tr_x11_libs_t *x11, Display *dpy, Window root,
                              Window w, const x11_drop_atoms_t *a,
                              bool read_meta, tr_x11_win_info_t *out) {
    memset(out, 0, sizeof(*out));
    out->window_id = w;
    out->desktop = TR_X11_ALL_DESKTOPS;

    XWindowAttributes attr;
    if (x11->XGetWindowAttributes(dpy, w, &attr) == 0) {
        return false;
    }
    out->viewable = (attr.map_state == TR_X11_IS_VIEWABLE);
    out->w = attr.width;
    out->h = attr.height;
    /* Skip remaining X11 property roundtrips for unmapped/degenerate windows during scans. */
    if (!read_meta && (!out->viewable || out->w <= 0 || out->h <= 0)) {
        return false;
    }

    int rx = 0, ry = 0;
    Window child = TR_X11_NONE;
    if (x11->XTranslateCoordinates(dpy, w, root, 0, 0, &rx, &ry, &child) == 0) {
        return false;
    }
    out->x = rx;
    out->y = ry;

    unsigned long desk = TR_X11_ALL_DESKTOPS;
    if (read_cardinal32(x11, dpy, w, a->wm_desktop, &desk)) {
        out->desktop = desk;
    }
    out->hidden = window_has_atom(x11, dpy, w, a->wm_state, a->wm_state_hidden);
    out->is_desktop_type = window_has_atom(x11, dpy, w, a->wm_window_type, a->wm_window_type_desktop);

    if (read_meta) {
        unsigned long pid_val = 0;
        if (read_cardinal32(x11, dpy, w, a->wm_pid, &pid_val) &&
            pid_val > 0 && pid_val <= (unsigned long)INT_MAX) {
            out->pid = (int)pid_val;
        }
        XClassHint hint;
        memset(&hint, 0, sizeof(hint));
        if (x11->XGetClassHint(dpy, w, &hint) != 0) {
            if (hint.res_class) {
                snprintf(out->wm_class, sizeof(out->wm_class), "%s", hint.res_class);
                x11->XFree(hint.res_class);
            }
            if (hint.res_name) {
                snprintf(out->wm_instance, sizeof(out->wm_instance), "%s", hint.res_name);
                x11->XFree(hint.res_name);
            }
        }
        read_window_title(x11, dpy, w, a, out->title, sizeof(out->title));
    }
    return true;
}

static bool clip_rect(int64_t x, int64_t y, uint64_t w, uint64_t h, int root_w, int root_h,
                      int *ox, int *oy, int *ow, int *oh) {
    if (root_w <= 0 || root_h <= 0 || w == 0 || h == 0 ||
        w > (uint64_t)INT_MAX || h > (uint64_t)INT_MAX) {
        return false;
    }
    int64_t x0 = x < 0 ? 0 : x;
    int64_t y0 = y < 0 ? 0 : y;
    int64_t x1 = x + (int64_t)w;
    int64_t y1 = y + (int64_t)h;
    if (x1 > (int64_t)root_w) x1 = (int64_t)root_w;
    if (y1 > (int64_t)root_h) y1 = (int64_t)root_h;
    if (x1 <= x0 || y1 <= y0) return false;
    *ox = (int)x0;
    *oy = (int)y0;
    *ow = (int)(x1 - x0);
    *oh = (int)(y1 - y0);
    return true;
}

/* Reuses the open Display to avoid a second X11 roundtrip and clips CRTCs to root bounds. */
static int list_monitors_on_dpy(const tr_x11_libs_t *x11, Display *dpy,
                                x11_mon_t *out, int max_out) {
    if (max_out <= 0) return 0;
    int scr = x11->XDefaultScreen(dpy);
    Window root = x11->XRootWindow(dpy, scr);
    int root_w = 0, root_h = 0;
    XWindowAttributes root_attr;
    if (x11->XGetWindowAttributes(dpy, root, &root_attr) != 0 &&
        root_attr.width > 0 && root_attr.height > 0) {
        root_w = root_attr.width;
        root_h = root_attr.height;
    } else {
        root_w = x11->XDisplayWidth(dpy, scr);
        root_h = x11->XDisplayHeight(dpy, scr);
    }
    if (root_w <= 0 || root_h <= 0) return 0;

    int count = 0;
    int ev_base = 0, err_base = 0;
    if (x11->has_xrandr && x11->XRRQueryExtension(dpy, &ev_base, &err_base)) {
        XRRScreenResources *res = x11->XRRGetScreenResourcesCurrent(dpy, root);
        if (!res) {
            res = x11->XRRGetScreenResources(dpy, root);
        }
        if (res) {
            RROutput primary = x11->XRRGetOutputPrimary(dpy, root);
            for (int i = 0; i < res->noutput && count < max_out; ++i) {
                XRROutputInfo *oi = x11->XRRGetOutputInfo(dpy, res, res->outputs[i]);
                if (!oi) continue;
                if (oi->crtc != 0) {
                    XRRCrtcInfo *ci = x11->XRRGetCrtcInfo(dpy, res, oi->crtc);
                    int cx = 0, cy = 0, cw = 0, ch = 0;
                    if (ci && clip_rect((int64_t)ci->x, (int64_t)ci->y,
                                        (uint64_t)ci->width, (uint64_t)ci->height,
                                        root_w, root_h, &cx, &cy, &cw, &ch)) {
                        x11_mon_t *m = &out[count++];
                        memset(m, 0, sizeof(*m));
                        if (oi->name && oi->nameLen > 0) {
                            int n = oi->nameLen < (int)sizeof(m->id) - 1 ? oi->nameLen : (int)sizeof(m->id) - 1;
                            memcpy(m->id, oi->name, (size_t)n);
                            m->id[n] = '\0';
                        } else {
                            snprintf(m->id, sizeof(m->id), "OUTPUT-%d", i);
                        }
                        m->x = cx; m->y = cy; m->w = cw; m->h = ch;
                        m->primary = (res->outputs[i] == primary);
                    }
                    if (ci) x11->XRRFreeCrtcInfo(ci);
                }
                x11->XRRFreeOutputInfo(oi);
            }
            x11->XRRFreeScreenResources(res);
        }
    }

    if (count == 0) {
        memset(&out[0], 0, sizeof(out[0]));
        snprintf(out[0].id, sizeof(out[0].id), "SCREEN-0");
        out[0].x = 0;
        out[0].y = 0;
        out[0].w = root_w;
        out[0].h = root_h;
        out[0].primary = true;
        count = 1;
    } else {
        bool any_primary = false;
        for (int i = 0; i < count; ++i) {
            if (out[i].primary) { any_primary = true; break; }
        }
        if (!any_primary) out[0].primary = true;
    }
    return count;
}

static const x11_mon_t *select_monitor(const x11_mon_t *mons, int count, const char *display_id) {
    if (count <= 0) return NULL;
    if (display_id && display_id[0]) {
        for (int i = 0; i < count; ++i) {
            if (strcmp(mons[i].id, display_id) == 0) return &mons[i];
        }
    }
    for (int i = 0; i < count; ++i) {
        if (mons[i].primary) return &mons[i];
    }
    return &mons[0];
}

static const x11_mon_t *find_monitor_containing(const x11_mon_t *mons, int count, int64_t px, int64_t py) {
    for (int i = 0; i < count; ++i) {
        int64_t x1 = (int64_t)mons[i].x + (int64_t)mons[i].w;
        int64_t y1 = (int64_t)mons[i].y + (int64_t)mons[i].h;
        if (px >= (int64_t)mons[i].x && px < x1 &&
            py >= (int64_t)mons[i].y && py < y1) {
            return &mons[i];
        }
    }
    return NULL;
}

static void norm_to_mon_point(const x11_mon_t *mon, double nx, double ny,
                              double *px_out, double *py_out) {
    *px_out = (double)mon->x + nx * (double)(mon->w > 1 ? mon->w - 1 : 0);
    *py_out = (double)mon->y + ny * (double)(mon->h > 1 ? mon->h - 1 : 0);
}

/* Fails closed (returns true) if target cannot be linked to root or XQueryTree fails. */
static bool root_tree_has_occluder(const tr_x11_libs_t *x11, Display *dpy, Window root,
                                   Window target_id, double px, double py) {
    Window target_top = TR_X11_NONE;
    Window cur = target_id;
    for (int hop = 0; hop < TR_X11_MAX_TREE_HOPS; ++hop) {
        Window qroot = TR_X11_NONE;
        Window parent = TR_X11_NONE;
        Window *children = NULL;
        unsigned int nchildren = 0;
        if (x11->XQueryTree(dpy, cur, &qroot, &parent, &children, &nchildren) == 0) {
            return true;
        }
        if (children) x11->XFree(children);
        if (parent == root) {
            target_top = cur;
            break;
        }
        if (parent == TR_X11_NONE || parent == cur) {
            break;
        }
        cur = parent;
    }
    if (target_top == TR_X11_NONE) {
        return true;
    }

    Window qroot = TR_X11_NONE;
    Window parent = TR_X11_NONE;
    Window *children = NULL;
    unsigned int nchildren = 0;
    if (x11->XQueryTree(dpy, root, &qroot, &parent, &children, &nchildren) == 0) {
        return true;
    }

    bool occluded = true;
    for (unsigned int i = nchildren; i-- > 0; ) {
        Window w = children[i];
        if (w == target_top) {
            occluded = false;
            break;
        }
        XWindowAttributes attr;
        if (x11->XGetWindowAttributes(dpy, w, &attr) == 0) {
            continue;
        }
        if (attr.map_state != TR_X11_IS_VIEWABLE || attr.class != TR_X11_INPUT_OUTPUT ||
            attr.width <= 0 || attr.height <= 0) {
            continue;
        }
        int64_t x1 = (int64_t)attr.x + (int64_t)attr.width;
        int64_t y1 = (int64_t)attr.y + (int64_t)attr.height;
        if (px >= (double)attr.x && px < (double)x1 &&
            py >= (double)attr.y && py < (double)y1) {
            occluded = true;
            break;
        }
    }
    if (children) x11->XFree(children);
    return occluded;
}

static bool load_xres_sym(void *so, const char *name, void *out_fn) {
    void *sym = dlsym(so, name);
    if (!sym) return false;
    memcpy(out_fn, &sym, sizeof(sym));
    return true;
}

/* Requires libXRes.so.1 to verify _NET_WM_PID against the server's real client PID;
 * fails closed if libXRes is unavailable. Keeps *so_out mapped until after XCloseDisplay(). */
static bool xres_verify_window_pid(Display *dpy, Window win_id, int claimed_pid, void **so_out) {
    *so_out = NULL;
    void *so = dlopen("libXRes.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!so) {
        return false;
    }
    Bool (*fn_query_ext)(Display *, int *, int *) = NULL;
    Status (*fn_query_ids)(Display *, long, tr_xres_client_id_spec_t *, long *, tr_xres_client_id_value_t **) = NULL;
    pid_t (*fn_get_pid)(tr_xres_client_id_value_t *) = NULL;
    void (*fn_destroy)(long, tr_xres_client_id_value_t *) = NULL;

    bool loaded = load_xres_sym(so, "XResQueryExtension", &fn_query_ext) &&
                  load_xres_sym(so, "XResQueryClientIds", &fn_query_ids) &&
                  load_xres_sym(so, "XResGetClientPid", &fn_get_pid) &&
                  load_xres_sym(so, "XResClientIdsDestroy", &fn_destroy);
    if (!loaded) {
        dlclose(so);
        return false;
    }

    int ev_base = 0, err_base = 0;
    if (!fn_query_ext(dpy, &ev_base, &err_base)) {
        dlclose(so);
        return false;
    }

    *so_out = so;
    tr_xres_client_id_spec_t spec = { .client = win_id, .mask = TR_XRES_CLIENT_ID_PID_M };
    long num_ids = 0;
    tr_xres_client_id_value_t *ids = NULL;
    bool ok = false;
    if (fn_query_ids(dpy, 1, &spec, &num_ids, &ids) == TR_X11_SUCCESS && ids && num_ids > 0) {
        for (long i = 0; i < num_ids; ++i) {
            pid_t real_pid = fn_get_pid(&ids[i]);
            if (real_pid > 0) {
                ok = ((int)real_pid == claimed_pid);
                break;
            }
        }
    }
    if (ids) fn_destroy(num_ids, ids);
    return ok;
}

static bool verify_terminal_proc(int pid) {
    if (pid <= 0) return false;

    char status_path[64];
    snprintf(status_path, sizeof(status_path), "/proc/%d/status", pid);
    FILE *f = fopen(status_path, "r");
    if (!f) return false;
    bool uid_ok = false;
    char line[256];
    unsigned long my_euid = (unsigned long)geteuid();
    while (fgets(line, sizeof(line), f)) {
        unsigned long ruid = 0, euid = 0;
        if (sscanf(line, "Uid:\t%lu\t%lu", &ruid, &euid) == 2 ||
            sscanf(line, "Uid: %lu %lu", &ruid, &euid) == 2) {
            uid_ok = (euid == my_euid);
            break;
        }
    }
    fclose(f);
    if (!uid_ok) return false;

    char exe_link[64];
    char exe_path[PATH_MAX];
    snprintf(exe_link, sizeof(exe_link), "/proc/%d/exe", pid);
    ssize_t n = readlink(exe_link, exe_path, sizeof(exe_path) - 1);
    if (n <= 0 || (size_t)n >= sizeof(exe_path) - 1) {
        return false;
    }
    exe_path[n] = '\0';
    const char *base = strrchr(exe_path, '/');
    base = base ? base + 1 : exe_path;
    return tr_drop_target_is_terminal_app(base);
}

static bool load_stacking_infos(const tr_x11_libs_t *x11, Display *dpy, Window root,
                                const x11_drop_atoms_t *a,
                                bool allow_client_list_fallback,
                                bool *has_stacking_out,
                                unsigned long *cur_desktop_out,
                                tr_x11_win_info_t **infos_out, size_t *count_out) {
    *has_stacking_out = false;
    *cur_desktop_out = TR_X11_ALL_DESKTOPS;
    *infos_out = NULL;
    *count_out = 0;

    unsigned long desk = TR_X11_ALL_DESKTOPS;
    if (read_cardinal32(x11, dpy, root, a->cur_desktop, &desk)) {
        *cur_desktop_out = desk;
    }

    Atom actual_type = TR_X11_NONE;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *prop = NULL;
    int rc = x11->XGetWindowProperty(dpy, root, a->stacking, 0, TR_X11_MAX_STACK, 0,
                                     TR_X11_ANY_PROPERTY_TYPE, &actual_type,
                                     &actual_format, &nitems, &bytes_after, &prop);
    if (rc == TR_X11_SUCCESS && prop && actual_format == 32 && nitems > 0 && bytes_after == 0) {
        *has_stacking_out = true;
    } else {
        if (prop) { x11->XFree(prop); prop = NULL; }
        if (!allow_client_list_fallback) {
            return true;
        }
        /* xfwm4 4.20 may populate _NET_CLIENT_LIST before _NET_CLIENT_LIST_STACKING.
         * Callers keep *has_stacking_out == false so FOLDER upgrades remain disabled. */
        rc = x11->XGetWindowProperty(dpy, root, a->client_list, 0, TR_X11_MAX_STACK, 0,
                                     TR_X11_ANY_PROPERTY_TYPE, &actual_type,
                                     &actual_format, &nitems, &bytes_after, &prop);
        if (rc != TR_X11_SUCCESS || !prop || actual_format != 32 || nitems == 0 || bytes_after != 0) {
            if (prop) x11->XFree(prop);
            return true;
        }
    }

    if (nitems > TR_X11_MAX_STACK) {
        nitems = TR_X11_MAX_STACK;
    }
    const Window *list = (const Window *)prop;
    tr_x11_win_info_t *infos = (tr_x11_win_info_t *)calloc((size_t)nitems, sizeof(*infos));
    if (!infos) {
        x11->XFree(prop);
        return false;
    }

    size_t out_n = 0;
    for (unsigned long i = 0; i < nitems; ++i) {
        if (query_window_info(x11, dpy, root, list[i], a, false, &infos[out_n])) {
            out_n++;
        }
    }
    x11->XFree(prop);

    *infos_out = infos;
    *count_out = out_n;
    return true;
}

static bool parse_window_id(const char *str, unsigned long *out) {
    if (!str || str[0] != '0' || (str[1] != 'x' && str[1] != 'X') || str[2] == '\0') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    unsigned long val = strtoul(str, &end, 16);
    if (errno != 0 || !end || *end != '\0' || val == 0) {
        return false;
    }
    *out = val;
    return true;
}

static const char *match_fm_label(const tr_x11_win_info_t *w) {
    const char *lbl = tr_drop_target_fm_display_name(w->wm_class);
    return lbl ? lbl : tr_drop_target_fm_display_name(w->wm_instance);
}

static bool match_terminal(const tr_x11_win_info_t *w) {
    return tr_drop_target_is_terminal_app(w->wm_class) ||
           tr_drop_target_is_terminal_app(w->wm_instance);
}

/* ---------- Public Entry Points ---------- */

int tr_drop_target_x11_probe(double norm_x, double norm_y, const char *display_id,
                             tr_drop_target_t *out) {
    if (!out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->kind = TR_DROP_KIND_DEFAULT;

    if (!isfinite(norm_x)) norm_x = 0.0;
    if (!isfinite(norm_y)) norm_y = 0.0;
    if (norm_x < 0.0) norm_x = 0.0;
    if (norm_x > 1.0) norm_x = 1.0;
    if (norm_y < 0.0) norm_y = 0.0;
    if (norm_y > 1.0) norm_y = 1.0;

    tr_x11_libs_t x11;
    if (!tr_x11_load(&x11)) {
        return -1;
    }
    tr_x11_install_error_handler(&x11);

    Display *dpy = x11.XOpenDisplay(NULL);
    if (!dpy) {
        tr_x11_unload(&x11);
        return -1;
    }

    int rc = 0;
    void *xres_so = NULL;
    int scr = x11.XDefaultScreen(dpy);
    Window root = x11.XRootWindow(dpy, scr);

    x11_mon_t mons[TR_X11_MAX_MONITORS];
    int mon_n = list_monitors_on_dpy(&x11, dpy, mons, TR_X11_MAX_MONITORS);
    const x11_mon_t *mon = select_monitor(mons, mon_n, display_id);
    if (!mon) {
        goto done;
    }

    x11_drop_atoms_t atoms;
    intern_drop_atoms(&x11, dpy, &atoms);

    bool has_stacking = false;
    unsigned long cur_desktop = TR_X11_ALL_DESKTOPS;
    tr_x11_win_info_t *infos = NULL;
    size_t count = 0;
    if (!load_stacking_infos(&x11, dpy, root, &atoms, true, &has_stacking, &cur_desktop, &infos, &count)) {
        rc = -1;
        goto done;
    }

    double px = 0.0, py = 0.0;
    norm_to_mon_point(mon, norm_x, norm_y, &px, &py);
    int hit_idx = tr_drop_target_x11_hit_test(infos, count, cur_desktop, px, py);
    if (hit_idx < 0) {
        free(infos);
        goto done;
    }

    tr_x11_win_info_t hit;
    if (!query_window_info(&x11, dpy, root, infos[hit_idx].window_id, &atoms, true, &hit)) {
        free(infos);
        goto done;
    }
    free(infos);

    const char *app_name = hit.wm_class[0] ? hit.wm_class
                         : (hit.wm_instance[0] ? hit.wm_instance : hit.title);
    copy_utf8_trunc(out->app_name, sizeof(out->app_name), (const unsigned char *)app_name, strlen(app_name));
    if (hit.window_id != 0) {
        snprintf(out->window_id, sizeof(out->window_id), "0x%lx", hit.window_id);
    }

    const char *fm_label = match_fm_label(&hit);
    if (fm_label) {
        out->kind = TR_DROP_KIND_APP;
        snprintf(out->label, sizeof(out->label), "%s", fm_label);
        if (hit.window_id != 0 && hit.w > 0 && hit.h > 0) {
            int rel_x = (int)floor(px) - hit.x;
            int rel_y = (int)floor(py) - hit.y;
            if (rel_x < 0) rel_x = 0;
            if (rel_x >= hit.w) rel_x = hit.w - 1;
            if (rel_y < 0) rel_y = 0;
            if (rel_y >= hit.h) rel_y = hit.h - 1;
            out->track_window = true;
            out->rel_x = rel_x;
            out->rel_y = rel_y;
            out->win_w = hit.w;
            out->win_h = hit.h;
        }
        goto done;
    }

    if (has_stacking && match_terminal(&hit) && hit.pid > 0 &&
        !root_tree_has_occluder(&x11, dpy, root, hit.window_id, px, py) &&
        xres_verify_window_pid(dpy, hit.window_id, hit.pid, &xres_so) &&
        verify_terminal_proc(hit.pid)) {
        const char *home_env = getenv("HOME");
        char home_real[PATH_MAX];
        if (home_env && realpath(home_env, home_real) != NULL) {
            char dir_path[sizeof(out->path)];
            bool resolved = tr_drop_target_find_child_shell_cwd(hit.pid, 0, home_real, dir_path, sizeof(dir_path)) ||
                            tr_drop_target_read_proc_cwd(hit.pid, home_real, dir_path, sizeof(dir_path));
            if (resolved) {
                out->kind = TR_DROP_KIND_FOLDER;
                snprintf(out->path, sizeof(out->path), "%s", dir_path);
                tr_drop_target_extract_folder_label(dir_path, home_real, out->label, sizeof(out->label));
                goto done;
            }
        }
    }

    out->kind = TR_DROP_KIND_APP;
    const char *lbl = hit.title[0] ? hit.title : app_name;
    copy_utf8_trunc(out->label, sizeof(out->label), (const unsigned char *)lbl, strlen(lbl));

done:
    x11.XCloseDisplay(dpy);
    if (xres_so) dlclose(xres_so);
    tr_x11_unload(&x11);
    return rc;
}

int tr_drop_target_x11_resolve_tracked_window(const char *window_id,
                                              int rel_x, int rel_y,
                                              int orig_w, int orig_h,
                                              double *out_nx, double *out_ny,
                                              char *out_display, size_t out_display_cap) {
    unsigned long target_id = 0;
    if (!parse_window_id(window_id, &target_id) || !out_nx || !out_ny ||
        orig_w <= 0 || orig_h <= 0 ||
        rel_x < 0 || rel_x >= orig_w || rel_y < 0 || rel_y >= orig_h) {
        return -1;
    }

    tr_x11_libs_t x11;
    if (!tr_x11_load(&x11)) {
        return -1;
    }
    tr_x11_install_error_handler(&x11);

    Display *dpy = x11.XOpenDisplay(NULL);
    if (!dpy) {
        tr_x11_unload(&x11);
        return -1;
    }

    int rc = -1;
    int scr = x11.XDefaultScreen(dpy);
    Window root = x11.XRootWindow(dpy, scr);

    x11_mon_t mons[TR_X11_MAX_MONITORS];
    int mon_n = list_monitors_on_dpy(&x11, dpy, mons, TR_X11_MAX_MONITORS);

    x11_drop_atoms_t atoms;
    intern_drop_atoms(&x11, dpy, &atoms);

    bool has_stacking = false;
    unsigned long cur_desktop = TR_X11_ALL_DESKTOPS;
    tr_x11_win_info_t *infos = NULL;
    size_t count = 0;
    if (!load_stacking_infos(&x11, dpy, root, &atoms, true, &has_stacking, &cur_desktop, &infos, &count)) {
        goto done;
    }

    const tr_x11_win_info_t *target = NULL;
    for (size_t i = 0; i < count; ++i) {
        if (infos[i].window_id == target_id) {
            target = &infos[i];
            break;
        }
    }

    if (target && tr_drop_target_x11_win_visible(target, cur_desktop) &&
        target->w == orig_w && target->h == orig_h) {
        const int64_t raw_x = (int64_t)target->x + (int64_t)rel_x;
        const int64_t raw_y = (int64_t)target->y + (int64_t)rel_y;
        const x11_mon_t *mon = find_monitor_containing(mons, mon_n, raw_x, raw_y);
        if (mon && mon->w >= 16 && mon->h >= 16) {
            int64_t lx = raw_x - (int64_t)mon->x;
            int64_t ly = raw_y - (int64_t)mon->y;
            const int64_t dnd_inset = 4;
            if (lx < dnd_inset) lx = dnd_inset;
            if (ly < dnd_inset) ly = dnd_inset;
            if (lx > (int64_t)mon->w - dnd_inset - 1) lx = (int64_t)mon->w - dnd_inset - 1;
            if (ly > (int64_t)mon->h - dnd_inset - 1) ly = (int64_t)mon->h - dnd_inset - 1;

            const int64_t deliv_x = (int64_t)mon->x + lx;
            const int64_t deliv_y = (int64_t)mon->y + ly;
            const int64_t tx1 = (int64_t)target->x + (int64_t)target->w;
            const int64_t ty1 = (int64_t)target->y + (int64_t)target->h;
            if (deliv_x >= (int64_t)target->x && deliv_x < tx1 &&
                deliv_y >= (int64_t)target->y && deliv_y < ty1 &&
                !tr_drop_target_x11_has_occluder(infos, count, cur_desktop, target_id,
                                                  (double)deliv_x, (double)deliv_y)) {
                double nx = (double)lx / (double)mon->w;
                double ny = (double)ly / (double)mon->h;
                if (nx < 0.0) nx = 0.0;
                if (nx > 1.0) nx = 1.0;
                if (ny < 0.0) ny = 0.0;
                if (ny > 1.0) ny = 1.0;
                *out_nx = nx;
                *out_ny = ny;
                if (out_display && out_display_cap > 0) {
                    snprintf(out_display, out_display_cap, "%s", mon->id);
                }
                rc = 0;
            }
        }
    }

    free(infos);
done:
    x11.XCloseDisplay(dpy);
    tr_x11_unload(&x11);
    return rc;
}

bool tr_drop_target_x11_window_can_paste(const char *window_id,
                                         double norm_x, double norm_y,
                                         const char *display_id) {
    unsigned long target_id = 0;
    if (!parse_window_id(window_id, &target_id) || !isfinite(norm_x) || !isfinite(norm_y)) {
        return false;
    }
    if (norm_x < 0.0) norm_x = 0.0;
    if (norm_x > 1.0) norm_x = 1.0;
    if (norm_y < 0.0) norm_y = 0.0;
    if (norm_y > 1.0) norm_y = 1.0;

    tr_x11_libs_t x11;
    if (!tr_x11_load(&x11)) {
        return false;
    }
    tr_x11_install_error_handler(&x11);

    Display *dpy = x11.XOpenDisplay(NULL);
    if (!dpy) {
        tr_x11_unload(&x11);
        return false;
    }

    bool ok = false;
    int scr = x11.XDefaultScreen(dpy);
    Window root = x11.XRootWindow(dpy, scr);

    x11_drop_atoms_t atoms;
    intern_drop_atoms(&x11, dpy, &atoms);

    unsigned long active_win = 0;
    if (!read_cardinal32(&x11, dpy, root, atoms.active_window, &active_win) ||
        active_win != target_id) {
        goto done;
    }

    x11_mon_t mons[TR_X11_MAX_MONITORS];
    int mon_n = list_monitors_on_dpy(&x11, dpy, mons, TR_X11_MAX_MONITORS);
    const x11_mon_t *mon = select_monitor(mons, mon_n, display_id);
    if (!mon) {
        goto done;
    }

    bool has_stacking = false;
    unsigned long cur_desktop = TR_X11_ALL_DESKTOPS;
    tr_x11_win_info_t *infos = NULL;
    size_t count = 0;
    if (!load_stacking_infos(&x11, dpy, root, &atoms, false, &has_stacking,
                             &cur_desktop, &infos, &count) || !has_stacking) {
        free(infos);
        goto done;
    }

    const tr_x11_win_info_t *target = NULL;
    for (size_t i = 0; i < count; ++i) {
        if (infos[i].window_id == target_id) {
            target = &infos[i];
            break;
        }
    }

    double px = 0.0, py = 0.0;
    norm_to_mon_point(mon, norm_x, norm_y, &px, &py);
    if (target && tr_drop_target_x11_win_visible(target, cur_desktop) &&
        point_in_win(target, px, py) &&
        !tr_drop_target_x11_has_occluder(infos, count, cur_desktop, target_id, px, py) &&
        !root_tree_has_occluder(&x11, dpy, root, target_id, px, py)) {
        ok = true;
    }

    free(infos);
done:
    x11.XCloseDisplay(dpy);
    tr_x11_unload(&x11);
    return ok;
}
