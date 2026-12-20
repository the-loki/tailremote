#pragma once

#include "tr_capture.h"
#include "util/tr_x11_abi.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tr_capture_x11 tr_capture_x11_t;

typedef struct {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
} tr_x11_rect_t;

/* Clip a RandR CRTC rectangle to root [0, 0, root_w, root_h].
 * Returns false if root dimensions are invalid or intersection is empty. */
bool tr_x11_clip_rect_to_root(tr_x11_rect_t rect, int32_t root_w, int32_t root_h,
                              tr_x11_rect_t *out);

/* Pick matching display_id, else primary, else index 0. Returns -1 if empty. */
int tr_x11_select_display(const tr_display_t *displays, int count,
                          const char *display_id);

/* Map normalized [0, 1] coordinates (NaN -> 0.5) into display bounds. */
void tr_x11_norm_to_screen_pos(const tr_display_t *disp, double nx, double ny,
                               int *out_x, int *out_y);

/* Alpha-blend premultiplied ARGB cursor pixels (low 32 bits of each entry,
 * matching XFixesCursorImage.pixels) onto an XRGB8888/BGRX framebuffer. */
void tr_x11_composite_cursor_argb(uint8_t *dst, uint32_t dst_w, uint32_t dst_h,
                                  uint32_t dst_stride,
                                  const unsigned long *cursor_pixels,
                                  uint32_t cur_w, uint32_t cur_h,
                                  int32_t cur_x, int32_t cur_y,
                                  int32_t hot_x, int32_t hot_y);

/* Test/diagnostic check: returns true if XImage pixel format is supported for
 * conversion to XRGB8888/BGRX (works before img->data is allocated). */
bool tr_x11_image_format_supported(const XImage *img);

/* Convert a supported XImage (32bpp BGRX/RGBX or 24bpp packed BGR/RGB, LSBFirst)
 * into tightly packed or strided XRGB8888/BGRX destination bytes. */
bool tr_x11_convert_ximage_to_xrgb8888(const XImage *img, uint8_t *dst,
                                       uint32_t dst_stride);

/* Enumerate displays on an existing X11 connection (zero extra open/close). */
int tr_capture_x11_list_displays_on_dpy(const tr_x11_libs_t *x11, Display *dpy,
                                         tr_display_t *out, int max_out);

int tr_capture_x11_list_displays(tr_display_t *out, int max_out);
int tr_capture_x11_ensure_headless(int width, int height, int fps, float scale,
                                   char *out_name, size_t out_cap, bool *out_created);
int tr_capture_x11_remove_headless(const char *name);
void tr_capture_x11_wake_dpms(void);

tr_capture_x11_t *tr_capture_x11_create(const char *display_id, int target_fps,
                                        tr_frame_cb on_frame, void *userdata);
int tr_capture_x11_start(tr_capture_x11_t *cap);
/* Start capture with caller-supplied X11 dispatch table (NULL loads system libs). */
int tr_capture_x11_start_with_libs(tr_capture_x11_t *cap, const tr_x11_libs_t *libs);
void tr_capture_x11_stop(tr_capture_x11_t *cap);
void tr_capture_x11_set_show_cursor(tr_capture_x11_t *cap, bool show);
void tr_capture_x11_disable_dmabuf(tr_capture_x11_t *cap);
void tr_capture_x11_request_settle(tr_capture_x11_t *cap);
void tr_capture_x11_destroy(tr_capture_x11_t *cap);

/* Diagnostic hook: disable XShm and use XGetImage fallback on this session. */
void tr_capture_x11_force_xgetimage(tr_capture_x11_t *cap, bool force);

#ifdef __cplusplus
}
#endif
