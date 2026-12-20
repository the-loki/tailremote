#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "tr_clipboard_x11.h"

#include "tr_proc.h"
#include "util/tr_proc_internal.h"
#include "util/tr_x11_abi.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum {
    TR_CLIP_X11_TIMEOUT_MS      = 1500,
    TR_CLIP_X11_SEL_TIMEOUT_MS  = 2000,
    TR_CLIP_X11_INCR_TIMEOUT_MS = 5000,
    TR_CLIP_WATCH_TIMEOUT_MS    = 500,
    TR_CLIP_WATCH_INCR_MS       = 1000,
    TR_CLIP_WATCH_INLINE_MAX    = 65536,
    TR_CLIP_WATCH_SUPPRESS_MS   = 5000,
    TR_CLIP_WATCH_RECONNECT_MS  = 1000,
    TR_CLIP_WATCH_PROP_COUNT    = 16,
    TR_CLIP_WATCH_MAX_RETRIES   = 2,
    TR_CLIP_X11_MAX_BYTES       = 16 * 1024 * 1024, /* 16 MiB cap */
    TR_CLIP_X11_MAX_ATOMS       = 4096,
    TR_CLIP_X11_ATOM_TYPE       = 4, /* XA_ATOM */
    TR_CLIP_X11_INTEGER_TYPE    = 19, /* XA_INTEGER */
};

static void secure_zero(void *ptr, size_t len) {
    if (ptr && len > 0) {
        explicit_bzero(ptr, len);
    }
}

uint64_t tr_clipboard_x11_text_hash(const uint8_t *data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    if (!data) {
        return h;
    }
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static bool is_valid_utf8_no_nul(const uint8_t *s, size_t len) {
    if (!s || len == 0) {
        return false;
    }
    size_t i = 0;
    while (i < len) {
        const uint8_t b0 = s[i];
        if (b0 == 0x00u) {
            return false;
        }
        if (b0 < 0x80u) {
            ++i;
            continue;
        }
        if ((b0 & 0xE0u) == 0xC0u) {
            if (b0 < 0xC2u || i + 1u >= len) return false;
            if ((s[i + 1u] & 0xC0u) != 0x80u) return false;
            i += 2u;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            if (i + 2u >= len) return false;
            const uint8_t b1 = s[i + 1u];
            const uint8_t b2 = s[i + 2u];
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xE0u && b1 < 0xA0u) return false; /* overlong */
            if (b0 == 0xEDu && b1 >= 0xA0u) return false; /* surrogate */
            i += 3u;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            if (b0 > 0xF4u || i + 3u >= len) return false;
            const uint8_t b1 = s[i + 1u];
            const uint8_t b2 = s[i + 2u];
            const uint8_t b3 = s[i + 3u];
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xF0u && b1 < 0x90u) return false; /* overlong */
            if (b0 == 0xF4u && b1 >= 0x90u) return false; /* > U+10FFFF */
            i += 4u;
        } else {
            return false;
        }
    }
    return true;
}

static bool is_ascii_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

static bool mime_line_matches(const char *line, size_t line_len,
                              const char *target, bool strip_params) {
    while (line_len > 0 && is_ascii_ws((unsigned char)*line)) {
        ++line;
        --line_len;
    }
    while (line_len > 0 && is_ascii_ws((unsigned char)line[line_len - 1])) {
        --line_len;
    }
    if (strip_params) {
        const char *semi = (const char *)memchr(line, ';', line_len);
        if (semi) {
            line_len = (size_t)(semi - line);
            while (line_len > 0 && is_ascii_ws((unsigned char)line[line_len - 1])) {
                --line_len;
            }
        }
    }
    const size_t tlen = strlen(target);
    return line_len == tlen && strncasecmp(line, target, tlen) == 0;
}

static bool mime_list_contains_len(const char *list, size_t list_len,
                                   const char *target, bool strip_params) {
    if (!list || !target || !target[0]) {
        return false;
    }
    const char *p = list;
    const char *end = list + list_len;
    while (p < end) {
        const char *nl = (const char *)memchr(p, '\n', (size_t)(end - p));
        size_t line_len = nl ? (size_t)(nl - p) : (size_t)(end - p);
        if (mime_line_matches(p, line_len, target, strip_params)) {
            return true;
        }
        if (!nl) {
            break;
        }
        p = nl + 1;
    }
    return false;
}

static bool is_plain_text_mime(const char *mime) {
    if (!mime || !mime[0]) {
        return true;
    }
    return strcasecmp(mime, "text/plain;charset=utf-8") == 0 ||
           strcasecmp(mime, "text/plain") == 0 ||
           strcasecmp(mime, "UTF8_STRING") == 0 ||
           strcasecmp(mime, "STRING") == 0;
}

static bool is_text_mime_name(const char *mime) {
    if (!mime || !mime[0]) {
        return false;
    }
    return strncasecmp(mime, "text/", 5) == 0 ||
           strcasecmp(mime, "UTF8_STRING") == 0 ||
           strcasecmp(mime, "STRING") == 0;
}

tr_clip_target_status_t tr_clipboard_x11_parse_targets_len(const char *targets_text,
                                                           size_t targets_len,
                                                           const char *hint_mime,
                                                           bool text_only,
                                                           char *out_target,
                                                           size_t out_cap) {
    if (out_target && out_cap > 0) {
        out_target[0] = '\0';
    }
    if (!targets_text || targets_len == 0) {
        return TR_CLIP_TARGET_NONE;
    }
    if (memchr(targets_text, '\0', targets_len) != NULL) {
        return TR_CLIP_TARGET_BLOCKED;
    }
    if (mime_list_contains_len(targets_text, targets_len, "x-kde-passwordManagerHint", true)) {
        return TR_CLIP_TARGET_BLOCKED;
    }

    const char *chosen = NULL;
    if (hint_mime && hint_mime[0] &&
        (!text_only || is_text_mime_name(hint_mime)) &&
        mime_list_contains_len(targets_text, targets_len, hint_mime, false)) {
        chosen = hint_mime;
    } else {
        static const char *const k_priority[] = {
            "UTF8_STRING",
            "text/plain;charset=utf-8",
            "text/plain",
            "STRING",
            "image/png",
        };
        const size_t n = text_only ? 4u : (sizeof(k_priority) / sizeof(k_priority[0]));
        for (size_t i = 0; i < n; ++i) {
            if (mime_list_contains_len(targets_text, targets_len, k_priority[i], false)) {
                chosen = k_priority[i];
                break;
            }
        }
    }

    if (!chosen) {
        return TR_CLIP_TARGET_NONE;
    }
    if (out_target && out_cap > 0) {
        snprintf(out_target, out_cap, "%s", chosen);
    }
    return TR_CLIP_TARGET_OK;
}

