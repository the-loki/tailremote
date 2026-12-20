#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Minimal runtime ABI declarations for X11 libraries loaded lazily via dlopen():
 *   - libX11.so.6    (required)
 *   - libXext.so.6   (optional: XShm + DPMS)
 *   - libXfixes.so.3 (optional: cursor image)
 *   - libXrandr.so.2 (optional: multi-monitor enumeration)
 *   - libXtst.so.6   (optional: XTest input injection)
 *   - libX11-xcb.so.1 + libxcb-dri3.so.0 (optional: DRI3 DMA-BUF zero-copy capture)
 *   - libXrender.so.1 (optional: GPU cursor compositing)
 *
 * Keeps builds and packages free of hard X11 compile/runtime dependencies.
 */

struct _XDisplay;
struct _XScreen;
struct _XGC;
struct _XImage;
struct _XRenderPictureAttributes;
struct xcb_connection_t;

typedef struct _XDisplay Display;
typedef struct _XScreen Screen;
typedef struct _XGC *GC;
typedef struct _XRenderPictureAttributes XRenderPictureAttributes;
typedef struct xcb_connection_t xcb_connection_t;

typedef unsigned long XID;
typedef unsigned long VisualID;
typedef unsigned long Time;
typedef unsigned long Atom;
typedef unsigned long KeySym;
typedef unsigned char KeyCode;
typedef int Bool;
typedef int Status;
typedef char *XPointer;

typedef XID Window;
typedef XID Drawable;
typedef XID Pixmap;
typedef XID Cursor;
typedef XID Colormap;
typedef XID PictFormat;
typedef XID Picture;
typedef XID ShmSeg;
typedef XID RROutput;
typedef XID RRCrtc;
typedef XID RRMode;
typedef uint32_t xcb_pixmap_t;

typedef unsigned short tr_x11_card16_t;
typedef unsigned short tr_x11_conn_t;
typedef unsigned short tr_x11_subpixel_t;
typedef unsigned short tr_x11_rotation_t;
typedef unsigned long tr_x11_mode_flags_t;

enum {
    TR_X11_NONE               = 0L,
    TR_X11_COPY_FROM_PARENT   = 0L,
    TR_X11_ANY_PROPERTY_TYPE  = 0L,
    TR_X11_CURRENT_TIME       = 0L,
    TR_X11_SUCCESS            = 0,
    TR_X11_BAD_REQUEST        = 1,
    TR_X11_BAD_WINDOW         = 3,
    TR_X11_BAD_MATCH          = 8,
    TR_X11_BAD_DRAWABLE       = 9,
    TR_X11_BAD_ACCESS         = 10,
    TR_X11_INPUT_OUTPUT       = 1,
    TR_X11_IS_VIEWABLE        = 2,
    TR_X11_PROP_MODE_REPLACE  = 0,
    TR_X11_ZPIXMAP            = 2,
    TR_X11_TRUE_COLOR         = 4,
    TR_X11_LSB_FIRST          = 0,
    TR_X11_MSB_FIRST          = 1,
    TR_X11_ALL_PLANES         = ~0L,
    TR_X11_RR_CONNECTED       = 0,
    TR_X11_RR_DISCONNECTED    = 1,
    TR_X11_RR_UNKNOWN_CONN    = 2,
    TR_X11_DPMS_MODE_ON       = 0,
    TR_X11_DPMS_MODE_STANDBY  = 1,
    TR_X11_DPMS_MODE_SUSPEND  = 2,
    TR_X11_DPMS_MODE_OFF      = 3,
    TR_X11_SAVER_RESET        = 0,
    TR_X11_XC_HAND2           = 60,
    TR_X11_XC_LEFT_PTR        = 68,
    TR_X11_XC_XTERM           = 152,
    TR_X11_QUEUED_AFTER_READING = 1,
    TR_X11_INCLUDE_INFERIORS  = 1,
    TR_X11_PICT_STANDARD_ARGB32 = 0,
    TR_X11_PICT_OP_OVER       = 3,
};

