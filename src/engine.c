/* SaveSync Retro - wątek roboczy: skanowanie, kopie, przywracanie, usuwanie, miejsce na Drive */
#include "app.h"

typedef struct { jobtype_t type; char id[IDLEN]; char arg[128]; } job_t;
#ifdef _WIN32
static const char *getenv_ms(const char *n) { (void)n; return NULL; }
#else
#define getenv_ms getenv
#endif
#define QMAX 256

static entry_t *g_entries, *g_local;
static int g_n, g_nlocal;
static usage_t *g_usage;
static int g_nusage = -1;
static os_lock e_lock, q_lock;
static os_event q_ev;
static job_t q[QMAX];
static int q_head, q_len;
static status_t g_st;
static void (*g_ui)(int);
static volatile int g_login_cancel;
static char g_notice[256];
typedef struct { char id[IDLEN]; char path[PATHMAX]; } rtarget_t;
static rtarget_t g_rt[4];
static job_t g_deferred[64];                 /* zadania odłożone do zamknięcia gry */
static int g_ndeferred;
static volatile int g_game_running;
static int g_watch_ms = 4000, g_exit_delay_ms = 5000;

static void ui(int what) { if (g_ui) g_ui(what); }

static void set_op(const char *op) {
    os_lock_on(e_lock);
    str_cpy(g_st.op, op ? op : "", sizeof g_st.op);
    g_st.done = g_st.total = 0;
    os_lock_off(e_lock);
    ui(1);
}

static uint32_t g_last_prog;
static void progress(uint64_t done, uint64_t total) {
    g_st.done = done;
    g_st.total = total;
    uint32_t t = os_ticks();
    if (t - g_last_prog >= 300 || done >= total) { g_last_prog = t; ui(1); }   /* nie zasypuj okna na wolnym komputerze */
}

static void set_error(const char *m) {
    os_lock_on(e_lock);
    str_cpy(g_st.error, m, sizeof g_st.error);
    os_lock_off(e_lock);
    log_w(TR("ERROR: %s", "BŁĄD: %s"), m);
    ui(1);
}

static void notice(const char *m) {
    os_lock_on(e_lock);
    str_cpy(g_notice, m, sizeof g_notice);
    os_lock_off(e_lock);
    ui(3);
}

const char *engine_last_notice(char *buf, size_t n) {
    os_lock_on(e_lock);
    str_cpy(buf, g_notice, n);
    os_lock_off(e_lock);
    return buf;
}

void engine_status(status_t *st) {
    os_lock_on(e_lock);
    *st = g_st;
    os_lock_off(e_lock);
    os_lock_on(q_lock);
    st->deferred = g_ndeferred;
    os_lock_off(q_lock);
}

static void entry_state(const char *id, int state, const char *msg) {
    os_lock_on(e_lock);
    for (int i = 0; i < g_n; i++)
        if (!strcmp(g_entries[i].id, id)) { g_entries[i].state = state; str_cpy(g_entries[i].msg, msg ? msg : "", sizeof g_entries[i].msg); break; }
    os_lock_off(e_lock);
    ui(2);
}

static bool find_entry(const char *id, entry_t *out) {
    bool ok = false;
    os_lock_on(e_lock);
    for (int i = 0; i < g_n && !ok; i++) if (!strcmp(g_entries[i].id, id)) { *out = g_entries[i]; ok = true; }
    os_lock_off(e_lock);
    return ok;
}

int engine_snapshot(entry_t **out) {
    os_lock_on(e_lock);
    int n = g_n;
    *out = (entry_t *)malloc(sizeof(entry_t) * (size_t)(n ? n : 1));
    if (*out && n) memcpy(*out, g_entries, sizeof(entry_t) * (size_t)n);
    os_lock_off(e_lock);
    return *out ? n : 0;
}

bool engine_changed(const entry_t *e) {
    if (e->remote) return false;
    os_lock_on(g_cfg_lock);
    synced_t *s = cfg_synced(e->id, false);
    bool ch = !s || !s->fp || s->fp != e->fp;
    os_lock_off(g_cfg_lock);
    return ch;
}

int64_t engine_last_sync(const entry_t *e) {
    os_lock_on(g_cfg_lock);
    synced_t *s = cfg_synced(e->id, false);
    int64_t t = s ? s->ts : 0;
    os_lock_off(g_cfg_lock);
    os_lock_on(e_lock);
    for (int i = 0; i < g_nusage; i++)
        if (!strcmp(g_usage[i].id, e->id)) { if (g_usage[i].newest > t) t = g_usage[i].newest; break; }
    os_lock_off(e_lock);
    return t;
}

