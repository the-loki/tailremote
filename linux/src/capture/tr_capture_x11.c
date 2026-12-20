#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "capture/tr_capture_x11.h"
#include "util/tr_x11_abi.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <time.h>
#include <unistd.h>

#define TR_X11_MAX_OUTPUTS 16
#define TR_X11_BUF_SLOTS   3
#define TR_X11_SETTLE_STEPS 6

#define TR_FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define TR_DRM_FORMAT_XRGB8888 TR_FOURCC('X', 'R', '2', '4')

static const int k_settle_intervals_ms[TR_X11_SETTLE_STEPS] = {35, 50, 70, 95, 120, 150};

/* shortcut: captures full frames at target_fps without XDamage dirty tracking,
 * fixes display scale at 1.0, and does not dynamically spawn Xvfb; upgrade when
 * idle CPU, HiDPI XFCE4 sharpness, or dynamic headless sessions matter. */

static _Atomic uint64_t g_next_dmabuf_id = 1;

typedef struct {
    uint8_t *data;
    size_t   cap;
    size_t   size;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
} x11_slot_t;

typedef struct {
    Pixmap   pixmap;
    Picture  pic;
    int      dmabuf_fd;
    uint64_t dmabuf_id;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t drm_format;
    uint64_t drm_modifier;
} x11_dri3_slot_t;

typedef struct {
    x11_dri3_slot_t    slots[TR_X11_BUF_SLOTS];
    GC                 gc;
    bool               has_xrender;
    XRenderPictFormat *argb_fmt;
    Pixmap             cur_pixmap;
    Picture            cur_pic;
    unsigned long      cur_serial;
    uint32_t           cur_w;
    uint32_t           cur_h;
    bool               cur_valid;
} x11_dri3_t;

typedef struct {
    XShmSegmentInfo seg;
    XImage         *img;
    int             width;
    int             height;
    bool            attached;
    bool            mapped;
} x11_shm_t;

struct tr_capture_x11 {
    char         display_id[64];
    int          target_fps;
    tr_frame_cb  on_frame;
    void        *userdata;

    pthread_t    thread;
    bool         started;
    atomic_bool  active;
    atomic_bool  stop_req;
    atomic_bool  settle_req;
    atomic_bool  show_cursor;
    atomic_bool  dmabuf_disabled;
    atomic_bool  force_xgetimage;
    bool         has_custom_libs;
    tr_x11_libs_t custom_libs;
    int          wake_fd;

    x11_slot_t   slots[TR_X11_BUF_SLOTS];
    x11_dri3_t   dri3;

    pthread_t       worker_thread;
    bool            worker_started;
    pthread_mutex_t mb_mu;
    pthread_cond_t  mb_cv;
    bool            mb_stop;
    bool            mb_has_frame;
    bool            mb_has_new;
    bool            mb_is_dmabuf;
    bool            mb_is_settle;
    int             mb_idx;
    int             worker_idx;
    int64_t         mb_pts_us;
};

static int64_t mono_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + (int64_t)ts.tv_nsec / 1000LL;
}

bool tr_x11_clip_rect_to_root(tr_x11_rect_t rect, int32_t root_w, int32_t root_h,
                              tr_x11_rect_t *out) {
    if (!out || root_w <= 0 || root_h <= 0 || rect.width <= 0 || rect.height <= 0) {
        return false;
    }
    int64_t x1 = rect.x;
    int64_t y1 = rect.y;
    int64_t x2 = x1 + rect.width;
    int64_t y2 = y1 + rect.height;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > root_w) x2 = root_w;
    if (y2 > root_h) y2 = root_h;
    if (x2 <= x1 || y2 <= y1) {
        return false;
    }
    out->x = (int32_t)x1;
    out->y = (int32_t)y1;
    out->width = (int32_t)(x2 - x1);
    out->height = (int32_t)(y2 - y1);
    return true;
}

int tr_x11_select_display(const tr_display_t *displays, int count,
                          const char *display_id) {
    if (!displays || count <= 0) {
        return -1;
    }
    if (display_id && display_id[0] != '\0') {
        for (int i = 0; i < count; i++) {
            if (strcmp(displays[i].id, display_id) == 0) {
                return i;
            }
        }
    }
    for (int i = 0; i < count; i++) {
        if (displays[i].primary) {
            return i;
        }
    }
    return 0;
}

void tr_x11_norm_to_screen_pos(const tr_display_t *disp, double nx, double ny,
                               int *out_x, int *out_y) {
    if (!disp || !out_x || !out_y) {
        return;
    }
    if (isnan(nx)) nx = 0.5;
    if (isnan(ny)) ny = 0.5;
    if (nx < 0.0) nx = 0.0;
    if (nx > 1.0) nx = 1.0;
    if (ny < 0.0) ny = 0.0;
    if (ny > 1.0) ny = 1.0;
    int max_x = disp->width > 1 ? disp->width - 1 : 0;
    int max_y = disp->height > 1 ? disp->height - 1 : 0;
    *out_x = disp->x + (int)lround(nx * (double)max_x);
    *out_y = disp->y + (int)lround(ny * (double)max_y);
}

static inline uint8_t clamp_u8(uint32_t v) {
    return v > 255u ? 255u : (uint8_t)v;
}

void tr_x11_composite_cursor_argb(uint8_t *dst, uint32_t dst_w, uint32_t dst_h,
                                  uint32_t dst_stride,
                                  const unsigned long *cursor_pixels,
                                  uint32_t cur_w, uint32_t cur_h,
                                  int32_t cur_x, int32_t cur_y,
                                  int32_t hot_x, int32_t hot_y) {
    if (!dst || !cursor_pixels || dst_w == 0 || dst_h == 0 ||
        cur_w == 0 || cur_h == 0 || dst_stride < dst_w * 4u) {
        return;
    }
    int64_t ox = (int64_t)cur_x - (int64_t)hot_x;
    int64_t oy = (int64_t)cur_y - (int64_t)hot_y;

    for (uint32_t sy = 0; sy < cur_h; sy++) {
        int64_t dy = oy + (int64_t)sy;
        if (dy < 0 || dy >= (int64_t)dst_h) continue;
        uint8_t *row = dst + (size_t)dy * dst_stride;
        const unsigned long *srow = cursor_pixels + (size_t)sy * cur_w;
        for (uint32_t sx = 0; sx < cur_w; sx++) {
            int64_t dx = ox + (int64_t)sx;
            if (dx < 0 || dx >= (int64_t)dst_w) continue;
            uint32_t argb = (uint32_t)srow[sx];
            uint32_t a = (argb >> 24) & 0xFFu;
            if (a == 0u) continue;
            uint8_t *p = row + (size_t)dx * 4u;
            uint32_t r = (argb >> 16) & 0xFFu;
            uint32_t g = (argb >> 8) & 0xFFu;
            uint32_t b = argb & 0xFFu;
            if (a == 255u) {
                p[0] = (uint8_t)b;
                p[1] = (uint8_t)g;
                p[2] = (uint8_t)r;
                p[3] = 255u;
            } else {
                uint32_t inv = 255u - a;
                p[0] = clamp_u8(b + ((uint32_t)p[0] * inv + 127u) / 255u);
                p[1] = clamp_u8(g + ((uint32_t)p[1] * inv + 127u) / 255u);
                p[2] = clamp_u8(r + ((uint32_t)p[2] * inv + 127u) / 255u);
            }
        }
    }
}

static int32_t mode_refresh_hz(const XRRScreenResources *res, RRMode mode) {
    if (!res || mode == TR_X11_NONE) {
        return 60;
    }
    for (int i = 0; i < res->nmode; i++) {
        const XRRModeInfo *m = &res->modes[i];
        if (m->id == mode && m->hTotal > 0 && m->vTotal > 0 && m->dotClock > 0) {
            int32_t hz = (int32_t)lround((double)m->dotClock /
                                         ((double)m->hTotal * (double)m->vTotal));
            return hz > 0 ? hz : 60;
        }
    }
    return 60;
}

