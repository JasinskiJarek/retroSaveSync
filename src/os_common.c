/* SaveSync Retro - wspólne funkcje ścieżek i plików (oparte na os_*) */
#include "os.h"

static bool is_sep(char c) { return c == '\\' || c == '/'; }

void path_join(char *out, size_t n, const char *a, const char *b) {
    char tmp[PATHMAX];
    str_cpy(tmp, a, sizeof tmp);
    size_t l = strlen(tmp);
    if (l && !is_sep(tmp[l - 1])) str_cat(tmp, OS_SEPS, sizeof tmp);
    while (is_sep(*b)) b++;
    str_cat(tmp, b, sizeof tmp);
    str_cpy(out, tmp, n);
}

const char *path_name(const char *p) {
    const char *r = p;
    for (const char *c = p; *c; c++) if (is_sep(*c) && c[1]) r = c + 1;
    return r;
}

static size_t trim_len(const char *p) {
    size_t l = strlen(p);
    while (l > 1 && is_sep(p[l - 1]) && !(l == 3 && p[1] == ':')) l--;
    return l;
}

bool path_inside(const char *child, const char *parent) {
    size_t pl = trim_len(parent), cl = trim_len(child);
    if (!pl || cl <= pl) return false;
    for (size_t i = 0; i < pl; i++) {
        char x = child[i], y = parent[i];
        if (is_sep(x) && is_sep(y)) continue;
        if (chr_lower((unsigned char)x) != chr_lower((unsigned char)y)) return false;
    }
    return is_sep(child[pl]) || is_sep(parent[pl - 1]);
}

char *read_file(const char *p, size_t *len) {
    os_file f = os_open_read(p);
    if (!f) return NULL;
    uint64_t sz = os_fsize(f);
    if (sz > 64u * 1024 * 1024) { os_close(f); return NULL; }
    char *buf = (char *)malloc((size_t)sz + 1);
    size_t got = 0;
    while (buf && got < sz) {
        int r = os_read(f, buf + got, (uint32_t)(sz - got));
        if (r <= 0) break;
        got += (size_t)r;
    }
    os_close(f);
    if (!buf) return NULL;
    buf[got] = 0;
    if (len) *len = got;
    return buf;
}

int write_file_atomic(const char *p, const void *d, size_t n) {
    char tmp[PATHMAX], bak[PATHMAX];
    fmt(tmp, sizeof tmp, "%s.new", p);
    fmt(bak, sizeof bak, "%s.old", p);
    os_file f = os_create(tmp);
    if (!f) return -1;
    int ok = os_write(f, d, (uint32_t)n) == (int)n;
    os_close(f);
    if (!ok) { os_remove(tmp); return -1; }
    /* Windows 9x nie ma MoveFileEx z zastępowaniem: stary plik na bok, nowy na miejsce */
    os_remove(bak);
    if (os_exists(p) && os_rename(p, bak)) { os_remove(tmp); return -1; }
    if (os_rename(tmp, p)) { os_rename(bak, p); return -1; }
    os_remove(bak);
    return 0;
}

bool os_can_write(const char *path) {
#ifndef _WIN32
    const char *nw = getenv("SSR_NOWRITE");            /* testy: root pisze wszędzie */
    if (nw && (path_inside(path, nw) || !strcmp(path, nw))) return false;
#endif
    char d[PATHMAX], t[PATHMAX];
    str_cpy(d, path, sizeof d);
    while (d[0] && !os_is_dir(d)) {
        char *s = strrchr(d, OS_SEP);
        if (!s) return false;
        *s = 0;
    }
    path_join(t, sizeof t, d, "ssr_write_test.tmp");
    os_file f = os_create(t);
    if (!f) return false;
    os_close(f);
    os_remove(t);
    return true;
}

static int rm_cb(void *ctx, const char *dir, const os_dirent *e) {
    char p[PATHMAX];
    path_join(p, sizeof p, dir, e->name);
    if (e->dir) os_rm_rf(p);
    else os_remove(p);
    (void)ctx;
    return 0;
}

int os_rm_rf(const char *p) {
    if (!os_is_dir(p)) return os_exists(p) ? os_remove(p) : 0;
    os_list(p, rm_cb, NULL);
    return os_remove(p);
}
