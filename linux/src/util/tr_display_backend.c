#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "util/tr_display_backend.h"

#include <ctype.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static atomic_int g_backend_override = TR_BACKEND_NONE;

static bool non_empty(const char *s) {
    return s && s[0] != '\0';
}

static bool str_contains_ci(const char *haystack, const char *needle) {
    if (!non_empty(haystack) || !non_empty(needle)) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p != '\0'; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] != '\0' &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            ++i;
        }
        if (i == nlen) {
            return true;
        }
    }
    return false;
}

tr_display_backend_t tr_display_backend_select(const char *forced_env,
                                               const char *xdg_session,
                                               const char *wayland_dpy,
                                               const char *x11_dpy,
                                               const char *xdg_desktop,
                                               bool has_hyprland) {
    if (non_empty(forced_env)) {
        if (strcasecmp(forced_env, "x11") == 0) {
            return TR_BACKEND_X11;
        }
        if (strcasecmp(forced_env, "wayland") == 0) {
            return TR_BACKEND_WAYLAND;
        }
    }

    bool has_wl  = non_empty(wayland_dpy);
    bool has_x11 = non_empty(x11_dpy);

    if (non_empty(xdg_session)) {
        if (strcasecmp(xdg_session, "x11") == 0 && has_x11) {
            return TR_BACKEND_X11;
        }
        if (strcasecmp(xdg_session, "wayland") == 0 && has_wl) {
            return TR_BACKEND_WAYLAND;
        }
    }

    if (has_x11 && !has_wl) {
        return TR_BACKEND_X11;
    }
    if (has_wl && !has_x11) {
        return TR_BACKEND_WAYLAND;
    }
    if (has_wl && has_x11) {
        if (has_hyprland) {
            return TR_BACKEND_WAYLAND;
        }
        return str_contains_ci(xdg_desktop, "xfce") ? TR_BACKEND_X11 : TR_BACKEND_WAYLAND;
    }
    return TR_BACKEND_NONE;
}

void tr_display_backend_set_override(tr_display_backend_t backend) {
    if (backend != TR_BACKEND_WAYLAND && backend != TR_BACKEND_X11) {
        backend = TR_BACKEND_NONE;
    }
    atomic_store(&g_backend_override, (int)backend);
}

tr_display_backend_t tr_display_backend_get(void) {
    int ov = atomic_load(&g_backend_override);
    if (ov == TR_BACKEND_WAYLAND || ov == TR_BACKEND_X11) {
        return (tr_display_backend_t)ov;
    }
    return tr_display_backend_select(
        getenv("TAILREMOTE_BACKEND"),
        getenv("XDG_SESSION_TYPE"),
        getenv("WAYLAND_DISPLAY"),
        getenv("DISPLAY"),
        getenv("XDG_CURRENT_DESKTOP"),
        non_empty(getenv("HYPRLAND_INSTANCE_SIGNATURE")));
}

const char *tr_display_backend_name(tr_display_backend_t backend) {
    switch (backend) {
        case TR_BACKEND_WAYLAND:
            return "wayland";
        case TR_BACKEND_X11:
            return "x11";
        case TR_BACKEND_NONE:
        default:
            return "none";
    }
}

bool tr_display_is_xfce(void) {
    return str_contains_ci(getenv("XDG_CURRENT_DESKTOP"), "xfce");
}