int tr_capture_x11_list_displays_on_dpy(const tr_x11_libs_t *x11, Display *dpy,
                                         tr_display_t *out, int max_out) {
    if (!x11 || !dpy || !out || max_out <= 0) {
        return -1;
    }
    int scr = x11->XDefaultScreen(dpy);
    Window root = x11->XRootWindow(dpy, scr);
    int32_t root_w = 0;
    int32_t root_h = 0;
    XWindowAttributes attr;
    memset(&attr, 0, sizeof(attr));
    if (x11->XGetWindowAttributes &&
        x11->XGetWindowAttributes(dpy, root, &attr) &&
        attr.width > 0 && attr.height > 0) {
        root_w = attr.width;
        root_h = attr.height;
    } else if (x11->XDisplayWidth && x11->XDisplayHeight) {
        root_w = x11->XDisplayWidth(dpy, scr);
        root_h = x11->XDisplayHeight(dpy, scr);
    }
    if (root_w <= 0 || root_h <= 0) {
        return -1;
    }

    int count = 0;
    bool any_primary = false;

    int rr_ev = 0, rr_err = 0;
    if (x11->has_xrandr && x11->XRRQueryExtension(dpy, &rr_ev, &rr_err)) {
        XRRScreenResources *res = x11->XRRGetScreenResourcesCurrent(dpy, root);
        if (!res) {
            res = x11->XRRGetScreenResources(dpy, root);
        }
        if (res) {
            RROutput primary_out = x11->XRRGetOutputPrimary(dpy, root);
            for (int i = 0; i < res->noutput && count < max_out; i++) {
                RROutput oid = res->outputs[i];
                XRROutputInfo *oi = x11->XRRGetOutputInfo(dpy, res, oid);
                if (!oi) continue;
                if (oi->crtc != TR_X11_NONE) {
                    XRRCrtcInfo *ci = x11->XRRGetCrtcInfo(dpy, res, oi->crtc);
                    if (ci) {
                        tr_x11_rect_t raw = {
                            ci->x, ci->y, (int32_t)ci->width, (int32_t)ci->height
                        };
                        tr_x11_rect_t clipped = {0};
                        if (tr_x11_clip_rect_to_root(raw, root_w, root_h, &clipped)) {
                            tr_display_t d;
                            memset(&d, 0, sizeof(d));
                            if (oi->name && oi->nameLen > 0) {
                                snprintf(d.id, sizeof(d.id), "%.*s", oi->nameLen, oi->name);
                            } else {
                                snprintf(d.id, sizeof(d.id), "OUTPUT-%d", i);
                            }
                            snprintf(d.name, sizeof(d.name), "%s", d.id);
                            d.x = clipped.x;
                            d.y = clipped.y;
                            d.width = clipped.width;
                            d.height = clipped.height;
                            d.refresh_hz = mode_refresh_hz(res, ci->mode);
                            d.scale = 1.0f;
                            d.primary = (oid == primary_out);
                            d.headless = false;
                            if (d.primary) any_primary = true;
                            out[count++] = d;
                        }
                        x11->XRRFreeCrtcInfo(ci);
                    }
                }
                x11->XRRFreeOutputInfo(oi);
            }
            x11->XRRFreeScreenResources(res);
        }
    }

    if (count == 0) {
        tr_display_t d;
        memset(&d, 0, sizeof(d));
        snprintf(d.id, sizeof(d.id), "SCREEN-0");
        snprintf(d.name, sizeof(d.name), "X11 Screen");
        d.x = 0;
        d.y = 0;
        d.width = root_w;
        d.height = root_h;
        d.refresh_hz = 60;
        d.scale = 1.0f;
        d.primary = true;
        d.headless = false;
        out[count++] = d;
    } else if (!any_primary) {
        out[0].primary = true;
    }

    return count;
}

int tr_capture_x11_list_displays(tr_display_t *out, int max_out) {
    if (!out || max_out <= 0) {
        return -1;
    }
    tr_x11_libs_t x11;
    if (!tr_x11_load(&x11)) {
        return -1;
    }
    tr_x11_install_error_handler(&x11);
    Display *dpy = x11.XOpenDisplay(NULL);
    if (!dpy) {
        tr_x11_unload(&x11);
        return -1;
    }
    int n = tr_capture_x11_list_displays_on_dpy(&x11, dpy, out, max_out);
    x11.XCloseDisplay(dpy);
    tr_x11_unload(&x11);
    return n;
}

int tr_capture_x11_ensure_headless(int width, int height, int fps, float scale,
                                   char *out_name, size_t out_cap, bool *out_created) {
    (void)width; (void)height; (void)fps; (void)scale;
    (void)out_name; (void)out_cap;
    if (out_created) *out_created = false;
    return -1;
}

int tr_capture_x11_remove_headless(const char *name) {
    (void)name;
    return -1;
}

void tr_capture_x11_wake_dpms(void) {
    tr_x11_libs_t x11;
    if (!tr_x11_load(&x11)) {
        return;
    }
    tr_x11_install_error_handler(&x11);
    Display *dpy = x11.XOpenDisplay(NULL);
    if (!dpy) {
        tr_x11_unload(&x11);
        return;
    }
    x11.XResetScreenSaver(dpy);
    int ev = 0, err = 0;
    if (x11.has_dpms && x11.DPMSQueryExtension(dpy, &ev, &err) && x11.DPMSCapable(dpy)) {
        (void)x11.DPMSForceLevel(dpy, TR_X11_DPMS_MODE_ON);
    }
    x11.XFlush(dpy);
    x11.XCloseDisplay(dpy);
    tr_x11_unload(&x11);
}

typedef enum {
    X11_IMG_UNSUPPORTED = 0,
    X11_IMG_BGRX32,
    X11_IMG_RGBX32,
    X11_IMG_BGR24,
    X11_IMG_RGB24,
} x11_img_fmt_t;

static x11_img_fmt_t classify_ximage_format(const XImage *img) {
    if (!img || img->width <= 0 || img->height <= 0 ||
        img->byte_order != TR_X11_LSB_FIRST ||
        (img->depth != 24 && img->depth != 32)) {
        return X11_IMG_UNSUPPORTED;
    }
    bool is_bgr_masks = (img->red_mask == 0x00FF0000UL &&
                         img->green_mask == 0x0000FF00UL &&
                         img->blue_mask == 0x000000FFUL);
    bool is_rgb_masks = (img->red_mask == 0x000000FFUL &&
                         img->green_mask == 0x0000FF00UL &&
                         img->blue_mask == 0x00FF0000UL);
    if (!is_bgr_masks && !is_rgb_masks) {
        return X11_IMG_UNSUPPORTED;
    }
    int64_t w = (int64_t)img->width;
    int64_t stride = (int64_t)img->bytes_per_line;
    if (stride <= 0) {
        return X11_IMG_UNSUPPORTED;
    }
    if (img->bits_per_pixel == 32 && stride >= w * 4) {
        return is_bgr_masks ? X11_IMG_BGRX32 : X11_IMG_RGBX32;
    }
    if (img->bits_per_pixel == 24 && stride >= w * 3) {
        return is_bgr_masks ? X11_IMG_BGR24 : X11_IMG_RGB24;
    }
    return X11_IMG_UNSUPPORTED;
}

bool tr_x11_image_format_supported(const XImage *img) {
    return classify_ximage_format(img) != X11_IMG_UNSUPPORTED;
}

bool tr_x11_convert_ximage_to_xrgb8888(const XImage *img, uint8_t *dst,
                                       uint32_t dst_stride) {
    x11_img_fmt_t fmt = classify_ximage_format(img);
    if (fmt == X11_IMG_UNSUPPORTED || !img->data || !dst) {
        return false;
    }
    uint32_t w = (uint32_t)img->width;
    uint32_t h = (uint32_t)img->height;
    uint32_t row_bytes = w * 4u;
    if (dst_stride < row_bytes) {
        return false;
    }
    uint32_t src_stride = (uint32_t)img->bytes_per_line;
    if (fmt == X11_IMG_BGRX32) {
        if (src_stride == dst_stride && dst_stride == row_bytes) {
            memcpy(dst, img->data, (size_t)row_bytes * h);
        } else {
            for (uint32_t y = 0; y < h; y++) {
                memcpy(dst + (size_t)y * dst_stride,
                       img->data + (size_t)y * src_stride, row_bytes);
            }
        }
        return true;
    }
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *s = (const uint8_t *)img->data + (size_t)y * src_stride;
        uint8_t *d = dst + (size_t)y * dst_stride;
        if (fmt == X11_IMG_RGBX32) {
            for (uint32_t x = 0; x < w; x++) {
                d[x * 4u + 0] = s[x * 4u + 2];
                d[x * 4u + 1] = s[x * 4u + 1];
                d[x * 4u + 2] = s[x * 4u + 0];
                d[x * 4u + 3] = 0xFFu;
            }
        } else if (fmt == X11_IMG_BGR24) {
            for (uint32_t x = 0; x < w; x++) {
                d[x * 4u + 0] = s[x * 3u + 0];
                d[x * 4u + 1] = s[x * 3u + 1];
                d[x * 4u + 2] = s[x * 3u + 2];
                d[x * 4u + 3] = 0xFFu;
            }
        } else { /* X11_IMG_RGB24 */
            for (uint32_t x = 0; x < w; x++) {
                d[x * 4u + 0] = s[x * 3u + 2];
                d[x * 4u + 1] = s[x * 3u + 1];
                d[x * 4u + 2] = s[x * 3u + 0];
                d[x * 4u + 3] = 0xFFu;
            }
        }
    }
    return true;
}

static void log_unsupported_image(const char *kind, const XImage *img) {
    if (!img) {
        return;
    }
    fprintf(stderr,
            "[capture-x11] unsupported %s format: depth=%d bpp=%d order=%d masks=%#lx/%#lx/%#lx\n",
            kind, img->depth, img->bits_per_pixel, img->byte_order,
            img->red_mask, img->green_mask, img->blue_mask);
}

static void shm_destroy(const tr_x11_libs_t *x11, Display *dpy, x11_shm_t *shm) {
    if (shm->attached && dpy && x11 && x11->XShmDetach) {
        (void)x11->XShmDetach(dpy, &shm->seg);
        x11->XSync(dpy, 0);
        shm->attached = false;
    }
    if (shm->img) {
        /* Detach shmaddr before destroy_image so XDestroyImage never free()s SysV memory. */
        shm->img->data = NULL;
        if (shm->img->f.destroy_image) {
            shm->img->f.destroy_image(shm->img);
        } else if (x11 && x11->XDestroyImage) {
            x11->XDestroyImage(shm->img);
        }
        shm->img = NULL;
    }
    if (shm->mapped && shm->seg.shmaddr && shm->seg.shmaddr != (char *)-1) {
        shmdt(shm->seg.shmaddr);
        shm->seg.shmaddr = NULL;
        shm->mapped = false;
    }
    shm->seg.shmid = -1;
    shm->width = 0;
    shm->height = 0;
}

static bool shm_init(const tr_x11_libs_t *x11, Display *dpy, int scr,
                     int w, int h, x11_shm_t *shm) {
    memset(shm, 0, sizeof(*shm));
    shm->seg.shmid = -1;
    if (!x11->has_shm || !x11->XShmQueryExtension(dpy)) {
        return false;
    }

    Visual *vis = x11->XDefaultVisual(dpy, scr);
    int depth = x11->XDefaultDepth(dpy, scr);
    shm->img = x11->XShmCreateImage(dpy, vis, (unsigned int)depth, TR_X11_ZPIXMAP,
                                    NULL, &shm->seg, (unsigned int)w, (unsigned int)h);
    if (!shm->img || shm->img->bytes_per_line <= 0 || h <= 0) {
        shm_destroy(x11, dpy, shm);
        return false;
    }
    if (!tr_x11_image_format_supported(shm->img)) {
        log_unsupported_image("XShm", shm->img);
        shm_destroy(x11, dpy, shm);
        return false;
    }
    if ((size_t)shm->img->bytes_per_line > SIZE_MAX / (size_t)h) {
        shm_destroy(x11, dpy, shm);
        return false;
    }

    size_t size = (size_t)shm->img->bytes_per_line * (size_t)h;
    int shmid = shmget(IPC_PRIVATE, size, IPC_CREAT | 0600);
    if (shmid < 0) {
        shm_destroy(x11, dpy, shm);
        return false;
    }
    shm->seg.shmid = shmid;

    char *addr = (char *)shmat(shmid, NULL, 0);
    if (addr == (char *)-1) {
        (void)shmctl(shmid, IPC_RMID, NULL);
        shm_destroy(x11, dpy, shm);
        return false;
    }
    shm->seg.shmaddr = addr;
    shm->seg.readOnly = 0;
    shm->mapped = true;
    shm->img->data = addr;

    uint64_t err_before = tr_x11_error_count();
    Bool ok = x11->XShmAttach(dpy, &shm->seg);
    x11->XSync(dpy, 0);
    /* Mark SysV segment for removal immediately so crashes cannot leak it. */
    (void)shmctl(shmid, IPC_RMID, NULL);
    if (!ok || tr_x11_error_count() != err_before) {
        shm_destroy(x11, dpy, shm);
        return false;
    }

    shm->attached = true;
    shm->width = w;
    shm->height = h;
    return true;
}

typedef enum {
    SLOT_COPY_OK = 0,
    SLOT_COPY_UNSUPPORTED_FMT,
    SLOT_COPY_ERR,
} slot_copy_rc_t;

static slot_copy_rc_t slot_copy_image(x11_slot_t *slot, const XImage *img) {
    if (!tr_x11_image_format_supported(img)) {
        return SLOT_COPY_UNSUPPORTED_FMT;
    }
    if (!img->data) {
        return SLOT_COPY_ERR;
    }
    uint32_t w = (uint32_t)img->width;
    uint32_t h = (uint32_t)img->height;
    uint32_t stride = w * 4u;
    if ((size_t)stride > SIZE_MAX / (size_t)h) {
        return SLOT_COPY_ERR;
    }
    size_t need = (size_t)stride * (size_t)h;
    if (slot->cap < need) {
        uint8_t *nb = (uint8_t *)realloc(slot->data, need);
        if (!nb) return SLOT_COPY_ERR;
        slot->data = nb;
        slot->cap = need;
    }
    if (!tr_x11_convert_ximage_to_xrgb8888(img, slot->data, stride)) {
        return SLOT_COPY_UNSUPPORTED_FMT;
    }
    slot->size = need;
    slot->width = w;
    slot->height = h;
    slot->stride = stride;
    return SLOT_COPY_OK;
}

static bool display_geom_changed(const tr_display_t *a, const tr_display_t *b) {
    return a->x != b->x || a->y != b->y || a->width != b->width || a->height != b->height;
}

static bool reprobe_display_target(const tr_x11_libs_t *x11, Display *dpy,
                                   const char *display_id, tr_display_t *target,
                                   bool *out_changed) {
    if (out_changed) *out_changed = false;
    tr_display_t disps[TR_X11_MAX_OUTPUTS];
    int ndisps = tr_capture_x11_list_displays_on_dpy(x11, dpy, disps, TR_X11_MAX_OUTPUTS);
    int sel = tr_x11_select_display(disps, ndisps, display_id);
    if (sel < 0) {
        return false;
    }
    if (display_geom_changed(target, &disps[sel])) {
        *target = disps[sel];
        if (out_changed) *out_changed = true;
    }
    return true;
}

static void dri3_cursor_destroy(const tr_x11_libs_t *x11, Display *dpy, x11_dri3_t *dri3) {
    if (dri3->cur_pic != TR_X11_NONE && dpy && x11 && x11->XRenderFreePicture) {
        x11->XRenderFreePicture(dpy, dri3->cur_pic);
    }
    dri3->cur_pic = TR_X11_NONE;
    if (dri3->cur_pixmap != TR_X11_NONE && dpy && x11 && x11->XFreePixmap) {
        x11->XFreePixmap(dpy, dri3->cur_pixmap);
    }
    dri3->cur_pixmap = TR_X11_NONE;
    dri3->cur_serial = 0;
    dri3->cur_w = 0;
    dri3->cur_h = 0;
    dri3->cur_valid = false;
}

