#pragma once

#include <stdatomic.h>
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

typedef enum {
    TR_CLIP_EVT_NONE = 0,
    TR_CLIP_EVT_TEXT = 1,
    TR_CLIP_EVT_RICH = 2,
} tr_clip_evt_kind_t;

typedef struct tr_clip_x11_watch tr_clip_x11_watch_t;

#define TR_CLIP_SUPPRESS_MAX 8

uint64_t tr_clipboard_x11_text_hash(const uint8_t *data, size_t len);

tr_clip_x11_watch_t *tr_clip_x11_watch_open(void);
void tr_clip_x11_watch_close(tr_clip_x11_watch_t *w);
/* Record host-initiated clipboard write (hash + len, zero plaintext) to suppress echoes. */
void tr_clip_x11_watch_note_written(tr_clip_x11_watch_t *w, uint64_t hash, size_t len, bool is_rich);
/* Poll once on the cached single Display* connection.
 * First poll after open establishes a silent baseline and returns TR_CLIP_EVT_NONE.
 * Strictly fail-closed on x-kde-passwordManagerHint (never returns TEXT/RICH/fetch_only).
 * TEXT with 1..65536 valid UTF-8 bytes (no embedded NUL): *text_out heap-allocated (caller frees), *fetch_only_out=false.
 * TEXT > 65536 bytes (<= 16 MiB): *text_out=NULL, *fetch_only_out=true.
 * Optional stop_flag interrupts waits immediately for clean shutdown. */
tr_clip_evt_kind_t tr_clip_x11_watch_poll(tr_clip_x11_watch_t *w,
                                          uint8_t **text_out, size_t *text_len_out,
                                          bool *fetch_only_out,
                                          const atomic_bool *stop_flag);

#ifdef __cplusplus
}
#endif