tr_clip_target_status_t tr_clipboard_x11_parse_targets(const char *targets_text,
                                                       const char *hint_mime,
                                                       char *out_target,
                                                       size_t out_cap) {
    if (!targets_text) {
        return tr_clipboard_x11_parse_targets_len(NULL, 0, hint_mime, false, out_target, out_cap);
    }
    return tr_clipboard_x11_parse_targets_len(targets_text, strlen(targets_text),
                                              hint_mime, false, out_target, out_cap);
}

uint8_t *tr_clipboard_latin1_to_utf8(const uint8_t *src, size_t src_len, size_t *out_len) {
    if (out_len) {
        *out_len = 0;
    }
    if (!src && src_len > 0) {
        return NULL;
    }
    if (src_len > (SIZE_MAX - 1u) / 2u) {
        return NULL;
    }
    uint8_t *dst = (uint8_t *)malloc(src_len * 2u + 1u);
    if (!dst) {
        return NULL;
    }
    size_t w = 0;
    for (size_t i = 0; i < src_len; ++i) {
        const uint8_t b = src[i];
        if (b < 0x80u) {
            dst[w++] = b;
        } else {
            dst[w++] = (uint8_t)(0xC0u | (b >> 6));
            dst[w++] = (uint8_t)(0x80u | (b & 0x3Fu));
        }
    }
    dst[w] = '\0';
    if (out_len) {
        *out_len = w;
    }
    return dst;
}

static void write_normalized_mime(char *mime_out, size_t mime_cap, const char *raw_target) {
    if (!mime_out || mime_cap == 0 || !raw_target) {
        return;
    }
    if (strcasecmp(raw_target, "UTF8_STRING") == 0 ||
        strcasecmp(raw_target, "text/plain") == 0 ||
        strcasecmp(raw_target, "STRING") == 0) {
        snprintf(mime_out, mime_cap, "%s", "text/plain;charset=utf-8");
    } else {
        snprintf(mime_out, mime_cap, "%s", raw_target);
    }
}

static void drain_pending_events(const tr_x11_libs_t *libs, Display *dpy) {
    while (libs->XPending(dpy) > 0) {
        XEvent ev;
        libs->XNextEvent(dpy, &ev);
    }
}

static bool wait_for_x11_event(const tr_x11_libs_t *libs, Display *dpy,
                               int64_t deadline_ms, const atomic_bool *stop_flag) {
    if (stop_flag && atomic_load(stop_flag)) {
        return false;
    }
    if (libs->XPending(dpy) > 0) {
        return true;
    }
    const int fd = libs->XConnectionNumber(dpy);
    for (;;) {
        if (stop_flag && atomic_load(stop_flag)) {
            return false;
        }
        const int64_t rem = deadline_ms - tr_proc_monotonic_ms();
        if (rem <= 0) {
            return false;
        }
        int wait_ms = rem > INT_MAX ? INT_MAX : (int)rem;
        if (stop_flag && wait_ms > 50) {
            wait_ms = 50;
        }
        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        const int pr = poll(&pfd, 1, wait_ms);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (pr == 0) {
            if (stop_flag) {
                continue;
            }
            return false;
        }
        if (libs->XPending(dpy) > 0) {
            return true;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            return false;
        }
    }
}

static bool request_selection_and_wait(const tr_x11_libs_t *libs, Display *dpy,
                                       Window req, Atom sel, Atom target, Atom prop,
                                       int64_t deadline_ms, const atomic_bool *stop_flag,
                                       bool *out_need_recreate) {
    if (out_need_recreate) *out_need_recreate = false;
    if (stop_flag && atomic_load(stop_flag)) {
        return false;
    }
    drain_pending_events(libs, dpy);
    (void)libs->XDeleteProperty(dpy, req, prop);
    (void)libs->XConvertSelection(dpy, sel, target, prop, req, TR_X11_CURRENT_TIME);
    (void)libs->XFlush(dpy);

    while (wait_for_x11_event(libs, dpy, deadline_ms, stop_flag)) {
        XEvent ev;
        libs->XNextEvent(dpy, &ev);
        if (ev.type == TR_X11_SELECTION_NOTIFY &&
            ev.xselection.requestor == req &&
            ev.xselection.selection == sel &&
            ev.xselection.target == target) {
            return ev.xselection.property == prop;
        }
    }
    if (out_need_recreate) *out_need_recreate = true;
    return false;
}

static bool read_property_bounded(const tr_x11_libs_t *libs, Display *dpy,
                                  Window req, Atom prop, Atom incr_atom,
                                  size_t max_bytes, bool delete_prop,
                                  Atom *actual_type_out, int *actual_format_out,
                                  unsigned long *nitems_out,
                                  unsigned char **data_out, size_t *byte_len_out,
                                  bool *is_incr_out) {
    *actual_type_out = TR_X11_NONE;
    *actual_format_out = 0;
    *nitems_out = 0;
    *data_out = NULL;
    *byte_len_out = 0;
    *is_incr_out = false;

    const long long_len = (long)((max_bytes / 4u) + 2u);
    unsigned char *raw = NULL;
    unsigned long nitems = 0;
    unsigned long bytes_after = 0;
    Atom actual_type = TR_X11_NONE;
    int actual_format = 0;

    const int rc = libs->XGetWindowProperty(dpy, req, prop, 0L, long_len,
                                            delete_prop ? 1 : 0,
                                            TR_X11_ANY_PROPERTY_TYPE,
                                            &actual_type, &actual_format,
                                            &nitems, &bytes_after, &raw);
    if (rc != TR_X11_SUCCESS) {
        if (raw) libs->XFree(raw);
        return false;
    }
    if (actual_type == incr_atom) {
        if (raw) libs->XFree(raw);
        if (bytes_after != 0) {
            return false;
        }
        *actual_type_out = actual_type;
        *is_incr_out = true;
        return true;
    }
    if (bytes_after > 0) {
        if (raw) libs->XFree(raw);
        return false;
    }

    size_t nbytes = 0;
    if (nitems > 0) {
        size_t elem_size = 0;
        if (actual_format == 8) elem_size = 1u;
        else if (actual_format == 16) elem_size = 2u;
        else if (actual_format == 32) elem_size = sizeof(unsigned long);
        else {
            if (raw) libs->XFree(raw);
            return false;
        }
        if ((size_t)nitems > max_bytes / elem_size) {
            if (raw) libs->XFree(raw);
            return false;
        }
        nbytes = (size_t)nitems * elem_size;
    }

    *actual_type_out = actual_type;
    *actual_format_out = actual_format;
    *nitems_out = nitems;
    *data_out = raw;
    *byte_len_out = nbytes;
    return true;
}

