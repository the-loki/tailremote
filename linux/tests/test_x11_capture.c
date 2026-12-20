#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "capture/tr_capture_x11.h"
#include "util/tr_x11_abi.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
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
    CHECK(x11.XSetSubwindowMode != NULL);
    CHECK(x11.XQueryExtension != NULL);
    CHECK(x11.XCreatePixmap != NULL);
    CHECK(x11.XFreePixmap != NULL);
    CHECK(x11.XCopyArea != NULL);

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

    CHECK(x11.has_dri3);
    CHECK(x11.XGetXCBConnection != NULL);
    CHECK(x11.xcb_dri3_query_version != NULL);
    CHECK(x11.xcb_dri3_query_version_reply != NULL);
    CHECK(x11.xcb_dri3_buffers_from_pixmap != NULL);
    CHECK(x11.xcb_dri3_buffers_from_pixmap_reply != NULL);
    CHECK(x11.xcb_dri3_buffers_from_pixmap_strides != NULL);
    CHECK(x11.xcb_dri3_buffers_from_pixmap_offsets != NULL);
    CHECK(x11.xcb_dri3_buffers_from_pixmap_reply_fds != NULL);

    CHECK(x11.has_xrender);
    CHECK(x11.XRenderQueryExtension != NULL);
    CHECK(x11.XRenderFindVisualFormat != NULL);
    CHECK(x11.XRenderFindStandardFormat != NULL);
    CHECK(x11.XRenderCreatePicture != NULL);
    CHECK(x11.XRenderFreePicture != NULL);
    CHECK(x11.XRenderComposite != NULL);

    tr_x11_install_error_handler(&x11);
    tr_x11_install_error_handler(&x11);
    (void)tr_x11_error_count();
    (void)tr_x11_last_error_code();

    tr_x11_unload(&x11);
    CHECK(x11.x11_so == NULL);
    CHECK(x11.x11_xcb_so == NULL && x11.xcb_dri3_so == NULL && x11.xrender_so == NULL);
    CHECK(!x11.has_shm && !x11.has_dpms && !x11.has_xfixes && !x11.has_xrandr &&
          !x11.has_xtst && !x11.has_dri3 && !x11.has_xrender);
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

typedef struct {
    int fd;
    ino_t ino;
} tracked_fd_t;

typedef struct {
    int width;
    int height;
    int depth;
    Visual vis;
    bool dri3_ext_present;
    uint32_t dri3_major;
    uint32_t dri3_minor;
    uint8_t reply_nfd;
    uint32_t reply_offset;
    uint32_t reply_stride_override; /* 0 -> width * 4 + 256 */
    uint16_t reply_width_override;
    uint16_t reply_height_override;
    off_t reply_fd_size;            /* 0 -> unsized memfd */
    int shrink_root_attrs_after;    /* >0: shrink attr.width to 12 after N calls */
    int get_attrs_calls;
    bool fail_sync_after_putimage;
    bool putimage_just_ran;
    uint8_t reply_depth;
    uint8_t reply_bpp;
    uint64_t reply_modifier;
    bool fail_copy_on_mismatch;
    bool xrender_ext_present;
    bool xfixes_ext_present;
    bool trigger_disable_in_cb;
    bool trigger_resize_in_cb;
    tr_capture_x11_t *cap_ref;

    /* Cursor state */
    unsigned long cur_serial;
    unsigned short cur_w, cur_h;
    unsigned short cur_xhot, cur_yhot;
    short cur_x, cur_y;
    unsigned long cur_pixels[64];

    /* Counters / recorded state */
    int create_pixmap_calls;
    int free_pixmap_calls;
    int create_gc_calls;
    int free_gc_calls;
    int set_subwindow_calls;
    int copy_area_calls;
    int shm_attach_calls;
    int shm_getimage_calls;
    int getimage_calls;
    int putimage_calls;
    int create_pic_calls;
    int free_pic_calls;
    int composite_calls;
    int last_comp_op;
    int last_comp_src_x, last_comp_src_y;
    int last_comp_dst_x, last_comp_dst_y;
    unsigned int last_comp_w, last_comp_h;
    uint32_t last_put_w, last_put_h;
    bool offscreen_cursor_queried;
    int offscreen_comp_calls;

    tracked_fd_t issued_fds[16];
    int issued_fd_count;
    int pool1_fd_end;
    uint64_t pool1_max_id;
    uint64_t seen_ids[16];
    int seen_id_count;

    int dmabuf_frames;
    int dmabuf_old_frames;
    int dmabuf_new_frames;
    int dmabuf_after_disable;
    int shm_frames;
    uint32_t last_w, last_h, last_stride, last_fmt;
    uint64_t last_mod, last_id;
    bool last_y_invert;
    bool saw_null_shm;
    bool resize_done;
    bool disable_done;
    bool pool1_fds_closed_on_new;
    bool dmabuf_fds_closed_on_shm;

    Pixmap next_pixmap;
    Picture next_pic;
    XRenderPictFormat vis_fmt;
    XRenderPictFormat argb_fmt;

    pthread_mutex_t mu;
    pthread_cond_t cv;
} dri3_mock_t;

static dri3_mock_t g_dri3;

static bool fd_matches_open_ino(const tracked_fd_t *tf) {
    struct stat st;
    if (fstat(tf->fd, &st) != 0) {
        return false;
    }
    return st.st_ino == tf->ino;
}

static void record_tracked_fd(int fd) {
    struct stat st;
    CHECK(fstat(fd, &st) == 0);
    CHECK(g_dri3.issued_fd_count < 16);
    g_dri3.issued_fds[g_dri3.issued_fd_count].fd = fd;
    g_dri3.issued_fds[g_dri3.issued_fd_count].ino = st.st_ino;
    g_dri3.issued_fd_count++;
}

