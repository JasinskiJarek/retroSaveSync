/* SaveSync Retro - warstwa systemu dla Linuksa (tylko testy logiki) */
#ifndef _WIN32
#define _GNU_SOURCE
#include "os.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

int64_t os_now(void) { return (int64_t)time(NULL); }

void os_time_text(int64_t t, char *out, size_t n) {
    time_t tt = (time_t)t;
    struct tm tm;
    localtime_r(&tt, &tm);
    fmt(out, n, "%04d-%02d-%02d %02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
}

uint32_t os_ticks(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

void os_sleep(int ms) { usleep((useconds_t)ms * 1000); }

os_file os_open_read(const char *p) { int fd = open(p, O_RDONLY); return fd < 0 ? NULL : (os_file)(intptr_t)(fd + 1); }
os_file os_create(const char *p) { int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644); return fd < 0 ? NULL : (os_file)(intptr_t)(fd + 1); }
#define FD(f) ((int)(intptr_t)(f) - 1)
int os_read(os_file f, void *b, uint32_t n) { return (int)read(FD(f), b, n); }
int os_write(os_file f, const void *b, uint32_t n) {
    uint32_t done = 0;
    while (done < n) {
        ssize_t w = write(FD(f), (const char *)b + done, n - done);
        if (w <= 0) return -1;
        done += (uint32_t)w;
    }
    return (int)done;
}
int os_seek(os_file f, uint64_t off) { return lseek(FD(f), (off_t)off, SEEK_SET) < 0 ? -1 : 0; }
uint64_t os_fsize(os_file f) { struct stat st; return fstat(FD(f), &st) ? 0 : (uint64_t)st.st_size; }
void os_close(os_file f) { if (f) close(FD(f)); }
bool os_is_dir(const char *p) { struct stat st; return !stat(p, &st) && S_ISDIR(st.st_mode); }
bool os_exists(const char *p) { struct stat st; return !stat(p, &st); }

int os_mkdirs(const char *p) {
    char t[PATHMAX];
    str_cpy(t, p, sizeof t);
    for (char *c = t + 1; *c; c++)
        if (*c == '/') { *c = 0; mkdir(t, 0755); *c = '/'; }
    return (mkdir(t, 0755) && errno != EEXIST) ? -1 : 0;
}

int os_remove(const char *p) { return os_is_dir(p) ? rmdir(p) : unlink(p); }
int os_rename(const char *a, const char *b) { return rename(a, b); }

uint64_t os_disk_free(const char *p) {
    struct statvfs v;
    return statvfs(p, &v) ? (uint64_t)-1 : (uint64_t)v.f_bavail * v.f_frsize;
}

int os_list(const char *dir, os_dir_cb cb, void *ctx) {
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *de;
    int r = 0;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        os_dirent e;
        char p[PATHMAX];
        struct stat st;
        str_cpy(e.name, de->d_name, sizeof e.name);
        path_join(p, sizeof p, dir, de->d_name);
        if (lstat(p, &st)) continue;
        if (S_ISLNK(st.st_mode)) continue;
        e.dir = S_ISDIR(st.st_mode);
        e.size = e.dir ? 0 : (uint64_t)st.st_size;
        e.mtime = (int64_t)st.st_mtime;
        if ((r = cb(ctx, dir, &e))) break;
    }
    closedir(d);
    return r;
}

void os_to_utf8(const char *s, char *out, size_t n) { str_cpy(out, s, n); }
void os_from_utf8(const char *s, char *out, size_t n) { str_cpy(out, s, n); }

os_lock os_lock_new(void) {
    pthread_mutex_t *m = (pthread_mutex_t *)malloc(sizeof *m);
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(m, &a);
    return m;
}
void os_lock_on(os_lock l) { pthread_mutex_lock((pthread_mutex_t *)l); }
void os_lock_off(os_lock l) { pthread_mutex_unlock((pthread_mutex_t *)l); }

typedef struct { pthread_mutex_t m; pthread_cond_t c; int set; } ev_t;
os_event os_event_new(void) {
    ev_t *e = (ev_t *)calloc(1, sizeof *e);
    pthread_mutex_init(&e->m, NULL);
    pthread_cond_init(&e->c, NULL);
    return e;
}
void os_event_set(os_event x) {
    ev_t *e = (ev_t *)x;
    pthread_mutex_lock(&e->m);
    e->set = 1;
    pthread_cond_signal(&e->c);
    pthread_mutex_unlock(&e->m);
}
bool os_event_wait(os_event x, int ms) {
    ev_t *e = (ev_t *)x;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_mutex_lock(&e->m);
    while (!e->set) if (pthread_cond_timedwait(&e->c, &e->m, &ts)) break;
    bool r = e->set;
    e->set = 0;
    pthread_mutex_unlock(&e->m);
    return r;
}