/* ---- lista: lokalne + tylko na Drive ---- */
static void merge(void) {
    os_lock_on(g_cfg_lock);
    os_lock_on(e_lock);
    int nu = g_nusage > 0 ? g_nusage : 0;
    entry_t *v = (entry_t *)calloc((size_t)(g_nlocal + nu + 1), sizeof(entry_t));
    int n = 0;
    for (int i = 0; v && i < g_nlocal; i++) {
        entry_t *e = &v[n++];
        *e = g_local[i];
        for (int k = 0; k < nu; k++)
            if (!strcmp(g_usage[k].id, e->id)) { e->drive_count = g_usage[k].count; e->drive_bytes = g_usage[k].bytes; break; }
    }
    for (int k = 0; v && k < nu; k++) {
        usage_t *u = &g_usage[k];
        bool local = cfg_hidden(u->id);
        for (int i = 0; i < g_nlocal && !local; i++) local = !strcmp(g_local[i].id, u->id) || !str_icmp(g_local[i].path, u->path);
        if (local) continue;
        entry_t *e = &v[n++];
        str_cpy(e->id, u->id, IDLEN);
        const char *rn = cfg_renamed(u->id);
        str_cpy(e->name, rn && rn[0] ? rn : (u->name[0] ? u->name : u->id), sizeof e->name);
        str_cpy(e->source, "Google Drive", sizeof e->source);
        str_cpy(e->path, u->path, sizeof e->path);
        e->remote = true;
        e->mtime = u->newest;
        e->drive_count = u->count;
        e->drive_bytes = u->bytes;
    }
    for (int i = 0; v && i < n; i++)                               /* zachowaj stany z poprzedniej listy */
        for (int j = 0; j < g_n; j++)
            if (!strcmp(v[i].id, g_entries[j].id)) { v[i].state = g_entries[j].state; str_cpy(v[i].msg, g_entries[j].msg, sizeof v[i].msg); break; }
    if (v) { free(g_entries); g_entries = v; g_n = n; }
    os_lock_off(e_lock);
    os_lock_off(g_cfg_lock);
    ui(2);
}

/* save'y, które już są na Drive (np. po utracie SaveSync.ini) - nie wysyłaj ich drugi raz */
static void recover(void) {
    int fixed = 0;
    os_lock_on(g_cfg_lock);
    os_lock_on(e_lock);
    for (int i = 0; i < g_nlocal; i++) {
        synced_t *s = cfg_synced(g_local[i].id, false);
        if (s && s->fp == g_local[i].fp) continue;
        for (int k = 0; k < g_nusage; k++)
            if (!strcmp(g_usage[k].id, g_local[i].id) && g_usage[k].fp && g_usage[k].fp == g_local[i].fp) {
                s = cfg_synced(g_local[i].id, true);
                if (s) { s->fp = g_local[i].fp; s->ts = g_usage[k].newest; fixed++; }
                break;
            }
    }
    os_lock_off(e_lock);
    os_lock_off(g_cfg_lock);
    if (fixed) { config_save(); log_w(TR("Recognised %d saves already on Drive", "Rozpoznano %d save'ów, które już są na Drive"), fixed); }
}

/* ---- kolejka ---- */
static void push(const job_t *j) {
    os_lock_on(q_lock);
    for (int i = 0; i < q_len; i++) {
        job_t *o = &q[(q_head + i) % QMAX];
        if (o->type == j->type && !strcmp(o->id, j->id) && !strcmp(o->arg, j->arg)) { os_lock_off(q_lock); return; }
    }
    if (q_len < QMAX) { q[(q_head + q_len) % QMAX] = *j; q_len++; }
    os_lock_off(q_lock);
    os_event_set(q_ev);
}

static bool pop(job_t *out) {
    bool ok = false;
    os_lock_on(q_lock);
    if (q_len) { *out = q[q_head]; q_head = (q_head + 1) % QMAX; q_len--; ok = true; }
    os_lock_off(q_lock);
    return ok;
}

static bool queued(jobtype_t t) {
    bool r = false;
    os_lock_on(q_lock);
    for (int i = 0; i < q_len && !r; i++) r = q[(q_head + i) % QMAX].type == t;
    os_lock_off(q_lock);
    return r;
}

void engine_enqueue(jobtype_t t, const char *id, const char *arg) {
    job_t j;
    memset(&j, 0, sizeof j);
    j.type = t;
    if (id) str_cpy(j.id, id, IDLEN);
    if (arg) str_cpy(j.arg, arg, sizeof j.arg);
    if (t == JOB_SYNC_ONE || t == JOB_RESTORE || t == JOB_DELETE) entry_state(j.id, ST_QUEUED, TR("Queued", "W kolejce"));
    push(&j);
}