static void check_all_dri3_fds_closed(int from, int to) {
    for (int i = from; i < to; i++) {
        CHECK(!fd_matches_open_ino(&g_dri3.issued_fds[i]));
    }
}

static Display *d3_open_display(const char *name) { (void)name; return (Display *)&g_dri3; }
static int d3_close_display(Display *dpy) { (void)dpy; return 0; }
static int d3_default_screen(Display *dpy) { (void)dpy; return 0; }
static Window d3_root_window(Display *dpy, int scr) { (void)dpy; (void)scr; return 1; }
static int d3_display_width(Display *dpy, int scr) {
    (void)dpy; (void)scr;
    pthread_mutex_lock(&g_dri3.mu);
    int w = g_dri3.width;
    pthread_mutex_unlock(&g_dri3.mu);
    return w;
}
static int d3_display_height(Display *dpy, int scr) {
    (void)dpy; (void)scr;
    pthread_mutex_lock(&g_dri3.mu);
    int h = g_dri3.height;
    pthread_mutex_unlock(&g_dri3.mu);
    return h;
}
static Status d3_get_window_attrs(Display *dpy, Window w, XWindowAttributes *attr) {
    (void)dpy; (void)w;
    if (!attr) return 0;
    memset(attr, 0, sizeof(*attr));
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.get_attrs_calls++;
    int rw = g_dri3.width;
    if (g_dri3.shrink_root_attrs_after > 0 &&
        g_dri3.get_attrs_calls > g_dri3.shrink_root_attrs_after) {
        rw = 12;
    }
    attr->width = rw;
    attr->height = g_dri3.height;
    attr->depth = g_dri3.depth;
    attr->visual = &g_dri3.vis;
    pthread_mutex_unlock(&g_dri3.mu);
    return 1;
}
static int d3_default_depth(Display *dpy, int scr) {
    (void)dpy; (void)scr;
    return g_dri3.depth;
}
static Visual *d3_default_visual(Display *dpy, int scr) {
    (void)dpy; (void)scr;
    return &g_dri3.vis;
}
static int d3_sync(Display *dpy, Bool discard) {
    (void)dpy; (void)discard;
    int rc = 1;
    pthread_mutex_lock(&g_dri3.mu);
    if (g_dri3.fail_sync_after_putimage && g_dri3.putimage_just_ran) {
        g_dri3.putimage_just_ran = false;
        rc = 0;
    }
    pthread_mutex_unlock(&g_dri3.mu);
    return rc;
}
static int d3_free(void *ptr) { free(ptr); return 1; }
static Bool d3_query_ext(Display *dpy, const char *name, int *maj, int *ev, int *err) {
    (void)dpy;
    if (maj) *maj = 140;
    if (ev) *ev = 80;
    if (err) *err = 160;
    return (name && strcmp(name, "DRI3") == 0 && g_dri3.dri3_ext_present) ? 1 : 0;
}
static Pixmap d3_create_pixmap(Display *dpy, Drawable d, unsigned int w, unsigned int h, unsigned int depth) {
    (void)dpy; (void)d; (void)w; (void)h; (void)depth;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.create_pixmap_calls++;
    Pixmap pm = ++g_dri3.next_pixmap;
    pthread_mutex_unlock(&g_dri3.mu);
    return pm;
}
static int d3_free_pixmap(Display *dpy, Pixmap pm) {
    (void)dpy; (void)pm;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.free_pixmap_calls++;
    pthread_mutex_unlock(&g_dri3.mu);
    return 1;
}
static GC d3_create_gc(Display *dpy, Drawable d, unsigned long vm, void *vals) {
    (void)dpy; (void)d; (void)vm; (void)vals;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.create_gc_calls++;
    pthread_mutex_unlock(&g_dri3.mu);
    return (GC)&g_dri3.create_gc_calls;
}
static int d3_free_gc(Display *dpy, GC gc) {
    (void)dpy; (void)gc;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.free_gc_calls++;
    pthread_mutex_unlock(&g_dri3.mu);
    return 1;
}
static int d3_set_subwindow_mode(Display *dpy, GC gc, int mode) {
    (void)dpy; (void)gc;
    if (mode == TR_X11_INCLUDE_INFERIORS) {
        pthread_mutex_lock(&g_dri3.mu);
        g_dri3.set_subwindow_calls++;
        pthread_mutex_unlock(&g_dri3.mu);
    }
    return 1;
}
static int d3_copy_area(Display *dpy, Drawable src, Drawable dst, GC gc,
                        int sx, int sy, unsigned int w, unsigned int h, int dx, int dy) {
    (void)dpy; (void)src; (void)dst; (void)gc; (void)sx; (void)sy; (void)dx; (void)dy;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.copy_area_calls++;
    bool mismatch = g_dri3.fail_copy_on_mismatch &&
                    ((int)w != g_dri3.width || (int)h != g_dri3.height);
    pthread_mutex_unlock(&g_dri3.mu);
    return mismatch ? 0 : 1;
}
static xcb_connection_t *d3_get_xcb(Display *dpy) {
    (void)dpy;
    return (xcb_connection_t *)&g_dri3;
}
static xcb_dri3_query_version_cookie_t d3_qv(xcb_connection_t *c, uint32_t maj, uint32_t min) {
    (void)c; (void)maj; (void)min;
    return (xcb_dri3_query_version_cookie_t){1};
}
static xcb_dri3_query_version_reply_t *d3_qv_reply(xcb_connection_t *c,
                                                   xcb_dri3_query_version_cookie_t ck,
                                                   xcb_generic_error_t **e) {
    (void)c; (void)ck;
    if (e) *e = NULL;
    xcb_dri3_query_version_reply_t *r = (xcb_dri3_query_version_reply_t *)calloc(1, sizeof(*r));
    CHECK(r != NULL);
    r->major_version = g_dri3.dri3_major;
    r->minor_version = g_dri3.dri3_minor;
    return r;
}
static xcb_dri3_buffers_from_pixmap_cookie_t d3_bfp(xcb_connection_t *c, xcb_pixmap_t pm) {
    (void)c; (void)pm;
    return (xcb_dri3_buffers_from_pixmap_cookie_t){2};
}
static xcb_dri3_buffers_from_pixmap_reply_t *d3_bfp_reply(xcb_connection_t *c,
                                                          xcb_dri3_buffers_from_pixmap_cookie_t ck,
                                                          xcb_generic_error_t **e) {
    (void)c; (void)ck;
    if (e) *e = NULL;
    pthread_mutex_lock(&g_dri3.mu);
    uint8_t nfd = g_dri3.reply_nfd;
    uint16_t w = (uint16_t)g_dri3.width;
    uint16_t h = (uint16_t)g_dri3.height;
    uint32_t stride = g_dri3.reply_stride_override ? g_dri3.reply_stride_override
                                                   : (uint32_t)w * 4u + 256u;
    uint32_t off = g_dri3.reply_offset;
    uint8_t depth = g_dri3.reply_depth;
    uint8_t bpp = g_dri3.reply_bpp;
    uint64_t mod = g_dri3.reply_modifier;
    size_t sz = sizeof(xcb_dri3_buffers_from_pixmap_reply_t) +
                (size_t)nfd * sizeof(uint32_t) * 2u +
                (size_t)nfd * sizeof(int);
    xcb_dri3_buffers_from_pixmap_reply_t *r =
        (xcb_dri3_buffers_from_pixmap_reply_t *)calloc(1, sz);
    CHECK(r != NULL);
    r->nfd = nfd;
    r->width = g_dri3.reply_width_override ? g_dri3.reply_width_override : w;
    r->height = g_dri3.reply_height_override ? g_dri3.reply_height_override : h;
    r->modifier = mod;
    r->depth = depth;
    r->bpp = bpp;
    uint32_t *strides = (uint32_t *)(r + 1);
    uint32_t *offsets = strides + nfd;
    int *fds = (int *)(offsets + nfd);
    for (uint8_t i = 0; i < nfd; i++) {
        strides[i] = stride;
        offsets[i] = off;
        int fd = memfd_create("tr-dri3-mock", 0);
        CHECK(fd >= 0);
        if (g_dri3.reply_fd_size > 0) {
            CHECK(ftruncate(fd, g_dri3.reply_fd_size) == 0);
        }
        fds[i] = fd;
        record_tracked_fd(fd);
    }
    pthread_mutex_unlock(&g_dri3.mu);
    return r;
}
static uint32_t *d3_bfp_strides(const xcb_dri3_buffers_from_pixmap_reply_t *r) {
    return (uint32_t *)(r + 1);
}
static uint32_t *d3_bfp_offsets(const xcb_dri3_buffers_from_pixmap_reply_t *r) {
    return (uint32_t *)(r + 1) + r->nfd;
}
static int *d3_bfp_fds(xcb_connection_t *c, xcb_dri3_buffers_from_pixmap_reply_t *r) {
    (void)c;
    return (int *)((uint32_t *)(r + 1) + (size_t)r->nfd * 2u);
}
static Bool d3_xrender_query(Display *dpy, int *ev, int *err) {
    (void)dpy;
    if (ev) *ev = 0;
    if (err) *err = 0;
    return g_dri3.xrender_ext_present ? 1 : 0;
}
static XRenderPictFormat *d3_xrender_find_vis(Display *dpy, const Visual *vis) {
    (void)dpy; (void)vis;
    return &g_dri3.vis_fmt;
}
static XRenderPictFormat *d3_xrender_find_std(Display *dpy, int fmt) {
    (void)dpy;
    return (fmt == TR_X11_PICT_STANDARD_ARGB32) ? &g_dri3.argb_fmt : NULL;
}
static Picture d3_xrender_create_pic(Display *dpy, Drawable d, const XRenderPictFormat *fmt,
                                     unsigned long vm, const XRenderPictureAttributes *attr) {
    (void)dpy; (void)d; (void)fmt; (void)vm; (void)attr;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.create_pic_calls++;
    Picture pic = ++g_dri3.next_pic;
    pthread_mutex_unlock(&g_dri3.mu);
    return pic;
}
static void d3_xrender_free_pic(Display *dpy, Picture pic) {
    (void)dpy; (void)pic;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.free_pic_calls++;
    pthread_mutex_unlock(&g_dri3.mu);
}
static void d3_xrender_composite(Display *dpy, int op, Picture src, Picture mask, Picture dst,
                                 int sx, int sy, int mx, int my, int dx, int dy,
                                 unsigned int w, unsigned int h) {
    (void)dpy; (void)src; (void)mask; (void)dst; (void)mx; (void)my;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.composite_calls++;
    if (g_dri3.cur_x == 100 && g_dri3.cur_y == 100 && g_dri3.offscreen_cursor_queried) {
        g_dri3.offscreen_comp_calls++;
    }
    g_dri3.last_comp_op = op;
    g_dri3.last_comp_src_x = sx;
    g_dri3.last_comp_src_y = sy;
    g_dri3.last_comp_dst_x = dx;
    g_dri3.last_comp_dst_y = dy;
    g_dri3.last_comp_w = w;
    g_dri3.last_comp_h = h;
    pthread_mutex_unlock(&g_dri3.mu);
}
static XImage *d3_create_image(Display *dpy, Visual *vis, unsigned int depth, int fmt,
                               int off, char *data, unsigned int w, unsigned int h,
                               int pad, int bpl) {
    (void)dpy; (void)vis; (void)fmt; (void)off; (void)pad;
    XImage *img = (XImage *)calloc(1, sizeof(*img));
    CHECK(img != NULL);
    img->width = (int)w;
    img->height = (int)h;
    img->depth = (int)depth;
    img->data = data;
    img->bytes_per_line = bpl;
    img->f.destroy_image = fake_destroy_image;
    return img;
}
static int d3_put_image(Display *dpy, Drawable d, GC gc, XImage *img,
                        int sx, int sy, int dx, int dy, unsigned int w, unsigned int h) {
    (void)dpy; (void)d; (void)gc; (void)img; (void)sx; (void)sy; (void)dx; (void)dy;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.putimage_calls++;
    g_dri3.putimage_just_ran = true;
    g_dri3.last_put_w = w;
    g_dri3.last_put_h = h;
    pthread_mutex_unlock(&g_dri3.mu);
    return 1;
}
static Bool d3_xfixes_query(Display *dpy, int *ev, int *err) {
    (void)dpy;
    if (ev) *ev = 0;
    if (err) *err = 0;
    return g_dri3.xfixes_ext_present ? 1 : 0;
}
static XFixesCursorImage *d3_xfixes_get_cursor(Display *dpy) {
    (void)dpy;
    pthread_mutex_lock(&g_dri3.mu);
    size_t npx = (size_t)g_dri3.cur_w * g_dri3.cur_h;
    XFixesCursorImage *c = (XFixesCursorImage *)calloc(1, sizeof(*c) + npx * sizeof(unsigned long));
    CHECK(c != NULL);
    c->x = g_dri3.cur_x;
    c->y = g_dri3.cur_y;
    c->width = g_dri3.cur_w;
    c->height = g_dri3.cur_h;
    c->xhot = g_dri3.cur_xhot;
    c->yhot = g_dri3.cur_yhot;
    c->cursor_serial = g_dri3.cur_serial;
    if (g_dri3.cur_x == 100 && g_dri3.cur_y == 100) {
        g_dri3.offscreen_cursor_queried = true;
    }
    c->pixels = (unsigned long *)(c + 1);
    if (npx > 0) {
        size_t copy_n = npx < 64 ? npx : 64;
        memcpy(c->pixels, g_dri3.cur_pixels, copy_n * sizeof(unsigned long));
    }
    pthread_mutex_unlock(&g_dri3.mu);
    return c;
}
static Bool d3_shm_query(Display *dpy) { (void)dpy; return 1; }
static Bool d3_shm_attach(Display *dpy, XShmSegmentInfo *seg) {
    (void)dpy; (void)seg;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.shm_attach_calls++;
    pthread_mutex_unlock(&g_dri3.mu);
    return 1;
}
static Bool d3_shm_detach(Display *dpy, XShmSegmentInfo *seg) { (void)dpy; (void)seg; return 1; }
static XImage *d3_shm_create_image(Display *dpy, Visual *vis, unsigned int depth, int fmt,
                                   char *data, XShmSegmentInfo *seg,
                                   unsigned int w, unsigned int h) {
    (void)dpy; (void)vis; (void)fmt; (void)data; (void)seg;
    XImage *img = (XImage *)calloc(1, sizeof(*img));
    CHECK(img != NULL);
    img->width = (int)w;
    img->height = (int)h;
    img->depth = (int)depth;
    img->bits_per_pixel = 32;
    img->byte_order = TR_X11_LSB_FIRST;
    img->bytes_per_line = (int)w * 4;
    img->red_mask = g_dri3.vis.red_mask;
    img->green_mask = g_dri3.vis.green_mask;
    img->blue_mask = g_dri3.vis.blue_mask;
    img->f.destroy_image = fake_destroy_image;
    return img;
}
static Bool d3_shm_get_image(Display *dpy, Drawable d, XImage *img, int x, int y, unsigned long pm) {
    (void)dpy; (void)d; (void)x; (void)y; (void)pm;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.shm_getimage_calls++;
    pthread_mutex_unlock(&g_dri3.mu);
    memset(img->data, 0x42, (size_t)img->bytes_per_line * (size_t)img->height);
    return 1;
}
static XImage *d3_get_image(Display *dpy, Drawable d, int x, int y, unsigned int w, unsigned int h,
                            unsigned long pm, int fmt) {
    (void)dpy; (void)d; (void)x; (void)y; (void)w; (void)h; (void)pm; (void)fmt;
    pthread_mutex_lock(&g_dri3.mu);
    g_dri3.getimage_calls++;
    pthread_mutex_unlock(&g_dri3.mu);
    return NULL;
}