static void zero_and_xfree(const tr_x11_libs_t *libs, void *ptr, size_t len) {
    if (!ptr) {
        return;
    }
    secure_zero(ptr, len);
    libs->XFree(ptr);
}

static bool query_targets_and_select(const tr_x11_libs_t *libs, Display *dpy,
                                     Window req, Atom clipboard, Atom targets_atom,
                                     Atom incr_atom, Atom prop,
                                     const char *hint, bool text_only,
                                     bool include_rich_targets,
                                     bool privacy_check_only,
                                     Atom *out_target_atom,
                                     char *out_target_name, size_t out_name_cap,
                                     bool *out_blocked,
                                     bool *out_need_recreate,
                                     const atomic_bool *stop_flag,
                                     int timeout_ms) {
    if (out_target_atom) *out_target_atom = TR_X11_NONE;
    if (out_target_name && out_name_cap > 0) out_target_name[0] = '\0';
    if (out_blocked) *out_blocked = false;
    if (out_need_recreate) *out_need_recreate = false;

    const int64_t deadline = tr_proc_monotonic_ms() + timeout_ms;
    if (!request_selection_and_wait(libs, dpy, req, clipboard, targets_atom, prop,
                                    deadline, stop_flag, out_need_recreate)) {
        return false;
    }

    Atom actual_type = TR_X11_NONE;
    int actual_format = 0;
    unsigned long nitems = 0;
    unsigned char *raw = NULL;
    size_t nbytes = 0;
    bool is_incr = false;
    const size_t max_bytes = (size_t)TR_CLIP_X11_MAX_ATOMS * sizeof(unsigned long);

    if (!read_property_bounded(libs, dpy, req, prop, incr_atom, max_bytes, true,
                               &actual_type, &actual_format, &nitems,
                               &raw, &nbytes, &is_incr)) {
        return false;
    }
    if (is_incr || actual_type != (Atom)TR_CLIP_X11_ATOM_TYPE || actual_format != 32 ||
        nitems == 0 || nitems > TR_CLIP_X11_MAX_ATOMS || !raw) {
        if (raw) libs->XFree(raw);
        return false;
    }

    const unsigned long *atoms = (const unsigned long *)raw;
    Atom best_atom = TR_X11_NONE;
    int best_rank = 100;
    char best_name[128] = {0};
    bool ok = true;

    for (unsigned long i = 0; i < nitems; ++i) {
        if ((stop_flag && atomic_load(stop_flag)) || tr_proc_monotonic_ms() >= deadline) {
            if (out_need_recreate) *out_need_recreate = true;
            ok = false;
            break;
        }
        const Atom a = (Atom)atoms[i];
        if (a == TR_X11_NONE) {
            ok = false;
            break;
        }
        char *name = libs->XGetAtomName(dpy, a);
        if (!name) {
            ok = false;
            break;
        }
        const size_t name_len = strlen(name);
        if (mime_line_matches(name, name_len, "x-kde-passwordManagerHint", true)) {
            if (out_blocked) *out_blocked = true;
            libs->XFree(name);
            ok = false;
            break;
        }
        if (!privacy_check_only) {
            int rank = 100;
            if (hint && hint[0] && (!text_only || is_text_mime_name(hint)) &&
                mime_line_matches(name, name_len, hint, false)) {
                rank = 0;
            } else if (mime_line_matches(name, name_len, "UTF8_STRING", false)) {
                rank = 1;
            } else if (mime_line_matches(name, name_len, "text/plain;charset=utf-8", false)) {
                rank = 2;
            } else if (mime_line_matches(name, name_len, "text/plain", false)) {
                rank = 3;
            } else if (mime_line_matches(name, name_len, "STRING", false)) {
                rank = 4;
            } else if (!text_only && mime_line_matches(name, name_len, "image/png", false)) {
                rank = 5;
            } else if (!text_only && include_rich_targets &&
                       mime_line_matches(name, name_len, "text/html", false)) {
                rank = 6;
            } else if (!text_only && include_rich_targets &&
                       mime_line_matches(name, name_len, "text/uri-list", false)) {
                rank = 7;
            }
            if (rank < best_rank && name_len < sizeof(best_name)) {
                best_rank = rank;
                best_atom = a;
                snprintf(best_name, sizeof(best_name), "%s", name);
            }
        }
        libs->XFree(name);
    }

    libs->XFree(raw);
    if (!ok) {
        return false;
    }
    if (privacy_check_only) {
        return true;
    }
    if (best_atom == TR_X11_NONE) {
        return false;
    }
    if (out_target_atom) *out_target_atom = best_atom;
    if (out_target_name && out_name_cap > 0) {
        snprintf(out_target_name, out_name_cap, "%s", best_name);
    }
    return true;
}

static bool query_selection_timestamp(const tr_x11_libs_t *libs, Display *dpy,
                                      Window req, Atom clipboard, Atom timestamp_atom,
                                      Atom incr_atom, Atom prop, Time *out_ts,
                                      bool *out_need_recreate,
                                      const atomic_bool *stop_flag,
                                      int timeout_ms) {
    if (out_ts) *out_ts = 0;
    if (out_need_recreate) *out_need_recreate = false;
    const int64_t deadline = tr_proc_monotonic_ms() + timeout_ms;
    if (!request_selection_and_wait(libs, dpy, req, clipboard, timestamp_atom, prop,
                                    deadline, stop_flag, out_need_recreate)) {
        return false;
    }
    Atom actual_type = TR_X11_NONE;
    int actual_format = 0;
    unsigned long nitems = 0;
    unsigned char *raw = NULL;
    size_t nbytes = 0;
    bool is_incr = false;
    if (!read_property_bounded(libs, dpy, req, prop, incr_atom, sizeof(unsigned long), true,
                               &actual_type, &actual_format, &nitems,
                               &raw, &nbytes, &is_incr)) {
        return false;
    }
    bool ok = !is_incr && actual_format == 32 && nitems == 1 && raw != NULL &&
              (actual_type == (Atom)TR_CLIP_X11_INTEGER_TYPE || actual_type == timestamp_atom);
    if (ok && out_ts) {
        *out_ts = (Time)(*(const unsigned long *)raw);
    }
    if (raw) libs->XFree(raw);
    return ok;
}