void engine_set_restore_target(const char *id, const char *path) {
    os_lock_on(q_lock);
    int slot = 0;
    for (int i = 0; i < 4; i++) if (!g_rt[i].id[0] || !strcmp(g_rt[i].id, id)) { slot = i; break; }
    str_cpy(g_rt[slot].id, id, IDLEN);
    str_cpy(g_rt[slot].path, path, PATHMAX);
    os_lock_off(q_lock);
}

static bool take_target(const char *id, char *out) {
    bool ok = false;
    os_lock_on(q_lock);
    for (int i = 0; i < 4 && !ok; i++)
        if (g_rt[i].id[0] && !strcmp(g_rt[i].id, id)) { str_cpy(out, g_rt[i].path, PATHMAX); g_rt[i].id[0] = 0; ok = true; }
    os_lock_off(q_lock);
    return ok;
}

void engine_cancel_login(void) { g_login_cancel = 1; }

/* ---- wykrywanie gier: proces z folderu gry ---- */
static bool is_bin_dir(const char *name) {
    static const char *B[] = { "bin", "binaries", "system", "x86", "win32", "exe", "game", "release" };
    for (size_t i = 0; i < sizeof B / sizeof B[0]; i++) if (!str_icmp(name, B[i])) return true;
    return false;
}

typedef struct { char (*paths)[PATHMAX]; int n; char dirs[512]; const char *roots; char found[96]; int count; } gscan_t;

static bool in_list(const char *exe, const char *list) {             /* exe w jednym z folderów "a;b;c" */
    for (const char *p = list; *p; ) {
        while (*p == ';' || *p == ' ') p++;
        const char *e = p;
        while (*e && *e != ';') e++;
        if (e > p && e - p < PATHMAX) {
            char d[PATHMAX];
            memcpy(d, p, (size_t)(e - p));
            d[e - p] = 0;
            if (path_inside(exe, d)) return true;
        }
        p = e;
    }
    return false;
}

/* same litery i cyfry, małe: "Far Cry" -> "farcry" */
static void norm_name(const char *s, size_t len, char *out, size_t n) {
    size_t o = 0;
    for (size_t i = 0; i < len && s[i] && o + 1 < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80) out[o++] = (char)chr_lower(c);
    }
    out[o] = 0;
}

/* exe leży w folderze o nazwie folderu z save'ami albo sam się tak nazywa:
 * My Games\Far Cry  <->  C:\Program Files\Ubisoft\Far Cry\Bin32\FarCry.exe */
static bool name_match(const char *exe, const char *save) {
    static const char *const GENERIC[] = {
        "save", "saves", "savegame", "savegames", "saved", "savedgames", "profile", "profiles", "data", "user",
        "users", "config", "settings", "mygames", "games", "game", "steam", "microsoft", "windows",
    };
    char key[96], part[96];
    norm_name(path_name(save), (size_t)-1, key, sizeof key);
    if (strlen(key) < 4) return false;
    for (size_t i = 0; i < sizeof GENERIC / sizeof GENERIC[0]; i++) if (!strcmp(key, GENERIC[i])) return false;
    for (const char *p = exe; *p; ) {
        while (*p == '\\' || *p == '/') p++;
        const char *e = p;
        while (*e && *e != '\\' && *e != '/') e++;
        size_t len = (size_t)(e - p);
        if (!*e) { const char *dot = strrchr(p, '.'); if (dot) len = (size_t)(dot - p); }   /* nazwa pliku bez .exe */
        norm_name(p, len, part, sizeof part);
        if (!strcmp(part, key)) return true;
        p = e;
    }
    return false;
}