static void init_dri3_mock(tr_x11_libs_t *libs) {
    memset(&g_dri3, 0, sizeof(g_dri3));
    pthread_mutex_init(&g_dri3.mu, NULL);
    pthread_cond_init(&g_dri3.cv, NULL);
    g_dri3.width = 16;
    g_dri3.height = 12;
    g_dri3.depth = 24;
    g_dri3.vis.class = TR_X11_TRUE_COLOR;
    g_dri3.vis.red_mask = 0x00FF0000UL;
    g_dri3.vis.green_mask = 0x0000FF00UL;
    g_dri3.vis.blue_mask = 0x000000FFUL;
    g_dri3.dri3_ext_present = true;
    g_dri3.dri3_major = 1;
    g_dri3.dri3_minor = 2;
    g_dri3.reply_nfd = 1;
    g_dri3.reply_offset = 0;
    g_dri3.reply_depth = 24;
    g_dri3.reply_bpp = 32;
    g_dri3.reply_modifier = 0x00FFFFFFFFFFFFFFULL;
    g_dri3.vis_fmt.id = 1;
    g_dri3.argb_fmt.id = 2;

    memset(libs, 0, sizeof(*libs));
    libs->has_shm = true;
    libs->has_dri3 = true;
    libs->has_xrender = true;
    libs->has_xfixes = true;
    libs->XOpenDisplay = d3_open_display;
    libs->XCloseDisplay = d3_close_display;
    libs->XDefaultScreen = d3_default_screen;
    libs->XRootWindow = d3_root_window;
    libs->XDisplayWidth = d3_display_width;
    libs->XDisplayHeight = d3_display_height;
    libs->XGetWindowAttributes = d3_get_window_attrs;
    libs->XDefaultDepth = d3_default_depth;
    libs->XDefaultVisual = d3_default_visual;
    libs->XSync = d3_sync;
    libs->XFree = d3_free;
    libs->XQueryExtension = d3_query_ext;
    libs->XCreatePixmap = d3_create_pixmap;
    libs->XFreePixmap = d3_free_pixmap;
    libs->XCreateGC = d3_create_gc;
    libs->XFreeGC = d3_free_gc;
    libs->XSetSubwindowMode = d3_set_subwindow_mode;
    libs->XCopyArea = d3_copy_area;
    libs->XCreateImage = d3_create_image;
    libs->XPutImage = d3_put_image;
    libs->XDestroyImage = fake_destroy_image;
    libs->XShmQueryExtension = d3_shm_query;
    libs->XShmAttach = d3_shm_attach;
    libs->XShmDetach = d3_shm_detach;
    libs->XShmCreateImage = d3_shm_create_image;
    libs->XShmGetImage = d3_shm_get_image;
    libs->XGetImage = d3_get_image;
    libs->XGetXCBConnection = d3_get_xcb;
    libs->xcb_dri3_query_version = d3_qv;
    libs->xcb_dri3_query_version_reply = d3_qv_reply;
    libs->xcb_dri3_buffers_from_pixmap = d3_bfp;
    libs->xcb_dri3_buffers_from_pixmap_reply = d3_bfp_reply;
    libs->xcb_dri3_buffers_from_pixmap_strides = d3_bfp_strides;
    libs->xcb_dri3_buffers_from_pixmap_offsets = d3_bfp_offsets;
    libs->xcb_dri3_buffers_from_pixmap_reply_fds = d3_bfp_fds;
    libs->XRenderQueryExtension = d3_xrender_query;
    libs->XRenderFindVisualFormat = d3_xrender_find_vis;
    libs->XRenderFindStandardFormat = d3_xrender_find_std;
    libs->XRenderCreatePicture = d3_xrender_create_pic;
    libs->XRenderFreePicture = d3_xrender_free_pic;
    libs->XRenderComposite = d3_xrender_composite;
    libs->XFixesQueryExtension = d3_xfixes_query;
    libs->XFixesGetCursorImage = d3_xfixes_get_cursor;
}