static bool read_incr_payload(const tr_x11_libs_t *libs, Display *dpy,
                              Window req, Atom prop, Atom incr_atom,
                              int timeout_ms, const atomic_bool *stop_flag,
                              bool *out_need_recreate,
                              uint8_t **out_buf, size_t *out_len) {
    *out_buf = NULL;
    *out_len = 0;
    if (out_need_recreate) *out_need_recreate = false;

    size_t cap = 4096u;
    size_t total = 0u;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) {
        return false;
    }

    /* Caller already deleted the INCR marker property via XGetWindowProperty(delete=true),
     * so do not delete again here (a second delete could wipe chunk 1 if the owner raced ahead). */
    (void)libs->XFlush(dpy);

    const int64_t deadline = tr_proc_monotonic_ms() + timeout_ms;
    bool ok = false;

    while (wait_for_x11_event(libs, dpy, deadline, stop_flag)) {
        XEvent ev;
        libs->XNextEvent(dpy, &ev);
        if (ev.type != TR_X11_PROPERTY_NOTIFY ||
            ev.xproperty.window != req ||
            ev.xproperty.atom != prop ||
            ev.xproperty.state != TR_X11_PROPERTY_NEW_VALUE) {
            continue;
        }

        Atom actual_type = TR_X11_NONE;
        int actual_format = 0;
        unsigned long nitems = 0;
        unsigned char *chunk = NULL;
        size_t chunk_len = 0;
        bool is_incr = false;
        const size_t avail = (size_t)TR_CLIP_X11_MAX_BYTES - total;

        if (!read_property_bounded(libs, dpy, req, prop, incr_atom, avail, true,
                                   &actual_type, &actual_format, &nitems,
                                   &chunk, &chunk_len, &is_incr) || is_incr) {
            zero_and_xfree(libs, chunk, chunk_len);
            break;
        }
        if (actual_type == TR_X11_NONE) {
            /* Stale/out-of-order PropertyNotify for a deleted property; keep waiting until deadline. */
            if (chunk) libs->XFree(chunk);
            continue;
        }
        if (chunk_len == 0) {
            if (chunk) libs->XFree(chunk);
            if (actual_format == 8) {
                ok = true;
            }
            break;
        }
        if (actual_format != 8 || !chunk) {
            zero_and_xfree(libs, chunk, chunk_len);
            break;
        }
        if (chunk_len > (size_t)TR_CLIP_X11_MAX_BYTES - total) {
            zero_and_xfree(libs, chunk, chunk_len);
            break;
        }
        const size_t need = total + chunk_len + 1u;
        if (need > cap) {
            size_t ncap = cap;
            const size_t max_cap = (size_t)TR_CLIP_X11_MAX_BYTES + 1u;
            while (ncap < need) {
                if (ncap > max_cap / 2u) {
                    ncap = max_cap;
                    break;
                }
                ncap *= 2u;
            }
            /* Allocate + copy + explicit_bzero old buffer instead of realloc so plaintext is never left behind. */
            uint8_t *nb = (uint8_t *)malloc(ncap);
            if (!nb) {
                zero_and_xfree(libs, chunk, chunk_len);
                break;
            }
            if (total > 0) {
                memcpy(nb, buf, total);
                secure_zero(buf, total);
            }
            free(buf);
            buf = nb;
            cap = ncap;
        }
        memcpy(buf + total, chunk, chunk_len);
        total += chunk_len;
        zero_and_xfree(libs, chunk, chunk_len);
    }

    if (!ok) {
        if (out_need_recreate) *out_need_recreate = true;
        secure_zero(buf, total);
        free(buf);
        return false;
    }
    buf[total] = '\0';
    *out_buf = buf;
    *out_len = total;
    return true;
}

static bool read_selection_payload_on_dpy(const tr_x11_libs_t *libs, Display *dpy,
                                          Window req, Atom clipboard, Atom targets_atom,
                                          Atom incr_atom, Atom prop, Atom post_prop,
                                          Window owner_0, Atom target_atom, const char *chosen_name,
                                          int sel_timeout_ms, int incr_timeout_ms,
                                          int post_timeout_ms, const atomic_bool *stop_flag,
                                          bool *out_blocked, bool *out_need_recreate,
                                          uint8_t **out_payload, size_t *out_len) {
    *out_payload = NULL;
    *out_len = 0;
    if (out_blocked) *out_blocked = false;
    if (out_need_recreate) *out_need_recreate = false;

    uint8_t *payload = NULL;
    size_t payload_len = 0;

    /* Pre-read TOCTOU check: ensure selection owner has not changed. */
    if (libs->XGetSelectionOwner(dpy, clipboard) != owner_0) {
        return false;
    }

    const int64_t deadline = tr_proc_monotonic_ms() + sel_timeout_ms;
    if (!request_selection_and_wait(libs, dpy, req, clipboard, target_atom, prop,
                                    deadline, stop_flag, out_need_recreate)) {
        return false;
    }

    Atom actual_type = TR_X11_NONE;
    int actual_format = 0;
    unsigned long nitems = 0;
    unsigned char *raw = NULL;
    size_t raw_len = 0;
    bool is_incr = false;

    if (!read_property_bounded(libs, dpy, req, prop, incr_atom, TR_CLIP_X11_MAX_BYTES, true,
                               &actual_type, &actual_format, &nitems,
                               &raw, &raw_len, &is_incr)) {
        return false;
    }

    if (is_incr) {
        if (!read_incr_payload(libs, dpy, req, prop, incr_atom, incr_timeout_ms,
                               stop_flag, out_need_recreate, &payload, &payload_len)) {
            return false;
        }
    } else {
        if (actual_type == TR_X11_NONE || (raw_len > 0 && (actual_format != 8 || !raw))) {
            zero_and_xfree(libs, raw, raw_len);
            return false;
        }
        payload = (uint8_t *)malloc(raw_len + 1u);
        if (!payload) {
            zero_and_xfree(libs, raw, raw_len);
            return false;
        }
        if (raw_len > 0) {
            memcpy(payload, raw, raw_len);
        }
        payload[raw_len] = '\0';
        payload_len = raw_len;
        zero_and_xfree(libs, raw, raw_len);
    }

    /* Post-read TOCTOU & same-owner secret-swap check. */
    if (libs->XGetSelectionOwner(dpy, clipboard) != owner_0 ||
        !query_targets_and_select(libs, dpy, req, clipboard, targets_atom, incr_atom, post_prop,
                                  NULL, false, false, true, NULL, NULL, 0,
                                  out_blocked, out_need_recreate, stop_flag, post_timeout_ms) ||
        libs->XGetSelectionOwner(dpy, clipboard) != owner_0) {
        secure_zero(payload, payload_len);
        free(payload);
        return false;
    }

    if (strcasecmp(chosen_name, "STRING") == 0) {
        size_t utf8_len = 0;
        uint8_t *utf8 = tr_clipboard_latin1_to_utf8(payload, payload_len, &utf8_len);
        secure_zero(payload, payload_len);
        free(payload);
        if (!utf8) {
            return false;
        }
        payload = utf8;
        payload_len = utf8_len;
    }

    *out_payload = payload;
    *out_len = payload_len;
    return true;
}