static bool exe_is_game(gscan_t *g, const char *exe) {
    if (path_inside(exe, g_dir)) return false;                         /* sam program */
    static const char *const NOT_GAME[] = { "\\steamworks shared\\", "\\_commonredist\\", "\\redist\\", "\\directx\\" };
    char bs[PATHMAX];
    str_cpy(bs, exe, sizeof bs);
    for (char *c = bs; *c; c++) if (*c == '/') *c = '\\';
    for (size_t i = 0; i < sizeof NOT_GAME / sizeof NOT_GAME[0]; i++) if (str_istr(bs, NOT_GAME[i])) return false;
    /* 1. typowe foldery z grami (Steam, X:\Games, Program Files\EA Games...) */
    if (g->roots && in_list(exe, g->roots)) return true;
    /* 2. foldery z grami z Ustawień */
    for (const char *p = g->dirs; *p; ) {
        while (*p == ';' || *p == ' ') p++;
        const char *e = p;
        while (*e && *e != ';') e++;
        if (e > p && e - p < PATHMAX) {
            char d[PATHMAX];
            memcpy(d, p, (size_t)(e - p));
            d[e - p] = 0;
            if (path_inside(exe, d)) return true;
        }
        p = e;
    }
    /* 3. exe leży w folderze, w którym są save'y gry z listy (stare gry: C:\GRY\GRA\GRA.EXE + C:\GRY\GRA\SAVE) */
    char dir[PATHMAX];
    str_cpy(dir, exe, sizeof dir);
    char *sl = strrchr(dir, OS_SEP);
    if (!sl) return false;
    *sl = 0;
    char up[PATHMAX] = "";
    if (is_bin_dir(path_name(dir))) {                                   /* GRA\BIN\GRA.EXE */
        str_cpy(up, dir, sizeof up);
        char *s2 = strrchr(up, OS_SEP);
        if (s2 && strchr(up, OS_SEP) != s2) *s2 = 0; else up[0] = 0;
    }
    for (int i = 0; i < g->n; i++)
        if (path_inside(g->paths[i], dir) || (up[0] && path_inside(g->paths[i], up))) return true;
    /* 4. ścieżka exe zawiera nazwę folderu z save'ami gry z listy (save'y w My Games / Saved Games, gra gdzie indziej) */
    for (int i = 0; i < g->n; i++) if (name_match(exe, g->paths[i])) return true;
    return false;
}

static int proc_cb(void *ctx, uint32_t pid, const char *exe) {
    (void)pid;
    gscan_t *g = (gscan_t *)ctx;
    if (exe_is_game(g, exe)) { if (!g->count++) str_cpy(g->found, path_name(exe), sizeof g->found); }
    return 0;
}

static void release_deferred(void) {
    job_t tmp[64];
    os_lock_on(q_lock);
    int n = g_ndeferred;
    memcpy(tmp, g_deferred, sizeof(job_t) * (size_t)n);
    g_ndeferred = 0;
    os_lock_off(q_lock);
    if (n) log_w(TR("Game closed - resuming %d postponed job(s)", "Gra zamknięta - wznawiam %d odłożonych zadań"), n);
    for (int i = 0; i < n; i++) push(&tmp[i]);
}

static void watcher(void *arg) {
    (void)arg;
    bool was = false;
    uint32_t closed_at = 0, roots_at = 0;
    static char roots[2048];
    for (;;) {
        os_sleep(g_watch_ms);
        if (!roots_at || os_ticks() - roots_at > 10u * 60 * 1000) {      /* foldery z grami: co 10 minut */
            os_game_roots(roots, sizeof roots);
            roots_at = os_ticks() | 1;
        }
        gscan_t g;
        memset(&g, 0, sizeof g);
        g.roots = roots;
        os_lock_on(e_lock);
        g.paths = (char (*)[PATHMAX])malloc(sizeof(*g.paths) * (size_t)(g_nlocal + 1));
        for (int i = 0; g.paths && i < g_nlocal; i++) str_cpy(g.paths[g.n++], g_local[i].path, PATHMAX);
        os_lock_off(e_lock);
        os_lock_on(g_cfg_lock);
        str_cpy(g.dirs, g_cfg.gamedirs, sizeof g.dirs);
        os_lock_off(g_cfg_lock);
        if (os_processes(proc_cb, &g) < 0) { free(g.paths); return; }        /* system bez listy procesów */
        free(g.paths);
        bool now = g.count > 0;
        os_lock_on(e_lock);
        bool changed = strcmp(g_st.game, now ? g.found : "") != 0;
        str_cpy(g_st.game, now ? g.found : "", sizeof g_st.game);
        os_lock_off(e_lock);
        g_game_running = now;
        if (now && !was) log_w(TR("Game started: %s", "Uruchomiono grę: %s"), g.found);
        if (!now && was) { log_w(TR("Game closed", "Gra zamknięta")); closed_at = os_ticks(); }
        if (!now && closed_at && os_ticks() - closed_at >= (uint32_t)g_exit_delay_ms) {   /* gra dokończyła zapis */
            closed_at = 0;
            release_deferred();
            if (g_cfg.auto_exit && drive_logged_in()) engine_enqueue(JOB_SYNC_CHANGED, NULL, NULL);
        }
        if (now) closed_at = 0;
        was = now;
        if (changed) ui(1);
    }
}

