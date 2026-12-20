#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TR_CLIP_TARGET_NONE    = 0,
    TR_CLIP_TARGET_BLOCKED = 1, /* x-kde-passwordManagerHint advertised or malformed TARGETS */
    TR_CLIP_TARGET_OK      = 2,
} tr_clip_target_status_t;

/* Pure TARGETS selector (explicit byte length; embedded NUL fails closed with BLOCKED).
 * Checks x-kde-passwordManagerHint case-insensitively after trimming ASCII whitespace and
 * stripping ";param" suffixes.
 * Priority: x-kde-passwordManagerHint (blocks) > hint_mime (if advertised and allowed) >
 *           UTF8_STRING > text/plain;charset=utf-8 > text/plain > STRING > image/png (unless text_only). */
tr_clip_target_status_t tr_clipboard_x11_parse_targets_len(const char *targets_text,
                                                           size_t targets_len,
                                                           const char *hint_mime,
                                                           bool text_only,
                                                           char *out_target,
                                                           size_t out_cap);

tr_clip_target_status_t tr_clipboard_x11_parse_targets(const char *targets_text,
                                                       const char *hint_mime,
                                                       char *out_target,
                                                       size_t out_cap);

/* Convert ISO-8859-1 bytes (X11 STRING target) to heap-allocated NUL-terminated UTF-8. */
uint8_t *tr_clipboard_latin1_to_utf8(const uint8_t *src, size_t src_len, size_t *out_len);

/* Read X11 CLIPBOARD selection natively via libX11 XConvertSelection (never xclip/xsel).
 * Write X11 CLIPBOARD selection via xclip (with xsel fallback for plain text).
 * On read success, *data_out is heap-allocated and NUL-terminated at (*data_out)[*len_out]. */
int tr_clipboard_x11_read(char *mime_out, size_t mime_cap, uint8_t **data_out, size_t *len_out);
int tr_clipboard_x11_read_text(char *mime_out, size_t mime_cap, uint8_t **data_out, size_t *len_out);
int tr_clipboard_x11_write(const char *mime, const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif
