#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "capture/tr_capture_x11.h"
#include "util/tr_x11_abi.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TR_FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define TR_DRM_FORMAT_XRGB8888 TR_FOURCC('X', 'R', '2', '4')

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void test_x11_abi_load_unload(void) {
    tr_x11_libs_t x11;
    CHECK(!tr_x11_load(NULL));
    tr_x11_unload(NULL);

    CHECK(tr_x11_load(&x11));
    CHECK(x11.x11_so != NULL);
    CHECK(x11.XInitThreads != NULL);
    CHECK(x11.XOpenDisplay != NULL);
    CHECK(x11.XCloseDisplay != NULL);
    CHECK(x11.XConnectionNumber != NULL);
    CHECK(x11.XDefaultScreen != NULL);
    CHECK(x11.XRootWindow != NULL);
    CHECK(x11.XDefaultRootWindow != NULL);
    CHECK(x11.XDisplayWidth != NULL);
    CHECK(x11.XDisplayHeight != NULL);
    CHECK(x11.XDefaultDepth != NULL);
    CHECK(x11.XDefaultVisual != NULL);
    CHECK(x11.XDefaultColormap != NULL);
    CHECK(x11.XFlush != NULL);
    CHECK(x11.XSync != NULL);
    CHECK(x11.XPending != NULL);
    CHECK(x11.XEventsQueued != NULL);
    CHECK(x11.XNextEvent != NULL);
    CHECK(x11.XSetErrorHandler != NULL);
    CHECK(x11.XFree != NULL);
    CHECK(x11.XResetScreenSaver != NULL);
    CHECK(x11.XForceScreenSaver != NULL);

    CHECK(x11.XInternAtom != NULL);
    CHECK(x11.XInternAtoms != NULL);
    CHECK(x11.XGetAtomName != NULL);
    CHECK(x11.XGetWindowProperty != NULL);
    CHECK(x11.XChangeProperty != NULL);
    CHECK(x11.XDeleteProperty != NULL);
    CHECK(x11.XGetSelectionOwner != NULL);
    CHECK(x11.XConvertSelection != NULL);
    CHECK(x11.XGetTextProperty != NULL);
    CHECK(x11.XFreeStringList != NULL);
    CHECK(x11.XGetWMName != NULL);
    CHECK(x11.XGetClassHint != NULL);
    CHECK(x11.XAllocClassHint != NULL);
    CHECK(x11.XSetClassHint != NULL);
    CHECK(x11.XAllocSizeHints != NULL);
    CHECK(x11.XSetWMNormalHints != NULL);
    CHECK(x11.XSetWMProtocols != NULL);
    CHECK(x11.XStoreName != NULL);

    CHECK(x11.XGetWindowAttributes != NULL);
    CHECK(x11.XTranslateCoordinates != NULL);
    CHECK(x11.XQueryPointer != NULL);
    CHECK(x11.XQueryTree != NULL);
    CHECK(x11.XCreateWindow != NULL);
    CHECK(x11.XCreateSimpleWindow != NULL);
    CHECK(x11.XDestroyWindow != NULL);
    CHECK(x11.XMapWindow != NULL);
    CHECK(x11.XUnmapWindow != NULL);
    CHECK(x11.XSelectInput != NULL);
    CHECK(x11.XSendEvent != NULL);
    CHECK(x11.XRaiseWindow != NULL);
    CHECK(x11.XMoveResizeWindow != NULL);
    CHECK(x11.XResizeWindow != NULL);
    CHECK(x11.XDefineCursor != NULL);
    CHECK(x11.XCreateFontCursor != NULL);
    CHECK(x11.XFreeCursor != NULL);
    CHECK(x11.XCreateGC != NULL);
    CHECK(x11.XFreeGC != NULL);

    CHECK(x11.XGetImage != NULL);
    CHECK(x11.XCreateImage != NULL);
    CHECK(x11.XInitImage != NULL);
    CHECK(x11.XPutImage != NULL);
    CHECK(x11.XDestroyImage != NULL);

    CHECK(x11.XKeysymToKeycode != NULL);
    CHECK(x11.XLookupKeysym != NULL);
    CHECK(x11.XLookupString != NULL);
    CHECK(x11.XStringToKeysym != NULL);
    CHECK(x11.XKeysymToString != NULL);
    CHECK(x11.XDisplayKeycodes != NULL);
    CHECK(x11.XGetKeyboardMapping != NULL);
    CHECK(x11.XQueryKeymap != NULL);
    CHECK(x11.XRefreshKeyboardMapping != NULL);
    CHECK(x11.XGetModifierMapping != NULL);
    CHECK(x11.XFreeModifiermap != NULL);

    CHECK(x11.has_shm);
    CHECK(x11.XShmQueryExtension != NULL);
    CHECK(x11.XShmAttach != NULL);
    CHECK(x11.XShmDetach != NULL);
    CHECK(x11.XShmCreateImage != NULL);
    CHECK(x11.XShmGetImage != NULL);
    CHECK(x11.XShmPutImage != NULL);

    CHECK(x11.has_dpms);
    CHECK(x11.DPMSQueryExtension != NULL);
    CHECK(x11.DPMSCapable != NULL);
    CHECK(x11.DPMSInfo != NULL);
    CHECK(x11.DPMSForceLevel != NULL);

    CHECK(x11.has_xfixes);
    CHECK(x11.XFixesQueryExtension != NULL);
    CHECK(x11.XFixesGetCursorImage != NULL);

    CHECK(x11.has_xrandr);
    CHECK(x11.XRRGetScreenResourcesCurrent != NULL);
    CHECK(x11.XRRGetOutputInfo != NULL);
    CHECK(x11.XRRGetCrtcInfo != NULL);
    CHECK(x11.XRRGetOutputPrimary != NULL);

    CHECK(x11.has_xtst);
    CHECK(x11.XTestQueryExtension != NULL);
    CHECK(x11.XTestFakeKeyEvent != NULL);
    CHECK(x11.XTestFakeButtonEvent != NULL);
    CHECK(x11.XTestFakeMotionEvent != NULL);

    tr_x11_install_error_handler(&x11);
    tr_x11_install_error_handler(&x11);
    (void)tr_x11_error_count();
    (void)tr_x11_last_error_code();

    tr_x11_unload(&x11);
    CHECK(x11.x11_so == NULL);
    CHECK(!x11.has_shm && !x11.has_dpms && !x11.has_xfixes && !x11.has_xrandr && !x11.has_xtst);
    CHECK(x11.XOpenDisplay == NULL);
    tr_x11_unload(&x11);
}