static void destroy_dri3_mock(void) {
    pthread_cond_destroy(&g_dri3.cv);
    pthread_mutex_destroy(&g_dri3.mu);
}

static void on_dri3_frame(const tr_frame_t *f, void *ud) {
    dri3_mock_t *m = (dri3_mock_t *)ud;
    if (!f) return;
    tr_capture_x11_t *disable_cap = NULL;

    pthread_mutex_lock(&m->mu);
    m->last_w = f->width;
    m->last_h = f->height;
    m->last_stride = f->stride;
    m->last_fmt = f->drm_format;
    m->last_mod = f->drm_modifier;
    m->last_id = f->dmabuf_id;
    m->last_y_invert = f->y_invert;
    if (f->is_dmabuf) {
        CHECK(f->dmabuf_fd >= 0);
        int fd_flags = fcntl(f->dmabuf_fd, F_GETFD);
        CHECK(fd_flags != -1);
        CHECK((fd_flags & FD_CLOEXEC) != 0);
        CHECK(f->dmabuf_id != 0);
        CHECK(f->drm_format == TR_DRM_FORMAT_XRGB8888);
        CHECK(!f->y_invert);
        if (m->disable_done) {
            m->dmabuf_after_disable++;
        }
        if (f->shm_data == NULL && f->shm_size == 0) {
            m->saw_null_shm = true;
        }
        bool seen = false;
        for (int i = 0; i < m->seen_id_count; i++) {
            if (m->seen_ids[i] == f->dmabuf_id) {
                seen = true;
                break;
            }
        }
        if (!seen && m->seen_id_count < 16) {
            m->seen_ids[m->seen_id_count++] = f->dmabuf_id;
        }
        m->dmabuf_frames++;
        if (f->width == 16 && f->height == 12) {
            m->dmabuf_old_frames++;
            if (f->dmabuf_id > m->pool1_max_id) {
                m->pool1_max_id = f->dmabuf_id;
            }
        } else if (f->width == 20 && f->height == 8) {
            m->dmabuf_new_frames++;
            bool all_closed = true;
            for (int i = 0; i < m->pool1_fd_end; i++) {
                if (fd_matches_open_ino(&m->issued_fds[i])) {
                    all_closed = false;
                }
            }
            m->pool1_fds_closed_on_new = all_closed;
        }
        if (m->trigger_disable_in_cb && !m->disable_done) {
            m->disable_done = true;
            disable_cap = m->cap_ref;
        }
        if (m->trigger_resize_in_cb && !m->resize_done) {
            m->resize_done = true;
            m->pool1_fd_end = m->issued_fd_count;
            m->width = 20;
            m->height = 8;
        }
    } else {
        m->shm_frames++;
        if (m->disable_done) {
            bool all_closed = true;
            for (int i = 0; i < m->issued_fd_count; i++) {
                if (fd_matches_open_ino(&m->issued_fds[i])) {
                    all_closed = false;
                }
            }
            m->dmabuf_fds_closed_on_shm = all_closed;
        }
    }
    pthread_cond_broadcast(&m->cv);
    pthread_mutex_unlock(&m->mu);

    if (disable_cap) {
        /* Must be non-blocking when called from on_frame() inside worker_thread. */
        tr_capture_x11_disable_dmabuf(disable_cap);
    }
}

