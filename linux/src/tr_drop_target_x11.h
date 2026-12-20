#pragma once

#include "tr_input.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    unsigned long window_id;
    int x;
    int y;
    int w;
    int h;
    unsigned long desktop; /* 0xFFFFFFFFUL = sticky / all desktops */
    bool viewable;
    bool hidden;
    bool is_desktop_type;
    int pid;
    char wm_class[128];
    char wm_instance[128];
    char title[512];
} tr_x11_win_info_t;

/* Pure EWMH visibility and stacking hit-test helpers (bottom-to-top order). */
bool tr_drop_target_x11_win_visible(const tr_x11_win_info_t *win,
                                    unsigned long current_desktop);
int tr_drop_target_x11_hit_test(const tr_x11_win_info_t *stack_bottom_to_top,
                                size_t count,
                                unsigned long current_desktop,
                                double px, double py);
bool tr_drop_target_x11_has_occluder(const tr_x11_win_info_t *stack_bottom_to_top,
                                     size_t count,
                                     unsigned long current_desktop,
                                     unsigned long target_window_id,
                                     double px, double py);

int tr_drop_target_x11_probe(double norm_x, double norm_y, const char *display_id,
                             tr_drop_target_t *out);
int tr_drop_target_x11_resolve_tracked_window(const char *window_id,
                                              int rel_x, int rel_y,
                                              int orig_w, int orig_h,
                                              double *out_nx, double *out_ny,
                                              char *out_display, size_t out_display_cap);

/* Returns true only when window_id is valid, _NET_ACTIVE_WINDOW matches,
 * _NET_CLIENT_LIST_STACKING exists (no _NET_CLIENT_LIST fallback), target is
 * visible on current desktop, and neither stacking nor XQueryTree root
 * InputOutput windows (including override_redirect) occlude (norm_x, norm_y). */
bool tr_drop_target_x11_window_can_paste(const char *window_id,
                                         double norm_x, double norm_y,
                                         const char *display_id);

#ifdef __cplusplus
}
#endif
