#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "util/tr_x11_abi.h"

#include <dlfcn.h>
#include <pthread.h>
#include <string.h>

static pthread_mutex_t g_x11_init_mu = PTHREAD_MUTEX_INITIALIZER;
static bool g_x11_threads_inited = false;
static bool g_x11_err_handler_installed = false;

static _Thread_local uint64_t g_x11_err_count = 0;
static _Thread_local unsigned char g_x11_last_err_code = 0;

static int x11_nonfatal_error_handler(Display *dpy, XErrorEvent *ev) {
    (void)dpy;
    if (ev) {
        g_x11_last_err_code = ev->error_code;
    }
    g_x11_err_count++;
    return 0;
}

static bool load_sym(void *so, const char *name, void *out_fn) {
    void *sym = dlsym(so, name);
    if (!sym) {
        return false;
    }
    memcpy(out_fn, &sym, sizeof(sym));
    return true;
}

#define LOAD_REQ(so, field) do { \
    if (!load_sym((so), #field, &libs->field)) goto fail; \
} while (0)

#define LOAD_OPT_ALL(so, ok_flag, field) do { \
    if (!load_sym((so), #field, &libs->field)) (ok_flag) = false; \
} while (0)

static void close_so(void **so) {
    if (so && *so) {
        dlclose(*so);
        *so = NULL;
    }
}

bool tr_x11_load(tr_x11_libs_t *libs) {
    if (!libs) {
        return false;
    }
    memset(libs, 0, sizeof(*libs));

    /* Pin libX11 once loaded: XInitThreads() and XSetErrorHandler() mutate
     * irreversible process-global state inside libX11.so.6, so unmapping and
     * reloading it would leave our static init flags stale and lose the handler. */
    libs->x11_so = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE);
    if (!libs->x11_so) {
        return false;
    }

    LOAD_REQ(libs->x11_so, XInitThreads);
    LOAD_REQ(libs->x11_so, XOpenDisplay);
    LOAD_REQ(libs->x11_so, XCloseDisplay);
    LOAD_REQ(libs->x11_so, XConnectionNumber);
    LOAD_REQ(libs->x11_so, XDefaultScreen);
    LOAD_REQ(libs->x11_so, XRootWindow);
    LOAD_REQ(libs->x11_so, XDefaultRootWindow);
    LOAD_REQ(libs->x11_so, XDisplayWidth);
    LOAD_REQ(libs->x11_so, XDisplayHeight);
    LOAD_REQ(libs->x11_so, XDefaultDepth);
    LOAD_REQ(libs->x11_so, XDefaultVisual);
    LOAD_REQ(libs->x11_so, XDefaultColormap);
    LOAD_REQ(libs->x11_so, XFlush);
    LOAD_REQ(libs->x11_so, XSync);
    LOAD_REQ(libs->x11_so, XPending);
    LOAD_REQ(libs->x11_so, XEventsQueued);
    LOAD_REQ(libs->x11_so, XNextEvent);
    LOAD_REQ(libs->x11_so, XSetErrorHandler);
    LOAD_REQ(libs->x11_so, XFree);
    LOAD_REQ(libs->x11_so, XResetScreenSaver);
    LOAD_REQ(libs->x11_so, XForceScreenSaver);

    LOAD_REQ(libs->x11_so, XInternAtom);
    LOAD_REQ(libs->x11_so, XInternAtoms);
    LOAD_REQ(libs->x11_so, XGetAtomName);
    LOAD_REQ(libs->x11_so, XGetWindowProperty);
    LOAD_REQ(libs->x11_so, XChangeProperty);
    LOAD_REQ(libs->x11_so, XDeleteProperty);
    LOAD_REQ(libs->x11_so, XGetSelectionOwner);
    LOAD_REQ(libs->x11_so, XConvertSelection);
    LOAD_REQ(libs->x11_so, XGetTextProperty);
    LOAD_REQ(libs->x11_so, XFreeStringList);
    LOAD_REQ(libs->x11_so, XGetWMName);
    LOAD_REQ(libs->x11_so, XGetClassHint);
    LOAD_REQ(libs->x11_so, XAllocClassHint);
    LOAD_REQ(libs->x11_so, XSetClassHint);
    LOAD_REQ(libs->x11_so, XAllocSizeHints);
    LOAD_REQ(libs->x11_so, XSetWMNormalHints);
    LOAD_REQ(libs->x11_so, XSetWMProtocols);
    LOAD_REQ(libs->x11_so, XStoreName);

    LOAD_REQ(libs->x11_so, XGetWindowAttributes);
    LOAD_REQ(libs->x11_so, XTranslateCoordinates);
    LOAD_REQ(libs->x11_so, XQueryPointer);
    LOAD_REQ(libs->x11_so, XQueryTree);
    LOAD_REQ(libs->x11_so, XCreateWindow);
    LOAD_REQ(libs->x11_so, XCreateSimpleWindow);
    LOAD_REQ(libs->x11_so, XDestroyWindow);
    LOAD_REQ(libs->x11_so, XMapWindow);
    LOAD_REQ(libs->x11_so, XUnmapWindow);
    LOAD_REQ(libs->x11_so, XSelectInput);
    LOAD_REQ(libs->x11_so, XSendEvent);
    LOAD_REQ(libs->x11_so, XRaiseWindow);
    LOAD_REQ(libs->x11_so, XMoveResizeWindow);
    LOAD_REQ(libs->x11_so, XResizeWindow);
    LOAD_REQ(libs->x11_so, XDefineCursor);
    LOAD_REQ(libs->x11_so, XCreateFontCursor);
    LOAD_REQ(libs->x11_so, XFreeCursor);
    LOAD_REQ(libs->x11_so, XCreateGC);
    LOAD_REQ(libs->x11_so, XFreeGC);
    LOAD_REQ(libs->x11_so, XSetSubwindowMode);
    LOAD_REQ(libs->x11_so, XQueryExtension);
    LOAD_REQ(libs->x11_so, XCreatePixmap);
    LOAD_REQ(libs->x11_so, XFreePixmap);
    LOAD_REQ(libs->x11_so, XCopyArea);

    LOAD_REQ(libs->x11_so, XGetImage);
    LOAD_REQ(libs->x11_so, XCreateImage);
    LOAD_REQ(libs->x11_so, XInitImage);
    LOAD_REQ(libs->x11_so, XPutImage);
    LOAD_REQ(libs->x11_so, XDestroyImage);

    LOAD_REQ(libs->x11_so, XKeysymToKeycode);
    LOAD_REQ(libs->x11_so, XLookupKeysym);
    LOAD_REQ(libs->x11_so, XLookupString);
    LOAD_REQ(libs->x11_so, XStringToKeysym);
    LOAD_REQ(libs->x11_so, XKeysymToString);
    LOAD_REQ(libs->x11_so, XDisplayKeycodes);
    LOAD_REQ(libs->x11_so, XGetKeyboardMapping);
    LOAD_REQ(libs->x11_so, XQueryKeymap);
    LOAD_REQ(libs->x11_so, XRefreshKeyboardMapping);
    LOAD_REQ(libs->x11_so, XGetModifierMapping);
    LOAD_REQ(libs->x11_so, XFreeModifiermap);

    pthread_mutex_lock(&g_x11_init_mu);
    if (!g_x11_threads_inited) {
        (void)libs->XInitThreads();
        g_x11_threads_inited = true;
    }
    pthread_mutex_unlock(&g_x11_init_mu);

    libs->xext_so = dlopen("libXext.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (libs->xext_so) {
        bool shm_ok = true;
        LOAD_OPT_ALL(libs->xext_so, shm_ok, XShmQueryExtension);
        LOAD_OPT_ALL(libs->xext_so, shm_ok, XShmQueryVersion);
        LOAD_OPT_ALL(libs->xext_so, shm_ok, XShmPixmapFormat);
        LOAD_OPT_ALL(libs->xext_so, shm_ok, XShmAttach);
        LOAD_OPT_ALL(libs->xext_so, shm_ok, XShmDetach);
        LOAD_OPT_ALL(libs->xext_so, shm_ok, XShmCreateImage);
        LOAD_OPT_ALL(libs->xext_so, shm_ok, XShmGetImage);
        LOAD_OPT_ALL(libs->xext_so, shm_ok, XShmPutImage);
        libs->has_shm = shm_ok;

        bool dpms_ok = true;
        LOAD_OPT_ALL(libs->xext_so, dpms_ok, DPMSQueryExtension);
        LOAD_OPT_ALL(libs->xext_so, dpms_ok, DPMSCapable);
        LOAD_OPT_ALL(libs->xext_so, dpms_ok, DPMSInfo);
        LOAD_OPT_ALL(libs->xext_so, dpms_ok, DPMSForceLevel);
        libs->has_dpms = dpms_ok;
    }

    libs->xfixes_so = dlopen("libXfixes.so.3", RTLD_LAZY | RTLD_LOCAL);
    if (libs->xfixes_so) {
        bool ok = true;
        LOAD_OPT_ALL(libs->xfixes_so, ok, XFixesQueryExtension);
        LOAD_OPT_ALL(libs->xfixes_so, ok, XFixesQueryVersion);
        LOAD_OPT_ALL(libs->xfixes_so, ok, XFixesGetCursorImage);
        libs->has_xfixes = ok;
    }

    libs->xrandr_so = dlopen("libXrandr.so.2", RTLD_LAZY | RTLD_LOCAL);
    if (libs->xrandr_so) {
        bool ok = true;
        LOAD_OPT_ALL(libs->xrandr_so, ok, XRRQueryExtension);
        LOAD_OPT_ALL(libs->xrandr_so, ok, XRRQueryVersion);
        LOAD_OPT_ALL(libs->xrandr_so, ok, XRRGetScreenResources);
        LOAD_OPT_ALL(libs->xrandr_so, ok, XRRGetScreenResourcesCurrent);
        LOAD_OPT_ALL(libs->xrandr_so, ok, XRRFreeScreenResources);
        LOAD_OPT_ALL(libs->xrandr_so, ok, XRRGetOutputInfo);
        LOAD_OPT_ALL(libs->xrandr_so, ok, XRRFreeOutputInfo);
        LOAD_OPT_ALL(libs->xrandr_so, ok, XRRGetCrtcInfo);
        LOAD_OPT_ALL(libs->xrandr_so, ok, XRRFreeCrtcInfo);
        LOAD_OPT_ALL(libs->xrandr_so, ok, XRRGetOutputPrimary);
        libs->has_xrandr = ok;
    }

    libs->xtst_so = dlopen("libXtst.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (libs->xtst_so) {
        bool ok = true;
        LOAD_OPT_ALL(libs->xtst_so, ok, XTestQueryExtension);
        LOAD_OPT_ALL(libs->xtst_so, ok, XTestFakeKeyEvent);
        LOAD_OPT_ALL(libs->xtst_so, ok, XTestFakeButtonEvent);
        LOAD_OPT_ALL(libs->xtst_so, ok, XTestFakeMotionEvent);
        LOAD_OPT_ALL(libs->xtst_so, ok, XTestFakeRelativeMotionEvent);
        LOAD_OPT_ALL(libs->xtst_so, ok, XTestGrabControl);
        libs->has_xtst = ok;
    }

    libs->x11_xcb_so = dlopen("libX11-xcb.so.1", RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE);
    /* Pin libxcb-dri3 and libXrender: libXrender hooks XESetCloseDisplay into libX11,
     * so unmapping before a Display closes would jump into freed code. */
    libs->xcb_dri3_so = dlopen("libxcb-dri3.so.0", RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE);
    if (libs->x11_xcb_so && libs->xcb_dri3_so) {
        bool ok = true;
        LOAD_OPT_ALL(libs->x11_xcb_so, ok, XGetXCBConnection);
        LOAD_OPT_ALL(libs->xcb_dri3_so, ok, xcb_dri3_query_version);
        LOAD_OPT_ALL(libs->xcb_dri3_so, ok, xcb_dri3_query_version_reply);
        LOAD_OPT_ALL(libs->xcb_dri3_so, ok, xcb_dri3_buffers_from_pixmap);
        LOAD_OPT_ALL(libs->xcb_dri3_so, ok, xcb_dri3_buffers_from_pixmap_reply);
        LOAD_OPT_ALL(libs->xcb_dri3_so, ok, xcb_dri3_buffers_from_pixmap_strides);
        LOAD_OPT_ALL(libs->xcb_dri3_so, ok, xcb_dri3_buffers_from_pixmap_offsets);
        LOAD_OPT_ALL(libs->xcb_dri3_so, ok, xcb_dri3_buffers_from_pixmap_reply_fds);
        libs->has_dri3 = ok;
    }

    libs->xrender_so = dlopen("libXrender.so.1", RTLD_LAZY | RTLD_LOCAL | RTLD_NODELETE);
    if (libs->xrender_so) {
        bool ok = true;
        LOAD_OPT_ALL(libs->xrender_so, ok, XRenderQueryExtension);
        LOAD_OPT_ALL(libs->xrender_so, ok, XRenderFindVisualFormat);
        LOAD_OPT_ALL(libs->xrender_so, ok, XRenderFindStandardFormat);
        LOAD_OPT_ALL(libs->xrender_so, ok, XRenderCreatePicture);
        LOAD_OPT_ALL(libs->xrender_so, ok, XRenderFreePicture);
        LOAD_OPT_ALL(libs->xrender_so, ok, XRenderComposite);
        libs->has_xrender = ok;
    }

    return true;

fail:
    tr_x11_unload(libs);
    return false;
}

void tr_x11_unload(tr_x11_libs_t *libs) {
    if (!libs) {
        return;
    }
    close_so(&libs->xrender_so);
    close_so(&libs->xcb_dri3_so);
    close_so(&libs->x11_xcb_so);
    close_so(&libs->xtst_so);
    close_so(&libs->xrandr_so);
    close_so(&libs->xfixes_so);
    close_so(&libs->xext_so);
    close_so(&libs->x11_so);
    memset(libs, 0, sizeof(*libs));
}

void tr_x11_install_error_handler(const tr_x11_libs_t *libs) {
    if (!libs || !libs->XSetErrorHandler) {
        return;
    }
    pthread_mutex_lock(&g_x11_init_mu);
    if (!g_x11_err_handler_installed) {
        (void)libs->XSetErrorHandler(x11_nonfatal_error_handler);
        g_x11_err_handler_installed = true;
    }
    pthread_mutex_unlock(&g_x11_init_mu);
}

uint64_t tr_x11_error_count(void) {
    return g_x11_err_count;
}

unsigned char tr_x11_last_error_code(void) {
    return g_x11_last_err_code;
}
