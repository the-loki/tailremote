#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "tr_clipboard_x11.h"

#include "tr_proc.h"
#include "util/tr_proc_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum {
    TR_CLIP_X11_TIMEOUT_MS = 1500,
    TR_CLIP_X11_MAX_BYTES  = 16 * 1024 * 1024, /* 16 MiB cap */
    TR_CLIP_X11_TYPES_CAP  = 65536,
};

static bool mime_list_contains(const char *list, const char *target) {
    if (!list || !target || !target[0]) {
        return false;
    }
    const size_t tlen = strlen(target);
    const char *p = list;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t line_len = nl ? (size_t)(nl - p) : strlen(p);
        while (line_len > 0 &&
               (p[line_len - 1] == '\r' || p[line_len - 1] == ' ' || p[line_len - 1] == '\t')) {
            --line_len;
        }
        if (line_len == tlen && strncmp(p, target, tlen) == 0) {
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
    return strcmp(mime, "text/plain;charset=utf-8") == 0 ||
           strcmp(mime, "text/plain") == 0 ||
           strcmp(mime, "UTF8_STRING") == 0 ||
           strcmp(mime, "STRING") == 0;
}

tr_clip_target_status_t tr_clipboard_x11_parse_targets(const char *targets_text,
                                                       const char *hint_mime,
                                                       char *out_target,
                                                       size_t out_cap) {
    if (out_target && out_cap > 0) {
        out_target[0] = '\0';
    }
    if (!targets_text || !targets_text[0]) {
        return TR_CLIP_TARGET_NONE;
    }
    if (mime_list_contains(targets_text, "x-kde-passwordManagerHint")) {
        return TR_CLIP_TARGET_BLOCKED;
    }

    const char *chosen = NULL;
    if (hint_mime && hint_mime[0] && mime_list_contains(targets_text, hint_mime)) {
        chosen = hint_mime;
    } else {
        static const char *const k_priority[] = {
            "text/plain;charset=utf-8",
            "UTF8_STRING",
            "text/plain",
            "STRING",
            "image/png",
        };
        for (size_t i = 0; i < sizeof(k_priority) / sizeof(k_priority[0]); ++i) {
            if (mime_list_contains(targets_text, k_priority[i])) {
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

static int run_capture_stdout(const char *const argv[], int timeout_ms, size_t max_bytes,
                              uint8_t **buf_out, size_t *len_out) {
    char *buf = NULL;
    size_t len = 0;
    int exit_code = -1;
    if (tr_proc_capture(argv, timeout_ms, max_bytes, false, &buf, &len, &exit_code) != 0 ||
        exit_code != 0) {
        free(buf);
        *buf_out = NULL;
        *len_out = 0;
        return -1;
    }
    *buf_out = (uint8_t *)buf;
    *len_out = len;
    return 0;
}

static void write_normalized_mime(char *mime_out, size_t mime_cap, const char *raw_target) {
    if (!mime_out || mime_cap == 0 || !raw_target) {
        return;
    }
    if (strcmp(raw_target, "UTF8_STRING") == 0 ||
        strcmp(raw_target, "text/plain") == 0 ||
        strcmp(raw_target, "STRING") == 0) {
        snprintf(mime_out, mime_cap, "%s", "text/plain;charset=utf-8");
    } else {
        snprintf(mime_out, mime_cap, "%s", raw_target);
    }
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
        while (sigtimedwait(&sigpipe_set, NULL, &zero) > 0) {}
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

int tr_clipboard_x11_read(char *mime_out, size_t mime_cap, uint8_t **data_out, size_t *len_out) {
    if (!data_out || !len_out) {
        return -1;
    }
    *data_out = NULL;
    *len_out = 0;

    const char *hint = (mime_out && mime_cap > 0) ? mime_out : NULL;

    if (tr_proc_find_in_path("xclip")) {
        const char *targets_argv[] = { "xclip", "-selection", "clipboard", "-o", "-t", "TARGETS", NULL };
        char *types_buf = NULL;
        size_t types_len = 0;
        int targets_exit = -1;
        char chosen[128] = {0};

        const int cap_rc = tr_proc_capture(targets_argv, 1000, TR_CLIP_X11_TYPES_CAP,
                                           false, &types_buf, &types_len, &targets_exit);
        if (cap_rc != 0) {
            /* Fail closed on timeout, >TR_CLIP_X11_TYPES_CAP, spawn/exec error, or signal
             * so x-kde-passwordManagerHint cannot be bypassed. */
            free(types_buf);
            return -1;
        }
        if (targets_exit == 0) {
            const tr_clip_target_status_t st = tr_clipboard_x11_parse_targets(
                types_buf ? types_buf : "", hint, chosen, sizeof(chosen));
            free(types_buf);
            if (st == TR_CLIP_TARGET_BLOCKED || st != TR_CLIP_TARGET_OK) {
                return -1;
            }
        } else {
            free(types_buf);
            /* Owner rejected TARGETS cleanly (minimal owner); try UTF8_STRING once. */
            snprintf(chosen, sizeof(chosen), "%s", "UTF8_STRING");
        }

        const char *read_argv[] = { "xclip", "-selection", "clipboard", "-o", "-t", chosen, NULL };
        int rc = run_capture_stdout(read_argv, TR_CLIP_X11_TIMEOUT_MS,
                                    TR_CLIP_X11_MAX_BYTES, data_out, len_out);
        if (rc == 0) {
            write_normalized_mime(mime_out, mime_cap, chosen);
        }
        return rc;
    }

    if (is_plain_text_mime(hint) && tr_proc_find_in_path("xsel")) {
        const char *xsel_argv[] = { "xsel", "--clipboard", "--output", NULL };
        int rc = run_capture_stdout(xsel_argv, TR_CLIP_X11_TIMEOUT_MS,
                                    TR_CLIP_X11_MAX_BYTES, data_out, len_out);
        if (rc == 0) {
            write_normalized_mime(mime_out, mime_cap, "text/plain;charset=utf-8");
        }
        return rc;
    }

    return -1;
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
