#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "tr_clipboard_x11.h"
#include "tr_input.h"
#include "tr_omarchy.h"
#include "tr_proc.h"
#include "util/tr_display_backend.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int g_checks = 0;

#define CHECK(cond)                                                                     \
    do {                                                                                \
        ++g_checks;                                                                     \
        if (!(cond)) {                                                                  \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);             \
            exit(1);                                                                    \
        }                                                                               \
    } while (0)

static int count_open_fds(void) {
    DIR *d = opendir("/proc/self/fd");
    if (!d) return -1;
    int n = 0;
    while (readdir(d) != NULL) {
        ++n;
    }
    closedir(d);
    return n;
}

static int64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static void write_exec_script(const char *path, const char *body) {
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    CHECK(fputs(body, f) >= 0);
    CHECK(fclose(f) == 0);
    CHECK(chmod(path, 0755) == 0);
}

static void test_parse_targets_priority_and_privacy(void) {
    char target[128];

    /* Password manager hint blocks unconditionally, even with matching caller hint */
    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\ntext/plain;charset=utf-8\nx-kde-passwordManagerHint\r\n",
              "text/plain;charset=utf-8", target, sizeof(target)) == TR_CLIP_TARGET_BLOCKED);

    /* Matching caller hint beats default priority */
    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\ntext/plain;charset=utf-8\nimage/png\n",
              "image/png", target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "image/png") == 0);

    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\r\nUTF8_STRING \r\ntext/html\r\n",
              "text/html", target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "text/html") == 0);

    /* Unavailable hint falls through to priority order */
    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\nSTRING\ntext/plain\nUTF8_STRING\ntext/plain;charset=utf-8\nimage/png\n",
              "text/html", target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "text/plain;charset=utf-8") == 0);

    CHECK(tr_clipboard_x11_parse_targets(
              "STRING\ntext/plain\nUTF8_STRING\nimage/png\n",
              NULL, target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "UTF8_STRING") == 0);

    CHECK(tr_clipboard_x11_parse_targets(
              "STRING\ntext/plain\nimage/png\n",
              "", target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "text/plain") == 0);

    CHECK(tr_clipboard_x11_parse_targets(
              "STRING\nimage/png\n",
              NULL, target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "STRING") == 0);

    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\nimage/png\n",
              NULL, target, sizeof(target)) == TR_CLIP_TARGET_OK);
    CHECK(strcmp(target, "image/png") == 0);

    /* No matching target or empty input */
    CHECK(tr_clipboard_x11_parse_targets(
              "TARGETS\nTIMESTAMP\nSAVE_TARGETS\n",
              NULL, target, sizeof(target)) == TR_CLIP_TARGET_NONE);
    CHECK(tr_clipboard_x11_parse_targets("", NULL, target, sizeof(target)) == TR_CLIP_TARGET_NONE);
    CHECK(tr_clipboard_x11_parse_targets(NULL, NULL, target, sizeof(target)) == TR_CLIP_TARGET_NONE);
}

