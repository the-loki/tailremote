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

int main(void) {
    test_x11_abi_load_unload();
    test_clip_rect_to_root();
    test_select_display_and_norm_pos();
    test_composite_cursor_argb();
    test_xvfb_capture_live();
    printf("test_x11_capture: PASS\n");
    return 0;
}
