#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int connect_umbriel(void) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;

    const char *env = getenv("UMBRIEL_SOCKET");
    int n;
    if (env && env[0]) {
        n = snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", env);
    } else {
        const char *rt = getenv("XDG_RUNTIME_DIR");
        const char *wd = getenv("WAYLAND_DISPLAY");
        if (!rt || !wd) return -1;
        n = snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/umbriel-%s.sock", rt, wd);
    }
    if (n < 0 || (size_t)n >= sizeof(addr.sun_path)) return -1;

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int send_all(int fd, const char *s, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, s + sent, len - sent);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static char *rpc(const char *req) {
    int fd = connect_umbriel();
    if (fd < 0) {
        perror("umbriel socket");
        return NULL;
    }
    if (send_all(fd, req, strlen(req)) < 0) {
        perror("umbriel write");
        close(fd);
        return NULL;
    }

    size_t cap = 65536, len = 0;
    char *buf = malloc(cap);
    if (!buf) { close(fd); return NULL; }

    for (;;) {
        if (len + 4096 >= cap) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); close(fd); return NULL; }
            buf = nb;
        }
        ssize_t n = read(fd, buf + len, cap - len - 1);
        if (n <= 0) break;
        size_t old = len;
        len += (size_t)n;
        if (memchr(buf + old, '\n', (size_t)n)) break;
    }
    buf[len] = '\0';
    close(fd);
    return buf;
}

static int is_json_err(const char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    return strncmp(s, "{\"err\"", 6) == 0;
}

static int rpc_action(const char *req) {
    char *res = rpc(req);
    if (!res) return 1;
    if (is_json_err(res)) {
        fprintf(stderr, "umbriel action error: %s\n", res);
        free(res);
        return 1;
    }
    free(res);
    return 0;
}

static int parse_string(const char **pp, char *out, size_t out_sz) {
    const char *p = *pp;
    if (*p != '"') return 0;
    p++;
    size_t n = 0;
    while (*p && *p != '"') {
        unsigned char c = (unsigned char)*p++;
        if (c == '\\' && *p) {
            char e = *p++;
            switch (e) {
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                default:  c = (unsigned char)e; break;
            }
        }
        if (out && n + 1 < out_sz) out[n++] = (char)c;
    }
    if (*p != '"') { *pp = p; return 0; }
    if (out && out_sz > 0) out[n] = '\0';
    *pp = p + 1;
    return 1;
}

static void skip_value(const char **pp) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p == '"') {
        parse_string(&p, NULL, 0);
    } else if (*p == '{' || *p == '[') {
        int depth = 0;
        while (*p) {
            if (*p == '"') {
                parse_string(&p, NULL, 0);
            } else {
                if (*p == '{' || *p == '[') depth++;
                else if (*p == '}' || *p == ']') {
                    depth--;
                    p++;
                    if (depth == 0) break;
                    continue;
                }
                p++;
            }
        }
    } else {
        while (*p && *p != ',' && *p != '}' && *p != ']' &&
               *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    }
    *pp = p;
}

static void read_string_val(const char **pp, char *out, size_t out_sz) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p == '"' && parse_string(&p, out, out_sz)) {
        *pp = p;
        return;
    }
    skip_value(&p);
    *pp = p;
}

static int parse_bool(const char **pp) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (strncmp(p, "true", 4) == 0) { *pp = p + 4; return 1; }
    if (strncmp(p, "false", 5) == 0) { *pp = p + 5; return 0; }
    skip_value(&p);
    *pp = p;
    return 0;
}

static long parse_int(const char **pp) {
    const char *p = *pp;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    char *end = NULL;
    long v = strtol(p, &end, 10);
    if (end != p) { *pp = end; return v; }
    skip_value(&p);
    *pp = p;
    return -1;
}

static const char *find_ok_array(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '{') return NULL;
    p++;
    while (*p && *p != '}') {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
        if (*p == '}') break;
        char key[64];
        if (!parse_string(&p, key, sizeof(key))) return NULL;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p != ':') return NULL;
        p++;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (strcmp(key, "ok") == 0) return (*p == '[') ? p + 1 : NULL;
        skip_value(&p);
    }
    return NULL;
}

static void json_escape(char *dst, size_t dst_sz, const char *src) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 2 < dst_sz; i++) {
        if (src[i] == '"' || src[i] == '\\') {
            if (j + 3 >= dst_sz) break;
            dst[j++] = '\\';
        }
        dst[j++] = src[i];
    }
    dst[j] = '\0';
}

static void find_focused_output(const char *json, char *out, size_t out_sz) {
    const char *p = find_ok_array(json);
    if (!p) return;
    while (*p && *p != ']') {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
        if (*p != '{') break;
        p++;
        char name[256] = "";
        int focused = 0;
        while (*p && *p != '}') {
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
            if (*p == '}') break;
            char key[64];
            if (!parse_string(&p, key, sizeof(key))) return;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p != ':') return;
            p++;
            if (strcmp(key, "name") == 0) read_string_val(&p, name, sizeof(name));
            else if (strcmp(key, "focused") == 0) focused = parse_bool(&p);
            else skip_value(&p);
        }
        if (*p == '}') p++;
        if (focused && name[0]) { snprintf(out, out_sz, "%s", name); return; }
    }
}