static void dri3_destroy(const tr_x11_libs_t *x11, Display *dpy, x11_dri3_t *dri3) {
    dri3_cursor_destroy(x11, dpy, dri3);
    for (int i = 0; i < TR_X11_BUF_SLOTS; i++) {
        x11_dri3_slot_t *s = &dri3->slots[i];
        if (s->dmabuf_fd >= 0) {
            close(s->dmabuf_fd);
            s->dmabuf_fd = -1;
        }
        if (s->pic != TR_X11_NONE && dpy && x11 && x11->XRenderFreePicture) {
            x11->XRenderFreePicture(dpy, s->pic);
        }
        s->pic = TR_X11_NONE;
        if (s->pixmap != TR_X11_NONE && dpy && x11 && x11->XFreePixmap) {
            x11->XFreePixmap(dpy, s->pixmap);
        }
        s->pixmap = TR_X11_NONE;
        s->dmabuf_id = 0;
        s->width = 0;
        s->height = 0;
        s->stride = 0;
        s->drm_format = 0;
        s->drm_modifier = 0;
    }
    if (dri3->gc && dpy && x11 && x11->XFreeGC) {
        x11->XFreeGC(dpy, dri3->gc);
    }
    dri3->gc = NULL;
    dri3->has_xrender = false;
    dri3->argb_fmt = NULL;
}

static bool dri3_init(const tr_x11_libs_t *x11, Display *dpy, int scr, Window root,
                      int src_x, int src_y, int w, int h, x11_dri3_t *dri3) {
    memset(dri3, 0, sizeof(*dri3));
    for (int i = 0; i < TR_X11_BUF_SLOTS; i++) {
        dri3->slots[i].dmabuf_fd = -1;
    }
    if (w <= 0 || h <= 0 || w > 65535 || h > 65535 || !x11->has_dri3 ||
        !x11->XQueryExtension || !x11->XCreatePixmap || !x11->XFreePixmap ||
        !x11->XCreateGC || !x11->XFreeGC || !x11->XSetSubwindowMode ||
        !x11->XCopyArea || !x11->XSync || !x11->XGetXCBConnection ||
        !x11->xcb_dri3_query_version || !x11->xcb_dri3_query_version_reply ||
        !x11->xcb_dri3_buffers_from_pixmap || !x11->xcb_dri3_buffers_from_pixmap_reply ||
        !x11->xcb_dri3_buffers_from_pixmap_strides ||
        !x11->xcb_dri3_buffers_from_pixmap_offsets ||
        !x11->xcb_dri3_buffers_from_pixmap_reply_fds) {
        return false;
    }

    int maj = 0, ev = 0, err_base = 0;
    if (!x11->XQueryExtension(dpy, "DRI3", &maj, &ev, &err_base)) {
        return false;
    }

    xcb_connection_t *conn = x11->XGetXCBConnection(dpy);
    if (!conn) {
        return false;
    }
    xcb_generic_error_t *qerr = NULL;
    xcb_dri3_query_version_cookie_t qck = x11->xcb_dri3_query_version(conn, 1, 2);
    xcb_dri3_query_version_reply_t *qv = x11->xcb_dri3_query_version_reply(conn, qck, &qerr);
    bool ver_ok = (qv && !qerr &&
                   (qv->major_version > 1u ||
                    (qv->major_version == 1u && qv->minor_version >= 2u)));
    free(qerr);
    free(qv);
    if (!ver_ok) {
        return false;
    }

    int depth = 0;
    Visual *vis = NULL;
    XWindowAttributes attr;
    memset(&attr, 0, sizeof(attr));
    bool have_attrs = false;
    if (x11->XGetWindowAttributes && x11->XGetWindowAttributes(dpy, root, &attr) &&
        attr.visual) {
        depth = attr.depth;
        vis = attr.visual;
        have_attrs = true;
    } else {
        if (x11->XDefaultDepth) depth = x11->XDefaultDepth(dpy, scr);
        if (x11->XDefaultVisual) vis = x11->XDefaultVisual(dpy, scr);
    }
    if ((depth != 24 && depth != 32) || !vis || vis->class != TR_X11_TRUE_COLOR ||
        vis->red_mask != 0x00FF0000UL || vis->green_mask != 0x0000FF00UL ||
        vis->blue_mask != 0x000000FFUL) {
        return false;
    }
    if (have_attrs &&
        (src_x < 0 || src_y < 0 ||
         (int64_t)src_x + (int64_t)w > (int64_t)attr.width ||
         (int64_t)src_y + (int64_t)h > (int64_t)attr.height)) {
        return false;
    }

    XRenderPictFormat *vis_fmt = NULL;
    if (x11->has_xrender && x11->XRenderQueryExtension && x11->XRenderFindVisualFormat &&
        x11->XRenderFindStandardFormat && x11->XRenderCreatePicture &&
        x11->XRenderFreePicture && x11->XRenderComposite) {
        int xr_ev = 0, xr_err = 0;
        if (x11->XRenderQueryExtension(dpy, &xr_ev, &xr_err)) {
            vis_fmt = x11->XRenderFindVisualFormat(dpy, vis);
            XRenderPictFormat *argb_fmt =
                x11->XRenderFindStandardFormat(dpy, TR_X11_PICT_STANDARD_ARGB32);
            if (vis_fmt && argb_fmt) {
                dri3->has_xrender = true;
                dri3->argb_fmt = argb_fmt;
            }
        }
    }

    dri3->gc = x11->XCreateGC(dpy, root, 0, NULL);
    if (!dri3->gc) {
        dri3_destroy(x11, dpy, dri3);
        return false;
    }
    (void)x11->XSetSubwindowMode(dpy, dri3->gc, TR_X11_INCLUDE_INFERIORS);

    for (int i = 0; i < TR_X11_BUF_SLOTS; i++) {
        x11_dri3_slot_t *s = &dri3->slots[i];
        uint64_t err_before = tr_x11_error_count();
        Pixmap pm = x11->XCreatePixmap(dpy, root, (unsigned int)w, (unsigned int)h,
                                       (unsigned int)depth);
        if (pm == TR_X11_NONE) {
            goto fail;
        }
        s->pixmap = pm;

        /* Touch the pixmap once via XCopyArea so glamor allocates the backing BO. */
        int copy_rc = x11->XCopyArea(dpy, root, pm, dri3->gc, src_x, src_y,
                                     (unsigned int)w, (unsigned int)h, 0, 0);
        int sync_rc = x11->XSync(dpy, 0);
        if (copy_rc == 0 || sync_rc == 0 || tr_x11_error_count() != err_before) {
            goto fail;
        }

        xcb_generic_error_t *berr = NULL;
        xcb_dri3_buffers_from_pixmap_cookie_t bck =
            x11->xcb_dri3_buffers_from_pixmap(conn, (xcb_pixmap_t)pm);
        xcb_dri3_buffers_from_pixmap_reply_t *rep =
            x11->xcb_dri3_buffers_from_pixmap_reply(conn, bck, &berr);
        if (!rep || berr) {
            free(berr);
            free(rep);
            goto fail;
        }

        uint8_t nfd = rep->nfd;
        uint32_t *strides = x11->xcb_dri3_buffers_from_pixmap_strides(rep);
        uint32_t *offsets = x11->xcb_dri3_buffers_from_pixmap_offsets(rep);
        int *fds = x11->xcb_dri3_buffers_from_pixmap_reply_fds(conn, rep);
        uint64_t plane_bytes = (nfd == 1 && strides) ? (uint64_t)strides[0] * (uint64_t)h : 0;
        bool ok = (nfd == 1 && strides && offsets && fds &&
                   rep->width == (uint32_t)w &&
                   rep->height == (uint32_t)h &&
                   offsets[0] == 0 &&
                   strides[0] <= (uint32_t)INT_MAX &&
                   (uint64_t)strides[0] >= (uint64_t)w * 4ULL &&
                   plane_bytes <= (uint64_t)UINT32_MAX &&
                   (rep->depth == 24 || rep->depth == 32) &&
                   rep->bpp == 32 &&
                   fds[0] >= 0);
        if (ok) {
            off_t fd_sz = lseek(fds[0], 0, SEEK_END);
            if (fd_sz > 0 && plane_bytes > (uint64_t)fd_sz) {
                ok = false;
            }
        }
        if (ok && fcntl(fds[0], F_SETFD, FD_CLOEXEC) != 0) {
            ok = false;
        }
        if (!ok) {
            if (fds) {
                for (uint8_t j = 0; j < nfd; j++) {
                    if (fds[j] >= 0) {
                        close(fds[j]);
                    }
                }
            }
            free(rep);
            goto fail;
        }

        s->dmabuf_fd = fds[0];
        uint64_t id = atomic_fetch_add(&g_next_dmabuf_id, 1);
        if (id == 0) {
            id = atomic_fetch_add(&g_next_dmabuf_id, 1);
        }
        s->dmabuf_id = id;
        s->width = (uint32_t)w;
        s->height = (uint32_t)h;
        s->stride = strides[0];
        s->drm_format = TR_DRM_FORMAT_XRGB8888;
        s->drm_modifier = rep->modifier;
        free(rep);

        if (dri3->has_xrender) {
            Picture pic = x11->XRenderCreatePicture(dpy, pm, vis_fmt, 0, NULL);
            if (pic != TR_X11_NONE) {
                s->pic = pic;
            } else {
                dri3->has_xrender = false;
                for (int j = 0; j < i; j++) {
                    if (dri3->slots[j].pic != TR_X11_NONE) {
                        x11->XRenderFreePicture(dpy, dri3->slots[j].pic);
                        dri3->slots[j].pic = TR_X11_NONE;
                    }
                }
            }
        }
    }
    return true;

fail:
    dri3_destroy(x11, dpy, dri3);
    return false;
}