static bool should_defer(const job_t *j) {
    bool sync = j->type == JOB_SYNC_ONE || j->type == JOB_SYNC_CHANGED || j->type == JOB_SYNC_ALL;
    return sync && g_cfg.pause_gaming && g_game_running;
}

static void defer(const job_t *j) {
    os_lock_on(q_lock);
    bool dup = false;
    for (int i = 0; i < g_ndeferred; i++) dup |= g_deferred[i].type == j->type && !strcmp(g_deferred[i].id, j->id);
    if (!dup && g_ndeferred < 64) g_deferred[g_ndeferred++] = *j;
    os_lock_off(q_lock);
    if (j->type == JOB_SYNC_ONE) entry_state(j->id, ST_QUEUED, TR("Waiting for the game to close", "Czeka na zamknięcie gry"));
    ui(1);
}

bool engine_idle(void) {
    os_lock_on(q_lock);
    bool idle = !q_len;
    os_lock_off(q_lock);
    os_lock_on(e_lock);
    idle = idle && !g_st.busy;
    os_lock_off(e_lock);
    return idle;
}

/* ---- zadania ---- */
static void do_scan(void) {
    set_op(TR("Looking for save folders...", "Szukanie folderów z save'ami..."));
    entry_t *found = NULL;
    int n = locate_saves(&found);
    for (int i = 0; i < n; i++) entry_fingerprint(&found[i]);
    os_lock_on(e_lock);
    free(g_local);
    g_local = found;
    g_nlocal = n;
    os_lock_off(e_lock);
    if (g_nusage > 0) recover();
    merge();
}

static void do_usage(void) {
    if (!drive_logged_in()) return;
    set_op(TR("Counting backups on Google Drive...", "Liczenie kopii na Google Drive..."));
    usage_t *u = NULL;
    uint64_t total, qu, ql;
    int files;
    char err[200] = "";
    int n = drive_usage(&u, &total, &files, &qu, &ql, err, sizeof err);
    if (n < 0) { free(u); set_error(err); return; }
    os_lock_on(e_lock);
    free(g_usage);
    g_usage = u;
    g_nusage = n;
    g_st.usage_ok = true;
    g_st.drive_bytes = total;
    g_st.drive_files = files;
    g_st.quota_used = qu;
    g_st.quota_limit = ql;
    os_lock_off(e_lock);
    recover();
    merge();
}

static void tmp_path(char *out, size_t n, const char *name) {
    char d[PATHMAX];
    path_join(d, sizeof d, g_dir, "tmp");
    os_mkdirs(d);
    path_join(out, n, d, name);
}

