#pragma once

#include "tr_panel.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Convert Cairo ARGB32 (little-endian BGRX) pixels to a 24/32-bit TrueColor
 * buffer matching XImage byte_order and RGB masks.
 * Returns false if bits_per_pixel, byte_order, or masks are unsupported. */
bool tr_panel_x11_convert_argb(const uint8_t *src_argb_le, int width, int height,
                               int src_stride, uint8_t *dst, int dst_stride,
                               int bits_per_pixel, int byte_order,
                               unsigned long red_mask, unsigned long green_mask,
                               unsigned long blue_mask);

/* Open the native X11 TailRemote Hub window (loaded lazily via dlopen).
 * Returns 0 on clean close, non-zero on error. */
int tr_panel_x11_run(const tr_panel_config_t *cfg);

#ifdef __cplusplus
}
#endif
