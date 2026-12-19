#pragma once

#include "tr_input.h"
#include "util/tr_x11_abi.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tr_input_x11 tr_input_x11_t;

/* Pure helpers (unit-testable without an X server). */
uint32_t tr_x11_dom_button_to_x11(uint32_t button_index);
uint32_t tr_x11_dom_code_to_keysym(const char *dom_code);
uint32_t tr_x11_dom_code_to_keycode(const char *dom_code,
                                    int min_keycode,
                                    int max_keycode,
                                    const tr_x11_libs_t *libs,
                                    Display *dpy);
int tr_x11_wheel_ticks(double delta, double *accum, int max_ticks);
uint8_t tr_x11_missing_hint_mods(const uint64_t pressed_evdev[4],
                                 bool magnify_synth_ctrl,
                                 bool is_modifier,
                                 bool down,
                                 uint8_t hint_mods);

tr_input_x11_t *tr_input_x11_create(const char *display_id);
void tr_input_x11_set_output(tr_input_x11_t *in, const char *display_id);
void tr_input_x11_destroy(tr_input_x11_t *in);
void tr_input_x11_mouse_move(tr_input_x11_t *in, double norm_x, double norm_y);
void tr_input_x11_mouse_button(tr_input_x11_t *in, uint32_t button_index, bool down);
void tr_input_x11_mouse_wheel(tr_input_x11_t *in, double dx, double dy);
void tr_input_x11_magnify(tr_input_x11_t *in, tr_magnify_phase_t phase,
                          bool has_pos, double norm_x, double norm_y, double amount);
void tr_input_x11_key(tr_input_x11_t *in, const char *dom_code, bool down, uint8_t mods);
void tr_input_x11_release_all(tr_input_x11_t *in);
void tr_input_x11_set_idle_inhibit(tr_input_x11_t *in, bool active);

#ifdef __cplusplus
}
#endif