static int do_sync_one(const char *id, bool manual) {
    entry_t e;
    char m[300], err[256] = "", tar[PATHMAX];
    if (!find_entry(id, &e)) return -1;
    if (e.remote) { entry_state(id, ST_ERROR, TR("Not on this computer - use Restore", "Nie ma na tym komputerze - użyj Przywróć")); return -1; }
    if (!drive_logged_in()) { entry_state(id, ST_ERROR, TR("Not signed in to Google Drive", "Nie zalogowano do Google Drive")); return -1; }
    entry_fingerprint(&e);
    if (!e.files) { entry_state(id, ST_ERROR, TR("The folder is empty", "Folder jest pusty")); return -1; }
    if (g_cfg.max_mb > 0 && e.size > (uint64_t)g_cfg.max_mb * 1024 * 1024) {
        fmt(m, sizeof m, TR("Too large (%llu MB, limit %d MB - change it in Settings)", "Za duże (%llu MB, limit %d MB - zmień w Ustawieniach)"),
            (unsigned long long)(e.size >> 20), g_cfg.max_mb);
        entry_state(id, ST_ERROR, m);
        return -1;
    }
    tmp_path(tar, sizeof tar, "upload.tar");
    uint64_t fr = os_disk_free(tar);
    if (fr != (uint64_t)-1 && fr < e.size + 20u * 1024 * 1024) {
        char a[32], b[32];
        fmt_size(e.size + 20u * 1024 * 1024, a, sizeof a);
        fmt_size(fr, b, sizeof b);
        fmt(m, sizeof m, TR("Not enough disk space (needs %s, free %s)", "Za mało miejsca na dysku (potrzeba %s, wolne %s)"), a, b);
        entry_state(id, ST_ERROR, m);
        return -1;
    }
    entry_state(id, ST_WORKING, TR("Packing...", "Pakowanie..."));
    fmt(m, sizeof m, TR("Packing: %s", "Pakowanie: %s"), e.name);
    set_op(m);
    uint64_t fp = e.fp;
    if (tar_pack(&e, tar, progress, err, sizeof err)) { entry_state(id, ST_ERROR, err); return -1; }
    entry_state(id, ST_WORKING, TR("Uploading...", "Wysyłanie..."));
    fmt(m, sizeof m, TR("Uploading: %s", "Wysyłanie: %s"), e.name);
    set_op(m);
    uint32_t t0 = os_ticks();
    int rc = drive_upload(&e, tar, progress, err, sizeof err);
    uint32_t secs = (os_ticks() - t0) / 1000;
    os_remove(tar);
    if (rc) {
        entry_state(id, ST_ERROR, err);
        fmt(m, sizeof m, "%s: %s", e.name, err);
        notice(m);
        return -1;
    }
    /* stare kopie ponad limit */
    drive_file_t *files = (drive_file_t *)calloc(100, sizeof(drive_file_t));
    int nf = files ? drive_list(e.id, files, 100, err, sizeof err) : 0;
    for (int i = g_cfg.keep; i < nf; i++) drive_delete(files[i].id, err, sizeof err);
    free(files);

    os_lock_on(g_cfg_lock);
    synced_t *s = cfg_synced(e.id, true);
    if (s) { s->fp = fp; s->ts = os_now(); }
    os_lock_off(g_cfg_lock);
    config_save();
    os_lock_on(e_lock);
    for (int i = 0; i < g_nlocal; i++) if (!strcmp(g_local[i].id, id)) { g_local[i].fp = fp; g_local[i].size = e.size; }
    for (int i = 0; i < g_n; i++) if (!strcmp(g_entries[i].id, id)) { g_entries[i].fp = fp; g_entries[i].size = e.size; }
    os_lock_off(e_lock);
    char sz[32];
    fmt_size(e.size, sz, sizeof sz);
    if (secs) fmt(m, sizeof m, TR("Uploaded %s in %u s", "Wysłano %s w %u s"), sz, secs);
    else fmt(m, sizeof m, TR("Uploaded %s", "Wysłano %s"), sz);
    entry_state(id, ST_OK, m);
    log_w(TR("Backup OK: %s (%s)", "Backup OK: %s (%s)"), e.name, m);
    if (manual) { fmt(m, sizeof m, TR("Saved to Google Drive: %s", "Zapisano na Google Drive: %s"), e.name); notice(m); }
    return 0;
}

static void do_sync_many(bool all) {
    if (!drive_logged_in()) { set_error(TR("Not signed in to Google Drive", "Nie zalogowano do Google Drive")); return; }
    do_scan();
    entry_t *snap = NULL;
    int n = engine_snapshot(&snap), ok = 0, fail = 0;
    for (int i = 0; i < n; i++) {
        if (snap[i].remote || (!all && !engine_changed(&snap[i]))) continue;
        if (do_sync_one(snap[i].id, false) == 0) ok++; else fail++;
    }
    free(snap);
    char m[200];
    if (fail) { fmt(m, sizeof m, TR("Uploaded %d, errors: %d (details in the list)", "Wysłano %d, błędy: %d (szczegóły na liście)"), ok, fail); notice(m); }
    else if (ok) { fmt(m, sizeof m, TR("Saved to Google Drive: %d game(s)", "Zapisano na Google Drive: %d gier"), ok); notice(m); }
}