static void test_clip_rect_to_root(void) {
    tr_x11_rect_t out = {0};

    /* Xvfb 26.1.0-4 case: CRTC 1280x1024+0+0 vs root 1280x720 -> 1280x720+0+0 */
    tr_x11_rect_t xvfb = {0, 0, 1280, 1024};
    CHECK(tr_x11_clip_rect_to_root(xvfb, 1280, 720, &out));
    CHECK(out.x == 0 && out.y == 0 && out.width == 1280 && out.height == 720);

    /* Partial negative origin */
    tr_x11_rect_t neg = {-100, -50, 400, 300};
    CHECK(tr_x11_clip_rect_to_root(neg, 1280, 720, &out));
    CHECK(out.x == 0 && out.y == 0 && out.width == 300 && out.height == 250);

    /* Partial right/bottom overflow */
    tr_x11_rect_t ov = {1000, 600, 500, 300};
    CHECK(tr_x11_clip_rect_to_root(ov, 1280, 720, &out));
    CHECK(out.x == 1000 && out.y == 600 && out.width == 280 && out.height == 120);

    /* Completely outside or degenerate */
    tr_x11_rect_t outside = {1280, 0, 640, 480};
    CHECK(!tr_x11_clip_rect_to_root(outside, 1280, 720, &out));
    CHECK(!tr_x11_clip_rect_to_root(xvfb, 0, 720, &out));
    CHECK(!tr_x11_clip_rect_to_root((tr_x11_rect_t){0, 0, 0, 100}, 1280, 720, &out));
    CHECK(!tr_x11_clip_rect_to_root(xvfb, 1280, 720, NULL));
}

static void test_select_display_and_norm_pos(void) {
    tr_display_t disps[2];
    memset(disps, 0, sizeof(disps));
    snprintf(disps[0].id, sizeof(disps[0].id), "HDMI-1");
    disps[0].x = 0; disps[0].y = 0; disps[0].width = 1920; disps[0].height = 1080;
    snprintf(disps[1].id, sizeof(disps[1].id), "DP-1");
    disps[1].x = 1920; disps[1].y = 100; disps[1].width = 1280; disps[1].height = 720;
    disps[1].primary = true;

    CHECK(tr_x11_select_display(NULL, 0, NULL) == -1);
    CHECK(tr_x11_select_display(disps, 0, "HDMI-1") == -1);
    CHECK(tr_x11_select_display(disps, 2, "HDMI-1") == 0);
    CHECK(tr_x11_select_display(disps, 2, "DP-1") == 1);
    CHECK(tr_x11_select_display(disps, 2, "MISSING") == 1);
    CHECK(tr_x11_select_display(disps, 2, NULL) == 1);
    disps[1].primary = false;
    CHECK(tr_x11_select_display(disps, 2, "") == 0);

    int ox = -1, oy = -1;
    tr_x11_norm_to_screen_pos(&disps[1], 0.0, 0.0, &ox, &oy);
    CHECK(ox == 1920 && oy == 100);
    tr_x11_norm_to_screen_pos(&disps[1], 1.0, 1.0, &ox, &oy);
    CHECK(ox == 1920 + 1279 && oy == 100 + 719);
    tr_x11_norm_to_screen_pos(&disps[1], -0.5, 2.0, &ox, &oy);
    CHECK(ox == 1920 && oy == 100 + 719);
    tr_x11_norm_to_screen_pos(&disps[1], NAN, NAN, &ox, &oy);
    CHECK(ox == 1920 + 640 && oy == 100 + 360);
}