static int clipboard_x11_read_impl(char *mime_out, size_t mime_cap,
                                   uint8_t **data_out, size_t *len_out,
                                   bool text_only) {
    if (!data_out || !len_out) {
        return -1;
    }
    *data_out = NULL;
    *len_out = 0;

    tr_x11_libs_t libs;
    if (!tr_x11_load(&libs)) {
        return -1;
    }
    tr_x11_install_error_handler(&libs);

    Display *dpy = libs.XOpenDisplay(NULL);
    if (!dpy) {
        tr_x11_unload(&libs);
        return -1;
    }

    int rc = -1;
    Window req = TR_X11_NONE;
    uint8_t *payload = NULL;
    size_t payload_len = 0;

    const Atom clipboard = libs.XInternAtom(dpy, "CLIPBOARD", 0);
    const Atom targets_atom = libs.XInternAtom(dpy, "TARGETS", 0);
    const Atom incr_atom = libs.XInternAtom(dpy, "INCR", 0);
    const Atom prop = libs.XInternAtom(dpy, "_TAILREMOTE_CLIPBOARD", 0);
    if (clipboard == TR_X11_NONE || targets_atom == TR_X11_NONE ||
        incr_atom == TR_X11_NONE || prop == TR_X11_NONE) {
        goto done;
    }

    const Window owner_0 = libs.XGetSelectionOwner(dpy, clipboard);
    if (owner_0 == TR_X11_NONE) {
        goto done;
    }

    const Window root = libs.XRootWindow(dpy, libs.XDefaultScreen(dpy));
    req = libs.XCreateSimpleWindow(dpy, root, -10, -10, 1u, 1u, 0u, 0UL, 0UL);
    if (req == TR_X11_NONE) {
        goto done;
    }
    (void)libs.XSelectInput(dpy, req, TR_X11_PROPERTY_CHANGE_MASK);

    const char *hint = (mime_out && mime_cap > 0) ? mime_out : NULL;
    Atom target_atom = TR_X11_NONE;
    char chosen_name[128] = {0};

    if (!query_targets_and_select(&libs, dpy, req, clipboard, targets_atom, incr_atom, prop,
                                  hint, text_only, false, false, &target_atom,
                                  chosen_name, sizeof(chosen_name), NULL, NULL, NULL,
                                  TR_CLIP_X11_SEL_TIMEOUT_MS)) {
        goto done;
    }

    if (!read_selection_payload_on_dpy(&libs, dpy, req, clipboard, targets_atom, incr_atom, prop,
                                       prop, owner_0, target_atom, chosen_name,
                                       TR_CLIP_X11_SEL_TIMEOUT_MS, TR_CLIP_X11_INCR_TIMEOUT_MS, 1000,
                                       NULL, NULL, NULL, &payload, &payload_len)) {
        goto done;
    }

    write_normalized_mime(mime_out, mime_cap, chosen_name);
    *data_out = payload;
    *len_out = payload_len;
    payload = NULL;
    payload_len = 0;
    rc = 0;

done:
    if (payload) {
        secure_zero(payload, payload_len);
        free(payload);
    }
    if (req != TR_X11_NONE) {
        (void)libs.XDestroyWindow(dpy, req);
    }
    (void)libs.XCloseDisplay(dpy);
    tr_x11_unload(&libs);
    return rc;
}

int tr_clipboard_x11_read(char *mime_out, size_t mime_cap, uint8_t **data_out, size_t *len_out) {
    return clipboard_x11_read_impl(mime_out, mime_cap, data_out, len_out, false);
}

int tr_clipboard_x11_read_text(char *mime_out, size_t mime_cap, uint8_t **data_out, size_t *len_out) {
    return clipboard_x11_read_impl(mime_out, mime_cap, data_out, len_out, true);
}

typedef struct {
    bool in_use;
    bool is_rich;
    uint64_t hash;
    size_t len;
    int64_t deadline_ms;
} tr_clip_suppress_slot_t;

struct tr_clip_x11_watch {
    tr_x11_libs_t libs;
    bool libs_loaded;
    Display *dpy;
    Window req;
    Atom clipboard;
    Atom targets_atom;
    Atom timestamp_atom;
    Atom incr_atom;
    Atom props[TR_CLIP_WATCH_PROP_COUNT];
    unsigned prop_idx;
    int64_t last_reconnect_ms;

    bool has_baseline;
    Window last_owner;
    bool has_last_ts;
    Time last_ts;
    bool has_last_sig;
    bool last_was_rich;
    uint64_t last_hash;
    size_t last_len;

    Window retry_owner;
    bool retry_has_ts;
    Time retry_ts;
    int retry_count;

    tr_clip_suppress_slot_t suppress[TR_CLIP_SUPPRESS_MAX];
};

static Atom watch_next_prop(tr_clip_x11_watch_t *w) {
    return w->props[w->prop_idx++ % TR_CLIP_WATCH_PROP_COUNT];
}

static bool watch_recreate_requestor(tr_clip_x11_watch_t *w) {
    if (!w || !w->dpy) {
        return false;
    }
    if (w->req != TR_X11_NONE) {
        (void)w->libs.XDestroyWindow(w->dpy, w->req);
        w->req = TR_X11_NONE;
    }
    drain_pending_events(&w->libs, w->dpy);
    const Window root = w->libs.XRootWindow(w->dpy, w->libs.XDefaultScreen(w->dpy));
    const Window req = w->libs.XCreateSimpleWindow(w->dpy, root, -10, -10, 1u, 1u, 0u, 0UL, 0UL);
    if (req == TR_X11_NONE) {
        return false;
    }
    (void)w->libs.XSelectInput(w->dpy, req, TR_X11_PROPERTY_CHANGE_MASK);
    (void)w->libs.XFlush(w->dpy);
    w->req = req;
    return true;
}

static void watch_prune_suppress(tr_clip_x11_watch_t *w, int64_t now) {
    for (int i = 0; i < TR_CLIP_SUPPRESS_MAX; ++i) {
        if (w->suppress[i].in_use && now > w->suppress[i].deadline_ms) {
            w->suppress[i].in_use = false;
        }
    }
}

static bool watch_consume_suppress(tr_clip_x11_watch_t *w, int64_t now,
                                   uint64_t hash, size_t len, bool is_rich) {
    watch_prune_suppress(w, now);
    for (int i = 0; i < TR_CLIP_SUPPRESS_MAX; ++i) {
        tr_clip_suppress_slot_t *s = &w->suppress[i];
        if (!s->in_use || s->is_rich != is_rich) {
            continue;
        }
        if (is_rich || (s->len == len && s->hash == hash)) {
            s->in_use = false;
            return true;
        }
    }
    return false;
}

