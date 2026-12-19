#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TR_BACKEND_NONE    = 0,
    TR_BACKEND_WAYLAND = 1,
    TR_BACKEND_X11     = 2,
} tr_display_backend_t;

/* Pure backend selector:
 * 1. forced_env ("wayland"|"x11"|"auto", case-insensitive)
 * 2. xdg_session ("x11" with x11_dpy, or "wayland" with wayland_dpy)
 * 3. single display var (only x11_dpy -> X11, only wayland_dpy -> WAYLAND)
 * 4. both display vars without xdg_session (has_hyprland -> WAYLAND,
 *    xdg_desktop containing "xfce" -> X11, else WAYLAND)
 * 5. none set -> NONE
 */
tr_display_backend_t tr_display_backend_select(const char *forced_env,
                                               const char *xdg_session,
                                               const char *wayland_dpy,
                                               const char *x11_dpy,
                                               const char *xdg_desktop,
                                               bool has_hyprland);

tr_display_backend_t tr_display_backend_get(void);
void tr_display_backend_set_override(tr_display_backend_t backend);
const char *tr_display_backend_name(tr_display_backend_t backend);
bool tr_display_is_xfce(void);

#ifdef __cplusplus
}
#endif