static void wait_cond_timeout(int sec, bool (*pred)(void)) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += sec;
    pthread_mutex_lock(&g_dri3.mu);
    while (!pred()) {
        if (pthread_cond_timedwait(&g_dri3.cv, &g_dri3.mu, &ts) != 0) break;
    }
    pthread_mutex_unlock(&g_dri3.mu);
}

static bool pred_dmabuf_4(void) { return g_dri3.dmabuf_frames >= 4; }
static bool pred_dmabuf_2(void) { return g_dri3.dmabuf_frames >= 2; }
static bool pred_dmabuf_3(void) { return g_dri3.dmabuf_frames >= 3; }
static bool pred_dmabuf_new_1(void) { return g_dri3.dmabuf_new_frames >= 1; }
static bool pred_shm_2(void) { return g_dri3.shm_frames >= 2; }

static void test_dri3_export_and_pool(void) {
    tr_x11_libs_t libs;
    init_dri3_mock(&libs);

    tr_capture_x11_t *cap = tr_capture_x11_create(NULL, 60, on_dri3_frame, &g_dri3);
    CHECK(cap != NULL);
    CHECK(tr_capture_x11_start_with_libs(cap, &libs) == 0);
    wait_cond_timeout(3, pred_dmabuf_4);
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);

    CHECK(g_dri3.dmabuf_frames >= 4);
    CHECK(g_dri3.shm_frames == 0);
    CHECK(g_dri3.saw_null_shm);
    CHECK(g_dri3.last_w == 16 && g_dri3.last_h == 12);
    CHECK(g_dri3.last_stride == 16u * 4u + 256u);
    CHECK(g_dri3.last_fmt == TR_DRM_FORMAT_XRGB8888);
    CHECK(g_dri3.last_mod == 0x00FFFFFFFFFFFFFFULL);
    CHECK(!g_dri3.last_y_invert);
    CHECK(g_dri3.seen_id_count >= 2 && g_dri3.seen_id_count <= 3);
    CHECK(g_dri3.issued_fd_count == 3);
    CHECK(g_dri3.set_subwindow_calls == 1);
    CHECK(g_dri3.copy_area_calls >= 4);
    CHECK(g_dri3.shm_attach_calls == 0);
    CHECK(g_dri3.shm_getimage_calls == 0);
    CHECK(g_dri3.getimage_calls == 0);
    CHECK(g_dri3.create_pixmap_calls == 3 && g_dri3.free_pixmap_calls == 3);
    CHECK(g_dri3.create_gc_calls == 1 && g_dri3.free_gc_calls == 1);
    check_all_dri3_fds_closed(0, g_dri3.issued_fd_count);
    destroy_dri3_mock();
}