static void do_restore(const char *id, const char *file_id) {
    entry_t e;
    char target[PATHMAX], m[300], err[256] = "", tar[PATHMAX], safety[PATHMAX];
    bool moved = take_target(id, target);
    if (!find_entry(id, &e)) return;
    if (g_game_running) { entry_state(id, ST_ERROR, TR("Close the game before restoring", "Zamknij grę przed przywracaniem")); return; }
    if (moved && str_icmp(target, e.path)) {
        log_w(TR("Restoring %s to another folder: %s (was %s)", "Przywracanie %s do innego folderu: %s (było %s)"), e.name, target, e.path);
        str_cpy(e.path, target, sizeof e.path);
    } else moved = false;
    /* Vista+: folder w Program Files - gra czyta save'y z VirtualStore, a SaveSync (bez praw administratora)
     * i tak nie może pisać do Program Files: przywracanie do VirtualStore */
    entry_t view = e;                                   /* to, co widzi gra: oryginał + nakładka */
    char vs[PATHMAX];
    if (os_virtual_store(e.path, vs, sizeof vs) && !os_can_write(e.path)) {   /* UAC wyłączony = pisze się normalnie */
        log_w(TR("%s: restoring into the Windows VirtualStore: %s", "%s: przywracanie do VirtualStore Windows: %s"), e.name, vs);
        str_cpy(view.vpath, vs, sizeof view.vpath);
        str_cpy(e.path, vs, sizeof e.path);
    } else view.vpath[0] = 0;
    e.vpath[0] = 0;
    if (!e.path[0]) { entry_state(id, ST_ERROR, TR("Unknown target folder", "Nieznany folder docelowy")); return; }
    tmp_path(tar, sizeof tar, "restore.tar");
    entry_state(id, ST_WORKING, TR("Downloading...", "Pobieranie..."));
    fmt(m, sizeof m, TR("Downloading: %s", "Pobieranie: %s"), e.name);
    set_op(m);
    if (drive_download(file_id, tar, progress, err, sizeof err)) { entry_state(id, ST_ERROR, err); return; }
    char sd[PATHMAX], ts[32], sn[120];
    path_join(sd, sizeof sd, g_dir, "safety");
    os_time_text(os_now(), ts, sizeof ts);
    for (char *c = ts; *c; c++) if (*c == ' ' || *c == ':') *c = '-';
    fmt(sn, sizeof sn, "%s_%s.tar", e.id, ts);
    path_join(safety, sizeof safety, sd, sn);
    entry_state(id, ST_WORKING, TR("Restoring...", "Przywracanie..."));
    fmt(m, sizeof m, TR("Restoring: %s", "Przywracanie: %s"), e.name);
    set_op(m);
    int rc = tar_restore(&e, tar, safety, progress, err, sizeof err);
    os_remove(tar);
    if (rc) { entry_state(id, ST_ERROR, err); fmt(m, sizeof m, "%s: %s", e.name, err); notice(m); return; }
    entry_fingerprint(&view);
    os_lock_on(g_cfg_lock);
    synced_t *s = cfg_synced(e.id, true);
    if (s) { s->fp = view.fp; s->ts = os_now(); }
    os_lock_off(g_cfg_lock);
    do_scan();
    bool found = false;
    os_lock_on(e_lock);
    for (int i = 0; i < g_nlocal && !found; i++) found = !strcmp(g_local[i].id, id);
    os_lock_off(e_lock);
    if (moved || !found) {                       /* zapamiętaj folder (ten sam identyfikator = ta sama historia kopii) */
        os_lock_on(g_cfg_lock);
        cfg_add_game(e.name, view.path, e.id);
        os_lock_off(g_cfg_lock);
    }
    config_save();
    do_scan();
    entry_state(id, ST_OK, TR("Restored (previous state in the safety folder)", "Przywrócono (poprzedni stan w folderze safety)"));
    fmt(m, sizeof m, TR("Save restored: %s", "Przywrócono save: %s"), e.name);
    notice(m);
}

static void do_delete(const char *id, const char *file_id) {
    char err[256] = "", m[300];
    int ok = 0, fail = 0;
    entry_state(id, ST_WORKING, TR("Deleting from Drive...", "Usuwanie z Drive..."));
    if (!strcmp(file_id, "*")) {
        drive_file_t *f = (drive_file_t *)calloc(100, sizeof(drive_file_t));
        for (int round = 0; f && round < 10; round++) {
            int n = drive_list(id, f, 100, err, sizeof err);
            if (n <= 0) { if (n < 0) fail++; break; }
            for (int i = 0; i < n; i++) { if (drive_delete(f[i].id, err, sizeof err) == 0) ok++; else fail++; progress((uint64_t)(i + 1), (uint64_t)n); }
            if (n < 100 || fail) break;
        }
        free(f);
    } else if (drive_delete(file_id, err, sizeof err) == 0) ok++; else fail++;
    if (fail) { entry_state(id, ST_ERROR, err); return; }
    drive_file_t one;
    if (drive_list(id, &one, 1, err, sizeof err) == 0) {          /* nie ma już kopii -> następny backup od nowa */
        os_lock_on(g_cfg_lock);
        synced_t *s = cfg_synced(id, false);
        if (s) s->fp = 0;
        os_lock_off(g_cfg_lock);
        config_save();
    }
    fmt(m, sizeof m, TR("Deleted %d backup(s)", "Usunięto kopii: %d"), ok);
    entry_state(id, ST_OK, m);
    log_w("%s: %s", id, m);
}

