/* SaveSync Retro - lista gier: foldery dodane ręcznie + Moje dokumenty\My Games + Saved Games (Vista).
 * Gry z lat 90. trzymają save'y we własnych katalogach - te dodaje się ręcznie ("Dodaj folder"). */
#include "app.h"

bool path_excluded(const char *excl, const char *name, bool dir) {
    if (!excl) return false;
    const char *p = excl;
    while (*p) {
        while (*p == ';' || *p == ' ') p++;
        const char *e = p;
        while (*e && *e != ';') e++;
        size_t l = (size_t)(e - p);
        while (l && p[l - 1] == ' ') l--;
        if (l && l < 128) {
            char pat[128];
            memcpy(pat, p, l);
            pat[l] = 0;
            bool dpat = pat[l - 1] == '\\' || pat[l - 1] == '/';
            if (dpat) pat[--l] = 0;
            if (l && dpat == dir && wild_match(pat, name)) return true;
        }
        p = e;
    }
    return false;
}

/* ---- odcisk folderu: nazwy, rozmiary i daty plików (bez czytania treści) ---- */
typedef struct { const char *excl; const char *overlay; uint64_t h, size; int files; int64_t mt; char rel[PATHMAX]; } fpw_t;

/* plik o tej ścieżce względnej jest w nakładce VirtualStore (gra widzi tamtą wersję) */
bool overlay_has(const char *overlay, const char *rel) {
    if (!overlay || !overlay[0]) return false;
    char p[PATHMAX], r[PATHMAX];
    str_cpy(r, rel, sizeof r);
    for (char *c = r; *c; c++) if (*c == '/') *c = OS_SEP;
    path_join(p, sizeof p, overlay, r);
    return os_exists(p);
}

static int fp_cb(void *ctx, const char *dir, const os_dirent *e) {
    fpw_t *w = (fpw_t *)ctx;
    if (path_excluded(w->excl, e->name, e->dir)) return 0;
    char old[PATHMAX];
    str_cpy(old, w->rel, sizeof old);
    if (w->rel[0]) str_cat(w->rel, "/", sizeof w->rel);
    str_cat(w->rel, e->name, sizeof w->rel);
    if (e->dir) {
        char sub[PATHMAX];
        path_join(sub, sizeof sub, dir, e->name);
        os_list(sub, fp_cb, w);
    } else if (!overlay_has(w->overlay, w->rel)) {
        w->h = fnv1a(w->h, w->rel, strlen(w->rel) + 1);
        w->h = fnv1a(w->h, &e->size, sizeof e->size);
        w->h = fnv1a(w->h, &e->mtime, sizeof e->mtime);
        w->size += e->size;
        w->files++;
        if (e->mtime > w->mt) w->mt = e->mtime;
    }
    str_cpy(w->rel, old, sizeof w->rel);
    return 0;
}

void entry_fingerprint(entry_t *e) {
    fpw_t *w = (fpw_t *)calloc(1, sizeof *w);
    if (!w) return;
    char excl[512];
    os_lock_on(g_cfg_lock);
    str_cpy(excl, g_cfg.exclude, sizeof excl);
    os_lock_off(g_cfg_lock);
    w->excl = excl;
    w->h = fnv1a(0, "", 0);
    w->overlay = e->vpath[0] ? e->vpath : NULL;
    os_list(e->path, fp_cb, w);                      /* oryginał (bez plików nadpisanych w VirtualStore) */
    if (e->vpath[0]) { w->overlay = NULL; w->rel[0] = 0; os_list(e->vpath, fp_cb, w); }
    e->fp = w->files ? w->h : 0;
    e->size = w->size;
    e->files = w->files;
    e->mtime = w->mt;
    free(w);
}

/* ---- typowe miejsca save'ów (przywracanie bez pytania o folder) ---- */
bool path_is_standard(const char *path) {
    static const char *names[] = { "Personal", "{4C5C32FF-BB9D-43b0-B5B4-2D72E54EAAA4}", "AppData", "Local AppData" };
    char p[PATHMAX];
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (os_shell_folder(names[i], p, sizeof p) && path_inside(path, p)) return true;
    return false;
}

/* ---- budowa listy ---- */
typedef struct { entry_t *v; int n, cap; } elist_t;