static void run_dri3_fallback_case(uint8_t nfd, uint32_t offset, uint32_t stride_ovr,
                                   uint32_t maj, uint32_t min, bool rgbx) {
    tr_x11_libs_t libs;
    init_dri3_mock(&libs);
    g_dri3.reply_nfd = nfd;
    g_dri3.reply_offset = offset;
    g_dri3.reply_stride_override = stride_ovr;
    g_dri3.dri3_major = maj;
    g_dri3.dri3_minor = min;
    if (rgbx) {
        g_dri3.vis.red_mask = 0x000000FFUL;
        g_dri3.vis.blue_mask = 0x00FF0000UL;
    }

    tr_capture_x11_t *cap = tr_capture_x11_create(NULL, 60, on_dri3_frame, &g_dri3);
    CHECK(cap != NULL);
    CHECK(tr_capture_x11_start_with_libs(cap, &libs) == 0);
    wait_cond_timeout(3, pred_shm_2);
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);

    CHECK(g_dri3.dmabuf_frames == 0);
    CHECK(g_dri3.shm_frames >= 2);
    CHECK(g_dri3.shm_attach_calls >= 1);
    CHECK(g_dri3.shm_getimage_calls >= 2);
    if (maj < 1 || (maj == 1 && min < 2) || rgbx) {
        CHECK(g_dri3.create_pixmap_calls == 0);
    }
    CHECK(g_dri3.create_pixmap_calls == g_dri3.free_pixmap_calls);
    CHECK(g_dri3.create_gc_calls == g_dri3.free_gc_calls);
    check_all_dri3_fds_closed(0, g_dri3.issued_fd_count);
    destroy_dri3_mock();
}

static void test_dri3_fallbacks(void) {
    run_dri3_fallback_case(1, 64, 0, 1, 2, false);          /* offset[0] != 0 */
    run_dri3_fallback_case(2, 0, 0, 1, 2, false);           /* nfd == 2, close both fds */
    run_dri3_fallback_case(1, 0, 16u * 4u - 4u, 1, 2, false); /* stride < w*4 */
    run_dri3_fallback_case(1, 0, 0, 1, 1, false);           /* DRI3 < 1.2 */
    run_dri3_fallback_case(1, 0, 0, 1, 2, true);            /* RGBX visual */

    /* rep->width != w -> fallback to XShm, fd closed */
    tr_x11_libs_t libs;
    init_dri3_mock(&libs);
    g_dri3.reply_width_override = 8;
    tr_capture_x11_t *cap = tr_capture_x11_create(NULL, 60, on_dri3_frame, &g_dri3);
    CHECK(cap != NULL);
    CHECK(tr_capture_x11_start_with_libs(cap, &libs) == 0);
    wait_cond_timeout(3, pred_shm_2);
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);
    CHECK(g_dri3.dmabuf_frames == 0 && g_dri3.shm_frames >= 2);
    CHECK(g_dri3.create_pixmap_calls == g_dri3.free_pixmap_calls);
    check_all_dri3_fds_closed(0, g_dri3.issued_fd_count);
    destroy_dri3_mock();

    /* strides[0] * h > fd_size -> fallback to XShm, fd closed */
    init_dri3_mock(&libs);
    g_dri3.reply_fd_size = 64;
    cap = tr_capture_x11_create(NULL, 60, on_dri3_frame, &g_dri3);
    CHECK(cap != NULL);
    CHECK(tr_capture_x11_start_with_libs(cap, &libs) == 0);
    wait_cond_timeout(3, pred_shm_2);
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);
    CHECK(g_dri3.dmabuf_frames == 0 && g_dri3.shm_frames >= 2);
    CHECK(g_dri3.create_pixmap_calls == g_dri3.free_pixmap_calls);
    check_all_dri3_fds_closed(0, g_dri3.issued_fd_count);
    destroy_dri3_mock();

    /* XCopyArea source rect exceeds shrunk root attrs -> fallback to XShm */
    init_dri3_mock(&libs);
    g_dri3.shrink_root_attrs_after = 1;
    cap = tr_capture_x11_create(NULL, 60, on_dri3_frame, &g_dri3);
    CHECK(cap != NULL);
    CHECK(tr_capture_x11_start_with_libs(cap, &libs) == 0);
    wait_cond_timeout(3, pred_shm_2);
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);
    CHECK(g_dri3.dmabuf_frames == 0 && g_dri3.shm_frames >= 2);
    CHECK(g_dri3.create_pixmap_calls == 0);
    destroy_dri3_mock();
}

