#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "tr_drop_target_internal.h"
#include "tr_drop_target_x11.h"
#include "util/tr_display_backend.h"
#include "util/tr_x11_abi.h"

#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void test_common_helpers(void) {
    CHECK(strcmp(tr_drop_target_fm_display_name("Thunar"), "Thunar") == 0);
    CHECK(strcmp(tr_drop_target_fm_display_name("thunar"), "Thunar") == 0);
    CHECK(strcmp(tr_drop_target_fm_display_name("org.gnome.Nautilus"), "Files") == 0);
    CHECK(tr_drop_target_fm_display_name("xfce4-terminal") == NULL);
    CHECK(tr_drop_target_fm_display_name(NULL) == NULL);

    CHECK(tr_drop_target_is_terminal_app("xfce4-terminal"));
    CHECK(tr_drop_target_is_terminal_app("Xfce4-terminal"));
    CHECK(tr_drop_target_is_terminal_app("xterm"));
    CHECK(tr_drop_target_is_terminal_app("XTerm"));
    CHECK(tr_drop_target_is_terminal_app("Terminal"));
    CHECK(tr_drop_target_is_terminal_app("kitty"));
    CHECK(!tr_drop_target_is_terminal_app("Thunar"));
    CHECK(!tr_drop_target_is_terminal_app(""));

    char home_tmpl[] = "/tmp/tr_drop_home_XXXXXX";
    char *home_dir = mkdtemp(home_tmpl);
    CHECK(home_dir != NULL);

    char sub_dir[PATH_MAX];
    snprintf(sub_dir, sizeof(sub_dir), "%s/projects", home_dir);
    CHECK(mkdir(sub_dir, 0700) == 0);

    char sib_dir[PATH_MAX];
    snprintf(sib_dir, sizeof(sib_dir), "%s_evil", home_dir);
    CHECK(mkdir(sib_dir, 0700) == 0);

    char home_real[PATH_MAX];
    CHECK(realpath(home_dir, home_real) != NULL);

    char label[64];
    tr_drop_target_extract_folder_label(home_real, home_real, label, sizeof(label));
    CHECK(strcmp(label, "Home") == 0);
    tr_drop_target_extract_folder_label(sub_dir, home_real, label, sizeof(label));
    CHECK(strcmp(label, "projects") == 0);

    /* Spawn child in sub_dir (inside HOME) and verify find_child_shell_cwd accepts it. */
    char old_cwd[PATH_MAX];
    CHECK(getcwd(old_cwd, sizeof(old_cwd)) != NULL);
    char out[512] = {0};

    CHECK(chdir(sub_dir) == 0);
    CHECK(tr_drop_target_read_proc_cwd((int)getpid(), home_real, out, sizeof(out)));
    CHECK(strcmp(out, sub_dir) == 0);

    /* Sibling prefix (/tmp/tr_drop_home_XXXX_evil) must be rejected. */
    CHECK(chdir(sib_dir) == 0);
    CHECK(!tr_drop_target_read_proc_cwd((int)getpid(), home_real, out, sizeof(out)));

    /* Outside HOME (/tmp) must be rejected. */
    CHECK(chdir("/tmp") == 0);
    CHECK(!tr_drop_target_read_proc_cwd((int)getpid(), home_real, out, sizeof(out)));

    /* Child shell cwd under HOME succeeds even when parent is in /tmp. */
    int pfd[2];
    CHECK(pipe(pfd) == 0);
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        close(pfd[0]);
        if (chdir(sub_dir) != 0) _exit(2);
        char c = 'R';
        if (write(pfd[1], &c, 1) != 1) _exit(3);
        pause();
        _exit(0);
    }
    close(pfd[1]);
    char ready = 0;
    CHECK(read(pfd[0], &ready, 1) == 1 && ready == 'R');
    close(pfd[0]);
    out[0] = '\0';
    CHECK(tr_drop_target_find_child_shell_cwd((int)getpid(), 0, home_real, out, sizeof(out)));
    CHECK(strcmp(out, sub_dir) == 0);
    kill(child, SIGTERM);
    waitpid(child, NULL, 0);

    CHECK(chdir(old_cwd) == 0);
    rmdir(sib_dir);
    rmdir(sub_dir);
    rmdir(home_dir);
}

