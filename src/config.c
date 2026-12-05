/* SaveSync Retro - ustawienia (SaveSync.ini obok programu, UTF-8) i dziennik */
#include "app.h"

config_t g_cfg;
os_lock  g_cfg_lock;
char     g_dir[PATHMAX];
static os_lock g_log_lock;

static void ini_path(char *out, size_t n) { path_join(out, n, g_dir, "SaveSync.ini"); }
void log_path(char *out, size_t n) { path_join(out, n, g_dir, "SaveSync.log"); }

void make_id(const char *path, char out[IDLEN]) {
    char low[PATHMAX];
    size_t i = 0;
    for (; path[i] && i + 1 < sizeof low; i++) low[i] = (char)chr_lower((unsigned char)(path[i] == '/' ? '\\' : path[i]));
    while (i > 3 && low[i - 1] == '\\') i--;
    low[i] = 0;
    fmt(out, IDLEN, "r%016llx", (unsigned long long)fnv1a(0, low, i));
}

static void defaults(void) {
    memset(&g_cfg, 0, sizeof g_cfg);
    str_cpy(g_cfg.lang, "en", sizeof g_cfg.lang);
    g_cfg.keep = 5;
    g_cfg.max_mb = 500;
    g_cfg.auto_min = 0;
    g_cfg.auto_exit = 1;
    g_cfg.pause_gaming = 1;
    str_cpy(g_cfg.exclude, EXCL_DEFAULT, sizeof g_cfg.exclude);
    str_cpy(g_cfg.api_base, "https://www.googleapis.com", sizeof g_cfg.api_base);
    str_cpy(g_cfg.upload_base, "https://www.googleapis.com", sizeof g_cfg.upload_base);
    str_cpy(g_cfg.oauth_base, "https://oauth2.googleapis.com", sizeof g_cfg.oauth_base);
}

static char *field(char **p) {                       /* "a|b|c" */
    char *s = *p;
    if (!s) return (char *)"";
    char *b = strchr(s, '|');
    if (b) { *b = 0; *p = b + 1; } else *p = NULL;
    return s;
}

static void kv(char *k, char *v) {
    if (!strcmp(k, "client_id")) str_cpy(g_cfg.client_id, v, sizeof g_cfg.client_id);
    else if (!strcmp(k, "client_secret")) str_cpy(g_cfg.client_secret, v, sizeof g_cfg.client_secret);
    else if (!strcmp(k, "refresh_token")) str_cpy(g_cfg.refresh_token, v, sizeof g_cfg.refresh_token);
    else if (!strcmp(k, "refresh_token_protected")) {
        if (os_unprotect(v, g_cfg.refresh_token, sizeof g_cfg.refresh_token))
            log_w("Could not decrypt the saved Google token - sign in again");
    }
    else if (!strcmp(k, "folder_id")) str_cpy(g_cfg.folder_id, v, sizeof g_cfg.folder_id);
    else if (!strcmp(k, "lang")) str_cpy(g_cfg.lang, !strcmp(v, "pl") ? "pl" : "en", sizeof g_cfg.lang);
    else if (!strcmp(k, "keep")) { int n = (int)parse_int(v); g_cfg.keep = n < 1 ? 1 : n > 50 ? 50 : n; }
    else if (!strcmp(k, "max_mb")) { int n = (int)parse_int(v); g_cfg.max_mb = n < 0 ? 0 : n; }
    else if (!strcmp(k, "auto_min")) { int n = (int)parse_int(v); g_cfg.auto_min = n < 0 ? 0 : n > 1440 ? 1440 : n; }
    else if (!strcmp(k, "start_windows")) g_cfg.start_win = parse_int(v) != 0;
    else if (!strcmp(k, "auto_exit")) g_cfg.auto_exit = parse_int(v) != 0;
    else if (!strcmp(k, "pause_gaming")) g_cfg.pause_gaming = parse_int(v) != 0;
    else if (!strcmp(k, "gamedirs")) str_cpy(g_cfg.gamedirs, v, sizeof g_cfg.gamedirs);
    else if (!strcmp(k, "start_minimized")) g_cfg.start_min = parse_int(v) != 0;
    else if (!strcmp(k, "exclude")) str_cpy(g_cfg.exclude, v, sizeof g_cfg.exclude);
    else if (!strcmp(k, "api_base")) str_cpy(g_cfg.api_base, v, sizeof g_cfg.api_base);
    else if (!strcmp(k, "upload_base")) str_cpy(g_cfg.upload_base, v, sizeof g_cfg.upload_base);
    else if (!strcmp(k, "oauth_base")) str_cpy(g_cfg.oauth_base, v, sizeof g_cfg.oauth_base);
    else if (!strcmp(k, "game") && g_cfg.ngames < MAX_GAMES) {          /* nazwa|ścieżka|id */
        game_t *g = &g_cfg.games[g_cfg.ngames];
        char *p = v;
        str_cpy(g->name, field(&p), sizeof g->name);
        str_cpy(g->path, field(&p), sizeof g->path);
        str_cpy(g->id, field(&p), sizeof g->id);
        if (g->path[0]) { if (!g->id[0]) make_id(g->path, g->id); g_cfg.ngames++; }
    } else if (!strcmp(k, "hidden") && g_cfg.nhidden < MAX_GAMES) str_cpy(g_cfg.hidden[g_cfg.nhidden++], v, IDLEN);
    else if (!strcmp(k, "renamed") && g_cfg.nrenamed < MAX_GAMES) {     /* id|nazwa */
        char *p = v;
        str_cpy(g_cfg.renamed_id[g_cfg.nrenamed], field(&p), IDLEN);
        str_cpy(g_cfg.renamed[g_cfg.nrenamed], field(&p), 96);
        g_cfg.nrenamed++;
    } else if (!strcmp(k, "synced") && g_cfg.nsynced < MAX_GAMES) {     /* id|fp|ts */
        char *p = v;
        synced_t *s = &g_cfg.synced[g_cfg.nsynced++];
        str_cpy(s->id, field(&p), IDLEN);
        s->fp = parse_u64(field(&p), NULL, 16);
        s->ts = (int64_t)parse_u64(field(&p), NULL, 10);
    }
}