static int check_same_ws(const char *json, const char *out, long target_idx, const char *target_name, int *has_ws_focus) {
    *has_ws_focus = 0;
    const char *p = find_ok_array(json);
    if (!p) return 0;
    while (*p && *p != ']') {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
        if (*p != '{') break;
        p++;
        char ws_out[256] = "", ws_name[256] = "", ws_fw[256] = "";
        int active = 0, named = 0;
        long idx = -1;
        while (*p && *p != '}') {
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
            if (*p == '}') break;
            char key[64];
            if (!parse_string(&p, key, sizeof(key))) return 0;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p != ':') return 0;
            p++;
            if (strcmp(key, "output") == 0) read_string_val(&p, ws_out, sizeof(ws_out));
            else if (strcmp(key, "name") == 0) read_string_val(&p, ws_name, sizeof(ws_name));
            else if (strcmp(key, "focused_window") == 0) read_string_val(&p, ws_fw, sizeof(ws_fw));
            else if (strcmp(key, "active") == 0) active = parse_bool(&p);
            else if (strcmp(key, "named") == 0) named = parse_bool(&p);
            else if (strcmp(key, "index") == 0) idx = parse_int(&p);
            else skip_value(&p);
        }
        if (*p == '}') p++;
        if (active && strcmp(ws_out, out) == 0) {
            int match = 0;
            if (target_idx > 0) match = (idx == target_idx);
            else if (target_name[0]) match = (named && strcmp(ws_name, target_name) == 0);
            if (match && ws_fw[0]) *has_ws_focus = 1;
            return match;
        }
    }
    return 0;
}

static void find_visible_pad(const char *json, const char *out, char *pad, size_t pad_sz) {
    const char *p = find_ok_array(json);
    if (!p) return;
    while (*p && *p != ']') {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
        if (*p != '{') break;
        p++;
        char w_out[256] = "", w_pad[256] = "";
        int visible = 0;
        while (*p && *p != '}') {
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',') p++;
            if (*p == '}') break;
            char key[64];
            if (!parse_string(&p, key, sizeof(key))) return;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p != ':') return;
            p++;
            if (strcmp(key, "output") == 0) read_string_val(&p, w_out, sizeof(w_out));
            else if (strcmp(key, "scratchpad") == 0) read_string_val(&p, w_pad, sizeof(w_pad));
            else if (strcmp(key, "visible") == 0) visible = parse_bool(&p);
            else skip_value(&p);
        }
        if (*p == '}') p++;
        if (visible && w_pad[0] && strcmp(w_out, out) == 0) {
            snprintf(pad, pad_sz, "%s", w_pad);
            return;
        }
    }
}