static void test_composite_cursor_argb(void) {
    /* 4x4 BGRX framebuffer initialized to opaque blue (B=200, G=0, R=0, X=0) */
    uint8_t fb[4 * 4 * 4];
    for (int i = 0; i < 16; i++) {
        fb[i * 4 + 0] = 200;
        fb[i * 4 + 1] = 0;
        fb[i * 4 + 2] = 0;
        fb[i * 4 + 3] = 255;
    }

    /* 2x2 premultiplied ARGB cursor:
     * (0,0): opaque red      0xFFFF0000
     * (1,0): transparent     0x00000000
     * (0,1): ~50% green      0x80008000  (a=128, inv=127)
     * (1,1): opaque white    0xFFFFFFFF
     */
    unsigned long cur[4] = {
        0xFFFF0000UL, 0x00000000UL,
        0x80008000UL, 0xFFFFFFFFUL,
    };

    /* Place cursor so hotspot (1, 1) lands at (1, 1) -> top-left at (0, 0) */
    tr_x11_composite_cursor_argb(fb, 4, 4, 16, cur, 2, 2, 1, 1, 1, 1);

    /* (0,0) opaque red -> BGRX = (0, 0, 255, 255) */
    CHECK(fb[0] == 0 && fb[1] == 0 && fb[2] == 255 && fb[3] == 255);
    /* (1,0) transparent -> unchanged blue */
    CHECK(fb[4] == 200 && fb[5] == 0 && fb[6] == 0 && fb[7] == 255);
    /* (0,1) ~50% green over blue: B = 200*127/255 = 99, G = 128, R = 0 */
    int p01 = 16;
    CHECK(fb[p01 + 0] >= 98 && fb[p01 + 0] <= 100);
    CHECK(fb[p01 + 1] == 128 && fb[p01 + 2] == 0);
    /* (1,1) opaque white */
    int p11 = 20;
    CHECK(fb[p11 + 0] == 255 && fb[p11 + 1] == 255 && fb[p11 + 2] == 255);

    /* Clipping at negative and overflow edges must not crash or corrupt */
    tr_x11_composite_cursor_argb(fb, 4, 4, 16, cur, 2, 2, 0, 0, 1, 1);
    tr_x11_composite_cursor_argb(fb, 4, 4, 16, cur, 2, 2, 4, 4, 0, 0);
    tr_x11_composite_cursor_argb(NULL, 4, 4, 16, cur, 2, 2, 0, 0, 0, 0);
    tr_x11_composite_cursor_argb(fb, 4, 4, 16, NULL, 2, 2, 0, 0, 0, 0);
}

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int frames;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t drm_format;
    bool is_dmabuf;
    bool saw_target_pixel;
    uint8_t sample_b, sample_g, sample_r;
} cap_probe_t;

static void on_test_frame(const tr_frame_t *frame, void *userdata) {
    cap_probe_t *p = (cap_probe_t *)userdata;
    if (!frame || !frame->shm_data) return;
    pthread_mutex_lock(&p->mu);
    p->width = frame->width;
    p->height = frame->height;
    p->stride = frame->stride;
    p->drm_format = frame->drm_format;
    p->is_dmabuf = frame->is_dmabuf;
    if (frame->width >= 200 && frame->height >= 200 && frame->shm_size >= (size_t)frame->stride * frame->height) {
        const uint8_t *px = frame->shm_data + (size_t)180 * frame->stride + (size_t)180 * 4;
        p->sample_b = px[0];
        p->sample_g = px[1];
        p->sample_r = px[2];
        if (px[0] == 0x55 && px[1] == 0xAA && px[2] == 0x22) {
            p->saw_target_pixel = true;
        }
    }
    p->frames++;
    pthread_cond_broadcast(&p->cv);
    pthread_mutex_unlock(&p->mu);
}