static void test_pure_stacking_hit_and_occlusion(void) {
    tr_x11_win_info_t stack[5];
    memset(stack, 0, sizeof(stack));

    /* [0]: xfdesktop covering entire screen (must be skipped) */
    stack[0].window_id = 0x10;
    stack[0].x = 0; stack[0].y = 0; stack[0].w = 1280; stack[0].h = 720;
    stack[0].desktop = 0xFFFFFFFFUL;
    stack[0].viewable = true;
    stack[0].is_desktop_type = true;

    /* [1]: Thunar visible on desktop 0 */
    stack[1].window_id = 0x20;
    stack[1].x = 100; stack[1].y = 100; stack[1].w = 400; stack[1].h = 300;
    stack[1].desktop = 0;
    stack[1].viewable = true;

    /* [2]: Hidden window overlapping Thunar (must be skipped) */
    stack[2].window_id = 0x30;
    stack[2].x = 100; stack[2].y = 100; stack[2].w = 400; stack[2].h = 300;
    stack[2].desktop = 0;
    stack[2].viewable = true;
    stack[2].hidden = true;

    /* [3]: Window on desktop 1 overlapping Thunar (must be skipped on desktop 0) */
    stack[3].window_id = 0x40;
    stack[3].x = 100; stack[3].y = 100; stack[3].w = 400; stack[3].h = 300;
    stack[3].desktop = 1;
    stack[3].viewable = true;

    /* [4]: Sticky window on right half of Thunar */
    stack[4].window_id = 0x50;
    stack[4].x = 300; stack[4].y = 150; stack[4].w = 250; stack[4].h = 200;
    stack[4].desktop = 0xFFFFFFFFUL;
    stack[4].viewable = true;

    CHECK(!tr_drop_target_x11_win_visible(&stack[0], 0));
    CHECK(tr_drop_target_x11_win_visible(&stack[1], 0));
    CHECK(!tr_drop_target_x11_win_visible(&stack[1], 1));
    CHECK(!tr_drop_target_x11_win_visible(&stack[2], 0));
    CHECK(!tr_drop_target_x11_win_visible(&stack[3], 0));
    CHECK(tr_drop_target_x11_win_visible(&stack[4], 0));
    CHECK(tr_drop_target_x11_win_visible(&stack[4], 1));

    /* Outside Thunar & sticky -> only xfdesktop there -> miss (-1) */
    CHECK(tr_drop_target_x11_hit_test(stack, 5, 0, 20.0, 20.0) == -1);
    /* Inside left half of Thunar (hidden + desktop-1 skipped) -> index 1 */
    CHECK(tr_drop_target_x11_hit_test(stack, 5, 0, 150.0, 150.0) == 1);
    /* Inside overlap with sticky window -> index 4 wins */
    CHECK(tr_drop_target_x11_hit_test(stack, 5, 0, 350.0, 200.0) == 4);
    /* On desktop 1, left half hits desktop-1 window (3); right half hits sticky (4); desktop 2 misses left half. */
    CHECK(tr_drop_target_x11_hit_test(stack, 5, 1, 150.0, 150.0) == 3);
    CHECK(tr_drop_target_x11_hit_test(stack, 5, 1, 350.0, 200.0) == 4);
    CHECK(tr_drop_target_x11_hit_test(stack, 5, 2, 150.0, 150.0) == -1);

    /* Unmapped (viewable=false) window must be skipped */
    stack[4].viewable = false;
    CHECK(tr_drop_target_x11_hit_test(stack, 5, 0, 350.0, 200.0) == 1);
    stack[4].viewable = true;

    /* Occluder checks */
    CHECK(!tr_drop_target_x11_has_occluder(stack, 5, 0, 0x20, 150.0, 150.0));
    CHECK(tr_drop_target_x11_has_occluder(stack, 5, 0, 0x20, 350.0, 200.0));
    CHECK(!tr_drop_target_x11_has_occluder(stack, 5, 0, 0x50, 350.0, 200.0));
    /* Target missing from visible stack fails safe as occluded */
    CHECK(tr_drop_target_x11_has_occluder(stack, 5, 0, 0x999, 150.0, 150.0));

    /* Extreme coordinates near INT_MAX must not trigger signed overflow UB. */
    tr_x11_win_info_t extreme = {0};
    extreme.window_id = 0x70;
    extreme.x = INT_MAX - 10;
    extreme.y = INT_MAX - 10;
    extreme.w = 100;
    extreme.h = 100;
    extreme.desktop = 0;
    extreme.viewable = true;
    CHECK(tr_drop_target_x11_hit_test(&extreme, 1, 0, (double)INT_MAX, (double)INT_MAX) == 0);
    CHECK(tr_drop_target_x11_hit_test(&extreme, 1, 0, 0.0, 0.0) == -1);
}