static void dri3_composite_cursor(const tr_x11_libs_t *x11, Display *dpy,
                                  x11_dri3_t *dri3, x11_dri3_slot_t *slot,
                                  const tr_display_t *target) {
    if (!dri3->has_xrender || slot->pic == TR_X11_NONE ||
        !x11->XFixesGetCursorImage || !x11->XCreateImage || !x11->XPutImage ||
        !x11->XFree) {
        return;
    }
    XFixesCursorImage *cur = x11->XFixesGetCursorImage(dpy);
    if (!cur || !cur->pixels || cur->width == 0 || cur->height == 0) {
        if (cur) x11->XFree(cur);
        return;
    }

    int64_t ox = (int64_t)cur->x - (int64_t)target->x - (int64_t)cur->xhot;
    int64_t oy = (int64_t)cur->y - (int64_t)target->y - (int64_t)cur->yhot;
    int64_t x1 = ox > 0 ? ox : 0;
    int64_t y1 = oy > 0 ? oy : 0;
    int64_t x2 = ox + (int64_t)cur->width;
    int64_t y2 = oy + (int64_t)cur->height;
    if (x2 > (int64_t)target->width) x2 = (int64_t)target->width;
    if (y2 > (int64_t)target->height) y2 = (int64_t)target->height;
    if (x2 <= x1 || y2 <= y1) {
        x11->XFree(cur);
        return;
    }

    uint32_t cw = cur->width;
    uint32_t ch = cur->height;
    if (cw > 512u || ch > 512u) {
        x11->XFree(cur);
        return;
    }
    if (!dri3->cur_valid || dri3->cur_serial != cur->cursor_serial ||
        dri3->cur_w != cw || dri3->cur_h != ch) {
        dri3_cursor_destroy(x11, dpy, dri3);
        size_t bytes = (size_t)cw * (size_t)ch * 4u;
        uint8_t *buf = (uint8_t *)malloc(bytes);
        if (!buf) {
            x11->XFree(cur);
            return;
        }
        size_t npx = (size_t)cw * (size_t)ch;
        for (size_t i = 0; i < npx; i++) {
            uint32_t px = (uint32_t)cur->pixels[i];
            buf[i * 4u + 0] = (uint8_t)(px & 0xFFu);
            buf[i * 4u + 1] = (uint8_t)((px >> 8) & 0xFFu);
            buf[i * 4u + 2] = (uint8_t)((px >> 16) & 0xFFu);
            buf[i * 4u + 3] = (uint8_t)((px >> 24) & 0xFFu);
        }

        uint64_t cur_err_before = tr_x11_error_count();
        Pixmap pm = x11->XCreatePixmap(dpy, slot->pixmap, cw, ch, 32);
        if (pm == TR_X11_NONE) {
            free(buf);
            x11->XFree(cur);
            return;
        }
        dri3->cur_pixmap = pm;

        Picture pic = x11->XRenderCreatePicture(dpy, pm, dri3->argb_fmt, 0, NULL);
        if (pic == TR_X11_NONE) {
            free(buf);
            dri3_cursor_destroy(x11, dpy, dri3);
            dri3->has_xrender = false;
            x11->XFree(cur);
            return;
        }
        dri3->cur_pic = pic;

        GC cur_gc = x11->XCreateGC(dpy, pm, 0, NULL);
        if (!cur_gc) {
            free(buf);
            dri3_cursor_destroy(x11, dpy, dri3);
            dri3->has_xrender = false;
            x11->XFree(cur);
            return;
        }

        XImage *img = x11->XCreateImage(dpy, NULL, 32, TR_X11_ZPIXMAP, 0,
                                        (char *)buf, cw, ch, 32, (int)(cw * 4u));
        if (!img) {
            x11->XFreeGC(dpy, cur_gc);
            free(buf);
            dri3_cursor_destroy(x11, dpy, dri3);
            dri3->has_xrender = false;
            x11->XFree(cur);
            return;
        }
        (void)x11->XPutImage(dpy, pm, cur_gc, img, 0, 0, 0, 0, cw, ch);
        img->data = NULL;
        if (img->f.destroy_image) {
            img->f.destroy_image(img);
        } else if (x11->XDestroyImage) {
            x11->XDestroyImage(img);
        }
        free(buf);
        x11->XFreeGC(dpy, cur_gc);

        /* Isolate depth-32 cursor X errors so they never tear down the DRI3 pool. */
        int cur_sync_rc = x11->XSync(dpy, 0);
        if (cur_sync_rc == 0 || tr_x11_error_count() != cur_err_before) {
            dri3_cursor_destroy(x11, dpy, dri3);
            dri3->has_xrender = false;
            x11->XFree(cur);
            return;
        }

        dri3->cur_serial = cur->cursor_serial;
        dri3->cur_w = cw;
        dri3->cur_h = ch;
        dri3->cur_valid = true;
    }

    uint64_t comp_err_before = tr_x11_error_count();
    x11->XRenderComposite(dpy, TR_X11_PICT_OP_OVER,
                          dri3->cur_pic, TR_X11_NONE, slot->pic,
                          (int)(x1 - ox), (int)(y1 - oy), 0, 0,
                          (int)x1, (int)y1,
                          (unsigned int)(x2 - x1), (unsigned int)(y2 - y1));
    int comp_sync_rc = x11->XSync(dpy, 0);
    if (comp_sync_rc == 0 || tr_x11_error_count() != comp_err_before) {
        dri3_cursor_destroy(x11, dpy, dri3);
    }
    x11->XFree(cur);
}