static void run_capture_mode_test(bool force_xgetimage) {
    cap_probe_t probe;
    memset(&probe, 0, sizeof(probe));
    pthread_mutex_init(&probe.mu, NULL);
    pthread_cond_init(&probe.cv, NULL);

    tr_capture_x11_t *cap = tr_capture_x11_create(NULL, 30, on_test_frame, &probe);
    CHECK(cap != NULL);
    tr_capture_x11_force_xgetimage(cap, force_xgetimage);
    tr_capture_x11_set_show_cursor(cap, true);
    tr_capture_x11_disable_dmabuf(cap);
    CHECK(tr_capture_x11_start(cap) == 0);
    tr_capture_x11_request_settle(cap);

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 3;
    pthread_mutex_lock(&probe.mu);
    while (probe.frames < 2) {
        if (pthread_cond_timedwait(&probe.cv, &probe.mu, &ts) != 0) break;
    }
    pthread_mutex_unlock(&probe.mu);

    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);

    CHECK(probe.frames >= 2);
    CHECK(probe.width == 1280 && probe.height == 720);
    CHECK(probe.stride >= probe.width * 4);
    CHECK(probe.drm_format == TR_DRM_FORMAT_XRGB8888);
    CHECK(!probe.is_dmabuf);
    if (!probe.saw_target_pixel) {
        fprintf(stderr, "FAIL force_xgetimage=%d: expected BGR=(0x55,0xAA,0x22) at (180,180), got (0x%02X,0x%02X,0x%02X)\n",
                (int)force_xgetimage, probe.sample_b, probe.sample_g, probe.sample_r);
        exit(1);
    }

    pthread_cond_destroy(&probe.cv);
    pthread_mutex_destroy(&probe.mu);
}

static void *bad_window_worker(void *arg) {
    (void)arg;
    tr_x11_libs_t x11;
    CHECK(tr_x11_load(&x11));
    tr_x11_install_error_handler(&x11);
    Display *dpy = x11.XOpenDisplay(NULL);
    CHECK(dpy != NULL);
    uint64_t before = tr_x11_error_count();
    XWindowAttributes attr;
    memset(&attr, 0, sizeof(attr));
    (void)x11.XGetWindowAttributes(dpy, (Window)0xDEADBEEFUL, &attr);
    x11.XSync(dpy, 0);
    CHECK(tr_x11_error_count() == before + 1);
    CHECK(tr_x11_last_error_code() == TR_X11_BAD_WINDOW);
    x11.XCloseDisplay(dpy);
    tr_x11_unload(&x11);
    return NULL;
}

static void test_x11_error_isolation_and_reload(const tr_x11_libs_t *x11, Display *dpy) {
    /* 1. Cross-thread BadWindow must not bump this thread's error count/code */
    uint64_t main_before = tr_x11_error_count();
    unsigned char code_before = tr_x11_last_error_code();
    pthread_t th;
    CHECK(pthread_create(&th, NULL, bad_window_worker, NULL) == 0);
    CHECK(pthread_join(th, NULL) == 0);
    CHECK(tr_x11_error_count() == main_before);
    CHECK(tr_x11_last_error_code() == code_before);

    /* 2. tr_capture_x11_list_displays_on_dpy reuses caller Display* safely */
    tr_display_t disps[8];
    CHECK(tr_capture_x11_list_displays_on_dpy(NULL, dpy, disps, 8) == -1);
    CHECK(tr_capture_x11_list_displays_on_dpy(x11, NULL, disps, 8) == -1);
    CHECK(tr_capture_x11_list_displays_on_dpy(x11, dpy, NULL, 8) == -1);
    CHECK(tr_capture_x11_list_displays_on_dpy(x11, dpy, disps, 0) == -1);
    int n = tr_capture_x11_list_displays_on_dpy(x11, dpy, disps, 8);
    CHECK(n >= 1);
    int primary_count = 0;
    for (int i = 0; i < n; i++) {
        CHECK(disps[i].id[0] != '\0');
        CHECK(disps[i].x >= 0 && disps[i].y >= 0);
        CHECK(disps[i].x + disps[i].width <= 1280);
        CHECK(disps[i].y + disps[i].height <= 720);
        if (disps[i].primary) primary_count++;
    }
    CHECK(primary_count >= 1);

    /* 3. Repeated load/unload cycles keep threads + non-fatal error handler valid */
    for (int i = 0; i < 3; i++) {
        tr_x11_libs_t tmp;
        CHECK(tr_x11_load(&tmp));
        tr_x11_install_error_handler(&tmp);
        Display *td = tmp.XOpenDisplay(NULL);
        CHECK(td != NULL);
        uint64_t eb = tr_x11_error_count();
        XWindowAttributes attr;
        memset(&attr, 0, sizeof(attr));
        (void)tmp.XGetWindowAttributes(td, (Window)0xDEADBEEFUL, &attr);
        tmp.XSync(td, 0);
        CHECK(tr_x11_error_count() == eb + 1);
        CHECK(tr_x11_last_error_code() == TR_X11_BAD_WINDOW);
        tmp.XCloseDisplay(td);
        tr_x11_unload(&tmp);
    }
}