static void do_delete_local(const char *id, bool force) {
    entry_t e;
    char m[PATHMAX + 100];
    if (!find_entry(id, &e) || e.remote) return;
    entry_fingerprint(&e);
    if (!force && engine_changed(&e)) {
        entry_state(id, ST_ERROR, TR("Not deleted: no current backup on Drive", "Nie usunięto: brak aktualnej kopii na Drive"));
        return;
    }
    set_op(TR("Deleting the local save...", "Usuwanie lokalnego save'a..."));
    if (e.vpath[0]) os_rm_rf(e.vpath);
    os_rm_rf(e.path);
    if (os_exists(e.path) || (e.vpath[0] && os_exists(e.vpath))) {
        fmt(m, sizeof m, TR("Could not delete the folder (in use?): %s", "Nie udało się usunąć folderu (w użyciu?): %s"), e.path);
        entry_state(id, ST_ERROR, m);
        return;
    }
    log_w(TR("Deleted local save: %s (%s)", "Usunięto lokalny save: %s (%s)"), e.name, e.path);
    do_scan();
}

static void do_login(void) {
    if (!drive_has_creds()) { set_error(TR("Enter the Client ID and Client secret in Settings first", "Najpierw wpisz Client ID i Client secret w Ustawieniach")); return; }
    g_login_cancel = 0;
    set_op(TR("Signing in to Google...", "Logowanie do Google..."));
    char dev[512], uc[32], url[96], err[256] = "";
    int interval, expires;
    if (drive_device_start(dev, sizeof dev, uc, sizeof uc, url, sizeof url, &interval, &expires, err, sizeof err)) { set_error(err); return; }
    os_lock_on(e_lock);
    str_cpy(g_st.user_code, uc, sizeof g_st.user_code);
    str_cpy(g_st.verify_url, url, sizeof g_st.verify_url);
    os_lock_off(e_lock);
    ui(1);
    int rc = drive_device_wait(dev, interval, expires, &g_login_cancel, err, sizeof err);
    os_lock_on(e_lock);
    g_st.user_code[0] = g_st.verify_url[0] = 0;
    os_lock_off(e_lock);
    if (rc) { set_error(err); return; }
    log_w(TR("Connected to Google Drive", "Połączono z Google Drive"));
    notice(TR("Connected to Google Drive", "Połączono z Google Drive"));
    engine_enqueue(JOB_USAGE, NULL, NULL);
}

static void worker(void *arg) {
    (void)arg;
    uint32_t last_auto = os_ticks();
    for (;;) {
        job_t j;
        if (!pop(&j)) {
            os_event_wait(q_ev, 30000);
            int am = g_cfg.auto_min;
            if (am > 0 && drive_logged_in() && !g_game_running && os_ticks() - last_auto >= (uint32_t)am * 60000u) {
                last_auto = os_ticks();
                engine_enqueue(JOB_SYNC_CHANGED, NULL, NULL);
            }
            continue;
        }
        if (should_defer(&j)) { defer(&j); continue; }
        os_low_priority(g_game_running);              /* w trakcie gry: najniższy priorytet procesora */
        os_lock_on(e_lock);
        g_st.busy = true;
        g_st.error[0] = 0;
        os_lock_off(e_lock);
        ui(1);
        bool drive_changed = false;
        switch (j.type) {
        case JOB_SCAN: do_scan(); break;
        case JOB_SYNC_ONE: do_sync_one(j.id, true); drive_changed = true; break;
        case JOB_SYNC_CHANGED: do_sync_many(false); drive_changed = true; last_auto = os_ticks(); break;
        case JOB_SYNC_ALL: do_sync_many(true); drive_changed = true; break;
        case JOB_RESTORE: do_restore(j.id, j.arg); break;
        case JOB_DELETE: do_delete(j.id, j.arg); drive_changed = true; break;
        case JOB_DELETE_LOCAL: do_delete_local(j.id, !strcmp(j.arg, "1")); break;
        case JOB_USAGE: do_usage(); break;
        case JOB_LOGIN: do_login(); break;
        }
        if (drive_changed && drive_logged_in() && !queued(JOB_USAGE)) engine_enqueue(JOB_USAGE, NULL, NULL);
        os_lock_on(e_lock);
        g_st.busy = false;
        g_st.op[0] = 0;
        g_st.done = g_st.total = 0;
        os_lock_off(e_lock);
        ui(1);
        ui(2);
    }
}

void engine_start(void (*notify_ui)(int)) {
    g_ui = notify_ui;
    e_lock = os_lock_new();
    q_lock = os_lock_new();
    q_ev = os_event_new();
    engine_enqueue(JOB_SCAN, NULL, NULL);
    if (drive_logged_in()) engine_enqueue(JOB_USAGE, NULL, NULL);
    const char *w = getenv_ms("SSR_WATCH_MS"), *d = getenv_ms("SSR_EXIT_DELAY_MS");
    if (w) g_watch_ms = (int)parse_int(w);
    if (d) g_exit_delay_ms = (int)parse_int(d);
    os_thread(worker, NULL);
    os_thread(watcher, NULL);
}