static void test_mock_privacy_xsel_argv_timeout(void) {
    char tmpdir[] = "/tmp/tr-clip-test-XXXXXX";
    CHECK(mkdtemp(tmpdir) != NULL);

    char *orig_path = getenv("PATH");
    char saved_path[4096];
    snprintf(saved_path, sizeof(saved_path), "%s", orig_path ? orig_path : "");

    char xclip_path[64];
    char xsel_path[64];
    char trace_path[64];
    char pwn_path[64];
    snprintf(xclip_path, sizeof(xclip_path), "%s/xclip", tmpdir);
    snprintf(xsel_path, sizeof(xsel_path), "%s/xsel", tmpdir);
    snprintf(trace_path, sizeof(trace_path), "%s/trace.log", tmpdir);
    snprintf(pwn_path, sizeof(pwn_path), "%s/pwned", tmpdir);

    /* 1. Privacy hint blocks read without fetching secret payload */
    char script[1024];
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "echo \"$*\" >> '%s'\n"
             "for a in \"$@\"; do\n"
             "  if [ \"$a\" = \"TARGETS\" ]; then\n"
             "    printf 'TARGETS\\ntext/plain;charset=utf-8\\nx-kde-passwordManagerHint\\n'\n"
             "    exit 0\n"
             "  fi\n"
             "done\n"
             "printf 'TOP_SECRET_PASSWORD'\n"
             "exit 0\n",
             trace_path);
    write_exec_script(xclip_path, script);
    CHECK(setenv("PATH", tmpdir, 1) == 0);

    const int fd_before = count_open_fds();
    char mime[128] = {0};
    uint8_t *data = NULL;
    size_t len = 0;
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL && len == 0);
    CHECK(count_open_fds() == fd_before);

    /* Ensure fake xclip was only called for TARGETS, never to fetch content */
    FILE *tf = fopen(trace_path, "r");
    CHECK(tf != NULL);
    char trace[512] = {0};
    size_t tn = fread(trace, 1, sizeof(trace) - 1, tf);
    fclose(tf);
    CHECK(tn > 0);
    CHECK(strstr(trace, "TARGETS") != NULL);
    CHECK(strstr(trace, "charset=utf-8") == NULL);

    /* 1b. Oversized TARGETS (>8KB and >64KB) ending with password hint must fail closed */
    char trace_over[64];
    snprintf(trace_over, sizeof(trace_over), "%s/trace_over.log", tmpdir);
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "PATH=/usr/bin:/bin\n"
             "echo \"$*\" >> '%s'\n"
             "for a in \"$@\"; do\n"
             "  if [ \"$a\" = \"TARGETS\" ]; then\n"
             "    printf 'TARGETS\\ntext/plain;charset=utf-8\\n'\n"
             "    seq -f 'application/x-pad-%%05g' 1 500\n"
             "    printf 'x-kde-passwordManagerHint\\n'\n"
             "    exit 0\n"
             "  fi\n"
             "done\n"
             "printf 'TOP_SECRET_PASSWORD'\n"
             "exit 0\n",
             trace_over);
    write_exec_script(xclip_path, script);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL && len == 0);
    tf = fopen(trace_over, "r");
    CHECK(tf != NULL);
    memset(trace, 0, sizeof(trace));
    tn = fread(trace, 1, sizeof(trace) - 1, tf);
    fclose(tf);
    CHECK(tn > 0 && strstr(trace, "TARGETS") != NULL && strstr(trace, "UTF8_STRING") == NULL);
    unlink(trace_over);

    snprintf(trace_over, sizeof(trace_over), "%s/trace_64k.log", tmpdir);
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "PATH=/usr/bin:/bin\n"
             "echo \"$*\" >> '%s'\n"
             "for a in \"$@\"; do\n"
             "  if [ \"$a\" = \"TARGETS\" ]; then\n"
             "    printf 'TARGETS\\ntext/plain;charset=utf-8\\n'\n"
             "    seq -f 'application/x-pad-%%05g' 1 3500\n"
             "    printf 'x-kde-passwordManagerHint\\n'\n"
             "    exit 0\n"
             "  fi\n"
             "done\n"
             "printf 'TOP_SECRET_PASSWORD'\n"
             "exit 0\n",
             trace_over);
    write_exec_script(xclip_path, script);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL && len == 0);
    tf = fopen(trace_over, "r");
    CHECK(tf != NULL);
    memset(trace, 0, sizeof(trace));
    tn = fread(trace, 1, sizeof(trace) - 1, tf);
    fclose(tf);
    CHECK(tn > 0 && strstr(trace, "TARGETS") != NULL && strstr(trace, "UTF8_STRING") == NULL);
    unlink(trace_over);

    /* 1c. TARGETS timeout must fail closed without falling back to UTF8_STRING */
    snprintf(trace_over, sizeof(trace_over), "%s/trace_to.log", tmpdir);
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "PATH=/usr/bin:/bin\n"
             "echo \"$*\" >> '%s'\n"
             "for a in \"$@\"; do\n"
             "  if [ \"$a\" = \"TARGETS\" ]; then exec sleep 5; fi\n"
             "done\n"
             "printf 'TOP_SECRET_PASSWORD'\n"
             "exit 0\n",
             trace_over);
    write_exec_script(xclip_path, script);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL && len == 0);
    tf = fopen(trace_over, "r");
    CHECK(tf != NULL);
    memset(trace, 0, sizeof(trace));
    tn = fread(trace, 1, sizeof(trace) - 1, tf);
    fclose(tf);
    CHECK(tn > 0 && strstr(trace, "TARGETS") != NULL && strstr(trace, "UTF8_STRING") == NULL);
    unlink(trace_over);

    /* 1d. Clean non-zero exit from TARGETS (minimal owner) still falls back to UTF8_STRING once */
    write_exec_script(xclip_path,
                      "#!/bin/sh\n"
                      "for a in \"$@\"; do\n"
                      "  if [ \"$a\" = \"TARGETS\" ]; then exit 1; fi\n"
                      "done\n"
                      "printf 'minimal-owner'\n"
                      "exit 0\n");
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == strlen("minimal-owner") &&
          memcmp(data, "minimal-owner", len) == 0);
    CHECK(strcmp(mime, "text/plain;charset=utf-8") == 0);
    free(data);
    data = NULL;

    /* 2. Zero shell interpretation of MIME or payload */
    char evil_mime[128];
    snprintf(evil_mime, sizeof(evil_mime), "text/plain; $(touch %s)", pwn_path);
    const char *evil_payload = "$(touch /tmp/should-not-exist); `id`";
    CHECK(tr_clipboard_x11_write(evil_mime, (const uint8_t *)evil_payload,
                                 strlen(evil_payload)) == 0);
    CHECK(access(pwn_path, F_OK) != 0);

    /* 3. Timeout kills hanging xclip without zombie or FD leak */
    write_exec_script(xclip_path, "#!/bin/sh\nPATH=/usr/bin:/bin\nexec sleep 10\n");
    int64_t t0 = now_ms();
    CHECK(tr_clipboard_x11_write("text/plain;charset=utf-8",
                                 (const uint8_t *)"x", 1) == -1);
    int64_t elapsed = now_ms() - t0;
    CHECK(elapsed >= 1000 && elapsed < 3500);
    CHECK(count_open_fds() == fd_before);

    /* 4. xsel fallback when xclip is absent (plain text works, binary refused) */
    CHECK(unlink(xclip_path) == 0);
    char store_path[64];
    snprintf(store_path, sizeof(store_path), "%s/xsel.buf", tmpdir);
    snprintf(script, sizeof(script),
             "#!/bin/sh\n"
             "PATH=/usr/bin:/bin\n"
             "for a in \"$@\"; do\n"
             "  if [ \"$a\" = \"--input\" ]; then cat > '%s'; exit 0; fi\n"
             "  if [ \"$a\" = \"--output\" ]; then cat '%s'; exit 0; fi\n"
             "done\n"
             "exit 1\n",
             store_path, store_path);
    write_exec_script(xsel_path, script);

    const char *msg = "xsel-utf8-你好";
    CHECK(tr_clipboard_x11_write("text/plain;charset=utf-8",
                                 (const uint8_t *)msg, strlen(msg)) == 0);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == strlen(msg));
    CHECK(memcmp(data, msg, len) == 0);
    CHECK(strcmp(mime, "text/plain;charset=utf-8") == 0);
    free(data);
    data = NULL;

    CHECK(tr_clipboard_x11_write("image/png", (const uint8_t *)"PNG", 3) == -1);

    /* tr_omarchy_copy_text_spawn falls back to xsel under TR_BACKEND_X11 */
    tr_display_backend_set_override(TR_BACKEND_X11);
    CHECK(tr_omarchy_copy_text("omarchy-xsel-ok"));
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(len == strlen("omarchy-xsel-ok") &&
          memcmp(data, "omarchy-xsel-ok", len) == 0);
    free(data);
    data = NULL;
    tr_display_backend_set_override(TR_BACKEND_NONE);

    CHECK(count_open_fds() == fd_before);
    CHECK(setenv("PATH", saved_path, 1) == 0);

    unlink(store_path);
    unlink(xsel_path);
    unlink(trace_path);
    unlink(pwn_path);
    rmdir(tmpdir);
}