static void emit_slot(tr_capture_x11_t *cap, int slot_idx, bool is_dmabuf,
                      bool is_settle, int64_t pts_us) {
    if (!cap->on_frame || slot_idx < 0 || slot_idx >= TR_X11_BUF_SLOTS) {
        return;
    }
    tr_frame_t f;
    memset(&f, 0, sizeof(f));
    if (is_dmabuf) {
        x11_dri3_slot_t *ds = &cap->dri3.slots[slot_idx];
        if (ds->dmabuf_fd < 0 || ds->dmabuf_id == 0) {
            return;
        }
        f.width = ds->width;
        f.height = ds->height;
        f.stride = ds->stride;
        f.drm_format = ds->drm_format;
        f.drm_modifier = ds->drm_modifier;
        f.dmabuf_fd = ds->dmabuf_fd;
        f.dmabuf_id = ds->dmabuf_id;
        f.shm_data = NULL;
        f.shm_size = 0;
        f.pts_us = pts_us;
        f.is_dmabuf = true;
        f.is_settle = is_settle;
        f.y_invert = false;
    } else {
        x11_slot_t *slot = &cap->slots[slot_idx];
        if (!slot->data || slot->size == 0) {
            return;
        }
        f.width = slot->width;
        f.height = slot->height;
        f.stride = slot->stride;
        f.drm_format = TR_DRM_FORMAT_XRGB8888;
        f.dmabuf_fd = -1;
        f.shm_data = slot->data;
        f.shm_size = slot->size;
        f.pts_us = pts_us;
        f.is_dmabuf = false;
        f.is_settle = is_settle;
        f.y_invert = false;
    }
    cap->on_frame(&f, cap->userdata);
}

static void wait_worker_idle(tr_capture_x11_t *cap) {
    pthread_mutex_lock(&cap->mb_mu);
    cap->mb_has_frame = false;
    cap->mb_has_new = false;
    cap->mb_idx = -1;
    cap->mb_is_dmabuf = false;
    while (cap->worker_idx >= 0 && !cap->mb_stop) {
        pthread_cond_wait(&cap->mb_cv, &cap->mb_mu);
    }
    pthread_mutex_unlock(&cap->mb_mu);
}

static void *worker_main(void *arg) {
    tr_capture_x11_t *cap = (tr_capture_x11_t *)arg;
    pthread_mutex_lock(&cap->mb_mu);
    for (;;) {
        while (!cap->mb_stop && !cap->mb_has_new) {
            pthread_cond_wait(&cap->mb_cv, &cap->mb_mu);
        }
        if (cap->mb_stop) {
            break;
        }
        int idx = cap->mb_idx;
        bool is_dmabuf = cap->mb_is_dmabuf;
        bool is_settle = cap->mb_is_settle;
        int64_t pts_us = cap->mb_pts_us;
        cap->mb_has_new = false;
        cap->worker_idx = idx;
        pthread_mutex_unlock(&cap->mb_mu);

        emit_slot(cap, idx, is_dmabuf, is_settle, pts_us);

        pthread_mutex_lock(&cap->mb_mu);
        cap->worker_idx = -1;
        pthread_cond_broadcast(&cap->mb_cv);
    }
    cap->worker_idx = -1;
    pthread_mutex_unlock(&cap->mb_mu);
    return NULL;
}

static void stop_worker(tr_capture_x11_t *cap) {
    if (!cap->worker_started) {
        return;
    }
    pthread_mutex_lock(&cap->mb_mu);
    cap->mb_stop = true;
    pthread_cond_broadcast(&cap->mb_cv);
    pthread_mutex_unlock(&cap->mb_mu);
    pthread_join(cap->worker_thread, NULL);
    cap->worker_started = false;
}