void config_load(void) {
    if (!g_cfg_lock) g_cfg_lock = os_lock_new();
    if (!g_log_lock) g_log_lock = os_lock_new();
    os_exe_dir(g_dir, sizeof g_dir);
    defaults();
    char p[PATHMAX];
    ini_path(p, sizeof p);
    size_t len;
    char *d = read_file(p, &len);
    if (!d) return;
    for (char *line = d; line && *line; ) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        size_t l = strlen(line);
        if (l && line[l - 1] == '\r') line[l - 1] = 0;
        char *eq = strchr(line, '=');
        if (eq && line[0] != ';' && line[0] != '#') { *eq = 0; kv(line, eq + 1); }
        line = nl ? nl + 1 : NULL;
    }
    free(d);
}

void config_save(void) {
    sb_t s;
    sb_init(&s);
    os_lock_on(g_cfg_lock);
    sb_printf(&s, "; %s %s\r\n", APP_NAME, APP_VERSION);
    sb_printf(&s, "client_id=%s\r\nclient_secret=%s\r\n", g_cfg.client_id, g_cfg.client_secret);
    if (g_cfg.refresh_token[0]) {
        char hex[2048];
        if (!os_protect(g_cfg.refresh_token, hex, sizeof hex)) sb_printf(&s, "refresh_token_protected=%s\r\n", hex);
        else sb_printf(&s, "refresh_token=%s\r\n", g_cfg.refresh_token);
    }
    sb_printf(&s, "folder_id=%s\r\nlang=%s\r\nkeep=%d\r\nmax_mb=%d\r\nauto_min=%d\r\n", g_cfg.folder_id, g_cfg.lang,
              g_cfg.keep, g_cfg.max_mb, g_cfg.auto_min);
    sb_printf(&s, "start_windows=%d\r\nstart_minimized=%d\r\nexclude=%s\r\n", g_cfg.start_win, g_cfg.start_min, g_cfg.exclude);
    sb_printf(&s, "auto_exit=%d\r\npause_gaming=%d\r\ngamedirs=%s\r\n", g_cfg.auto_exit, g_cfg.pause_gaming, g_cfg.gamedirs);
    if (strcmp(g_cfg.api_base, "https://www.googleapis.com")) sb_printf(&s, "api_base=%s\r\n", g_cfg.api_base);
    if (strcmp(g_cfg.upload_base, "https://www.googleapis.com")) sb_printf(&s, "upload_base=%s\r\n", g_cfg.upload_base);
    if (strcmp(g_cfg.oauth_base, "https://oauth2.googleapis.com")) sb_printf(&s, "oauth_base=%s\r\n", g_cfg.oauth_base);
    for (int i = 0; i < g_cfg.ngames; i++)
        sb_printf(&s, "game=%s|%s|%s\r\n", g_cfg.games[i].name, g_cfg.games[i].path, g_cfg.games[i].id);
    for (int i = 0; i < g_cfg.nhidden; i++) sb_printf(&s, "hidden=%s\r\n", g_cfg.hidden[i]);
    for (int i = 0; i < g_cfg.nrenamed; i++) sb_printf(&s, "renamed=%s|%s\r\n", g_cfg.renamed_id[i], g_cfg.renamed[i]);
    for (int i = 0; i < g_cfg.nsynced; i++)
        if (g_cfg.synced[i].fp)
            sb_printf(&s, "synced=%s|%llx|%lld\r\n", g_cfg.synced[i].id, (unsigned long long)g_cfg.synced[i].fp, (long long)g_cfg.synced[i].ts);
    os_lock_off(g_cfg_lock);
    char p[PATHMAX];
    ini_path(p, sizeof p);
    if (s.buf && write_file_atomic(p, s.buf, s.len)) log_w(TR("Could not save settings: %s", "Nie udało się zapisać ustawień: %s"), p);
    sb_free(&s);
}