static int find_single_scratchpad(char *out, size_t out_sz) {
    char dir_path[512];
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) {
        snprintf(dir_path, sizeof(dir_path), "%s/umbriel", xdg);
    } else {
        const char *home = getenv("HOME");
        if (!home || !home[0]) return 0;
        snprintf(dir_path, sizeof(dir_path), "%s/.config/umbriel", home);
    }

    DIR *d = opendir(dir_path);
    if (!d) return 0;

    char names[8][256];
    int count = 0;
    struct dirent *ent;

    while ((ent = readdir(d)) != NULL) {
        size_t nlen = strlen(ent->d_name);
        if (nlen <= 5 || strcmp(ent->d_name + nlen - 5, ".toml") != 0) continue;

        char file_path[1024];
        snprintf(file_path, sizeof(file_path), "%s/%s", dir_path, ent->d_name);
        FILE *fp = fopen(file_path, "r");
        if (!fp) continue;

        char line[1024];
        int in_pad = 0;
        while (fgets(line, sizeof(line), fp)) {
            char *s = line;
            while (*s == ' ' || *s == '\t') s++;
            if (*s == '\0' || *s == '\n' || *s == '\r' || *s == '#') continue;

            if (*s == '[') {
                in_pad = (strncmp(s, "[[scratchpad]]", 14) == 0 &&
                          (s[14] == '\0' || s[14] == ' ' || s[14] == '\t' ||
                           s[14] == '\r' || s[14] == '\n' || s[14] == '#'));
                continue;
            }

            if (in_pad && strncmp(s, "name", 4) == 0) {
                char *p = s + 4;
                while (*p == ' ' || *p == '\t') p++;
                if (*p != '=') continue;
                p++;
                while (*p == ' ' || *p == '\t') p++;
                if (*p != '"' && *p != '\'') continue;

                char q = *p++;
                char val[256];
                size_t vi = 0;
                while (*p && *p != q && vi + 1 < sizeof(val)) {
                    if (*p == '\\' && p[1]) p++;
                    val[vi++] = *p++;
                }
                val[vi] = '\0';

                if (val[0]) {
                    int dup = 0;
                    for (int i = 0; i < count; i++) {
                        if (strcmp(names[i], val) == 0) { dup = 1; break; }
                    }
                    if (!dup && count < 8) {
                        snprintf(names[count++], sizeof(names[0]), "%s", val);
                    }
                }
                in_pad = 0;
            }
        }
        fclose(fp);
    }
    closedir(d);

    if (count == 1) {
        snprintf(out, out_sz, "%s", names[0]);
        return 1;
    }
    if (count > 1) {
        fprintf(stderr, "umbriel: multiple [[scratchpad]] found; pass --pad <name>\n");
    }
    return 0;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);

    long target_idx = -1;
    const char *target_name = "", *target_out = "", *explicit_pad = NULL;
    int opt_create = 0, opt_pull = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--index") == 0 && i + 1 < argc) {
            target_idx = strtol(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--output") == 0 && i + 1 < argc) {
            target_out = argv[++i];
        } else if (strcmp(argv[i], "--pad") == 0 && i + 1 < argc) {
            explicit_pad = argv[++i];
        } else if (strcmp(argv[i], "--create") == 0) {
            opt_create = 1;
        } else if (strcmp(argv[i], "--pull") == 0) {
            opt_pull = 1;
        } else if (!target_name[0]) {
            target_name = argv[i];
        }
    }

    if (target_idx <= 0 && !target_name[0]) {
        fprintf(stderr, "usage: %s --index <1-64> [--output <out>] [--pad <name>] | <name> [--create] [--pull]\n", argv[0]);
        return 1;
    }

    char check_out[256] = "";
    if (target_out[0]) {
        snprintf(check_out, sizeof(check_out), "%s", target_out);
    } else {
        char *outs = rpc("{\"cmd\":\"outputs\"}\n");
        if (outs) { find_focused_output(outs, check_out, sizeof(check_out)); free(outs); }
    }

    if (check_out[0]) {
        int has_ws_focus = 0;
        char *wss = rpc("{\"cmd\":\"workspaces\"}\n");
        int same = 0;
        if (wss) { same = check_same_ws(wss, check_out, target_idx, target_name, &has_ws_focus); free(wss); }
        if (same) {
            char *wins = rpc("{\"cmd\":\"windows\"}\n");
            char pad[256] = "";
            if (wins) { find_visible_pad(wins, check_out, pad, sizeof(pad)); free(wins); }

            if (pad[0]) {
                char cmd[1280], esc_pad[512];
                json_escape(esc_pad, sizeof(esc_pad), pad);
                snprintf(cmd, sizeof(cmd),
                    "{\"cmd\":\"action\",\"action\":\"scratchpad-toggle\",\"scratchpad\":\"%s\"}\n",
                    esc_pad);
                return rpc_action(cmd);
            }

            if (has_ws_focus) {
                char *fw = rpc("{\"cmd\":\"focused-window\"}\n");
                int empty_pad_open = (fw && is_json_err(fw));
                free(fw);

                if (empty_pad_open) {
                    char cmd[1280], esc_pad[512];
                    const char *try_pad = explicit_pad ? explicit_pad : "default";
                    json_escape(esc_pad, sizeof(esc_pad), try_pad);
                    snprintf(cmd, sizeof(cmd),
                        "{\"cmd\":\"action\",\"action\":\"scratchpad-toggle\",\"scratchpad\":\"%s\"}\n",
                        esc_pad);

                    char *res = rpc(cmd);
                    if (res && !is_json_err(res)) {
                        free(res);
                        return 0;
                    }
                    if (!explicit_pad) {
                        char auto_pad[256] = "";
                        if (find_single_scratchpad(auto_pad, sizeof(auto_pad))) {
                            free(res);
                            json_escape(esc_pad, sizeof(esc_pad), auto_pad);
                            snprintf(cmd, sizeof(cmd),
                                "{\"cmd\":\"action\",\"action\":\"scratchpad-toggle\",\"scratchpad\":\"%s\"}\n",
                                esc_pad);
                            return rpc_action(cmd);
                        }
                    }
                    if (res) {
                        fprintf(stderr, "umbriel action error: %s\n", res);
                        free(res);
                    }
                    return 1;
                }
            }
        }
    }

    char cmd[1280], esc_name[512], esc_out[512];
    if (target_idx > 0) {
        if (target_out[0]) {
            json_escape(esc_out, sizeof(esc_out), target_out);
            snprintf(cmd, sizeof(cmd),
                "{\"cmd\":\"action\",\"action\":\"workspace-switch\",\"workspace\":%ld,\"output\":\"%s\"}\n",
                target_idx, esc_out);
        } else {
            snprintf(cmd, sizeof(cmd),
                "{\"cmd\":\"action\",\"action\":\"workspace-switch\",\"workspace\":%ld}\n",
                target_idx);
        }
    } else {
        json_escape(esc_name, sizeof(esc_name), target_name);
        snprintf(cmd, sizeof(cmd),
            "{\"cmd\":\"action\",\"action\":\"workspace-switch\",\"workspace\":\"%s\"%s%s}\n",
            esc_name,
            opt_create ? ",\"create\":true" : "",
            opt_pull ? ",\"pull\":true" : "");
    }
    return rpc_action(cmd);
}
