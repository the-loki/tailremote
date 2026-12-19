#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "util/tr_display_backend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void test_forced_env_priority(void) {
    CHECK(tr_display_backend_select("x11", "wayland", "wayland-0", ":0", "Hyprland", true) == TR_BACKEND_X11);
    CHECK(tr_display_backend_select("X11", "wayland", "wayland-0", ":0", "Hyprland", true) == TR_BACKEND_X11);
    CHECK(tr_display_backend_select("wayland", "x11", "wayland-0", ":0", "XFCE", false) == TR_BACKEND_WAYLAND);
    CHECK(tr_display_backend_select("Wayland", "x11", NULL, ":0", "XFCE", false) == TR_BACKEND_WAYLAND);
    CHECK(tr_display_backend_select("auto", "x11", "wayland-0", ":0", "XFCE", false) == TR_BACKEND_X11);
    CHECK(tr_display_backend_select("AUTO", "wayland", "wayland-0", ":0", "XFCE", false) == TR_BACKEND_WAYLAND);
}

static void test_xdg_session_and_residual_vars(void) {
    /* x11 session with valid DISPLAY beats stale WAYLAND_DISPLAY */
    CHECK(tr_display_backend_select(NULL, "x11", "wayland-0", ":0", "XFCE", false) == TR_BACKEND_X11);
    CHECK(tr_display_backend_select("", "X11", "wayland-0", ":99", "GNOME", true) == TR_BACKEND_X11);
    /* wayland session with valid WAYLAND_DISPLAY is not fooled by XWayland DISPLAY */
    CHECK(tr_display_backend_select(NULL, "wayland", "wayland-0", ":0", "XFCE", false) == TR_BACKEND_WAYLAND);
    /* x11 session with empty DISPLAY does not blindly pick X11 if WAYLAND_DISPLAY exists */
    CHECK(tr_display_backend_select(NULL, "x11", "wayland-0", "", "Hyprland", true) == TR_BACKEND_WAYLAND);
}

static void test_display_var_fallbacks(void) {
    /* Single display var */
    CHECK(tr_display_backend_select(NULL, NULL, NULL, ":0", NULL, false) == TR_BACKEND_X11);
    CHECK(tr_display_backend_select(NULL, "", "", ":99", "XFCE", true) == TR_BACKEND_X11);
    CHECK(tr_display_backend_select(NULL, NULL, "wayland-0", NULL, "XFCE", false) == TR_BACKEND_WAYLAND);
    CHECK(tr_display_backend_select(NULL, "", "wayland-1", "", NULL, false) == TR_BACKEND_WAYLAND);

    /* Both display vars without XDG_SESSION_TYPE */
    CHECK(tr_display_backend_select(NULL, NULL, "wayland-0", ":0", "XFCE", true) == TR_BACKEND_WAYLAND);
    CHECK(tr_display_backend_select(NULL, NULL, "wayland-0", ":0", "XFCE", false) == TR_BACKEND_X11);
    CHECK(tr_display_backend_select(NULL, NULL, "wayland-0", ":0", "ubuntu:xfce", false) == TR_BACKEND_X11);
    CHECK(tr_display_backend_select(NULL, NULL, "wayland-0", ":0", "GNOME", false) == TR_BACKEND_WAYLAND);
    CHECK(tr_display_backend_select(NULL, NULL, "wayland-0", ":0", NULL, false) == TR_BACKEND_WAYLAND);

    /* Nothing set -> NONE */
    CHECK(tr_display_backend_select(NULL, NULL, NULL, NULL, NULL, false) == TR_BACKEND_NONE);
    CHECK(tr_display_backend_select("", "", "", "", "", true) == TR_BACKEND_NONE);
}

static void test_override_get_name_and_xfce(void) {
    CHECK(strcmp(tr_display_backend_name(TR_BACKEND_NONE), "none") == 0);
    CHECK(strcmp(tr_display_backend_name(TR_BACKEND_WAYLAND), "wayland") == 0);
    CHECK(strcmp(tr_display_backend_name(TR_BACKEND_X11), "x11") == 0);

    tr_display_backend_set_override(TR_BACKEND_X11);
    CHECK(tr_display_backend_get() == TR_BACKEND_X11);

    tr_display_backend_set_override(TR_BACKEND_WAYLAND);
    CHECK(tr_display_backend_get() == TR_BACKEND_WAYLAND);

    tr_display_backend_set_override(TR_BACKEND_NONE);
    CHECK(setenv("TAILREMOTE_BACKEND", "x11", 1) == 0);
    CHECK(tr_display_backend_get() == TR_BACKEND_X11);
    unsetenv("TAILREMOTE_BACKEND");

    unsetenv("TAILREMOTE_BACKEND");
    unsetenv("XDG_SESSION_TYPE");
    unsetenv("WAYLAND_DISPLAY");
    unsetenv("DISPLAY");
    unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    unsetenv("XDG_CURRENT_DESKTOP");
    CHECK(tr_display_backend_get() == TR_BACKEND_NONE);
    CHECK(!tr_display_is_xfce());

    CHECK(setenv("XDG_CURRENT_DESKTOP", "ubuntu:XfCe:foo", 1) == 0);
    CHECK(tr_display_is_xfce());
    CHECK(setenv("XDG_CURRENT_DESKTOP", "Hyprland", 1) == 0);
    CHECK(!tr_display_is_xfce());
    unsetenv("XDG_CURRENT_DESKTOP");
}

int main(void) {
    test_forced_env_priority();
    test_xdg_session_and_residual_vars();
    test_display_var_fallbacks();
    test_override_get_name_and_xfce();
    printf("test_display_backend: PASS\n");
    return 0;
}