static void *capture_thread_main(void *arg) {
    tr_capture_x11_t *cap = (tr_capture_x11_t *)arg;
    tr_x11_libs_t x11;
    bool owns_x11 = !cap->has_custom_libs;
    if (owns_x11) {
        if (!tr_x11_load(&x11)) {
            atomic_store(&cap->active, false);
            return NULL;
        }
    } else {
        x11 = cap->custom_libs;
    }
    tr_x11_install_error_handler(&x11);

    Display *dpy = x11.XOpenDisplay(NULL);
    if (!dpy) {
        if (owns_x11) tr_x11_unload(&x11);
        atomic_store(&cap->active, false);
        return NULL;
    }

    int scr = x11.XDefaultScreen(dpy);
    Window root = x11.XRootWindow(dpy, scr);
    tr_display_t disps[TR_X11_MAX_OUTPUTS];
    int ndisps = tr_capture_x11_list_displays_on_dpy(&x11, dpy, disps, TR_X11_MAX_OUTPUTS);
    int sel = tr_x11_select_display(disps, ndisps, cap->display_id);
    if (sel < 0) {
        x11.XCloseDisplay(dpy);
        if (owns_x11) tr_x11_unload(&x11);
        atomic_store(&cap->active, false);
        return NULL;
    }

    tr_display_t target = disps[sel];
    bool use_xfixes = false;
    int xf_ev = 0, xf_err = 0;
    if (x11.has_xfixes && x11.XFixesQueryExtension &&
        x11.XFixesQueryExtension(dpy, &xf_ev, &xf_err)) {
        use_xfixes = true;
    }

    x11_shm_t shm;
    memset(&shm, 0, sizeof(shm));
    shm.seg.shmid = -1;
    for (int i = 0; i < TR_X11_BUF_SLOTS; i++) {
        cap->dri3.slots[i].dmabuf_fd = -1;
    }
    bool use_dri3 = !atomic_load(&cap->dmabuf_disabled) &&
                    !atomic_load(&cap->force_xgetimage) &&
                    dri3_init(&x11, dpy, scr, root, target.x, target.y,
                              target.width, target.height, &cap->dri3);
    bool use_shm = !use_dri3 &&
                   !atomic_load(&cap->force_xgetimage) &&
                   shm_init(&x11, dpy, scr, target.width, target.height, &shm);

    pthread_mutex_lock(&cap->mb_mu);
    cap->mb_stop = false;
    cap->mb_has_frame = false;
    cap->mb_has_new = false;
    cap->mb_is_dmabuf = false;
    cap->mb_is_settle = false;
    cap->mb_idx = -1;
    cap->worker_idx = -1;
    cap->mb_pts_us = 0;
    pthread_mutex_unlock(&cap->mb_mu);

    if (pthread_create(&cap->worker_thread, NULL, worker_main, cap) != 0) {
        dri3_destroy(&x11, dpy, &cap->dri3);
        shm_destroy(&x11, dpy, &shm);
        x11.XCloseDisplay(dpy);
        if (owns_x11) tr_x11_unload(&x11);
        atomic_store(&cap->active, false);
        return NULL;
    }
    cap->worker_started = true;

    int fps = cap->target_fps > 0 ? cap->target_fps : 60;
    int64_t interval_us = 1000000LL / (int64_t)fps;
    int64_t next_cap_us = 0;
    int64_t last_emit_us = 0;
    int64_t last_reprobe_us = 0;
    int64_t last_err_log_us = 0;
    int fail_streak = 0;
    int geom_churn = 0;
    int settle_remaining = 0;
    bool has_any_frame = false;
    int cap_idx = 0;

    while (!atomic_load(&cap->stop_req)) {
        int64_t now = mono_us();
        /* Handle mode switches before next_cap_us so disable_dmabuf() never emits
         * a stale dmabuf settle frame at low target_fps. */
        if (use_dri3 && (atomic_load(&cap->dmabuf_disabled) ||
                         atomic_load(&cap->force_xgetimage))) {
            wait_worker_idle(cap);
            has_any_frame = false;
            settle_remaining = 0;
            dri3_destroy(&x11, dpy, &cap->dri3);
            use_dri3 = false;
            if (!atomic_load(&cap->force_xgetimage)) {
                use_shm = shm_init(&x11, dpy, scr, target.width, target.height, &shm);
            }
            next_cap_us = now;
        }
        if (use_shm && atomic_load(&cap->force_xgetimage)) {
            shm_destroy(&x11, dpy, &shm);
            use_shm = false;
        }
        if (now >= next_cap_us) {
            bool got = false;
            bool unsupported_fmt = false;
            bool geom_rebuilt = false;

            if (use_dri3) {
                x11_dri3_slot_t *ds = &cap->dri3.slots[cap_idx];
                uint64_t err_before = tr_x11_error_count();
                int copy_rc = x11.XCopyArea(dpy, root, ds->pixmap, cap->dri3.gc,
                                            target.x, target.y,
                                            (unsigned int)target.width,
                                            (unsigned int)target.height, 0, 0);
                int sync_rc = x11.XSync(dpy, 0);
                if (copy_rc != 0 && sync_rc != 0 && tr_x11_error_count() == err_before) {
                    if (atomic_load(&cap->show_cursor) && use_xfixes &&
                        cap->dri3.has_xrender) {
                        dri3_composite_cursor(&x11, dpy, &cap->dri3, ds, &target);
                    }
                    got = true;
                } else {
                    bool changed = false;
                    wait_worker_idle(cap);
                    has_any_frame = false;
                    dri3_destroy(&x11, dpy, &cap->dri3);
                    use_dri3 = false;
                    if (reprobe_display_target(&x11, dpy, cap->display_id, &target, &changed) &&
                        changed) {
                        geom_churn++;
                        if (geom_churn <= 2 || now - last_err_log_us >= 5000000LL) {
                            fprintf(stderr, "[capture-x11] display geometry changed to %dx%d+%d+%d\n",
                                    target.width, target.height, target.x, target.y);
                            last_err_log_us = now;
                        }
                        if (!atomic_load(&cap->dmabuf_disabled) &&
                            !atomic_load(&cap->force_xgetimage)) {
                            use_dri3 = dri3_init(&x11, dpy, scr, root, target.x, target.y,
                                                 target.width, target.height, &cap->dri3);
                        }
                        if (!use_dri3 && !atomic_load(&cap->force_xgetimage)) {
                            use_shm = shm_init(&x11, dpy, scr, target.width, target.height, &shm);
                        }
                        last_reprobe_us = 0;
                        fail_streak = 0;
                        if (geom_churn <= 1) {
                            next_cap_us = now;
                            geom_rebuilt = true;
                        } else {
                            int mult = geom_churn - 1;
                            if (mult > 10) mult = 10;
                            next_cap_us = now + (int64_t)mult * 50000LL;
                        }
                    } else if (!atomic_load(&cap->force_xgetimage)) {
                        use_shm = shm_init(&x11, dpy, scr, target.width, target.height, &shm);
                        if (use_shm) {
                            geom_rebuilt = true;
                        }
                    }
                }
            }
            if (geom_rebuilt) {
                continue;
            }
            if (!got && use_shm) {
                uint64_t err_before = tr_x11_error_count();
                Bool ok = x11.XShmGetImage(dpy, root, shm.img, target.x, target.y, TR_X11_ALL_PLANES);
                if (ok && tr_x11_error_count() == err_before) {
                    slot_copy_rc_t rc = slot_copy_image(&cap->slots[cap_idx], shm.img);
                    got = (rc == SLOT_COPY_OK);
                    if (rc == SLOT_COPY_UNSUPPORTED_FMT) {
                        log_unsupported_image("XShm", shm.img);
                        unsupported_fmt = true;
                    }
                } else {
                    bool changed = false;
                    shm_destroy(&x11, dpy, &shm);
                    use_shm = false;
                    if (reprobe_display_target(&x11, dpy, cap->display_id, &target, &changed) &&
                        changed) {
                        geom_churn++;
                        if (geom_churn <= 2 || now - last_err_log_us >= 5000000LL) {
                            fprintf(stderr, "[capture-x11] display geometry changed to %dx%d+%d+%d\n",
                                    target.width, target.height, target.x, target.y);
                            last_err_log_us = now;
                        }
                        use_shm = !atomic_load(&cap->force_xgetimage) &&
                                  shm_init(&x11, dpy, scr, target.width, target.height, &shm);
                        last_reprobe_us = 0;
                        fail_streak = 0;
                        if (geom_churn <= 1) {
                            next_cap_us = now;
                            geom_rebuilt = true;
                        } else {
                            int mult = geom_churn - 1;
                            if (mult > 10) mult = 10;
                            next_cap_us = now + (int64_t)mult * 50000LL;
                        }
                    }
                }
            }
            if (geom_rebuilt) {
                continue;
            }
            if (!got && !unsupported_fmt && !use_dri3 && !use_shm && next_cap_us <= now) {
                XImage *img = x11.XGetImage(dpy, root, target.x, target.y,
                                            (unsigned int)target.width, (unsigned int)target.height,
                                            TR_X11_ALL_PLANES, TR_X11_ZPIXMAP);
                if (img) {
                    slot_copy_rc_t rc = slot_copy_image(&cap->slots[cap_idx], img);
                    got = (rc == SLOT_COPY_OK);
                    if (rc == SLOT_COPY_UNSUPPORTED_FMT) {
                        log_unsupported_image("XGetImage", img);
                        unsupported_fmt = true;
                    }
                    if (img->f.destroy_image) {
                        img->f.destroy_image(img);
                    } else if (x11.XDestroyImage) {
                        x11.XDestroyImage(img);
                    }
                }
            }

            if (unsupported_fmt) {
                fprintf(stderr, "[capture-x11] stopping capture due to unsupported pixel format\n");
                atomic_store(&cap->active, false);
                break;
            }

            if (got) {
                fail_streak = 0;
                geom_churn = 0;
                last_reprobe_us = 0;
                if (!use_dri3 && atomic_load(&cap->show_cursor) && use_xfixes) {
                    XFixesCursorImage *cur = x11.XFixesGetCursorImage(dpy);
                    if (cur && cur->pixels) {
                        x11_slot_t *s = &cap->slots[cap_idx];
                        tr_x11_composite_cursor_argb(
                            s->data, s->width, s->height, s->stride,
                            cur->pixels, cur->width, cur->height,
                            (int32_t)cur->x - target.x,
                            (int32_t)cur->y - target.y,
                            (int32_t)cur->xhot, (int32_t)cur->yhot);
                    }
                    if (cur) x11.XFree(cur);
                }

                int64_t t_ready = mono_us();
                pthread_mutex_lock(&cap->mb_mu);
                cap->mb_idx = cap_idx;
                cap->mb_pts_us = t_ready;
                cap->mb_has_frame = true;
                cap->mb_has_new = true;
                cap->mb_is_dmabuf = use_dri3;
                cap->mb_is_settle = false;
                int next_idx = cap_idx;
                for (int i = 0; i < TR_X11_BUF_SLOTS; i++) {
                    if (i != cap->mb_idx && i != cap->worker_idx) {
                        next_idx = i;
                        break;
                    }
                }
                cap_idx = next_idx;
                pthread_cond_signal(&cap->mb_cv);
                pthread_mutex_unlock(&cap->mb_mu);

                has_any_frame = true;
                last_emit_us = t_ready;
                settle_remaining = TR_X11_SETTLE_STEPS;
                if (next_cap_us > 0 && t_ready - next_cap_us < interval_us) {
                    next_cap_us += interval_us;
                } else {
                    next_cap_us = t_ready + interval_us;
                }
            } else {
                fail_streak++;
                if (last_err_log_us == 0 || now - last_err_log_us >= 5000000LL) {
                    fprintf(stderr,
                            "[capture-x11] frame capture failed (%d consecutive) on %dx%d+%d+%d\n",
                            fail_streak, target.width, target.height, target.x, target.y);
                    last_err_log_us = now;
                }
                if (next_cap_us > now) {
                    /* Already backed off after oscillating geometry reprobe. */
                } else if (last_reprobe_us == 0 || now - last_reprobe_us >= 500000LL) {
                    bool changed = false;
                    last_reprobe_us = now;
                    if (reprobe_display_target(&x11, dpy, cap->display_id, &target, &changed) &&
                        changed) {
                        geom_churn++;
                        if (geom_churn <= 2 || now - last_err_log_us >= 5000000LL) {
                            fprintf(stderr, "[capture-x11] display geometry changed to %dx%d+%d+%d\n",
                                    target.width, target.height, target.x, target.y);
                            last_err_log_us = now;
                        }
                        if (use_dri3) {
                            wait_worker_idle(cap);
                            has_any_frame = false;
                            dri3_destroy(&x11, dpy, &cap->dri3);
                            use_dri3 = false;
                        }
                        shm_destroy(&x11, dpy, &shm);
                        use_shm = false;
                        if (!atomic_load(&cap->dmabuf_disabled) &&
                            !atomic_load(&cap->force_xgetimage)) {
                            use_dri3 = dri3_init(&x11, dpy, scr, root, target.x, target.y,
                                                 target.width, target.height, &cap->dri3);
                        }
                        if (!use_dri3 && !atomic_load(&cap->force_xgetimage)) {
                            use_shm = shm_init(&x11, dpy, scr, target.width, target.height, &shm);
                        }
                        fail_streak = 0;
                        last_reprobe_us = 0;
                        if (geom_churn <= 1) {
                            next_cap_us = now;
                            continue;
                        }
                        int mult = geom_churn - 1;
                        if (mult > 10) mult = 10;
                        next_cap_us = now + (int64_t)mult * 50000LL;
                    } else {
                        next_cap_us = mono_us() + 50000LL;
                    }
                } else {
                    next_cap_us = mono_us() + 50000LL;
                }
            }
        }

        int64_t t_now = mono_us();
        if (settle_remaining > 0 && has_any_frame) {
            int sidx = TR_X11_SETTLE_STEPS - settle_remaining;
            if (sidx < 0) sidx = 0;
            if (sidx >= TR_X11_SETTLE_STEPS) sidx = TR_X11_SETTLE_STEPS - 1;
            if (t_now >= last_emit_us + (int64_t)k_settle_intervals_ms[sidx] * 1000LL) {
                pthread_mutex_lock(&cap->mb_mu);
                if (cap->mb_has_frame && !cap->mb_has_new && cap->worker_idx < 0) {
                    cap->mb_is_settle = true;
                    cap->mb_pts_us = t_now;
                    cap->mb_has_new = true;
                    pthread_cond_signal(&cap->mb_cv);
                }
                pthread_mutex_unlock(&cap->mb_mu);
                settle_remaining--;
                last_emit_us = t_now;
            }
        }

        int64_t wake_at = next_cap_us;
        if (settle_remaining > 0 && has_any_frame) {
            int sidx = TR_X11_SETTLE_STEPS - settle_remaining;
            if (sidx < 0) sidx = 0;
            if (sidx >= TR_X11_SETTLE_STEPS) sidx = TR_X11_SETTLE_STEPS - 1;
            int64_t settle_due = last_emit_us + (int64_t)k_settle_intervals_ms[sidx] * 1000LL;
            if (settle_due < wake_at) wake_at = settle_due;
        }
        int timeout_ms = 0;
        if (wake_at > t_now) {
            int64_t dms = (wake_at - t_now + 999LL) / 1000LL;
            timeout_ms = dms > 250 ? 250 : (int)dms;
        }

        struct pollfd pfd = {.fd = cap->wake_fd, .events = POLLIN, .revents = 0};
        if (poll(&pfd, 1, timeout_ms) > 0 && (pfd.revents & POLLIN)) {
            uint64_t v = 0;
            if (read(cap->wake_fd, &v, sizeof(v)) < 0) {
                /* ignore spurious wake */
            }
        }

        if (atomic_exchange(&cap->settle_req, false)) {
            settle_remaining = TR_X11_SETTLE_STEPS;
            last_emit_us = mono_us() - (int64_t)k_settle_intervals_ms[0] * 1000LL;
        }
    }

    stop_worker(cap);
    dri3_destroy(&x11, dpy, &cap->dri3);
    shm_destroy(&x11, dpy, &shm);
    x11.XCloseDisplay(dpy);
    if (owns_x11) tr_x11_unload(&x11);
    atomic_store(&cap->active, false);
    return NULL;
}

