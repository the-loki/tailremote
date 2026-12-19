#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TR_CLIP_TARGET_NONE    = 0,
    TR_CLIP_TARGET_BLOCKED = 1, /* x-kde-passwordManagerHint advertised */
    TR_CLIP_TARGET_OK      = 2,
} tr_clip_target_status_t;

/* Pure TARGETS selector.
 * Priority: x-kde-passwordManagerHint (blocks) > hint_mime (if advertised) >
 *           text/plain;charset=utf-8 > UTF8_STRING > text/plain > STRING > image/png. */
tr_clip_target_status_t tr_clipboard_x11_parse_targets(const char *targets_text,
                                                       const char *hint_mime,
                                                       char *out_target,
                                                       size_t out_cap);

/* Read/write X11 clipboard selection via xclip (with xsel fallback for plain text).
 * On read success, *data_out is heap-allocated and NUL-terminated at (*data_out)[*len_out]. */
int tr_clipboard_x11_read(char *mime_out, size_t mime_cap, uint8_t **data_out, size_t *len_out);
int tr_clipboard_x11_write(const char *mime, const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