static void set_window_cardinal(const tr_x11_libs_t *x11, Display *dpy, Window w,
                                const char *atom_name, unsigned long val) {
    Atom prop = x11->XInternAtom(dpy, atom_name, 0);
    Atom cardinal = x11->XInternAtom(dpy, "CARDINAL", 0);
    x11->XChangeProperty(dpy, w, prop, cardinal, 32, TR_X11_PROP_MODE_REPLACE,
                         (const unsigned char *)&val, 1);
}

static void set_window_atom(const tr_x11_libs_t *x11, Display *dpy, Window w,
                            const char *prop_name, const char *val_name) {
    Atom prop = x11->XInternAtom(dpy, prop_name, 0);
    Atom atom_type = x11->XInternAtom(dpy, "ATOM", 0);
    Atom val = x11->XInternAtom(dpy, val_name, 0);
    x11->XChangeProperty(dpy, w, prop, atom_type, 32, TR_X11_PROP_MODE_REPLACE,
                         (const unsigned char *)&val, 1);
}

static Window create_test_window(const tr_x11_libs_t *x11, Display *dpy, Window root,
                                 int x, int y, int w, int h,
                                 const char *res_name, const char *res_class,
                                 const char *title, bool is_desktop) {
    Window win = x11->XCreateSimpleWindow(dpy, root, x, y, (unsigned)w, (unsigned)h, 0, 0, 0x00223344UL);
    XClassHint *hint = x11->XAllocClassHint();
    CHECK(hint != NULL);
    hint->res_name = (char *)res_name;
    hint->res_class = (char *)res_class;
    x11->XSetClassHint(dpy, win, hint);
    x11->XFree(hint);

    if (title) {
        x11->XStoreName(dpy, win, title);
    }
    set_window_cardinal(x11, dpy, win, "_NET_WM_PID", (unsigned long)getpid());
    if (is_desktop) {
        set_window_atom(x11, dpy, win, "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DESKTOP");
    }
    x11->XMapWindow(dpy, win);
    x11->XSync(dpy, 0);
    return win;
}

static bool wait_for_window_in_stack(const tr_x11_libs_t *x11, Display *dpy, Window root, Window target) {
    Atom stack_atom = x11->XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", 0);
    for (int attempt = 0; attempt < 100; ++attempt) {
        Atom actual_type = TR_X11_NONE;
        int actual_format = 0;
        unsigned long nitems = 0, bytes_after = 0;
        unsigned char *prop = NULL;
        int rc = x11->XGetWindowProperty(dpy, root, stack_atom, 0, 256, 0,
                                         TR_X11_ANY_PROPERTY_TYPE, &actual_type,
                                         &actual_format, &nitems, &bytes_after, &prop);
        bool found = false;
        if (rc == TR_X11_SUCCESS && prop && actual_format == 32) {
            const Window *list = (const Window *)prop;
            for (unsigned long i = 0; i < nitems; ++i) {
                if (list[i] == target) {
                    found = true;
                    break;
                }
            }
        }
        if (prop) x11->XFree(prop);
        if (found) return true;
        usleep(20000);
    }
    return false;
}

static void get_win_root_rect(const tr_x11_libs_t *x11, Display *dpy, Window root,
                              Window w, int *rx, int *ry, int *rw, int *rh) {
    XWindowAttributes attr;
    CHECK(x11->XGetWindowAttributes(dpy, w, &attr) != 0);
    Window child = TR_X11_NONE;
    CHECK(x11->XTranslateCoordinates(dpy, w, root, 0, 0, rx, ry, &child) != 0);
    *rw = attr.width;
    *rh = attr.height;
}