static void test_xvfb_capture_live(void) {
    const char *dpy_env = getenv("DISPLAY");
    const char *req_env = getenv("TR_REQUIRE_X11_TESTS");
    const bool require = (req_env && req_env[0] != '\0' && strcmp(req_env, "0") != 0);
    if (!dpy_env || !dpy_env[0]) {
        if (require) {
            fprintf(stderr, "DISPLAY not set with TR_REQUIRE_X11_TESTS\n");
            exit(1);
        }
        return;
    }

    tr_x11_libs_t x11;
    if (!tr_x11_load(&x11)) {
        if (require) {
            fprintf(stderr, "libX11 unavailable with TR_REQUIRE_X11_TESTS\n");
            exit(1);
        }
        return;
    }
    tr_x11_install_error_handler(&x11);
    Display *dpy = x11.XOpenDisplay(NULL);
    if (!dpy) {
        tr_x11_unload(&x11);
        if (require) {
            fprintf(stderr, "XOpenDisplay failed with TR_REQUIRE_X11_TESTS\n");
            exit(1);
        }
        return;
    }

    tr_display_t disps[8];
    int n = tr_capture_x11_list_displays(disps, 8);
    CHECK(n >= 1);
    int primary_count = 0;
    for (int i = 0; i < n; i++) {
        CHECK(disps[i].id[0] != '\0');
        CHECK(disps[i].width > 0 && disps[i].height > 0);
        /* Must be clipped to Xvfb root 1280x720 (guards against Xvfb 26.1.0-4 1280x1024 bug) */
        CHECK(disps[i].x >= 0 && disps[i].y >= 0);
        CHECK(disps[i].x + disps[i].width <= 1280);
        CHECK(disps[i].y + disps[i].height <= 720);
        if (disps[i].primary) primary_count++;
    }
    CHECK(primary_count >= 1);

    char out_name[64] = {0};
    bool created = true;
    CHECK(tr_capture_x11_ensure_headless(1280, 720, 60, 1.0f, out_name, sizeof(out_name), &created) == -1);
    CHECK(!created);
    CHECK(tr_capture_x11_remove_headless("TAILREMOTE") == -1);
    tr_capture_x11_wake_dpms();

    /* Map an override-redirect #22AA55 window at (100,100)-(300,300) so WM/panel cannot move or cover it */
    const unsigned long cw_override_redirect = 1L << 9;
    int scr = x11.XDefaultScreen(dpy);
    Window root = x11.XRootWindow(dpy, scr);
    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.background_pixel = 0x0022AA55UL;
    swa.border_pixel = 0x0022AA55UL;
    swa.override_redirect = 1;
    Window win = x11.XCreateWindow(
        dpy, root, 100, 100, 200, 200, 0,
        x11.XDefaultDepth(dpy, scr), TR_X11_INPUT_OUTPUT, x11.XDefaultVisual(dpy, scr),
        TR_X11_CW_BACK_PIXEL | TR_X11_CW_BORDER_PIXEL | cw_override_redirect, &swa);
    x11.XMapWindow(dpy, win);
    x11.XRaiseWindow(dpy, win);
    x11.XSync(dpy, 0);
    usleep(50000);

    run_capture_mode_test(false); /* XShm path */
    run_capture_mode_test(true);  /* XGetImage fallback path */
    test_x11_error_isolation_and_reload(&x11, dpy);

    x11.XDestroyWindow(dpy, win);
    x11.XCloseDisplay(dpy);
    tr_x11_unload(&x11);
}