static entry_t *add(elist_t *L, const char *name, const char *source, const char *path, const char *fixed_id, bool manual) {
    if (L->n == L->cap) {
        int nc = L->cap ? L->cap * 2 : 32;
        entry_t *nv = (entry_t *)realloc(L->v, sizeof(entry_t) * (size_t)nc);
        if (!nv) return NULL;
        L->v = nv;
        L->cap = nc;
    }
    entry_t *e = &L->v[L->n];
    memset(e, 0, sizeof *e);
    str_cpy(e->name, name, sizeof e->name);
    str_cpy(e->source, source, sizeof e->source);
    str_cpy(e->path, path, sizeof e->path);
    size_t l = strlen(e->path);
    while (l > 3 && (e->path[l - 1] == '\\' || e->path[l - 1] == '/')) e->path[--l] = 0;
    if (fixed_id && fixed_id[0]) str_cpy(e->id, fixed_id, IDLEN);
    else make_id(e->path, e->id);
    e->manual = manual;
    L->n++;
    return e;
}

typedef struct { elist_t *L; const char *source; const char *excl; } sub_t;

static int any_cb(void *ctx, const char *dir, const os_dirent *e) {
    const char *excl = (const char *)ctx;
    if (path_excluded(excl, e->name, e->dir)) return 0;
    if (!e->dir) return 1;
    char sub[PATHMAX];
    path_join(sub, sizeof sub, dir, e->name);
    return os_list(sub, any_cb, ctx) == 1;
}

static int sub_cb(void *ctx, const char *dir, const os_dirent *e) {
    sub_t *s = (sub_t *)ctx;
    if (!e->dir) return 0;
    char p[PATHMAX];
    path_join(p, sizeof p, dir, e->name);
    if (os_list(p, any_cb, (void *)s->excl) == 1) add(s->L, e->name, s->source, p, NULL, false);
    return 0;
}

static void add_children(elist_t *L, const char *root, const char *source, const char *excl) {
    if (!os_is_dir(root)) return;
    sub_t s = { L, source, excl };
    os_list(root, sub_cb, &s);
}

int locate_saves(entry_t **out) {
    elist_t L = { NULL, 0, 0 };
    char excl[512], p[PATHMAX], q[PATHMAX];
    os_lock_on(g_cfg_lock);
    str_cpy(excl, g_cfg.exclude, sizeof excl);
    int ng = g_cfg.ngames;
    game_t *games = (game_t *)malloc(sizeof(game_t) * (size_t)(ng ? ng : 1));
    if (games) memcpy(games, g_cfg.games, sizeof(game_t) * (size_t)ng);
    os_lock_off(g_cfg_lock);

    /* 1. dodane ręcznie (także foldery, których już nie ma - pokażą się jako "tylko na Drive") */
    for (int i = 0; games && i < ng; i++) {
        char vs[PATHMAX];
        if (os_is_dir(games[i].path) || (os_virtual_store(games[i].path, vs, sizeof vs) && os_is_dir(vs)))
            add(&L, games[i].name[0] ? games[i].name : path_name(games[i].path), TR("Added manually", "Dodane ręcznie"),
                games[i].path, games[i].id, true);
    }
    free(games);

    /* 2. Moje dokumenty\My Games (gry z czasów XP) */
    if (os_shell_folder("Personal", p, sizeof p)) {
        path_join(q, sizeof q, p, "My Games");
        add_children(&L, q, "My Games", excl);
    }
    /* 3. Saved Games (Vista) */
    if (os_shell_folder("{4C5C32FF-BB9D-43b0-B5B4-2D72E54EAAA4}", p, sizeof p)) add_children(&L, p, "Saved Games", excl);

    /* bez duplikatów i zagnieżdżeń (wygrywa dodane ręcznie, potem krótsza ścieżka) */
    int w = 0;
    for (int i = 0; i < L.n; i++) {
        bool keep = true;
        for (int j = 0; j < w && keep; j++)
            if (!strcmp(L.v[i].id, L.v[j].id) || !str_icmp(L.v[i].path, L.v[j].path) ||
                path_inside(L.v[i].path, L.v[j].path) || path_inside(L.v[j].path, L.v[i].path)) keep = false;
        if (keep) { if (w != i) L.v[w] = L.v[i]; w++; }
    }
    L.n = w;

    /* Vista+: nowsze save'y gier z Program Files leżą w VirtualStore */
    for (int i = 0; i < L.n; i++) {
        char vs[PATHMAX];
        if (os_virtual_store(L.v[i].path, vs, sizeof vs) && os_is_dir(vs)) str_cpy(L.v[i].vpath, vs, sizeof L.v[i].vpath);
    }

    /* ukryte i nazwy zmienione przez użytkownika */
    os_lock_on(g_cfg_lock);
    w = 0;
    for (int i = 0; i < L.n; i++) {
        if (cfg_hidden(L.v[i].id)) continue;
        const char *rn = cfg_renamed(L.v[i].id);
        if (rn && rn[0]) str_cpy(L.v[i].name, rn, sizeof L.v[i].name);
        if (w != i) L.v[w] = L.v[i];
        w++;
    }
    os_lock_off(g_cfg_lock);
    L.n = w;
    *out = L.v;
    return L.n;
}