static bool can_open_x11_display(void) {
    void *so = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
    if (!so) return false;
    void *(*open_dpy)(const char *) = NULL;
    int (*close_dpy)(void *) = NULL;
    void *s_open = dlsym(so, "XOpenDisplay");
    void *s_close = dlsym(so, "XCloseDisplay");
    bool ok = false;
    if (s_open && s_close) {
        memcpy(&open_dpy, &s_open, sizeof(open_dpy));
        memcpy(&close_dpy, &s_close, sizeof(close_dpy));
        void *dpy = open_dpy(NULL);
        if (dpy) {
            close_dpy(dpy);
            ok = true;
        }
    }
    dlclose(so);
    return ok;
}

static void test_xvfb_xclip_roundtrip(void) {
    const char *env_dpy = getenv("DISPLAY");
    const char *req_env = getenv("TR_REQUIRE_X11_TESTS");
    const bool require = (req_env && req_env[0] && strcmp(req_env, "0") != 0);
    if (!env_dpy || !env_dpy[0] || !tr_proc_find_in_path("xclip")) {
        if (require) {
            fprintf(stderr, "DISPLAY or xclip missing with TR_REQUIRE_X11_TESTS\n");
            exit(1);
        }
        return;
    }
    if (!can_open_x11_display()) {
        if (require) {
            fprintf(stderr, "XOpenDisplay failed with TR_REQUIRE_X11_TESTS\n");
            exit(1);
        }
        return;
    }

    const int fd_before = count_open_fds();
    tr_display_backend_set_override(TR_BACKEND_X11);

    /* 1. UTF-8 plain text roundtrip via tr_clipboard_write/read dispatch */
    const char *text = "Hello 世界 🚀\nLine 2";
    CHECK(tr_clipboard_write("text/plain;charset=utf-8",
                             (const uint8_t *)text, strlen(text)) == 0);
    char mime[128] = {0};
    uint8_t *data = NULL;
    size_t len = 0;
    CHECK(tr_clipboard_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == strlen(text));
    CHECK(memcmp(data, text, len) == 0);
    CHECK(data[len] == '\0');
    CHECK(strcmp(mime, "text/plain;charset=utf-8") == 0);
    free(data);
    data = NULL;

    /* 2. text/html roundtrip */
    const char *html = "<p><strong>TailRemote</strong> X11</p>";
    CHECK(tr_clipboard_x11_write("text/html",
                                 (const uint8_t *)html, strlen(html)) == 0);
    snprintf(mime, sizeof(mime), "text/html");
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == strlen(html));
    CHECK(memcmp(data, html, len) == 0);
    CHECK(strcmp(mime, "text/html") == 0);
    free(data);
    data = NULL;

    /* 3. text/uri-list roundtrip */
    const char *uris = "file:///tmp/demo%20file.txt\r\n";
    CHECK(tr_clipboard_x11_write("text/uri-list",
                                 (const uint8_t *)uris, strlen(uris)) == 0);
    snprintf(mime, sizeof(mime), "text/uri-list");
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == strlen(uris));
    CHECK(memcmp(data, uris, len) == 0);
    CHECK(strcmp(mime, "text/uri-list") == 0);
    free(data);
    data = NULL;

    /* 4. tr_omarchy_copy_text under TR_BACKEND_X11 uses xclip */
    const char *url = "https://host.ts.net/?k=世界";
    CHECK(tr_omarchy_copy_text(url));
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == 0);
    CHECK(data != NULL && len == strlen(url));
    CHECK(memcmp(data, url, len) == 0);
    free(data);
    data = NULL;

    /* 5. Single-target password manager hint is blocked */
    CHECK(tr_clipboard_x11_write("x-kde-passwordManagerHint",
                                 (const uint8_t *)"secret", 6) == 0);
    mime[0] = '\0';
    CHECK(tr_clipboard_x11_read(mime, sizeof(mime), &data, &len) == -1);
    CHECK(data == NULL);

    tr_display_backend_set_override(TR_BACKEND_NONE);
    CHECK(count_open_fds() == fd_before);
}

int main(void) {
    test_parse_targets_priority_and_privacy();
    test_mock_privacy_xsel_argv_timeout();
    test_xvfb_xclip_roundtrip();
    printf("test_x11_clipboard: %d checks passed\n", g_checks);
    return 0;
}