synced_t *cfg_synced(const char *id, bool create) {
    for (int i = 0; i < g_cfg.nsynced; i++) if (!strcmp(g_cfg.synced[i].id, id)) return &g_cfg.synced[i];
    if (!create) return NULL;
    for (int i = 0; i < g_cfg.nsynced; i++)                     /* wolne miejsce po usuniętym */
        if (!g_cfg.synced[i].fp) { memset(&g_cfg.synced[i], 0, sizeof g_cfg.synced[i]); str_cpy(g_cfg.synced[i].id, id, IDLEN); return &g_cfg.synced[i]; }
    if (g_cfg.nsynced >= MAX_GAMES) return NULL;
    synced_t *s = &g_cfg.synced[g_cfg.nsynced++];
    memset(s, 0, sizeof *s);
    str_cpy(s->id, id, IDLEN);
    return s;
}

const char *cfg_renamed(const char *id) {
    for (int i = 0; i < g_cfg.nrenamed; i++) if (!strcmp(g_cfg.renamed_id[i], id)) return g_cfg.renamed[i];
    return NULL;
}

void cfg_set_renamed(const char *id, const char *name) {
    int w = 0;
    for (int i = 0; i < g_cfg.nrenamed; i++)
        if (strcmp(g_cfg.renamed_id[i], id)) {
            str_cpy(g_cfg.renamed_id[w], g_cfg.renamed_id[i], IDLEN);
            str_cpy(g_cfg.renamed[w], g_cfg.renamed[i], 96);
            w++;
        }
    g_cfg.nrenamed = w;
    if (name && name[0] && w < MAX_GAMES) {
        str_cpy(g_cfg.renamed_id[w], id, IDLEN);
        str_cpy(g_cfg.renamed[w], name, 96);
        g_cfg.nrenamed++;
    }
}

bool cfg_hidden(const char *id) {
    for (int i = 0; i < g_cfg.nhidden; i++) if (!strcmp(g_cfg.hidden[i], id)) return true;
    return false;
}

void cfg_hide(const char *id, bool hide) {
    int w = 0;
    for (int i = 0; i < g_cfg.nhidden; i++) if (strcmp(g_cfg.hidden[i], id)) str_cpy(g_cfg.hidden[w++], g_cfg.hidden[i], IDLEN);
    g_cfg.nhidden = w;
    if (hide && w < MAX_GAMES) str_cpy(g_cfg.hidden[g_cfg.nhidden++], id, IDLEN);
}

void cfg_remove_game(const char *id) {
    int w = 0;
    for (int i = 0; i < g_cfg.ngames; i++) if (strcmp(g_cfg.games[i].id, id)) g_cfg.games[w++] = g_cfg.games[i];
    g_cfg.ngames = w;
}

void cfg_add_game(const char *name, const char *path, const char *fixed_id) {
    char id[IDLEN];
    if (fixed_id && fixed_id[0]) str_cpy(id, fixed_id, IDLEN);
    else make_id(path, id);
    cfg_remove_game(id);
    cfg_hide(id, false);
    if (g_cfg.ngames >= MAX_GAMES) return;
    game_t *g = &g_cfg.games[g_cfg.ngames++];
    str_cpy(g->name, name, sizeof g->name);
    str_cpy(g->path, path, sizeof g->path);
    str_cpy(g->id, id, IDLEN);
}

void log_w(const char *f, ...) {
    char msg[600], line[700], ts[32];
    va_list ap;
    va_start(ap, f);
    vfmt(msg, sizeof msg, f, ap);
    va_end(ap);
    os_time_text(os_now(), ts, sizeof ts);
    char u[700];
    fmt(u, sizeof u, "%s  %s\r\n", ts, msg);
    os_from_utf8(u, line, sizeof line);             /* Notatnik w Windows 9x czyta stronę kodową systemu */
    int n = (int)strlen(line);
    if (g_log_lock) os_lock_on(g_log_lock);
    char p[PATHMAX];
    log_path(p, sizeof p);
    /* dopisanie na końcu; duży dziennik zaczyna się od nowa */
    size_t len = 0;
    char *old = read_file(p, &len);
    sb_t s;
    sb_init(&s);
    if (old && len < 128 * 1024) sb_addn(&s, old, len);
    free(old);
    sb_addn(&s, line, (size_t)(n < (int)sizeof line ? n : (int)sizeof line - 1));
    os_file fh = os_create(p);
    if (fh) { os_write(fh, s.buf, (uint32_t)s.len); os_close(fh); }
    if (g_log_lock) os_lock_off(g_log_lock);
    sb_free(&s);
}