enum {
    TR_X11_KEY_PRESS          = 2,
    TR_X11_KEY_RELEASE        = 3,
    TR_X11_BUTTON_PRESS       = 4,
    TR_X11_BUTTON_RELEASE     = 5,
    TR_X11_MOTION_NOTIFY      = 6,
    TR_X11_ENTER_NOTIFY       = 7,
    TR_X11_LEAVE_NOTIFY       = 8,
    TR_X11_EXPOSE             = 12,
    TR_X11_DESTROY_NOTIFY     = 17,
    TR_X11_CONFIGURE_NOTIFY   = 22,
    TR_X11_PROPERTY_NOTIFY    = 28,
    TR_X11_SELECTION_NOTIFY   = 31,
    TR_X11_CLIENT_MESSAGE     = 33,
    TR_X11_MAPPING_NOTIFY     = 34,
};

enum {
    TR_X11_PROPERTY_NEW_VALUE = 0,
};

enum {
    TR_X11_KEY_PRESS_MASK       = 1L << 0,
    TR_X11_KEY_RELEASE_MASK     = 1L << 1,
    TR_X11_BUTTON_PRESS_MASK    = 1L << 2,
    TR_X11_BUTTON_RELEASE_MASK  = 1L << 3,
    TR_X11_ENTER_WINDOW_MASK    = 1L << 4,
    TR_X11_LEAVE_WINDOW_MASK    = 1L << 5,
    TR_X11_POINTER_MOTION_MASK  = 1L << 6,
    TR_X11_EXPOSURE_MASK        = 1L << 15,
    TR_X11_STRUCTURE_NOTIFY_MASK = 1L << 17,
    TR_X11_FOCUS_CHANGE_MASK    = 1L << 21,
    TR_X11_PROPERTY_CHANGE_MASK = 1L << 22,
};

enum {
    TR_X11_SHIFT_MASK   = 1u << 0,
    TR_X11_LOCK_MASK    = 1u << 1,
    TR_X11_CONTROL_MASK = 1u << 2,
    TR_X11_MOD1_MASK    = 1u << 3,
    TR_X11_MOD2_MASK    = 1u << 4,
    TR_X11_MOD4_MASK    = 1u << 6,
};

enum {
    TR_X11_P_SIZE     = 1L << 3,
    TR_X11_P_MIN_SIZE = 1L << 4,
    TR_X11_P_MAX_SIZE = 1L << 5,
};

enum {
    TR_X11_CW_BACK_PIXEL  = 1L << 1,
    TR_X11_CW_BORDER_PIXEL = 1L << 3,
    TR_X11_CW_EVENT_MASK  = 1L << 11,
    TR_X11_CW_COLORMAP    = 1L << 13,
};

enum {
    TR_X11_BUTTON1 = 1,
    TR_X11_BUTTON2 = 2,
    TR_X11_BUTTON3 = 3,
    TR_X11_BUTTON4 = 4,
    TR_X11_BUTTON5 = 5,
    TR_X11_BUTTON6 = 6,
    TR_X11_BUTTON7 = 7,
    TR_X11_BUTTON8 = 8,
    TR_X11_BUTTON9 = 9,
};

typedef struct {
    void *ext_data;
    VisualID visualid;
#if defined(__cplusplus)
    int c_class;
#else
    int class;
#endif
    unsigned long red_mask, green_mask, blue_mask;
    int bits_per_rgb;
    int map_entries;
} Visual;

typedef struct {
    Pixmap background_pixmap;
    unsigned long background_pixel;
    Pixmap border_pixmap;
    unsigned long border_pixel;
    int bit_gravity;
    int win_gravity;
    int backing_store;
    unsigned long backing_planes;
    unsigned long backing_pixel;
    Bool save_under;
    long event_mask;
    long do_not_propagate_mask;
    Bool override_redirect;
    Colormap colormap;
    Cursor cursor;
} XSetWindowAttributes;

typedef struct {
    int x, y;
    int width, height;
    int border_width;
    int depth;
    Visual *visual;
    Window root;
#if defined(__cplusplus)
    int c_class;
#else
    int class;
#endif
    int bit_gravity;
    int win_gravity;
    int backing_store;
    unsigned long backing_planes;
    unsigned long backing_pixel;
    Bool save_under;
    Colormap colormap;
    Bool map_installed;
    int map_state;
    long all_event_masks;
    long your_event_mask;
    long do_not_propagate_mask;
    Bool override_redirect;
    Screen *screen;
} XWindowAttributes;