static void test_xvfb_xfwm4_live(void) {
    const char *dpy_env = getenv("DISPLAY");
    const char *req_env = getenv("TR_REQUIRE_X11_TESTS");
    const bool require = (req_env && req_env[0] && strcmp(req_env, "0") != 0);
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
            fprintf(stderr, "libX11 unavailable\n");
            exit(1);
        }
        return;
    }
    tr_x11_install_error_handler(&x11);
    Display *dpy = x11.XOpenDisplay(NULL);
    if (!dpy) {
        tr_x11_unload(&x11);
        if (require) {
            fprintf(stderr, "XOpenDisplay failed\n");
            exit(1);
        }
        return;
    }
    int scr = x11.XDefaultScreen(dpy);
    Window root = x11.XRootWindow(dpy, scr);
    int root_w = x11.XDisplayWidth(dpy, scr);
    int root_h = x11.XDisplayHeight(dpy, scr);
    CHECK(root_w > 0 && root_h > 0);

    tr_display_backend_set_override(TR_BACKEND_X11);

    /* Ensure invalid tracked window IDs are rejected cleanly. */
    double rnx = 0.0, rny = 0.0;
    char rdisp[64] = {0};
    CHECK(tr_drop_target_resolve_tracked_window("not-hex", 10, 10, 100, 100, &rnx, &rny, rdisp, sizeof(rdisp)) == -1);
    CHECK(tr_drop_target_resolve_tracked_window("0x0", 10, 10, 100, 100, &rnx, &rny, rdisp, sizeof(rdisp)) == -1);
    CHECK(tr_drop_target_resolve_tracked_window("1234", 10, 10, 100, 100, &rnx, &rny, rdisp, sizeof(rdisp)) == -1);

    /* 1. Desktop window (xfdesktop) must fall back to TR_DROP_KIND_DEFAULT. */
    Window desk = create_test_window(&x11, dpy, root, 0, 0, root_w, root_h,
                                     "xfdesktop", "Xfdesktop", "Desktop", true);
    /* Some WMs (e.g. xfwm4) may omit _NET_WM_WINDOW_TYPE_DESKTOP from _NET_CLIENT_LIST_STACKING. */
    (void)wait_for_window_in_stack(&x11, dpy, root, desk);
    tr_drop_target_t dt;
    CHECK(tr_drop_target_probe(0.1, 0.1, NULL, &dt) == 0);
    CHECK(dt.kind == TR_DROP_KIND_DEFAULT);

    /* 2. Thunar window: probe returns APP + tracked window_id "0x%lx". */
    Window thunar = create_test_window(&x11, dpy, root, 120, 120, 320, 220,
                                       "thunar", "Thunar", "Downloads - Thunar", false);
    CHECK(wait_for_window_in_stack(&x11, dpy, root, thunar));
    x11.XMoveResizeWindow(dpy, thunar, 120, 120, 320, 220);
    x11.XRaiseWindow(dpy, thunar);
    x11.XSync(dpy, 0);
    usleep(80000);

    int tx = 0, ty = 0, tw = 0, th = 0;
    get_win_root_rect(&x11, dpy, root, thunar, &tx, &ty, &tw, &th);
    double probe_nx = (double)(tx + tw / 2) / (double)root_w;
    double probe_ny = (double)(ty + th / 2) / (double)root_h;

    CHECK(tr_drop_target_probe(probe_nx, probe_ny, NULL, &dt) == 0);
    CHECK(dt.kind == TR_DROP_KIND_APP);
    CHECK(strcmp(dt.label, "Thunar") == 0);
    CHECK(dt.track_window);
    char expected_id[64];
    snprintf(expected_id, sizeof(expected_id), "0x%lx", thunar);
    CHECK(strcmp(dt.window_id, expected_id) == 0);
    CHECK(dt.win_w == tw && dt.win_h == th);

    /* 3. Move window (same size) -> resolve_tracked_window tracks new coords. */
    x11.XMoveResizeWindow(dpy, thunar, 380, 200, (unsigned)tw, (unsigned)th);
    x11.XRaiseWindow(dpy, thunar);
    x11.XSync(dpy, 0);
    usleep(80000);
    int tx2 = 0, ty2 = 0, tw2 = 0, th2 = 0;
    get_win_root_rect(&x11, dpy, root, thunar, &tx2, &ty2, &tw2, &th2);
    CHECK(tw2 == tw && th2 == th);
    CHECK(tx2 != tx || ty2 != ty);

    CHECK(tr_drop_target_resolve_tracked_window(dt.window_id, dt.rel_x, dt.rel_y,
                                                dt.win_w, dt.win_h,
                                                &rnx, &rny, rdisp, sizeof(rdisp)) == 0);
    double exp_nx = (double)(tx2 + dt.rel_x) / (double)root_w;
    double exp_ny = (double)(ty2 + dt.rel_y) / (double)root_h;
    CHECK(fabs(rnx - exp_nx) < 0.02);
    CHECK(fabs(rny - exp_ny) < 0.02);
    CHECK(rdisp[0] != '\0');

    /* 4. Resize window -> resolve_tracked_window must reject. */
    x11.XMoveResizeWindow(dpy, thunar, 380, 200, (unsigned)(tw + 40), (unsigned)(th + 20));
    x11.XSync(dpy, 0);
    usleep(80000);
    CHECK(tr_drop_target_resolve_tracked_window(dt.window_id, dt.rel_x, dt.rel_y,
                                                dt.win_w, dt.win_h,
                                                &rnx, &rny, rdisp, sizeof(rdisp)) == -1);

    /* 5. xfce4-terminal with child cwd inside HOME -> TR_DROP_KIND_FOLDER; outside HOME -> TR_DROP_KIND_APP. */
    char home_tmpl[] = "/tmp/tr_term_home_XXXXXX";
    char *home_dir = mkdtemp(home_tmpl);
    CHECK(home_dir != NULL);
    char work_dir[PATH_MAX];
    snprintf(work_dir, sizeof(work_dir), "%s/workspace", home_dir);
    CHECK(mkdir(work_dir, 0700) == 0);
    char work_real[PATH_MAX];
    CHECK(realpath(work_dir, work_real) != NULL);

    const char *orig_home_ptr = getenv("HOME");
    char orig_home[PATH_MAX] = {0};
    if (orig_home_ptr) snprintf(orig_home, sizeof(orig_home), "%s", orig_home_ptr);
    CHECK(setenv("HOME", home_dir, 1) == 0);

    char orig_cwd[PATH_MAX];
    CHECK(getcwd(orig_cwd, sizeof(orig_cwd)) != NULL);
    CHECK(chdir("/tmp") == 0);

    Window term = create_test_window(&x11, dpy, root, 620, 140, 320, 220,
                                     "xfce4-terminal", "Xfce4-terminal", "Terminal", false);
    CHECK(wait_for_window_in_stack(&x11, dpy, root, term));
    x11.XMoveResizeWindow(dpy, term, 620, 140, 320, 220);
    x11.XRaiseWindow(dpy, term);
    x11.XSync(dpy, 0);
    usleep(80000);
    int fx = 0, fy = 0, fw = 0, fh = 0;
    get_win_root_rect(&x11, dpy, root, term, &fx, &fy, &fw, &fh);
    double term_nx = (double)(fx + fw / 2) / (double)root_w;
    double term_ny = (double)(fy + fh / 2) / (double)root_h;

    /* Outside HOME -> must NOT resolve to TR_DROP_KIND_FOLDER. */
    CHECK(tr_drop_target_probe(term_nx, term_ny, NULL, &dt) == 0);
    CHECK(dt.kind == TR_DROP_KIND_APP);

    /* Spawn child in work_dir (inside HOME) -> resolves to TR_DROP_KIND_FOLDER. */
    int pfd[2];
    CHECK(pipe(pfd) == 0);
    pid_t child = fork();
    CHECK(child >= 0);
    if (child == 0) {
        close(pfd[0]);
        if (chdir(work_dir) != 0) _exit(2);
        char c = 'R';
        if (write(pfd[1], &c, 1) != 1) _exit(3);
        pause();
        _exit(0);
    }
    close(pfd[1]);
    char ready = 0;
    CHECK(read(pfd[0], &ready, 1) == 1 && ready == 'R');
    close(pfd[0]);

    CHECK(tr_drop_target_probe(term_nx, term_ny, NULL, &dt) == 0);
    CHECK(dt.kind == TR_DROP_KIND_FOLDER);
    CHECK(strcmp(dt.path, work_real) == 0);
    CHECK(strcmp(dt.label, "workspace") == 0);

    kill(child, SIGTERM);
    waitpid(child, NULL, 0);

    /* Restore HOME & cwd */
    CHECK(chdir(orig_cwd) == 0);
    if (orig_home[0]) {
        CHECK(setenv("HOME", orig_home, 1) == 0);
    } else {
        unsetenv("HOME");
    }
    rmdir(work_dir);
    rmdir(home_dir);

    /* Occlude Thunar check: raise terminal over Thunar after restoring Thunar's size */
    x11.XMoveResizeWindow(dpy, thunar, 380, 200, (unsigned)tw, (unsigned)th);
    x11.XMoveResizeWindow(dpy, term, 380, 200, (unsigned)tw, (unsigned)th);
    x11.XRaiseWindow(dpy, term);
    x11.XSync(dpy, 0);
    usleep(80000);
    char thunar_id[64];
    snprintf(thunar_id, sizeof(thunar_id), "0x%lx", thunar);
    CHECK(tr_drop_target_resolve_tracked_window(thunar_id, tw / 2, th / 2, tw, th,
                                                &rnx, &rny, rdisp, sizeof(rdisp)) == -1);

    tr_display_backend_set_override(TR_BACKEND_NONE);
    x11.XDestroyWindow(dpy, term);
    x11.XDestroyWindow(dpy, thunar);
    x11.XDestroyWindow(dpy, desk);
    x11.XCloseDisplay(dpy);
    tr_x11_unload(&x11);
}

int main(void) {
    test_common_helpers();
    test_pure_stacking_hit_and_occlusion();
    test_xvfb_xfwm4_live();
    printf("test_x11_drop_target: PASS\n");
    return 0;
}