static void wake_thread(tr_capture_x11_t *cap) {
    if (cap && cap->wake_fd >= 0) {
        uint64_t one = 1;
        if (write(cap->wake_fd, &one, sizeof(one)) < 0) {
            /* best effort wakeup */
        }
    }
}

tr_capture_x11_t *tr_capture_x11_create(const char *display_id, int target_fps,
                                        tr_frame_cb on_frame, void *userdata) {
    if (!on_frame) {
        return NULL;
    }
    tr_capture_x11_t *cap = (tr_capture_x11_t *)calloc(1, sizeof(*cap));
    if (!cap) {
        return NULL;
    }
    for (int i = 0; i < TR_X11_BUF_SLOTS; i++) {
        cap->dri3.slots[i].dmabuf_fd = -1;
    }
    cap->mb_idx = -1;
    cap->worker_idx = -1;
    pthread_mutex_init(&cap->mb_mu, NULL);
    pthread_cond_init(&cap->mb_cv, NULL);
    cap->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (cap->wake_fd < 0) {
        pthread_cond_destroy(&cap->mb_cv);
        pthread_mutex_destroy(&cap->mb_mu);
        free(cap);
        return NULL;
    }
    if (display_id && display_id[0] != '\0') {
        snprintf(cap->display_id, sizeof(cap->display_id), "%s", display_id);
    }
    cap->target_fps = target_fps > 0 ? target_fps : 60;
    cap->on_frame = on_frame;
    cap->userdata = userdata;
    atomic_init(&cap->active, false);
    atomic_init(&cap->stop_req, false);
    atomic_init(&cap->settle_req, false);
    atomic_init(&cap->show_cursor, false);
    atomic_init(&cap->dmabuf_disabled, false);
    atomic_init(&cap->force_xgetimage, false);
    return cap;
}

int tr_capture_x11_start_with_libs(tr_capture_x11_t *cap, const tr_x11_libs_t *libs) {
    if (!cap || cap->started) {
        return -1;
    }
    if (libs) {
        cap->custom_libs = *libs;
        cap->has_custom_libs = true;
    } else {
        memset(&cap->custom_libs, 0, sizeof(cap->custom_libs));
        cap->has_custom_libs = false;
        tr_capture_x11_wake_dpms();
    }
    atomic_store(&cap->stop_req, false);
    atomic_store(&cap->active, true);
    if (pthread_create(&cap->thread, NULL, capture_thread_main, cap) != 0) {
        cap->has_custom_libs = false;
        atomic_store(&cap->active, false);
        return -1;
    }
    cap->started = true;
    return 0;
}

int tr_capture_x11_start(tr_capture_x11_t *cap) {
    return tr_capture_x11_start_with_libs(cap, NULL);
}

void tr_capture_x11_stop(tr_capture_x11_t *cap) {
    if (!cap || !cap->started) {
        return;
    }
    atomic_store(&cap->stop_req, true);
    atomic_store(&cap->active, false);
    wake_thread(cap);
    pthread_join(cap->thread, NULL);
    cap->started = false;
}

void tr_capture_x11_set_show_cursor(tr_capture_x11_t *cap, bool show) {
    if (!cap) return;
    atomic_store(&cap->show_cursor, show);
    wake_thread(cap);
}

void tr_capture_x11_disable_dmabuf(tr_capture_x11_t *cap) {
    if (!cap) return;
    atomic_store(&cap->dmabuf_disabled, true);
    wake_thread(cap);
}

void tr_capture_x11_request_settle(tr_capture_x11_t *cap) {
    if (!cap) return;
    atomic_store(&cap->settle_req, true);
    wake_thread(cap);
}

void tr_capture_x11_force_xgetimage(tr_capture_x11_t *cap, bool force) {
    if (!cap) return;
    atomic_store(&cap->force_xgetimage, force);
    wake_thread(cap);
}

void tr_capture_x11_destroy(tr_capture_x11_t *cap) {
    if (!cap) {
        return;
    }
    tr_capture_x11_stop(cap);
    for (int i = 0; i < TR_X11_BUF_SLOTS; i++) {
        free(cap->slots[i].data);
        cap->slots[i].data = NULL;
        cap->slots[i].cap = 0;
        cap->slots[i].size = 0;
    }
    if (cap->wake_fd >= 0) {
        close(cap->wake_fd);
        cap->wake_fd = -1;
    }
    pthread_cond_destroy(&cap->mb_cv);
    pthread_mutex_destroy(&cap->mb_mu);
    free(cap);
}