typedef struct _XImage {
    int width, height;
    int xoffset;
    int format;
    char *data;
    int byte_order;
    int bitmap_unit;
    int bitmap_bit_order;
    int bitmap_pad;
    int depth;
    int bytes_per_line;
    int bits_per_pixel;
    unsigned long red_mask;
    unsigned long green_mask;
    unsigned long blue_mask;
    XPointer obdata;
    struct {
        struct _XImage *(*create_image)(Display *, Visual *, unsigned int, int, int,
                                        char *, unsigned int, unsigned int, int, int);
        int (*destroy_image)(struct _XImage *);
        unsigned long (*get_pixel)(struct _XImage *, int, int);
        int (*put_pixel)(struct _XImage *, int, int, unsigned long);
        struct _XImage *(*sub_image)(struct _XImage *, int, int, unsigned int, unsigned int);
        int (*add_pixel)(struct _XImage *, long);
    } f;
} XImage;

typedef struct {
    long flags;
    int x, y;
    int width, height;
    int min_width, min_height;
    int max_width, max_height;
    int width_inc, height_inc;
    struct {
        int x;
        int y;
    } min_aspect, max_aspect;
    int base_width, base_height;
    int win_gravity;
} XSizeHints;

typedef struct {
    unsigned char *value;
    Atom encoding;
    int format;
    unsigned long nitems;
} XTextProperty;

typedef struct {
    char *res_name;
    char *res_class;
} XClassHint;

typedef struct {
    int type;
    Display *display;
    XID resourceid;
    unsigned long serial;
    unsigned char error_code;
    unsigned char request_code;
    unsigned char minor_code;
} XErrorEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
} XAnyEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    Window root;
    Window subwindow;
    Time time;
    int x, y;
    int x_root, y_root;
    unsigned int state;
    unsigned int keycode;
    Bool same_screen;
} XKeyEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    Window root;
    Window subwindow;
    Time time;
    int x, y;
    int x_root, y_root;
    unsigned int state;
    unsigned int button;
    Bool same_screen;
} XButtonEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    Window root;
    Window subwindow;
    Time time;
    int x, y;
    int x_root, y_root;
    unsigned int state;
    char is_hint;
    Bool same_screen;
} XMotionEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    Window root;
    Window subwindow;
    Time time;
    int x, y;
    int x_root, y_root;
    int mode;
    int detail;
    Bool same_screen;
    Bool focus;
    unsigned int state;
} XCrossingEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    int x, y;
    int width, height;
    int count;
} XExposeEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window event;
    Window window;
    int x, y;
    int width, height;
    int border_width;
    Window above;
    Bool override_redirect;
} XConfigureEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    Atom atom;
    Time time;
    int state;
} XPropertyEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window requestor;
    Atom selection;
    Atom target;
    Atom property;
    Time time;
} XSelectionEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    Atom message_type;
    int format;
    union {
        char b[20];
        short s[10];
        long l[5];
    } data;
} XClientMessageEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    int request;
    int first_keycode;
    int count;
} XMappingEvent;

typedef union {
    int type;
    XAnyEvent xany;
    XKeyEvent xkey;
    XButtonEvent xbutton;
    XMotionEvent xmotion;
    XCrossingEvent xcrossing;
    XExposeEvent xexpose;
    XConfigureEvent xconfigure;
    XPropertyEvent xproperty;
    XSelectionEvent xselection;
    XClientMessageEvent xclient;
    XMappingEvent xmapping;
    long pad[24];
} XEvent;

typedef struct {
    int max_keypermod;
    KeyCode *modifiermap;
} XModifierKeymap;

typedef struct {
    ShmSeg shmseg;
    int shmid;
    char *shmaddr;
    Bool readOnly;
} XShmSegmentInfo;

typedef struct {
    short x, y;
    unsigned short width, height;
    unsigned short xhot, yhot;
    unsigned long cursor_serial;
    unsigned long *pixels;
    Atom atom;
    const char *name;
} XFixesCursorImage;

typedef struct {
    RRMode id;
    unsigned int width;
    unsigned int height;
    unsigned long dotClock;
    unsigned int hSyncStart;
    unsigned int hSyncEnd;
    unsigned int hTotal;
    unsigned int hSkew;
    unsigned int vSyncStart;
    unsigned int vSyncEnd;
    unsigned int vTotal;
    char *name;
    unsigned int nameLength;
    tr_x11_mode_flags_t modeFlags;
} XRRModeInfo;

typedef struct {
    Time timestamp;
    Time configTimestamp;
    int ncrtc;
    RRCrtc *crtcs;
    int noutput;
    RROutput *outputs;
    int nmode;
    XRRModeInfo *modes;
} XRRScreenResources;