static void test_ximage_format_and_conversion(void) {
    uint8_t dst[2 * 4 * 2];
    XImage img;

    /* 32bpp LSB_FIRST BGRX */
    uint8_t bgrx[2 * 8] = {
        0x11, 0x22, 0x33, 0xAA,  0x44, 0x55, 0x66, 0xBB,
        0x77, 0x88, 0x99, 0xCC,  0xDD, 0xEE, 0xFF, 0x00,
    };
    memset(&img, 0, sizeof(img));
    img.width = 2; img.height = 2;
    img.depth = 24; img.bits_per_pixel = 32;
    img.byte_order = TR_X11_LSB_FIRST;
    img.bytes_per_line = 8;
    img.red_mask = 0x00FF0000UL; img.green_mask = 0x0000FF00UL; img.blue_mask = 0x000000FFUL;
    /* Format check must work before data is allocated (XShmCreateImage) */
    CHECK(tr_x11_image_format_supported(&img));
    img.data = (char *)bgrx;
    memset(dst, 0, sizeof(dst));
    CHECK(tr_x11_convert_ximage_to_xrgb8888(&img, dst, 8));
    CHECK(memcmp(dst, bgrx, sizeof(bgrx)) == 0);

    /* 32bpp LSB_FIRST RGBX (red_mask=0x000000FF) -> converted to BGRX */
    uint8_t rgbx[8] = {0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00};
    img.height = 1; img.data = (char *)rgbx;
    img.red_mask = 0x000000FFUL; img.blue_mask = 0x00FF0000UL;
    CHECK(tr_x11_image_format_supported(&img));
    memset(dst, 0, sizeof(dst));
    CHECK(tr_x11_convert_ximage_to_xrgb8888(&img, dst, 8));
    CHECK(dst[0] == 0x11 && dst[1] == 0x22 && dst[2] == 0x33 && dst[3] == 0xFF);
    CHECK(dst[4] == 0x44 && dst[5] == 0x55 && dst[6] == 0x66 && dst[7] == 0xFF);

    /* 24bpp packed LSB_FIRST, red_mask=0x00FF0000 -> [B, G, R] bytes in memory */
    uint8_t bgr24[7] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x99};
    img.bits_per_pixel = 24; img.bytes_per_line = 7; img.data = (char *)bgr24;
    img.red_mask = 0x00FF0000UL; img.blue_mask = 0x000000FFUL;
    CHECK(tr_x11_image_format_supported(&img));
    memset(dst, 0, sizeof(dst));
    CHECK(tr_x11_convert_ximage_to_xrgb8888(&img, dst, 8));
    CHECK(dst[0] == 0x10 && dst[1] == 0x20 && dst[2] == 0x30 && dst[3] == 0xFF);
    CHECK(dst[4] == 0x40 && dst[5] == 0x50 && dst[6] == 0x60 && dst[7] == 0xFF);

    /* 24bpp packed LSB_FIRST, red_mask=0x000000FF -> [R, G, B] bytes in memory */
    uint8_t rgb24[6] = {0x30, 0x20, 0x10, 0x60, 0x50, 0x40};
    img.bytes_per_line = 6; img.data = (char *)rgb24;
    img.red_mask = 0x000000FFUL; img.blue_mask = 0x00FF0000UL;
    CHECK(tr_x11_image_format_supported(&img));
    memset(dst, 0, sizeof(dst));
    CHECK(tr_x11_convert_ximage_to_xrgb8888(&img, dst, 8));
    CHECK(dst[0] == 0x10 && dst[1] == 0x20 && dst[2] == 0x30 && dst[3] == 0xFF);
    CHECK(dst[4] == 0x40 && dst[5] == 0x50 && dst[6] == 0x60 && dst[7] == 0xFF);

    /* Unsupported formats rejected cleanly */
    CHECK(!tr_x11_image_format_supported(NULL));
    img.depth = 16; img.bits_per_pixel = 16;
    CHECK(!tr_x11_image_format_supported(&img));
    CHECK(!tr_x11_convert_ximage_to_xrgb8888(&img, dst, 8));

    img.depth = 24; img.bits_per_pixel = 32; img.bytes_per_line = 8;
    img.byte_order = TR_X11_MSB_FIRST;
    CHECK(!tr_x11_image_format_supported(&img));

    img.byte_order = TR_X11_LSB_FIRST;
    img.red_mask = 0x0000FF00UL;
    CHECK(!tr_x11_image_format_supported(&img));

    img.red_mask = 0x00FF0000UL; img.green_mask = 0x0000FF00UL; img.blue_mask = 0x000000FFUL;
    img.bytes_per_line = 4; /* too narrow for width=2 */
    CHECK(!tr_x11_image_format_supported(&img));

    /* #69-3: huge width must not trigger signed int overflow UB */
    img.width = 0x20000000; img.height = 1; img.bits_per_pixel = 32;
    img.bytes_per_line = 0x7FFFFFFF;
    CHECK(!tr_x11_image_format_supported(&img));
    img.width = 0x30000000; img.bits_per_pixel = 24;
    img.bytes_per_line = 0x7FFFFFFF;
    CHECK(!tr_x11_image_format_supported(&img));
}

typedef struct {
    int width;
    int height;
    int depth;
    int bpp;
    int shm_attach_calls;
    int getimage_calls;
    bool fail_old_size;
    int frames_old;
    int frames_new;
    uint8_t new_b, new_g, new_r;
    pthread_mutex_t mu;
    pthread_cond_t cv;
} fake_x11_state_t;

static fake_x11_state_t g_fake_x11;

static int fake_destroy_image(XImage *img) {
    if (img) {
        free(img->data);
        free(img);
    }
    return 1;
}

