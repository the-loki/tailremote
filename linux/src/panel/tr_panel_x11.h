#pragma once

#include "tr_panel.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Open the native X11 TailRemote Hub window (loaded lazily via dlopen).
 * Returns 0 on clean close, non-zero on error. */
int tr_panel_x11_run(const tr_panel_config_t *cfg);

#ifdef __cplusplus
}
#endif
