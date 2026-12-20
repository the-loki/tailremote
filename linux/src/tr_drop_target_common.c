#include "tr_drop_target_internal.h"

static bool eq_case_insensitive(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

const char *tr_drop_target_fm_display_name(const char *cls) {
    if (!cls || !cls[0]) return NULL;
    static const struct {
        const char *cls;
        const char *label;
    } k_fms[] = {
        { "folio",              "Folio" },
        { "org.gnome.Nautilus", "Files" },
        { "nautilus",           "Files" },
        { "dolphin",            "Dolphin" },
        { "org.kde.dolphin",    "Dolphin" },
        { "thunar",             "Thunar" },
        { "pcmanfm",            "PCManFM" },
        { "pcmanfm-qt",         "PCManFM" },
        { "nemo",               "Nemo" },
    };
    for (size_t i = 0; i < sizeof(k_fms) / sizeof(k_fms[0]); ++i) {
        if (eq_case_insensitive(cls, k_fms[i].cls)) {
            return k_fms[i].label;
        }
    }
    return NULL;
}

bool tr_drop_target_is_terminal_app(const char *cls) {
    if (!cls || !cls[0]) return false;
    static const char *const k_terms[] = {
        "foot",
        "footclient",
        "ghostty",
        "com.mitchellh.ghostty",
        "alacritty",
        "kitty",
        "wezterm",
        "org.wezfurlong.wezterm",
        "xfce4-terminal",
        "xterm",
        "Terminal",
    };
    for (size_t i = 0; i < sizeof(k_terms) / sizeof(k_terms[0]); ++i) {
        if (eq_case_insensitive(cls, k_terms[i])) {
            return true;
        }
    }
    return false;
}

static bool is_sensitive_home_subdir(const char *real_buf, const char *home_real) {
    size_t hlen = strlen(home_real);
    const char *rel = real_buf + hlen;
    if (*rel == '/') rel++;
    if (!rel[0]) return false;

    static const char *const k_sensitive[] = {
        ".ssh",
        ".gnupg",
        ".config/autostart",
        ".local/share/applications",
    };
    for (size_t i = 0; i < sizeof(k_sensitive) / sizeof(k_sensitive[0]); ++i) {
        size_t slen = strlen(k_sensitive[i]);
        if (strncmp(rel, k_sensitive[i], slen) == 0 &&
            (rel[slen] == '\0' || rel[slen] == '/')) {
            return true;
        }
    }
    return false;
}

static bool validate_dir_under_home(const char *raw_path, const char *home_real,
                                    char *resolved_out, size_t cap) {
    if (!raw_path || !raw_path[0] || !home_real || !home_real[0]) {
        return false;
    }
    char real_buf[PATH_MAX];
    if (!realpath(raw_path, real_buf)) {
        return false;
    }
    struct stat st;
    if (stat(real_buf, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return false;
    }
    const size_t hlen = strlen(home_real);
    if (strncmp(real_buf, home_real, hlen) != 0) {
        return false;
    }
    if (real_buf[hlen] != '\0' && real_buf[hlen] != '/') {
        return false;
    }
    if (is_sensitive_home_subdir(real_buf, home_real)) {
        return false;
    }
    if (strlen(real_buf) >= cap) {
        return false;
    }
    snprintf(resolved_out, cap, "%s", real_buf);
    return true;
}

bool tr_drop_target_read_proc_cwd(int pid, const char *home_real, char *out, size_t cap) {
    if (pid <= 0) return false;
    char link_path[64];
    char target[PATH_MAX];
    snprintf(link_path, sizeof(link_path), "/proc/%d/cwd", pid);
    ssize_t n = readlink(link_path, target, sizeof(target) - 1);
    if (n <= 0 || (size_t)n >= sizeof(target) - 1) {
        return false;
    }
    target[n] = '\0';
    return validate_dir_under_home(target, home_real, out, cap);
}

enum {
    TR_DROP_PROC_BUDGET_NODES = 64,
    TR_DROP_PROC_MAX_TASKS    = 32,
    TR_DROP_PROC_MAX_CHILDREN = 32,
};

static bool find_child_shell_cwd_budgeted(int pid, int depth, const char *home_real,
                                          char *out, size_t cap, int *budget) {
    if (pid <= 0 || depth > 2 || !budget || *budget <= 0) {
        return false;
    }
    (*budget)--;

    char task_dir_path[64];
    snprintf(task_dir_path, sizeof(task_dir_path), "/proc/%d/task", pid);
    DIR *dir = opendir(task_dir_path);
    if (!dir) {
        return false;
    }

    bool found = false;
    int tasks_seen = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && *budget > 0 && tasks_seen < TR_DROP_PROC_MAX_TASKS) {
        if (ent->d_name[0] < '0' || ent->d_name[0] > '9') {
            continue;
        }
        tasks_seen++;
        (*budget)--;
        char children_path[128];
        snprintf(children_path, sizeof(children_path), "/proc/%d/task/%.32s/children",
                 pid, ent->d_name);
        FILE *f = fopen(children_path, "r");
        if (!f) continue;

        int child_pid = 0;
        int children_seen = 0;
        while (*budget > 0 && children_seen < TR_DROP_PROC_MAX_CHILDREN &&
               fscanf(f, "%d", &child_pid) == 1) {
            if (child_pid <= 0 || child_pid == pid) continue;
            children_seen++;
            /* Prefer deeper child (e.g. shell -> foreground child) if valid */
            if (depth < 2 && find_child_shell_cwd_budgeted(child_pid, depth + 1, home_real, out, cap, budget)) {
                found = true;
                break;
            }
            if (tr_drop_target_read_proc_cwd(child_pid, home_real, out, cap)) {
                found = true;
                break;
            }
        }
        fclose(f);
        if (found) break;
    }

    closedir(dir);
    return found;
}

bool tr_drop_target_find_child_shell_cwd(int pid, int depth, const char *home_real,
                                         char *out, size_t cap) {
    int budget = TR_DROP_PROC_BUDGET_NODES;
    return find_child_shell_cwd_budgeted(pid, depth, home_real, out, cap, &budget);
}

void tr_drop_target_extract_folder_label(const char *path, const char *home_real,
                                         char *label_out, size_t cap) {
    if (!path || !label_out || cap == 0) {
        return;
    }
    if (home_real && strcmp(path, home_real) == 0) {
        snprintf(label_out, cap, "%s", "Home");
        return;
    }
    const char *slash = strrchr(path, '/');
    if (slash && slash[1] != '\0') {
        snprintf(label_out, cap, "%s", slash + 1);
    } else {
        snprintf(label_out, cap, "%s", path);
    }
}