static Display *fake_open_display(const char *name) { (void)name; return (Display *)&g_fake_x11; }
static int fake_close_display(Display *dpy) { (void)dpy; return 0; }
static int fake_default_screen(Display *dpy) { (void)dpy; return 0; }
static Window fake_root_window(Display *dpy, int scr) { (void)dpy; (void)scr; return 1; }
static int fake_display_width(Display *dpy, int scr) {
    (void)dpy; (void)scr;
    pthread_mutex_lock(&g_fake_x11.mu);
    int w = g_fake_x11.width;
    pthread_mutex_unlock(&g_fake_x11.mu);
    return w;
}
static int fake_display_height(Display *dpy, int scr) {
    (void)dpy; (void)scr;
    pthread_mutex_lock(&g_fake_x11.mu);
    int h = g_fake_x11.height;
    pthread_mutex_unlock(&g_fake_x11.mu);
    return h;
}
static int fake_default_depth(Display *dpy, int scr) { (void)dpy; (void)scr; return g_fake_x11.depth; }
static Visual *fake_default_visual(Display *dpy, int scr) { (void)dpy; (void)scr; return NULL; }
static int fake_sync(Display *dpy, Bool discard) { (void)dpy; (void)discard; return 1; }
static Bool fake_shm_query(Display *dpy) { (void)dpy; return 1; }
static Bool fake_shm_attach(Display *dpy, XShmSegmentInfo *seg) {
    (void)dpy; (void)seg;
    g_fake_x11.shm_attach_calls++;
    return 1;
}
static Bool fake_shm_detach(Display *dpy, XShmSegmentInfo *seg) { (void)dpy; (void)seg; return 1; }
static XImage *fake_make_img(unsigned int w, unsigned int h, bool alloc_data) {
    XImage *img = (XImage *)calloc(1, sizeof(*img));
    CHECK(img != NULL);
    img->width = (int)w;
    img->height = (int)h;
    img->depth = g_fake_x11.depth;
    img->bits_per_pixel = g_fake_x11.bpp;
    img->byte_order = TR_X11_LSB_FIRST;
    img->bytes_per_line = (int)w * (g_fake_x11.bpp / 8);
    img->red_mask = 0x00FF0000UL;
    img->green_mask = 0x0000FF00UL;
    img->blue_mask = 0x000000FFUL;
    img->f.destroy_image = fake_destroy_image;
    if (alloc_data) {
        img->data = (char *)calloc((size_t)img->bytes_per_line * h, 1);
        CHECK(img->data != NULL);
    }
    return img;
}
static XImage *fake_shm_create_image(Display *dpy, Visual *vis, unsigned int depth, int fmt,
                                     char *data, XShmSegmentInfo *seg,
                                     unsigned int w, unsigned int h) {
    (void)dpy; (void)vis; (void)depth; (void)fmt; (void)data; (void)seg;
    return fake_make_img(w, h, false);
}
static Bool fake_shm_get_image(Display *dpy, Drawable d, XImage *img, int x, int y, unsigned long pm) {
    (void)dpy; (void)d; (void)x; (void)y; (void)pm;
    pthread_mutex_lock(&g_fake_x11.mu);
    bool mismatch = (img->width != g_fake_x11.width || img->height != g_fake_x11.height);
    pthread_mutex_unlock(&g_fake_x11.mu);
    if (mismatch) {
        return 0; /* Simulate BadMatch after resolution change */
    }
    uint8_t b = (img->width == 20) ? 0x66 : 0x33;
    uint8_t g = (img->width == 20) ? 0x55 : 0x22;
    uint8_t r = (img->width == 20) ? 0x44 : 0x11;
    for (int row = 0; row < img->height; row++) {
        uint8_t *p = (uint8_t *)img->data + (size_t)row * (size_t)img->bytes_per_line;
        for (int col = 0; col < img->width; col++) {
            p[col * 4 + 0] = b; p[col * 4 + 1] = g; p[col * 4 + 2] = r; p[col * 4 + 3] = 0xFF;
        }
    }
    return 1;
}
static XImage *fake_get_image(Display *dpy, Drawable d, int x, int y, unsigned int w, unsigned int h,
                              unsigned long pm, int fmt) {
    (void)dpy; (void)d; (void)x; (void)y; (void)pm; (void)fmt;
    g_fake_x11.getimage_calls++;
    return fake_make_img(w, h, true);
}

static void on_fake_frame(const tr_frame_t *f, void *ud) {
    fake_x11_state_t *st = (fake_x11_state_t *)ud;
    if (!f || !f->shm_data) return;
    pthread_mutex_lock(&st->mu);
    if (f->width == 16 && f->height == 12) {
        st->frames_old++;
        if (st->frames_old == 1 && !st->fail_old_size) {
            /* Trigger resolution resize mid-stream */
            st->width = 20;
            st->height = 8;
            st->fail_old_size = true;
        }
    } else if (f->width == 20 && f->height == 8) {
        st->new_b = f->shm_data[0];
        st->new_g = f->shm_data[1];
        st->new_r = f->shm_data[2];
        st->frames_new++;
    }
    pthread_cond_broadcast(&st->cv);
    pthread_mutex_unlock(&st->mu);
}

static Status fake_get_root_attrs(Display *dpy, Window w, XWindowAttributes *attr) {
    (void)dpy; (void)w;
    if (!attr) return 0;
    memset(attr, 0, sizeof(*attr));
    attr->width = 1920;
    attr->height = 1080;
    return 1;
}