static void watch_disconnect(tr_clip_x11_watch_t *w) {
    if (w->dpy) {
        if (w->req != TR_X11_NONE) {
            (void)w->libs.XDestroyWindow(w->dpy, w->req);
            w->req = TR_X11_NONE;
        }
        (void)w->libs.XCloseDisplay(w->dpy);
        w->dpy = NULL;
    }
    w->clipboard = TR_X11_NONE;
    w->targets_atom = TR_X11_NONE;
    w->timestamp_atom = TR_X11_NONE;
    w->incr_atom = TR_X11_NONE;
    memset(w->props, 0, sizeof(w->props));
    w->has_baseline = false;
    w->last_owner = TR_X11_NONE;
    w->has_last_ts = false;
    w->last_ts = 0;
    w->has_last_sig = false;
    w->last_was_rich = false;
    w->retry_owner = TR_X11_NONE;
    w->retry_has_ts = false;
    w->retry_ts = 0;
    w->retry_count = 0;
}

static bool watch_ensure_connected(tr_clip_x11_watch_t *w) {
    if (w->dpy) {
        struct pollfd pfd = {
            .fd = w->libs.XConnectionNumber(w->dpy),
            .events = 0,
            .revents = 0,
        };
        if (poll(&pfd, 1, 0) >= 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            watch_disconnect(w);
        } else if (w->req != TR_X11_NONE || watch_recreate_requestor(w)) {
            return true;
        } else {
            watch_disconnect(w);
        }
    }
    const int64_t now = tr_proc_monotonic_ms();
    if (w->last_reconnect_ms != 0 && now - w->last_reconnect_ms < TR_CLIP_WATCH_RECONNECT_MS) {
        return false;
    }
    w->last_reconnect_ms = now;
    Display *dpy = w->libs.XOpenDisplay(NULL);
    if (!dpy) {
        return false;
    }
    const Atom clipboard = w->libs.XInternAtom(dpy, "CLIPBOARD", 0);
    const Atom targets_atom = w->libs.XInternAtom(dpy, "TARGETS", 0);
    const Atom timestamp_atom = w->libs.XInternAtom(dpy, "TIMESTAMP", 0);
    const Atom incr_atom = w->libs.XInternAtom(dpy, "INCR", 0);
    bool props_ok = true;
    Atom props[TR_CLIP_WATCH_PROP_COUNT];
    for (int i = 0; i < TR_CLIP_WATCH_PROP_COUNT; ++i) {
        char pname[48];
        snprintf(pname, sizeof(pname), "_TAILREMOTE_CLIP_WATCH_%d", i);
        props[i] = w->libs.XInternAtom(dpy, pname, 0);
        if (props[i] == TR_X11_NONE) {
            props_ok = false;
            break;
        }
    }
    const Window root = w->libs.XRootWindow(dpy, w->libs.XDefaultScreen(dpy));
    const Window req = w->libs.XCreateSimpleWindow(dpy, root, -10, -10, 1u, 1u, 0u, 0UL, 0UL);
    if (!props_ok || clipboard == TR_X11_NONE || targets_atom == TR_X11_NONE ||
        timestamp_atom == TR_X11_NONE || incr_atom == TR_X11_NONE || req == TR_X11_NONE) {
        if (req != TR_X11_NONE) (void)w->libs.XDestroyWindow(dpy, req);
        (void)w->libs.XCloseDisplay(dpy);
        return false;
    }
    (void)w->libs.XSelectInput(dpy, req, TR_X11_PROPERTY_CHANGE_MASK);
    w->dpy = dpy;
    w->req = req;
    w->clipboard = clipboard;
    w->targets_atom = targets_atom;
    w->timestamp_atom = timestamp_atom;
    w->incr_atom = incr_atom;
    memcpy(w->props, props, sizeof(props));
    w->prop_idx = 0;
    w->has_baseline = false;
    return true;
}

tr_clip_x11_watch_t *tr_clip_x11_watch_open(void) {
    tr_clip_x11_watch_t *w = (tr_clip_x11_watch_t *)calloc(1, sizeof(*w));
    if (!w) {
        return NULL;
    }
    if (!tr_x11_load(&w->libs)) {
        free(w);
        return NULL;
    }
    w->libs_loaded = true;
    tr_x11_install_error_handler(&w->libs);
    (void)watch_ensure_connected(w);
    return w;
}

void tr_clip_x11_watch_close(tr_clip_x11_watch_t *w) {
    if (!w) {
        return;
    }
    watch_disconnect(w);
    if (w->libs_loaded) {
        tr_x11_unload(&w->libs);
        w->libs_loaded = false;
    }
    secure_zero(w->suppress, sizeof(w->suppress));
    free(w);
}

void tr_clip_x11_watch_note_written(tr_clip_x11_watch_t *w,
                                    uint64_t hash, size_t len, bool is_rich) {
    if (!w || (!is_rich && len == 0)) {
        return;
    }
    const int64_t now = tr_proc_monotonic_ms();
    watch_prune_suppress(w, now);

    int slot_idx = -1;
    int64_t oldest_dl = INT64_MAX;
    int oldest_idx = 0;
    for (int i = 0; i < TR_CLIP_SUPPRESS_MAX; ++i) {
        if (!w->suppress[i].in_use) {
            slot_idx = i;
            break;
        }
        if (w->suppress[i].deadline_ms < oldest_dl) {
            oldest_dl = w->suppress[i].deadline_ms;
            oldest_idx = i;
        }
    }
    if (slot_idx < 0) {
        slot_idx = oldest_idx;
    }
    w->suppress[slot_idx].in_use = true;
    w->suppress[slot_idx].is_rich = is_rich;
    w->suppress[slot_idx].hash = is_rich ? 0u : hash;
    w->suppress[slot_idx].len = is_rich ? 0u : len;
    w->suppress[slot_idx].deadline_ms = now + TR_CLIP_WATCH_SUPPRESS_MS;
}

static void watch_commit_state(tr_clip_x11_watch_t *w, Window owner, bool has_ts, Time ts) {
    w->last_owner = owner;
    w->has_last_ts = has_ts;
    w->last_ts = has_ts ? ts : 0;
    w->retry_owner = TR_X11_NONE;
    w->retry_has_ts = false;
    w->retry_ts = 0;
    w->retry_count = 0;
}