typedef struct {
    Time timestamp;
    RRCrtc crtc;
    char *name;
    int nameLen;
    unsigned long mm_width;
    unsigned long mm_height;
    tr_x11_conn_t connection;
    tr_x11_subpixel_t subpixel_order;
    int ncrtc;
    RRCrtc *crtcs;
    int nclone;
    RROutput *clones;
    int nmode;
    int npreferred;
    RRMode *modes;
} XRROutputInfo;

typedef struct {
    Time timestamp;
    int x, y;
    unsigned int width, height;
    RRMode mode;
    tr_x11_rotation_t rotation;
    int noutput;
    RROutput *outputs;
    tr_x11_rotation_t rotations;
    int npossible;
    RROutput *possible;
} XRRCrtcInfo;

typedef struct {
    unsigned int sequence;
} xcb_dri3_query_version_cookie_t;

typedef struct {
    uint8_t response_type;
    uint8_t pad0;
    uint16_t sequence;
    uint32_t length;
    uint32_t major_version;
    uint32_t minor_version;
} xcb_dri3_query_version_reply_t;

typedef struct {
    unsigned int sequence;
} xcb_dri3_buffers_from_pixmap_cookie_t;

typedef struct {
    uint8_t response_type;
    uint8_t nfd;
    uint16_t sequence;
    uint32_t length;
    uint16_t width;
    uint16_t height;
    uint8_t pad0[4];
    uint64_t modifier;
    uint8_t depth;
    uint8_t bpp;
    uint8_t pad1[6];
} xcb_dri3_buffers_from_pixmap_reply_t;

typedef struct {
    uint8_t response_type;
    uint8_t error_code;
    uint16_t sequence;
    uint32_t resource_id;
    uint16_t minor_code;
    uint8_t major_code;
    uint8_t pad0;
    uint32_t pad[5];
    uint32_t full_sequence;
} xcb_generic_error_t;

typedef struct {
    short red;
    short redMask;
    short green;
    short greenMask;
    short blue;
    short blueMask;
    short alpha;
    short alphaMask;
} XRenderDirectFormat;

typedef struct {
    PictFormat id;
    int type;
    int depth;
    XRenderDirectFormat direct;
    Colormap colormap;
} XRenderPictFormat;

typedef int (*tr_x11_error_handler_t)(Display *, XErrorEvent *);