static void test_dri3_disable_from_on_frame(void) {
    tr_x11_libs_t libs;
    init_dri3_mock(&libs);

    tr_capture_x11_t *cap = tr_capture_x11_create(NULL, 60, on_dri3_frame, &g_dri3);
    CHECK(cap != NULL);
    g_dri3.cap_ref = cap;
    g_dri3.trigger_disable_in_cb = true;

    CHECK(tr_capture_x11_start_with_libs(cap, &libs) == 0);
    wait_cond_timeout(3, pred_shm_2);
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);

    CHECK(g_dri3.dmabuf_frames >= 1);
    CHECK(g_dri3.shm_frames >= 2);
    CHECK(g_dri3.dmabuf_fds_closed_on_shm);
    CHECK(g_dri3.create_pixmap_calls == g_dri3.free_pixmap_calls);
    CHECK(g_dri3.create_gc_calls == g_dri3.free_gc_calls);
    check_all_dri3_fds_closed(0, g_dri3.issued_fd_count);
    destroy_dri3_mock();
}

static void test_dri3_resize_rebuild(void) {
    tr_x11_libs_t libs;
    init_dri3_mock(&libs);
    g_dri3.fail_copy_on_mismatch = true;
    g_dri3.trigger_resize_in_cb = true;

    tr_capture_x11_t *cap = tr_capture_x11_create(NULL, 60, on_dri3_frame, &g_dri3);
    CHECK(cap != NULL);
    CHECK(tr_capture_x11_start_with_libs(cap, &libs) == 0);
    wait_cond_timeout(3, pred_dmabuf_new_1);
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);

    CHECK(g_dri3.dmabuf_old_frames >= 1);
    CHECK(g_dri3.dmabuf_new_frames >= 1);
    CHECK(g_dri3.pool1_fds_closed_on_new);
    CHECK(g_dri3.last_w == 20 && g_dri3.last_h == 8);
    CHECK(g_dri3.last_stride == 20u * 4u + 256u);
    CHECK(g_dri3.last_id > g_dri3.pool1_max_id);
    CHECK(g_dri3.shm_getimage_calls == 0);
    CHECK(g_dri3.create_pixmap_calls == 6 && g_dri3.free_pixmap_calls == 6);
    CHECK(g_dri3.create_gc_calls == 2 && g_dri3.free_gc_calls == 2);
    check_all_dri3_fds_closed(0, g_dri3.issued_fd_count);
    destroy_dri3_mock();
}

static void test_dri3_xrender_cursor_cache(void) {
    tr_x11_libs_t libs;
    init_dri3_mock(&libs);
    g_dri3.xrender_ext_present = true;
    g_dri3.xfixes_ext_present = true;
    g_dri3.cur_serial = 101;
    g_dri3.cur_w = 4;
    g_dri3.cur_h = 4;
    g_dri3.cur_xhot = 1;
    g_dri3.cur_yhot = 1;
    g_dri3.cur_x = 2;
    g_dri3.cur_y = 2;
    for (int i = 0; i < 16; i++) g_dri3.cur_pixels[i] = 0x80402010UL;

    tr_capture_x11_t *cap = tr_capture_x11_create(NULL, 60, on_dri3_frame, &g_dri3);
    CHECK(cap != NULL);
    tr_capture_x11_set_show_cursor(cap, true);
    CHECK(tr_capture_x11_start_with_libs(cap, &libs) == 0);

    wait_cond_timeout(3, pred_dmabuf_2);
    pthread_mutex_lock(&g_dri3.mu);
    CHECK(g_dri3.putimage_calls == 1);
    CHECK(g_dri3.last_put_w == 4 && g_dri3.last_put_h == 4);
    CHECK(g_dri3.composite_calls >= 2);
    CHECK(g_dri3.last_comp_op == TR_X11_PICT_OP_OVER);
    CHECK(g_dri3.last_comp_src_x == 0 && g_dri3.last_comp_src_y == 0);
    CHECK(g_dri3.last_comp_dst_x == 1 && g_dri3.last_comp_dst_y == 1);
    CHECK(g_dri3.last_comp_w == 4 && g_dri3.last_comp_h == 4);

    /* Change cursor serial and place partially off top-left edge: ox=-1, oy=-2 */
    g_dri3.cur_serial = 102;
    g_dri3.cur_w = 6;
    g_dri3.cur_h = 6;
    g_dri3.cur_xhot = 2;
    g_dri3.cur_yhot = 3;
    g_dri3.cur_x = 1;
    g_dri3.cur_y = 1;
    g_dri3.dmabuf_frames = 0;
    pthread_mutex_unlock(&g_dri3.mu);

    wait_cond_timeout(3, pred_dmabuf_2);
    pthread_mutex_lock(&g_dri3.mu);
    CHECK(g_dri3.putimage_calls == 2);
    CHECK(g_dri3.last_put_w == 6 && g_dri3.last_put_h == 6);
    CHECK(g_dri3.last_comp_src_x == 1 && g_dri3.last_comp_src_y == 2);
    CHECK(g_dri3.last_comp_dst_x == 0 && g_dri3.last_comp_dst_y == 0);
    CHECK(g_dri3.last_comp_w == 5 && g_dri3.last_comp_h == 4);

    /* Move cursor completely outside target bounds: must skip XRenderComposite */
    g_dri3.cur_x = 100;
    g_dri3.cur_y = 100;
    g_dri3.dmabuf_frames = 0;
    pthread_mutex_unlock(&g_dri3.mu);

    wait_cond_timeout(3, pred_dmabuf_3);
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);

    CHECK(g_dri3.putimage_calls == 2);
    CHECK(g_dri3.offscreen_cursor_queried);
    CHECK(g_dri3.offscreen_comp_calls == 0);
    CHECK(g_dri3.create_pixmap_calls == g_dri3.free_pixmap_calls);
    CHECK(g_dri3.create_pic_calls == g_dri3.free_pic_calls);
    CHECK(g_dri3.create_gc_calls == g_dri3.free_gc_calls);
    check_all_dri3_fds_closed(0, g_dri3.issued_fd_count);
    destroy_dri3_mock();
}