typedef struct { void (*fn)(void *); void *arg; } th_t;
static void *th_main(void *p) { th_t t = *(th_t *)p; free(p); t.fn(t.arg); return NULL; }
int os_thread(void (*fn)(void *), void *arg) {
    th_t *t = (th_t *)malloc(sizeof *t);
    t->fn = fn;
    t->arg = arg;
    pthread_t id;
    if (pthread_create(&id, NULL, th_main, t)) { free(t); return -1; }
    pthread_detach(id);
    return 0;
}

int os_net_init(void) { return 0; }

os_sock os_connect(const char *host, int port, int timeout_ms) {
    struct addrinfo hints = { 0 }, *res;
    char ps[16];
    fmt(ps, sizeof ps, "%d", port);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, ps, &hints, &res)) return -1;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) { freeaddrinfo(res); return -1; }
    fcntl(s, F_SETFL, O_NONBLOCK);
    int r = connect(s, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (r && errno == EINPROGRESS) {
        struct pollfd pf = { s, POLLOUT, 0 };
        int err = 0;
        socklen_t el = sizeof err;
        if (poll(&pf, 1, timeout_ms) == 1 && !getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el) && !err) r = 0;
    }
    if (r) { close(s); return -1; }
    fcntl(s, F_SETFL, 0);
    return s;
}

int os_send(os_sock s, const void *b, int n, int timeout_ms) {
    struct pollfd pf = { (int)s, POLLOUT, 0 };
    if (poll(&pf, 1, timeout_ms) != 1) return -1;
    ssize_t w = send((int)s, b, (size_t)n, MSG_NOSIGNAL);
    return w < 0 ? -1 : (int)w;
}

int os_recv(os_sock s, void *b, int n, int timeout_ms) {
    struct pollfd pf = { (int)s, POLLIN, 0 };
    if (poll(&pf, 1, timeout_ms) != 1) return -1;
    ssize_t r = recv((int)s, b, (size_t)n, 0);
    return r < 0 ? -1 : (int)r;
}

void os_closesock(os_sock s) { if (s >= 0) close((int)s); }

int os_protect(const char *plain, char *hex, size_t n) { (void)plain; (void)hex; (void)n; return -1; }
int os_unprotect(const char *hex, char *plain, size_t n) { (void)hex; (void)plain; (void)n; return -1; }
void os_exe_dir(char *out, size_t n) {
    const char *d = getenv("SSR_DIR");
    str_cpy(out, d ? d : ".", n);
}

bool os_shell_folder(const char *name, char *out, size_t n) {
    char env[80];
    fmt(env, sizeof env, "SSR_SHELL_%s", name[0] == '{' ? "SavedGames" : name);
    for (char *c = env; *c; c++) if (*c == ' ') *c = '_';
    const char *v = getenv(env);
    if (!v) return false;
    str_cpy(out, v, n);
    return true;
}
void os_autostart(bool on, bool minimized) { (void)on; (void)minimized; }

/* testy: lista "pid ścieżka" w pliku $SSR_PROCS zamiast prawdziwych procesów */
int os_processes(os_proc_cb cb, void *ctx) {
    const char *f = getenv("SSR_PROCS");
    if (!f) return -1;
    size_t len;
    char *d = read_file(f, &len);
    if (!d) return 0;
    for (char *line = d; line && *line; ) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        const char *sp;
        uint32_t pid = (uint32_t)parse_u64(line, &sp, 10);
        if (*sp == ' ' && cb(ctx, pid, sp + 1)) break;
        line = nl ? nl + 1 : NULL;
    }
    free(d);
    return 0;
}

void os_low_priority(bool low) { (void)low; }

/* testy: $SSR_VSTORE_PROT = "chroniony" folder, $SSR_VSTORE = korzeń VirtualStore */
bool os_virtual_store(const char *path, char *out, size_t n) {
    const char *prot = getenv("SSR_VSTORE_PROT"), *vs = getenv("SSR_VSTORE");
    if (!prot || !vs || !(path_inside(path, prot) || !strcmp(path, prot))) return false;
    fmt(out, n, "%s%s", vs, path);
    return true;
}

/* testy: $SSR_GAME_ROOTS = lista folderów z grami */
void os_game_roots(char *out, size_t n) {
    const char *r = getenv("SSR_GAME_ROOTS");
    str_cpy(out, r ? r : "", n);
}

void os_entropy(void *buf, size_t n) {
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) { if (fread(buf, 1, n, f) != n) memset(buf, 0, n); fclose(f); }
}
#endif
