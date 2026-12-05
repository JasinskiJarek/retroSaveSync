/* SaveSync Retro - archiwa tar (ustar; otworzy je 7-Zip, WinRAR i Windows 11).
 * Kopia: savesync.json (opis) + data/<pliki>. Nazwy w UTF-8, separator "/". */
#include "app.h"

#define BLK 512
#define IOBUF (64 * 1024)

typedef struct {
    os_file f;
    char *buf;
    const char *excl;
    const char *overlay;             /* VirtualStore: pliki stąd zastępują te z oryginału */
    char rel[PATHMAX];
    uint64_t done, total, shown;
    prog_fn prog;
    int err;
    char *errmsg;
    size_t errn;
} tw_t;

static void octal(char *out, int width, uint64_t v) {
    out[width - 1] = 0;
    for (int i = width - 2; i >= 0; i--) { out[i] = (char)('0' + (v & 7)); v >>= 3; }
}

static void tw_write(tw_t *w, const void *p, uint32_t n) {
    if (!w->err && os_write(w->f, p, n) < 0) { w->err = 1; str_cpy(w->errmsg, TR("Cannot write the archive (disk full?)", "Nie mogę zapisać archiwum (pełny dysk?)"), w->errn); }
}

static void tw_pad(tw_t *w, uint64_t n) {
    static const char zero[BLK];
    if (n % BLK) tw_write(w, zero, (uint32_t)(BLK - n % BLK));
}

static void tw_header(tw_t *w, const char *name, uint64_t size, int64_t mtime, char type) {
    char h[BLK];
    size_t nl = strlen(name);
    if (nl > 100) {
        /* GNU: długa nazwa jako osobny wpis "././@LongLink" */
        char lh[BLK];
        memset(lh, 0, BLK);
        memcpy(lh, "././@LongLink", 13);
        octal(lh + 100, 8, 0644);
        octal(lh + 108, 8, 0);
        octal(lh + 116, 8, 0);
        octal(lh + 124, 12, nl + 1);
        octal(lh + 136, 12, 0);
        lh[156] = 'L';
        memcpy(lh + 257, "ustar  ", 8);
        memset(lh + 148, ' ', 8);
        unsigned sum = 0;
        for (int i = 0; i < BLK; i++) sum += (unsigned char)lh[i];
        octal(lh + 148, 7, sum);
        tw_write(w, lh, BLK);
        tw_write(w, name, (uint32_t)nl + 1);
        tw_pad(w, nl + 1);
    }
    memset(h, 0, BLK);
    memcpy(h, name, nl > 100 ? 100 : nl);
    octal(h + 100, 8, type == '5' ? 0755 : 0644);
    octal(h + 108, 8, 0);
    octal(h + 116, 8, 0);
    octal(h + 124, 12, size);
    octal(h + 136, 12, (uint64_t)(mtime > 0 ? mtime : 0));
    h[156] = type;
    memcpy(h + 257, "ustar", 6);
    memcpy(h + 263, "00", 2);
    memset(h + 148, ' ', 8);
    unsigned sum = 0;
    for (int i = 0; i < BLK; i++) sum += (unsigned char)h[i];
    octal(h + 148, 7, sum);
    tw_write(w, h, BLK);
}