static void watch_record_transient_failure(tr_clip_x11_watch_t *w, Window owner,
                                           bool has_ts, Time ts) {
    if (w->retry_owner == owner && w->retry_has_ts == has_ts &&
        (!has_ts || w->retry_ts == ts)) {
        w->retry_count++;
    } else {
        w->retry_owner = owner;
        w->retry_has_ts = has_ts;
        w->retry_ts = has_ts ? ts : 0;
        w->retry_count = 1;
    }
    if (w->retry_count > TR_CLIP_WATCH_MAX_RETRIES) {
        watch_commit_state(w, owner, has_ts, ts);
    }
}

tr_clip_evt_kind_t tr_clip_x11_watch_poll(tr_clip_x11_watch_t *w,
                                          uint8_t **text_out, size_t *text_len_out,
                                          bool *fetch_only_out,
                                          const atomic_bool *stop_flag) {
    if (text_out) *text_out = NULL;
    if (text_len_out) *text_len_out = 0;
    if (fetch_only_out) *fetch_only_out = false;
    if (!w || (stop_flag && atomic_load(stop_flag)) || !watch_ensure_connected(w)) {
        return TR_CLIP_EVT_NONE;
    }

    const int64_t now = tr_proc_monotonic_ms();
    watch_prune_suppress(w, now);

    const Window owner = w->libs.XGetSelectionOwner(w->dpy, w->clipboard);
    if (!w->has_baseline) {
        w->has_baseline = true;
        watch_commit_state(w, owner, false, 0);
        w->has_last_sig = false;
        w->last_was_rich = false;
        if (owner != TR_X11_NONE) {
            Time ts = 0;
            bool need_recreate = false;
            if (query_selection_timestamp(&w->libs, w->dpy, w->req, w->clipboard,
                                          w->timestamp_atom, w->incr_atom, watch_next_prop(w),
                                          &ts, &need_recreate, stop_flag, TR_CLIP_WATCH_TIMEOUT_MS)) {
                w->has_last_ts = true;
                w->last_ts = ts;
            } else if (need_recreate && !watch_recreate_requestor(w)) {
                watch_disconnect(w);
            }
        }
        return TR_CLIP_EVT_NONE;
    }

    if (owner == TR_X11_NONE) {
        watch_commit_state(w, TR_X11_NONE, false, 0);
        w->has_last_sig = false;
        w->last_was_rich = false;
        return TR_CLIP_EVT_NONE;
    }

    bool cur_has_ts = false;
    Time cur_ts = 0;
    bool need_recreate = false;

    if (owner == w->last_owner) {
        if (!w->has_last_ts) {
            /* shortcut: owners without ICCCM TIMESTAMP are not re-polled while ownership stays unchanged; upgrade to XFixesSelectSelectionInput for event-driven updates. */
            return TR_CLIP_EVT_NONE;
        }
        if (!query_selection_timestamp(&w->libs, w->dpy, w->req, w->clipboard,
                                       w->timestamp_atom, w->incr_atom, watch_next_prop(w),
                                       &cur_ts, &need_recreate, stop_flag, TR_CLIP_WATCH_TIMEOUT_MS)) {
            if (need_recreate && !watch_recreate_requestor(w)) {
                watch_disconnect(w);
            }
            return TR_CLIP_EVT_NONE;
        }
        if (cur_ts == w->last_ts) {
            return TR_CLIP_EVT_NONE;
        }
        cur_has_ts = true;
    } else {
        if (query_selection_timestamp(&w->libs, w->dpy, w->req, w->clipboard,
                                      w->timestamp_atom, w->incr_atom, watch_next_prop(w),
                                      &cur_ts, &need_recreate, stop_flag, TR_CLIP_WATCH_TIMEOUT_MS)) {
            cur_has_ts = true;
        } else if (need_recreate && !watch_recreate_requestor(w)) {
            watch_disconnect(w);
            return TR_CLIP_EVT_NONE;
        }
        if (stop_flag && atomic_load(stop_flag)) {
            return TR_CLIP_EVT_NONE;
        }
    }

    Atom target_atom = TR_X11_NONE;
    char chosen_name[128] = {0};
    bool blocked = false;
    need_recreate = false;
    if (!query_targets_and_select(&w->libs, w->dpy, w->req, w->clipboard,
                                  w->targets_atom, w->incr_atom, watch_next_prop(w),
                                  NULL, false, true, false,
                                  &target_atom, chosen_name, sizeof(chosen_name),
                                  &blocked, &need_recreate, stop_flag,
                                  TR_CLIP_WATCH_TIMEOUT_MS)) {
        if (need_recreate && !watch_recreate_requestor(w)) {
            watch_disconnect(w);
            return TR_CLIP_EVT_NONE;
        }
        if (stop_flag && atomic_load(stop_flag)) {
            return TR_CLIP_EVT_NONE;
        }
        if (blocked) {
            watch_commit_state(w, owner, cur_has_ts, cur_ts);
            w->has_last_sig = false;
            w->last_was_rich = false;
        } else {
            watch_record_transient_failure(w, owner, cur_has_ts, cur_ts);
        }
        return TR_CLIP_EVT_NONE;
    }

    if (!is_text_mime_name(chosen_name) ||
        strcasecmp(chosen_name, "text/html") == 0 ||
        strcasecmp(chosen_name, "text/uri-list") == 0) {
        if (w->libs.XGetSelectionOwner(w->dpy, w->clipboard) != owner) {
            watch_record_transient_failure(w, owner, cur_has_ts, cur_ts);
            return TR_CLIP_EVT_NONE;
        }
        watch_commit_state(w, owner, cur_has_ts, cur_ts);
        w->has_last_sig = false;
        w->last_was_rich = true;
        if (watch_consume_suppress(w, tr_proc_monotonic_ms(), 0u, 0u, true)) {
            return TR_CLIP_EVT_NONE;
        }
        return TR_CLIP_EVT_RICH;
    }

    uint8_t *payload = NULL;
    size_t payload_len = 0;
    need_recreate = false;
    const Atom data_prop = watch_next_prop(w);
    const Atom post_prop = watch_next_prop(w);
    if (!read_selection_payload_on_dpy(&w->libs, w->dpy, w->req, w->clipboard,
                                       w->targets_atom, w->incr_atom, data_prop, post_prop,
                                       owner, target_atom, chosen_name,
                                       TR_CLIP_WATCH_TIMEOUT_MS, TR_CLIP_WATCH_INCR_MS,
                                       TR_CLIP_WATCH_TIMEOUT_MS, stop_flag,
                                       &blocked, &need_recreate, &payload, &payload_len)) {
        if (need_recreate && !watch_recreate_requestor(w)) {
            watch_disconnect(w);
            return TR_CLIP_EVT_NONE;
        }
        if (stop_flag && atomic_load(stop_flag)) {
            return TR_CLIP_EVT_NONE;
        }
        if (blocked) {
            watch_commit_state(w, owner, cur_has_ts, cur_ts);
            w->has_last_sig = false;
            w->last_was_rich = false;
        } else {
            watch_record_transient_failure(w, owner, cur_has_ts, cur_ts);
        }
        return TR_CLIP_EVT_NONE;
    }

    watch_commit_state(w, owner, cur_has_ts, cur_ts);

    if (payload_len == 0 || !is_valid_utf8_no_nul(payload, payload_len)) {
        secure_zero(payload, payload_len);
        free(payload);
        return TR_CLIP_EVT_NONE;
    }

    const uint64_t hash = tr_clipboard_x11_text_hash(payload, payload_len);
    if (watch_consume_suppress(w, tr_proc_monotonic_ms(), hash, payload_len, false)) {
        w->has_last_sig = true;
        w->last_was_rich = false;
        w->last_hash = hash;
        w->last_len = payload_len;
        secure_zero(payload, payload_len);
        free(payload);
        return TR_CLIP_EVT_NONE;
    }
    if (w->has_last_sig && !w->last_was_rich &&
        w->last_len == payload_len && w->last_hash == hash) {
        secure_zero(payload, payload_len);
        free(payload);
        return TR_CLIP_EVT_NONE;
    }

    w->has_last_sig = true;
    w->last_was_rich = false;
    w->last_hash = hash;
    w->last_len = payload_len;

    if (payload_len > TR_CLIP_WATCH_INLINE_MAX) {
        secure_zero(payload, payload_len);
        free(payload);
        if (fetch_only_out) *fetch_only_out = true;
        return TR_CLIP_EVT_TEXT;
    }

    if (text_out && text_len_out) {
        *text_out = payload;
        *text_len_out = payload_len;
    } else {
        secure_zero(payload, payload_len);
        free(payload);
    }
    return TR_CLIP_EVT_TEXT;
}