static void test_dri3_disable_15fps_no_stale_settle(void) {
    tr_x11_libs_t libs;
    init_dri3_mock(&libs);

    tr_capture_x11_t *cap = tr_capture_x11_create(NULL, 15, on_dri3_frame, &g_dri3);
    CHECK(cap != NULL);
    g_dri3.cap_ref = cap;
    g_dri3.trigger_disable_in_cb = true;

    CHECK(tr_capture_x11_start_with_libs(cap, &libs) == 0);
    wait_cond_timeout(3, pred_shm_2);
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);

    CHECK(g_dri3.dmabuf_frames == 1);
    CHECK(g_dri3.dmabuf_after_disable == 0);
    CHECK(g_dri3.shm_frames >= 2);
    CHECK(g_dri3.dmabuf_fds_closed_on_shm);
    check_all_dri3_fds_closed(0, g_dri3.issued_fd_count);
    destroy_dri3_mock();
}

static void test_dri3_cursor_error_and_oversize(void) {
    tr_x11_libs_t libs;
    init_dri3_mock(&libs);
    g_dri3.xrender_ext_present = true;
    g_dri3.xfixes_ext_present = true;
    g_dri3.fail_sync_after_putimage = true;
    g_dri3.cur_serial = 201;
    g_dri3.cur_w = 4;
    g_dri3.cur_h = 4;
    g_dri3.cur_x = 2;
    g_dri3.cur_y = 2;

    tr_capture_x11_t *cap = tr_capture_x11_create(NULL, 60, on_dri3_frame, &g_dri3);
    CHECK(cap != NULL);
    tr_capture_x11_set_show_cursor(cap, true);
    CHECK(tr_capture_x11_start_with_libs(cap, &libs) == 0);
    wait_cond_timeout(3, pred_dmabuf_3);
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);

    CHECK(g_dri3.putimage_calls == 1);
    CHECK(g_dri3.composite_calls == 0);
    CHECK(g_dri3.dmabuf_frames >= 3);
    CHECK(g_dri3.shm_frames == 0);
    CHECK(g_dri3.shm_attach_calls == 0);
    CHECK(g_dri3.create_pixmap_calls == g_dri3.free_pixmap_calls);
    CHECK(g_dri3.create_pic_calls == g_dri3.free_pic_calls);
    CHECK(g_dri3.create_gc_calls == g_dri3.free_gc_calls);
    check_all_dri3_fds_closed(0, g_dri3.issued_fd_count);
    destroy_dri3_mock();

    /* 513x513 cursor must be skipped without uploading */
    init_dri3_mock(&libs);
    g_dri3.xrender_ext_present = true;
    g_dri3.xfixes_ext_present = true;
    g_dri3.cur_serial = 202;
    g_dri3.cur_w = 513;
    g_dri3.cur_h = 513;
    g_dri3.cur_x = 2;
    g_dri3.cur_y = 2;

    cap = tr_capture_x11_create(NULL, 60, on_dri3_frame, &g_dri3);
    CHECK(cap != NULL);
    tr_capture_x11_set_show_cursor(cap, true);
    CHECK(tr_capture_x11_start_with_libs(cap, &libs) == 0);
    wait_cond_timeout(3, pred_dmabuf_2);
    tr_capture_x11_stop(cap);
    tr_capture_x11_destroy(cap);

    CHECK(g_dri3.dmabuf_frames >= 2);
    CHECK(g_dri3.putimage_calls == 0);
    CHECK(g_dri3.composite_calls == 0);
    CHECK(g_dri3.create_pixmap_calls == 3 && g_dri3.free_pixmap_calls == 3);
    check_all_dri3_fds_closed(0, g_dri3.issued_fd_count);
    destroy_dri3_mock();
}

int main(void) {
    test_x11_abi_load_unload();
    test_clip_rect_to_root();
    test_ximage_format_and_conversion();
    test_live_root_attrs_override_cached_size();
    test_capture_resize_recovery_and_bad_format();
    test_dri3_export_and_pool();
    test_dri3_fallbacks();
    test_dri3_disable_from_on_frame();
    test_dri3_disable_15fps_no_stale_settle();
    test_dri3_resize_rebuild();
    test_dri3_xrender_cursor_cache();
    test_dri3_cursor_error_and_oversize();
    test_select_display_and_norm_pos();
    test_composite_cursor_argb();
    test_xvfb_capture_live();
    printf("test_x11_capture: PASS\n");
    return 0;
}