static int pack_cb(void *ctx, const char *dir, const os_dirent *e) {
    tw_t *w = (tw_t *)ctx;
    if (w->err || path_excluded(w->excl, e->name, e->dir)) return w->err;
    char old[PATHMAX], name[PATHMAX + 8], p[PATHMAX];
    str_cpy(old, w->rel, sizeof old);
    if (w->rel[0]) str_cat(w->rel, "/", sizeof w->rel);
    str_cat(w->rel, e->name, sizeof w->rel);
    path_join(p, sizeof p, dir, e->name);
    if (e->dir) {
        fmt(name, sizeof name, "data/%s/", w->rel);
        tw_header(w, name, 0, e->mtime, '5');
        os_list(p, pack_cb, w);
    } else if (overlay_has(w->overlay, w->rel)) {
        /* nowsza wersja w VirtualStore - trafi do archiwum z drugiego przebiegu */
    } else {
        os_file f = os_open_read(p);
        if (!f) {
            w->err = 1;
            fmt(w->errmsg, w->errn, TR("Cannot read %s (is the game running?)", "Nie mogę odczytać %s (czy gra działa?)"), w->rel);
        } else {
            uint64_t size = os_fsize(f);
            fmt(name, sizeof name, "data/%s", w->rel);
            tw_header(w, name, size, e->mtime, '0');
            uint64_t left = size;
            while (left && !w->err) {
                int r = os_read(f, w->buf, left < IOBUF ? (uint32_t)left : IOBUF);
                if (r <= 0) { w->err = 1; fmt(w->errmsg, w->errn, TR("Read error: %s", "Błąd odczytu: %s"), w->rel); break; }
                tw_write(w, w->buf, (uint32_t)r);
                left -= (uint64_t)r;
                w->done += (uint64_t)r;
                if (w->prog && w->done - w->shown >= 1024 * 1024) { w->shown = w->done; w->prog(w->done, w->total); }
            }
            tw_pad(w, size);
            os_close(f);
        }
    }
    str_cpy(w->rel, old, sizeof w->rel);
    return w->err;
}

int tar_pack(const entry_t *e, const char *tar_path, prog_fn prog, char *err, size_t errn) {
    tw_t *w = (tw_t *)calloc(1, sizeof *w);
    if (!w) return -1;
    w->buf = (char *)malloc(IOBUF);
    char excl[512];
    os_lock_on(g_cfg_lock);
    str_cpy(excl, g_cfg.exclude, sizeof excl);
    os_lock_off(g_cfg_lock);
    w->excl = excl;
    w->total = e->size;
    w->prog = prog;
    w->errmsg = err;
    w->errn = errn;
    w->f = os_create(tar_path);
    int rc = -1;
    if (!w->buf || !w->f) { str_cpy(err, TR("Cannot create the archive", "Nie mogę utworzyć archiwum"), errn); goto out; }
    {
        sb_t m;
        sb_init(&m);
        sb_add(&m, "{\"app\":\"savesyncretro\",\"version\":\"" APP_VERSION "\",\"id\":");
        sb_json_str(&m, e->id);
        sb_add(&m, ",\"name\":");
        sb_json_str(&m, e->name);
        sb_add(&m, ",\"path\":");
        sb_json_str(&m, e->path);
        sb_printf(&m, ",\"created\":%lld}\n", (long long)os_now());
        tw_header(w, "savesync.json", m.len, os_now(), '0');
        tw_write(w, m.buf, (uint32_t)m.len);
        tw_pad(w, m.len);
        sb_free(&m);
    }
    tw_header(w, "data/", 0, os_now(), '5');
    w->overlay = e->vpath[0] ? e->vpath : NULL;
    if (os_is_dir(e->path)) os_list(e->path, pack_cb, w);
    if (!w->err && e->vpath[0]) { w->overlay = NULL; w->rel[0] = 0; os_list(e->vpath, pack_cb, w); }
    if (!w->err) {
        char *z = (char *)calloc(1, BLK * 2);
        if (z) { tw_write(w, z, BLK * 2); free(z); }
    }
    rc = w->err ? -1 : 0;
    if (!rc && prog) prog(w->total, w->total);
out:
    if (w->f) os_close(w->f);
    if (rc && w->f) os_remove(tar_path);
    free(w->buf);
    free(w);
    return rc;
}

/* ---- przywracanie ---- */
static bool safe_rel(const char *r) {
    if (!r[0] || r[0] == '/' || r[0] == '\\' || strchr(r, ':')) return false;
    for (const char *p = r; *p; ) {
        const char *e = p;
        while (*e && *e != '/' && *e != '\\') e++;
        if (e - p == 2 && p[0] == '.' && p[1] == '.') return false;
        p = *e ? e + 1 : e;
    }
    return true;
}

