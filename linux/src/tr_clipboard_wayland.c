#include "tr_clipboard_x11.h"
#include "tr_input.h"
#include "tr_proc.h"
#include "util/tr_display_backend.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum {
    TR_CLIP_TIMEOUT_MS   = 1500,
    TR_CLIP_MAX_BYTES    = 16 * 1024 * 1024, /* 16 MiB cap */
    TR_CLIP_TYPES_CAP    = 65536,
};

static int64_t monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}

static void set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

static void set_cloexec(int fd) {
    int flags = fcntl(fd, F_GETFD, 0);
    if (flags >= 0) {
        (void)fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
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
    const int64_t deadline = monotonic_ms() + timeout_ms;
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
        if (monotonic_ms() >= deadline) {
            (void)kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
            return;
        }
        struct timespec nap = { .tv_sec = 0, .tv_nsec = 5 * 1000 * 1000 }; /* 5 ms */
        nanosleep(&nap, NULL);
    }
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

static bool is_ascii_ws(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

static bool mime_line_matches(const char *line, size_t line_len,
                              const char *target, bool strip_params) {
    while (line_len > 0 && is_ascii_ws((unsigned char)*line)) {
        ++line;
        --line_len;
    }
    while (line_len > 0 && is_ascii_ws((unsigned char)line[line_len - 1])) {
        --line_len;
    }
    if (strip_params) {
        const char *semi = (const char *)memchr(line, ';', line_len);
        if (semi) {
            line_len = (size_t)(semi - line);
            while (line_len > 0 && is_ascii_ws((unsigned char)line[line_len - 1])) {
                --line_len;
            }
        }
    }
    const size_t tlen = strlen(target);
    return line_len == tlen && strncasecmp(line, target, tlen) == 0;
}

static bool mime_list_contains_len(const char *list, size_t list_len,
                                   const char *target, bool strip_params) {
    if (!list || !target || !target[0]) {
        return false;
    }
    const char *p = list;
    const char *end = list + list_len;
    while (p < end) {
        const char *nl = (const char *)memchr(p, '\n', (size_t)(end - p));
        size_t line_len = nl ? (size_t)(nl - p) : (size_t)(end - p);
        if (mime_line_matches(p, line_len, target, strip_params)) {
            return true;
        }
        if (!nl) {
            break;
        }
        p = nl + 1;
    }
    return false;
}

static bool is_text_mime_name(const char *mime) {
    if (!mime || !mime[0]) {
        return false;
    }
    return strncasecmp(mime, "text/", 5) == 0 ||
           strcasecmp(mime, "UTF8_STRING") == 0 ||
           strcasecmp(mime, "STRING") == 0;
}

static int clipboard_wayland_read_impl(char *mime_out, size_t mime_cap,
                                       uint8_t **data_out, size_t *len_out,
                                       bool text_only) {
    if (!data_out || !len_out) {
        return -1;
    }
    *data_out = NULL;
    *len_out = 0;

    /* Probe advertised MIME types first; fail closed on timeout, overflow, error, or embedded NUL. */
    const char *list_argv[] = { "wl-paste", "--list-types", NULL };
    char *types_buf = NULL;
    size_t types_len = 0;
    int list_exit = -1;
    const int cap_rc = tr_proc_capture(list_argv, 1000, TR_CLIP_TYPES_CAP,
                                       false, &types_buf, &types_len, &list_exit);
    if (cap_rc != 0 || list_exit != 0 || !types_buf ||
        memchr(types_buf, '\0', types_len) != NULL) {
        free(types_buf);
        return -1;
    }

    if (mime_list_contains_len(types_buf, types_len, "x-kde-passwordManagerHint", true)) {
        free(types_buf);
        return -1;
    }

    const char *chosen_mime = NULL;
    /* Respect caller's pre-filled MIME hint if available (and text-only compatible). */
    if (mime_out && mime_cap > 0 && mime_out[0] != '\0' &&
        (!text_only || is_text_mime_name(mime_out)) &&
        mime_list_contains_len(types_buf, types_len, mime_out, false)) {
        chosen_mime = mime_out;
    } else if (mime_list_contains_len(types_buf, types_len, "text/plain;charset=utf-8", false)) {
        chosen_mime = "text/plain;charset=utf-8";
    } else if (mime_list_contains_len(types_buf, types_len, "UTF8_STRING", false)) {
        chosen_mime = "UTF8_STRING";
    } else if (mime_list_contains_len(types_buf, types_len, "text/plain", false)) {
        chosen_mime = "text/plain";
    } else if (!text_only && mime_list_contains_len(types_buf, types_len, "image/png", false)) {
        chosen_mime = "image/png";
    }

    char mime_copy[128] = { 0 };
    if (chosen_mime) {
        snprintf(mime_copy, sizeof(mime_copy), "%s", chosen_mime);
    }
    free(types_buf);

    if (mime_copy[0] == '\0') {
        return -1;
    }

    const bool is_text = is_text_mime_name(mime_copy);
    int rc = -1;
    if (is_text) {
        const char *argv[] = { "wl-paste", "--no-newline", "--type", mime_copy, NULL };
        rc = run_capture_stdout(argv, TR_CLIP_TIMEOUT_MS, TR_CLIP_MAX_BYTES, data_out, len_out);
    } else {
        const char *argv[] = { "wl-paste", "--type", mime_copy, NULL };
        rc = run_capture_stdout(argv, TR_CLIP_TIMEOUT_MS, TR_CLIP_MAX_BYTES, data_out, len_out);
    }

    if (rc == 0 && mime_out && mime_cap > 0) {
        if (strcasecmp(mime_copy, "UTF8_STRING") == 0 || strcasecmp(mime_copy, "text/plain") == 0) {
            snprintf(mime_out, mime_cap, "%s", "text/plain;charset=utf-8");
        } else {
            snprintf(mime_out, mime_cap, "%s", mime_copy);
        }
    }
    return rc;
}

int tr_clipboard_read(char *mime_out, size_t mime_cap, uint8_t **data_out, size_t *len_out) {
    if (tr_display_backend_get() == TR_BACKEND_X11) {
        return tr_clipboard_x11_read(mime_out, mime_cap, data_out, len_out);
    }
    return clipboard_wayland_read_impl(mime_out, mime_cap, data_out, len_out, false);
}

int tr_clipboard_read_text(char *mime_out, size_t mime_cap, uint8_t **data_out, size_t *len_out) {
    if (tr_display_backend_get() == TR_BACKEND_X11) {
        return tr_clipboard_x11_read_text(mime_out, mime_cap, data_out, len_out);
    }
    return clipboard_wayland_read_impl(mime_out, mime_cap, data_out, len_out, true);
}

int tr_clipboard_write(const char *mime, const uint8_t *data, size_t len) {
    if (tr_display_backend_get() == TR_BACKEND_X11) {
        return tr_clipboard_x11_write(mime, data, len);
    }
    if (!data && len > 0) {
        return -1;
    }
    if (len > TR_CLIP_MAX_BYTES) {
        return -1;
    }

    char mime_buf[128];
    if (mime && mime[0] != '\0') {
        snprintf(mime_buf, sizeof(mime_buf), "%s", mime);
    } else {
        snprintf(mime_buf, sizeof(mime_buf), "%s", "text/plain;charset=utf-8");
    }

    int pipefd[2];
    if (pipe(pipefd) != 0) {
        return -1;
    }
    set_cloexec(pipefd[0]);
    set_cloexec(pipefd[1]);

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }

    if (pid == 0) {
        /* Child process: redirect stdout/stderr to /dev/null and stdin to pipe */
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            (void)dup2(devnull, STDOUT_FILENO);
            (void)dup2(devnull, STDERR_FILENO);
            if (devnull > 2) {
                close(devnull);
            }
        }
        (void)dup2(pipefd[0], STDIN_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);
        tr_proc_close_fds_from(3);

        char *argv[] = { "wl-copy", "--type", mime_buf, NULL };
        execvp(argv[0], argv);
        _exit(127);
    }

    /* Parent */
    close(pipefd[0]);
    set_nonblock(pipefd[1]);

    /* Block SIGPIPE on this thread while writing to the pipe */
    sigset_t sigpipe_set;
    sigset_t old_mask;
    sigemptyset(&sigpipe_set);
    sigaddset(&sigpipe_set, SIGPIPE);
    const bool masked = (pthread_sigmask(SIG_BLOCK, &sigpipe_set, &old_mask) == 0);

    const int64_t deadline = monotonic_ms() + TR_CLIP_TIMEOUT_MS;
    size_t written = 0;
    bool write_ok = true;

    while (written < len) {
        int64_t rem = deadline - monotonic_ms();
        if (rem <= 0) {
            write_ok = false;
            break;
        }
        struct pollfd pfd = { .fd = pipefd[1], .events = POLLOUT, .revents = 0 };
        int pr = poll(&pfd, 1, (int)rem);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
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
#ifdef __linux__
        /* Drain any pending SIGPIPE generated by this thread before restoring mask */
        struct timespec zero = { 0, 0 };
        for (;;) {
            int sr = sigtimedwait(&sigpipe_set, NULL, &zero);
            if (sr > 0 || (sr < 0 && errno == EINTR)) {
                continue;
            }
            break;
        }
#endif
        (void)pthread_sigmask(SIG_SETMASK, &old_mask, NULL);
    }

    if (!write_ok) {
        (void)kill(pid, SIGKILL);
        reap_child_with_timeout(pid, 200, NULL);
        return -1;
    }

    int exit_code = -1;
    int64_t rem = deadline - monotonic_ms();
    reap_child_with_timeout(pid, rem > 100 ? (int)rem : 100, &exit_code);
    return (exit_code == 0) ? 0 : -1;
}