typedef struct {
    void *x11_so;
    void *xext_so;
    void *xfixes_so;
    void *xrandr_so;
    void *xtst_so;
    void *x11_xcb_so;
    void *xcb_dri3_so;
    void *xrender_so;

    bool has_shm;
    bool has_dpms;
    bool has_xfixes;
    bool has_xrandr;
    bool has_xtst;
    bool has_dri3;
    bool has_xrender;

    /* libX11.so.6 */
    Status (*XInitThreads)(void);
    Display *(*XOpenDisplay)(const char *display_name);
    int (*XCloseDisplay)(Display *dpy);
    int (*XConnectionNumber)(Display *dpy);
    int (*XDefaultScreen)(Display *dpy);
    Window (*XRootWindow)(Display *dpy, int screen_number);
    Window (*XDefaultRootWindow)(Display *dpy);
    int (*XDisplayWidth)(Display *dpy, int screen_number);
    int (*XDisplayHeight)(Display *dpy, int screen_number);
    int (*XDefaultDepth)(Display *dpy, int screen_number);
    Visual *(*XDefaultVisual)(Display *dpy, int screen_number);
    Colormap (*XDefaultColormap)(Display *dpy, int screen_number);
    int (*XFlush)(Display *dpy);
    int (*XSync)(Display *dpy, Bool discard);
    int (*XPending)(Display *dpy);
    int (*XEventsQueued)(Display *dpy, int mode);
    int (*XNextEvent)(Display *dpy, XEvent *event_return);
    tr_x11_error_handler_t (*XSetErrorHandler)(tr_x11_error_handler_t handler);
    int (*XFree)(void *data);
    int (*XResetScreenSaver)(Display *dpy);
    int (*XForceScreenSaver)(Display *dpy, int mode);

    Atom (*XInternAtom)(Display *dpy, const char *atom_name, Bool only_if_exists);
    Status (*XInternAtoms)(Display *dpy, char **names, int count, Bool only_if_exists, Atom *atoms_return);
    char *(*XGetAtomName)(Display *dpy, Atom atom);
    int (*XGetWindowProperty)(Display *dpy, Window w, Atom property, long long_offset,
                              long long_length, Bool delete_prop, Atom req_type,
                              Atom *actual_type_return, int *actual_format_return,
                              unsigned long *nitems_return, unsigned long *bytes_after_return,
                              unsigned char **prop_return);
    int (*XChangeProperty)(Display *dpy, Window w, Atom property, Atom type, int format,
                           int mode, const unsigned char *data, int nelements);
    int (*XDeleteProperty)(Display *dpy, Window w, Atom property);
    Window (*XGetSelectionOwner)(Display *dpy, Atom selection);
    int (*XConvertSelection)(Display *dpy, Atom selection, Atom target, Atom property,
                             Window requestor, Time time);
    Status (*XGetTextProperty)(Display *dpy, Window w, XTextProperty *text_prop_return, Atom property);
    void (*XFreeStringList)(char **list);
    Status (*XGetWMName)(Display *dpy, Window w, XTextProperty *text_prop_return);
    Status (*XGetClassHint)(Display *dpy, Window w, XClassHint *class_hints_return);
    XClassHint *(*XAllocClassHint)(void);
    int (*XSetClassHint)(Display *dpy, Window w, XClassHint *class_hints);
    XSizeHints *(*XAllocSizeHints)(void);
    void (*XSetWMNormalHints)(Display *dpy, Window w, XSizeHints *hints);
    Status (*XSetWMProtocols)(Display *dpy, Window w, Atom *protocols, int count);
    int (*XStoreName)(Display *dpy, Window w, const char *window_name);

    Status (*XGetWindowAttributes)(Display *dpy, Window w, XWindowAttributes *window_attributes_return);
    Bool (*XTranslateCoordinates)(Display *dpy, Window src_w, Window dest_w, int src_x, int src_y,
                                  int *dest_x_return, int *dest_y_return, Window *child_return);
    Bool (*XQueryPointer)(Display *dpy, Window w, Window *root_return, Window *child_return,
                          int *root_x_return, int *root_y_return, int *win_x_return, int *win_y_return,
                          unsigned int *mask_return);
    Status (*XQueryTree)(Display *dpy, Window w, Window *root_return, Window *parent_return,
                         Window **children_return, unsigned int *nchildren_return);
    Window (*XCreateWindow)(Display *dpy, Window parent, int x, int y,
                            unsigned int width, unsigned int height, unsigned int border_width,
                            int depth, unsigned int c_class, Visual *visual,
                            unsigned long valuemask, XSetWindowAttributes *attributes);
    Window (*XCreateSimpleWindow)(Display *dpy, Window parent, int x, int y,
                                  unsigned int width, unsigned int height, unsigned int border_width,
                                  unsigned long border, unsigned long background);
    int (*XDestroyWindow)(Display *dpy, Window w);
    int (*XMapWindow)(Display *dpy, Window w);
    int (*XUnmapWindow)(Display *dpy, Window w);
    int (*XSelectInput)(Display *dpy, Window w, long event_mask);
    Status (*XSendEvent)(Display *dpy, Window w, Bool propagate, long event_mask, XEvent *event_send);
    int (*XRaiseWindow)(Display *dpy, Window w);
    int (*XMoveResizeWindow)(Display *dpy, Window w, int x, int y, unsigned int width, unsigned int height);
    int (*XResizeWindow)(Display *dpy, Window w, unsigned int width, unsigned int height);
    int (*XDefineCursor)(Display *dpy, Window w, Cursor cursor);
    Cursor (*XCreateFontCursor)(Display *dpy, unsigned int shape);
    int (*XFreeCursor)(Display *dpy, Cursor cursor);
    GC (*XCreateGC)(Display *dpy, Drawable d, unsigned long valuemask, void *values);
    int (*XFreeGC)(Display *dpy, GC gc);
    int (*XSetSubwindowMode)(Display *dpy, GC gc, int subwindow_mode);
    Bool (*XQueryExtension)(Display *dpy, const char *name, int *major_opcode,
                            int *first_event, int *first_error);
    Pixmap (*XCreatePixmap)(Display *dpy, Drawable d, unsigned int width,
                            unsigned int height, unsigned int depth);
    int (*XFreePixmap)(Display *dpy, Pixmap pixmap);
    int (*XCopyArea)(Display *dpy, Drawable src, Drawable dest, GC gc,
                     int src_x, int src_y, unsigned int width, unsigned int height,
                     int dest_x, int dest_y);

    XImage *(*XGetImage)(Display *dpy, Drawable d, int x, int y, unsigned int width,
                         unsigned int height, unsigned long plane_mask, int format);
    XImage *(*XCreateImage)(Display *dpy, Visual *visual, unsigned int depth, int format,
                            int offset, char *data, unsigned int width, unsigned int height,
                            int bitmap_pad, int bytes_per_line);
    Status (*XInitImage)(XImage *image);
    int (*XPutImage)(Display *dpy, Drawable d, GC gc, XImage *image, int src_x, int src_y,
                     int dest_x, int dest_y, unsigned int width, unsigned int height);
    int (*XDestroyImage)(XImage *ximage);

    KeyCode (*XKeysymToKeycode)(Display *dpy, KeySym keysym);
    KeySym (*XLookupKeysym)(XKeyEvent *key_event, int index);
    int (*XLookupString)(XKeyEvent *event_struct, char *buffer_return, int bytes_buffer,
                         KeySym *keysym_return, void *status_in_out);
    KeySym (*XStringToKeysym)(const char *string);
    char *(*XKeysymToString)(KeySym keysym);
    int (*XDisplayKeycodes)(Display *dpy, int *min_keycodes_return, int *max_keycodes_return);
    KeySym *(*XGetKeyboardMapping)(Display *dpy, KeyCode first_keycode, int keycode_count,
                                   int *keysyms_per_keycode_return);
    int (*XQueryKeymap)(Display *dpy, char keys_return[32]);
    int (*XRefreshKeyboardMapping)(XMappingEvent *event_map);
    XModifierKeymap *(*XGetModifierMapping)(Display *dpy);
    int (*XFreeModifiermap)(XModifierKeymap *modmap);

    /* libXext.so.6: XShm */
    Bool (*XShmQueryExtension)(Display *dpy);
    Bool (*XShmQueryVersion)(Display *dpy, int *major_ver, int *minor_ver, Bool *shared_pixmaps);
    int (*XShmPixmapFormat)(Display *dpy);
    Bool (*XShmAttach)(Display *dpy, XShmSegmentInfo *shminfo);
    Bool (*XShmDetach)(Display *dpy, XShmSegmentInfo *shminfo);
    XImage *(*XShmCreateImage)(Display *dpy, Visual *visual, unsigned int depth, int format,
                               char *data, XShmSegmentInfo *shminfo,
                               unsigned int width, unsigned int height);
    Bool (*XShmGetImage)(Display *dpy, Drawable d, XImage *image, int x, int y,
                         unsigned long plane_mask);
    Bool (*XShmPutImage)(Display *dpy, Drawable d, GC gc, XImage *image, int src_x, int src_y,
                         int dest_x, int dest_y, unsigned int width, unsigned int height,
                         Bool send_event);

    /* libXext.so.6: DPMS (optional) */
    Bool (*DPMSQueryExtension)(Display *dpy, int *event_base, int *error_base);
    Bool (*DPMSCapable)(Display *dpy);
    Status (*DPMSInfo)(Display *dpy, tr_x11_card16_t *power_level, unsigned char *state);
    Status (*DPMSForceLevel)(Display *dpy, tr_x11_card16_t level);

    /* libXfixes.so.3 */
    Bool (*XFixesQueryExtension)(Display *dpy, int *event_base, int *error_base);
    Status (*XFixesQueryVersion)(Display *dpy, int *major_ver, int *minor_ver);
    XFixesCursorImage *(*XFixesGetCursorImage)(Display *dpy);

    /* libXrandr.so.2 */
    Bool (*XRRQueryExtension)(Display *dpy, int *event_base, int *error_base);
    Status (*XRRQueryVersion)(Display *dpy, int *major_ver, int *minor_ver);
    XRRScreenResources *(*XRRGetScreenResources)(Display *dpy, Window window);
    XRRScreenResources *(*XRRGetScreenResourcesCurrent)(Display *dpy, Window window);
    void (*XRRFreeScreenResources)(XRRScreenResources *resources);
    XRROutputInfo *(*XRRGetOutputInfo)(Display *dpy, XRRScreenResources *resources, RROutput output);
    void (*XRRFreeOutputInfo)(XRROutputInfo *output_info);
    XRRCrtcInfo *(*XRRGetCrtcInfo)(Display *dpy, XRRScreenResources *resources, RRCrtc crtc);
    void (*XRRFreeCrtcInfo)(XRRCrtcInfo *crtc_info);
    RROutput (*XRRGetOutputPrimary)(Display *dpy, Window window);

    /* libXtst.so.6 */
    Bool (*XTestQueryExtension)(Display *dpy, int *event_base, int *error_base,
                                int *major_ver, int *minor_ver);
    int (*XTestFakeKeyEvent)(Display *dpy, unsigned int keycode, Bool is_press, unsigned long delay);
    int (*XTestFakeButtonEvent)(Display *dpy, unsigned int button, Bool is_press, unsigned long delay);
    int (*XTestFakeMotionEvent)(Display *dpy, int screen, int x, int y, unsigned long delay);
    int (*XTestFakeRelativeMotionEvent)(Display *dpy, int x, int y, unsigned long delay);
    int (*XTestGrabControl)(Display *dpy, Bool impervious);

    /* libX11-xcb.so.1 + libxcb-dri3.so.0 */
    xcb_connection_t *(*XGetXCBConnection)(Display *dpy);
    xcb_dri3_query_version_cookie_t (*xcb_dri3_query_version)(
        xcb_connection_t *c, uint32_t major, uint32_t minor);
    xcb_dri3_query_version_reply_t *(*xcb_dri3_query_version_reply)(
        xcb_connection_t *c, xcb_dri3_query_version_cookie_t cookie, xcb_generic_error_t **e);
    xcb_dri3_buffers_from_pixmap_cookie_t (*xcb_dri3_buffers_from_pixmap)(
        xcb_connection_t *c, xcb_pixmap_t pixmap);
    xcb_dri3_buffers_from_pixmap_reply_t *(*xcb_dri3_buffers_from_pixmap_reply)(
        xcb_connection_t *c, xcb_dri3_buffers_from_pixmap_cookie_t cookie, xcb_generic_error_t **e);
    uint32_t *(*xcb_dri3_buffers_from_pixmap_strides)(
        const xcb_dri3_buffers_from_pixmap_reply_t *reply);
    uint32_t *(*xcb_dri3_buffers_from_pixmap_offsets)(
        const xcb_dri3_buffers_from_pixmap_reply_t *reply);
    int *(*xcb_dri3_buffers_from_pixmap_reply_fds)(
        xcb_connection_t *c, xcb_dri3_buffers_from_pixmap_reply_t *reply);

    /* libXrender.so.1 */
    Bool (*XRenderQueryExtension)(Display *dpy, int *event_base, int *error_base);
    XRenderPictFormat *(*XRenderFindVisualFormat)(Display *dpy, const Visual *visual);
    XRenderPictFormat *(*XRenderFindStandardFormat)(Display *dpy, int format);
    Picture (*XRenderCreatePicture)(Display *dpy, Drawable drawable,
                                    const XRenderPictFormat *format,
                                    unsigned long valuemask,
                                    const XRenderPictureAttributes *attributes);
    void (*XRenderFreePicture)(Display *dpy, Picture picture);
    void (*XRenderComposite)(Display *dpy, int op, Picture src, Picture mask, Picture dst,
                             int src_x, int src_y, int mask_x, int mask_y,
                             int dst_x, int dst_y, unsigned int width, unsigned int height);
} tr_x11_libs_t;

/* Loads libX11.so.6 (required) and optional extension libraries independently.
 * Calls XInitThreads() once before first display open. */
bool tr_x11_load(tr_x11_libs_t *libs);
void tr_x11_unload(tr_x11_libs_t *libs);

/* Installs a shared process-wide non-fatal XSetErrorHandler so BadWindow,
 * BadDrawable, BadAccess, BadMatch do not abort the host process.
 * libX11.so.6 is pinned with RTLD_NODELETE so XInitThreads() and the handler
 * remain valid across repeated tr_x11_load()/tr_x11_unload() cycles.
 * Error count and code are thread-local (Xlib invokes the handler synchronously
 * on the calling thread), so concurrent threads cannot clobber each other. */
void tr_x11_install_error_handler(const tr_x11_libs_t *libs);
uint64_t tr_x11_error_count(void);
unsigned char tr_x11_last_error_code(void);

#ifdef __cplusplus
}
#endif