static void to_os(char *p) {
#ifdef _WIN32
    for (; *p; p++) if (*p == '/') *p = '\\';
#else
    (void)p;
#endif
}

/* pliki/foldery pominięte w kopii (cache, logi) zostają ze starego folderu */
typedef struct { const char *excl; char to[PATHMAX]; } keep_t;
static int keep_cb(void *ctx, const char *dir, const os_dirent *e) {
    keep_t *k = (keep_t *)ctx;
    char src[PATHMAX], dst[PATHMAX];
    path_join(src, sizeof src, dir, e->name);
    path_join(dst, sizeof dst, k->to, e->name);
    if (path_excluded(k->excl, e->name, e->dir)) {
        if (!os_exists(dst)) { os_mkdirs(k->to); os_rename(src, dst); }
    } else if (e->dir) {
        keep_t sub = *k;
        str_cpy(sub.to, dst, sizeof sub.to);
        os_list(src, keep_cb, &sub);
    }
    return 0;
}

int tar_restore(const entry_t *e, const char *tar_path, const char *safety, prog_fn prog, char *err, size_t errn) {
    os_file f = os_open_read(tar_path);
    if (!f) { str_cpy(err, TR("Cannot open the downloaded backup", "Nie mogę otworzyć pobranej kopii"), errn); return -1; }
    uint64_t total = os_fsize(f), done = 0;
    char tmp[PATHMAX], old[PATHMAX];
    fmt(tmp, sizeof tmp, "%s.ssr_new", e->path);
    fmt(old, sizeof old, "%s.ssr_old", e->path);
    os_rm_rf(tmp);
    os_rm_rf(old);
    if (os_mkdirs(tmp)) { os_close(f); str_cpy(err, TR("Cannot create a temporary folder", "Nie mogę utworzyć folderu tymczasowego"), errn); return -1; }

    char *h = (char *)malloc(BLK), *buf = (char *)malloc(IOBUF), *longname = NULL;
    bool manifest_ok = false;
    int rc = -1;
    if (!h || !buf) goto out;
    for (;;) {
        if (os_read(f, h, BLK) != BLK) { str_cpy(err, TR("Damaged archive", "Uszkodzone archiwum"), errn); goto out; }
        if (!h[0]) { rc = 0; break; }                               /* koniec archiwum */
        char tmpsz[13];
        memcpy(tmpsz, h + 124, 12);
        tmpsz[12] = 0;
        uint64_t size = parse_u64(tmpsz, NULL, 8);
        char type = h[156];
        char name[PATHMAX];
        if (longname) { str_cpy(name, longname, sizeof name); free(longname); longname = NULL; }
        else {
            char pre[156], nm[101];
            memcpy(nm, h, 100); nm[100] = 0;
            memcpy(pre, h + 345, 155); pre[155] = 0;
            if (!memcmp(h + 257, "ustar", 5) && pre[0]) fmt(name, sizeof name, "%s/%s", pre, nm);
            else str_cpy(name, nm, sizeof name);
        }
        uint64_t padded = (size + BLK - 1) / BLK * BLK;
        if (type == 'L') {                                          /* GNU: długa nazwa następnego wpisu */
            longname = (char *)malloc((size_t)padded + 1);
            if (!longname || os_read(f, longname, (uint32_t)padded) != (int)padded) goto out;
            longname[size] = 0;
            continue;
        }
        if (!strcmp(name, "savesync.json")) {
            char *m = (char *)malloc((size_t)padded + 1);
            if (!m || size > 65536 || os_read(f, m, (uint32_t)padded) != (int)padded) { free(m); goto out; }
            m[size] = 0;
            char id[IDLEN] = "";
            json_str(json_get(m, "id"), id, sizeof id);
            free(m);
            if (strcmp(id, e->id)) { str_cpy(err, TR("This backup belongs to a different game", "Ta kopia należy do innej gry"), errn); goto out; }
            manifest_ok = true;
            continue;
        }
        if (strncmp(name, "data/", 5) || !manifest_ok) {             /* nieznany wpis - pomiń */
            for (uint64_t left = padded; left; ) {
                int r = os_read(f, buf, left < IOBUF ? (uint32_t)left : IOBUF);
                if (r <= 0) goto out;
                left -= (uint64_t)r;
            }
            continue;
        }
        char *rel = name + 5;
        size_t rl = strlen(rel);
        while (rl && rel[rl - 1] == '/') rel[--rl] = 0;
        if (!rl) continue;
        if (!safe_rel(rel)) { str_cpy(err, TR("Unsafe path in the archive", "Niebezpieczna ścieżka w archiwum"), errn); goto out; }
        to_os(rel);
        char dst[PATHMAX];
        path_join(dst, sizeof dst, tmp, rel);
        if (type == '5') { os_mkdirs(dst); continue; }
        char parent[PATHMAX];
        str_cpy(parent, dst, sizeof parent);
        char *sl = strrchr(parent, OS_SEP);
        if (sl) { *sl = 0; os_mkdirs(parent); }
        os_file o = os_create(dst);
        if (!o) { fmt(err, errn, TR("Cannot write %s", "Nie mogę zapisać %s"), rel); goto out; }
        uint64_t left = padded, data = size;
        while (left) {
            int r = os_read(f, buf, left < IOBUF ? (uint32_t)left : IOBUF);
            if (r <= 0) { os_close(o); str_cpy(err, TR("Damaged archive", "Uszkodzone archiwum"), errn); goto out; }
            uint32_t take = data < (uint64_t)r ? (uint32_t)data : (uint32_t)r;
            if (take && os_write(o, buf, take) < 0) { os_close(o); fmt(err, errn, TR("Cannot write %s (disk full?)", "Nie mogę zapisać %s (pełny dysk?)"), rel); goto out; }
            data -= take;
            left -= (uint64_t)r;
            done += (uint64_t)r;
        }
        os_close(o);
        if (prog) prog(done, total);
    }
    if (!manifest_ok) { rc = -1; str_cpy(err, TR("This is not a SaveSync Retro backup", "To nie jest kopia SaveSync Retro"), errn); goto out; }

    /* kopia bezpieczeństwa obecnego stanu, potem podmiana folderów */
    if (os_is_dir(e->path)) {
        entry_t cur = *e;
        entry_fingerprint(&cur);
        if (cur.files) {
            char sdir[PATHMAX];
            str_cpy(sdir, safety, sizeof sdir);
            char *sl = strrchr(sdir, OS_SEP);
            if (sl) { *sl = 0; os_mkdirs(sdir); }
            char e2[200];
            if (tar_pack(&cur, safety, NULL, e2, sizeof e2)) {
                str_cpy(err, TR("Could not make a safety copy - restore aborted", "Nie udało się zrobić kopii bezpieczeństwa - przerwano"), errn);
                rc = -1;
                goto out;
            }
        }
        if (os_rename(e->path, old)) {
            str_cpy(err, TR("The save folder is in use - close the game", "Folder save'ów jest używany - zamknij grę"), errn);
            rc = -1;
            goto out;
        }
    } else {
        char parent[PATHMAX];
        str_cpy(parent, e->path, sizeof parent);
        char *sl = strrchr(parent, OS_SEP);
        if (sl) { *sl = 0; os_mkdirs(parent); }
    }
    if (os_rename(tmp, e->path)) {
        os_rename(old, e->path);
        str_cpy(err, TR("Cannot replace the save folder", "Nie mogę podmienić folderu save'ów"), errn);
        rc = -1;
        goto out;
    }
    if (os_is_dir(old)) {
        keep_t k;
        char excl[512];
        os_lock_on(g_cfg_lock);
        str_cpy(excl, g_cfg.exclude, sizeof excl);
        os_lock_off(g_cfg_lock);
        k.excl = excl;
        str_cpy(k.to, e->path, sizeof k.to);
        os_list(old, keep_cb, &k);
        os_rm_rf(old);
    }
    rc = 0;
out:
    os_close(f);
    free(h);
    free(buf);
    free(longname);
    if (rc) os_rm_rf(tmp);
    return rc;
}