static void test_live_root_attrs_override_cached_size(void) {
    /* #69-1: cached XDisplayWidth/Height returns stale 1280x720 while root is 1920x1080 */
    tr_x11_libs_t fake;
    memset(&fake, 0, sizeof(fake));
    fake.XDefaultScreen = fake_default_screen;
    fake.XRootWindow = fake_root_window;
    fake.XDisplayWidth = fake_display_width;
    fake.XDisplayHeight = fake_display_height;
    fake.XGetWindowAttributes = fake_get_root_attrs;

    memset(&g_fake_x11, 0, sizeof(g_fake_x11));
    g_fake_x11.width = 1280;
    g_fake_x11.height = 720;
    pthread_mutex_init(&g_fake_x11.mu, NULL);

    tr_display_t disps[4];
    int n = tr_capture_x11_list_displays_on_dpy(&fake, (Display *)&g_fake_x11, disps, 4);
    CHECK(n == 1);
    CHECK(disps[0].width == 1920 && disps[0].height == 1080);

    /* Fallback to cached XDisplayWidth/Height when XGetWindowAttributes is absent */
    fake.XGetWindowAttributes = NULL;
    n = tr_capture_x11_list_displays_on_dpy(&fake, (Display *)&g_fake_x11, disps, 4);
    CHECK(n == 1);
    CHECK(disps[0].width == 1280 && disps[0].height == 720);

    pthread_mutex_destroy(&g_fake_x11.mu);
}

static void test_capture_resize_recovery_and_bad_format(void) {
    tr_x11_libs_t fake;
    memset(&fake, 0, sizeof(fake));
    fake.has_shm = true;
    fake.XOpenDisplay = fake_open_display;
    fake.XCloseDisplay = fake_close_display;
    fake.XDefaultScreen = fake_default_screen;
    fake.XRootWindow = fake_root_window;
    fake.XDisplayWidth = fake_display_width;
    fake.XDisplayHeight = fake_display_height;
    fake.XDefaultDepth = fake_default_depth;
    fake.XDefaultVisual = fake_default_visual;
    fake.XSync = fake_sync;
    fake.XShmQueryExtension = fake_shm_query;
    fake.XShmAttach = fake_shm_attach;
    fake.XShmDetach = fake_shm_detach;
    fake.XShmCreateImage = fake_shm_create_image;
    fake.XShmGetImage = fake_shm_get_image;
    fake.XGetImage = fake_get_image;
    fake.XDestroyImage = fake_destroy_image;

    /* 1. Resize recovery: 16x12 -> 20x8 must re-enumerate and rebuild XShm */
    memset(&g_fake_x11, 0, sizeof(g_fake_x11));
    g_fake_x11.width = 16; g_fake_x11.height = 12;
    g_fake_x11.depth = 24; g_fake_x11.bpp = 32;
    pthread_mutex_init(&g_fake_x11.mu, NULL);
    pthread_cond_init(&g_fake_x11.cv, NULL);

    tr_capture_x11_t *cap = tr_capture_x11_create(NULL, 60, on_fake_frame, &g_fake_x11);
    CHECK(cap != NULL);
    CHECK(tr_capture_x11_start_with_libs(cap, &fake) == 0);

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 3;
    pthread_mutex_lock(&g_fake_x11.mu);
    while (g_fake_x11.frames_new < 1) {
        if (pthread_cond_timedwait(&g_fake_x11.cv, &g_fake_x11.mu, &ts) != 0) break;
    }
    pthread_mutex_unlock(&g_fake_x11.mu);

    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);
    CHECK(g_fake_x11.frames_old >= 1);
    CHECK(g_fake_x11.frames_new >= 1);
    CHECK(g_fake_x11.shm_attach_calls >= 2);
    CHECK(g_fake_x11.new_b == 0x66 && g_fake_x11.new_g == 0x55 && g_fake_x11.new_r == 0x44);
    pthread_cond_destroy(&g_fake_x11.cv);
    pthread_mutex_destroy(&g_fake_x11.mu);

    /* 2. Unsupported 16bpp format: skip XShmAttach and exit without spinning */
    memset(&g_fake_x11, 0, sizeof(g_fake_x11));
    g_fake_x11.width = 16; g_fake_x11.height = 12;
    g_fake_x11.depth = 16; g_fake_x11.bpp = 16;
    pthread_mutex_init(&g_fake_x11.mu, NULL);
    pthread_cond_init(&g_fake_x11.cv, NULL);

    cap = tr_capture_x11_create(NULL, 60, on_fake_frame, &g_fake_x11);
    CHECK(cap != NULL);
    CHECK(tr_capture_x11_start_with_libs(cap, &fake) == 0);
    usleep(200000); /* Long enough that a 50ms retry loop would call XGetImage >= 3 times */
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);
    CHECK(g_fake_x11.shm_attach_calls == 0);
    CHECK(g_fake_x11.getimage_calls == 1);
    CHECK(g_fake_x11.frames_old == 0 && g_fake_x11.frames_new == 0);
    pthread_cond_destroy(&g_fake_x11.cv);
    pthread_mutex_destroy(&g_fake_x11.mu);
}

int main(void) {
    test_x11_abi_load_unload();
    test_clip_rect_to_root();
    test_ximage_format_and_conversion();
    test_live_root_attrs_override_cached_size();
    test_capture_resize_recovery_and_bad_format();
    test_select_display_and_norm_pos();
    test_composite_cursor_argb();
    test_xvfb_capture_live();
    printf("test_x11_capture: PASS\n");
    return 0;
}