static void reap_child_with_timeout(pid_t pid, int timeout_ms, int *exit_code_out) {
    if (exit_code_out) {
        *exit_code_out = -1;
    }
    if (pid <= 0) {
        return;
    }
    int status = 0;
    const int64_t deadline = tr_proc_monotonic_ms() + timeout_ms;
    struct timespec nap = { .tv_sec = 0, .tv_nsec = 5 * 1000 * 1000 };
    for (;;) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            if (exit_code_out && WIFEXITED(status)) {
                *exit_code_out = WEXITSTATUS(status);
            }
            return;
        }
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            return;
        }
        if (tr_proc_monotonic_ms() >= deadline) {
            (void)kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            return;
        }
        nanosleep(&nap, NULL);
    }
}

static int run_write_stdin(const char *const argv[], const uint8_t *data, size_t len) {
    int pipefd[2];
    if (pipe2(pipefd, O_CLOEXEC) != 0) {
        return -1;
    }

    int fd_upper = tr_proc_probe_fd_upper_bound();
    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }

    if (pid == 0) {
        if (pipefd[0] != STDIN_FILENO) {
            if (dup2(pipefd[0], STDIN_FILENO) < 0) _exit(126);
            close(pipefd[0]);
        } else {
            (void)fcntl(STDIN_FILENO, F_SETFD, 0);
        }
        close(pipefd[1]);

        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            (void)dup2(devnull, STDOUT_FILENO);
            (void)dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        tr_proc_close_fds_except(3, -1, fd_upper);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }

    close(pipefd[0]);
    int fl = fcntl(pipefd[1], F_GETFL, 0);
    if (fl >= 0) {
        (void)fcntl(pipefd[1], F_SETFL, fl | O_NONBLOCK);
    }

    sigset_t sigpipe_set;
    sigset_t old_mask;
    sigemptyset(&sigpipe_set);
    sigaddset(&sigpipe_set, SIGPIPE);
    const bool masked = (pthread_sigmask(SIG_BLOCK, &sigpipe_set, &old_mask) == 0);

    const int64_t deadline = tr_proc_monotonic_ms() + TR_CLIP_X11_TIMEOUT_MS;
    size_t written = 0;
    bool write_ok = true;

    while (written < len) {
        int64_t rem = deadline - tr_proc_monotonic_ms();
        if (rem <= 0) {
            write_ok = false;
            break;
        }
        struct pollfd pfd = { .fd = pipefd[1], .events = POLLOUT, .revents = 0 };
        int pr = poll(&pfd, 1, (int)rem);
        if (pr < 0) {
            if (errno == EINTR) continue;
            write_ok = false;
            break;
        }
        if (pr == 0) {
            write_ok = false;
            break;
        }
        if (pfd.revents & POLLOUT) {
            ssize_t n = write(pipefd[1], data + written, len - written);
            if (n > 0) {
                written += (size_t)n;
            } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                write_ok = false;
                break;
            }
        } else if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            write_ok = false;
            break;
        }
    }

    close(pipefd[1]);

    if (masked) {
        struct timespec zero = { 0, 0 };
        for (;;) {
            int sr = sigtimedwait(&sigpipe_set, NULL, &zero);
            if (sr > 0 || (sr < 0 && errno == EINTR)) {
                continue;
            }
            break;
        }
        (void)pthread_sigmask(SIG_SETMASK, &old_mask, NULL);
    }

    if (!write_ok) {
        (void)kill(pid, SIGKILL);
        reap_child_with_timeout(pid, 200, NULL);
        return -1;
    }

    int exit_code = -1;
    int64_t rem = deadline - tr_proc_monotonic_ms();
    reap_child_with_timeout(pid, rem > 100 ? (int)rem : 100, &exit_code);
    return (exit_code == 0) ? 0 : -1;
}

int tr_clipboard_x11_write(const char *mime, const uint8_t *data, size_t len) {
    if ((!data && len > 0) || len > TR_CLIP_X11_MAX_BYTES) {
        return -1;
    }

    char mime_buf[128];
    if (mime && mime[0]) {
        snprintf(mime_buf, sizeof(mime_buf), "%s", mime);
    } else {
        snprintf(mime_buf, sizeof(mime_buf), "%s", "text/plain;charset=utf-8");
    }

    if (tr_proc_find_in_path("xclip")) {
        const char *xclip_argv[] = { "xclip", "-selection", "clipboard", "-i", "-t", mime_buf, NULL };
        return run_write_stdin(xclip_argv, data, len);
    }

    if (is_plain_text_mime(mime_buf) && tr_proc_find_in_path("xsel")) {
        const char *xsel_argv[] = { "xsel", "--clipboard", "--input", NULL };
        return run_write_stdin(xsel_argv, data, len);
    }

    return -1;
}
