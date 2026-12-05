/* SaveSync Retro - Google Drive (OAuth "TV and Limited Input devices", zakres drive.file) */
#include "app.h"

#define SCOPE "https://www.googleapis.com/auth/drive.file"
#define UPLOAD_CHUNK (8u * 1024 * 1024)        /* wielokrotność 256 KB; mniejsza strata przy zerwaniu na wolnym łączu */

static os_lock g_tok;
static char    g_access[2048];
static int64_t g_access_exp;

static void api(char *out, size_t n, const char *path) { fmt(out, n, "%s/drive/v3%s", g_cfg.api_base, path); }

static void tok_init(void) { if (!g_tok) g_tok = os_lock_new(); }

/* "Upload start: 403 The user's Drive storage quota has been exceeded." */
static void set_err(char *err, size_t errn, const char *what, int rc, const http_resp_t *r) {
    if (!err) return;
    char msg[200] = "";
    if (r && r->body && r->body[0]) {
        const char *e = json_get(r->body, "error");
        if (e && *e == '{') json_str(json_get(e, "message"), msg, sizeof msg);
        else if (e) json_str(e, msg, sizeof msg);
        if (!msg[0]) json_str(json_get(r->body, "error_description"), msg, sizeof msg);
    }
    if (rc && (!r || !r->status)) fmt(err, errn, "%s: %s", what, r && r->err[0] ? r->err : TR("no connection", "brak połączenia"));
    else fmt(err, errn, "%s: %d %s", what, r ? r->status : 0, msg);
}

bool drive_logged_in(void) { return g_cfg.refresh_token[0] != 0; }
bool drive_has_creds(void) { return g_cfg.client_id[0] && g_cfg.client_secret[0]; }

void drive_logout(void) {
    tok_init();
    os_lock_on(g_tok);
    g_access[0] = 0;
    os_lock_off(g_tok);
    os_lock_on(g_cfg_lock);
    g_cfg.refresh_token[0] = 0;
    g_cfg.folder_id[0] = 0;
    os_lock_off(g_cfg_lock);
    config_save();
}

static int post_form(const char *url, const char *form, http_resp_t *rs) {
    http_req_t rq;
    memset(&rq, 0, sizeof rq);
    rq.method = "POST";
    rq.url = url;
    rq.headers = "Content-Type: application/x-www-form-urlencoded\r\n";
    rq.body = form;
    rq.body_len = (uint32_t)strlen(form);
    return http_request(&rq, rs);
}

/* ---------------- logowanie kodem (kod wpisuje się na telefonie / innym komputerze) ---------------- */
int drive_device_start(char *dev, size_t dn, char *user, size_t un, char *url, size_t urln, int *interval, int *expires,
                       char *err, size_t errn) {
    char cid[400], scope[200], u[200];
    url_encode(g_cfg.client_id, cid, sizeof cid);
    url_encode(SCOPE, scope, sizeof scope);
    sb_t f;
    sb_init(&f);
    sb_printf(&f, "client_id=%s&scope=%s", cid, scope);
    fmt(u, sizeof u, "%s/device/code", g_cfg.oauth_base);
    http_resp_t r;
    int rc = post_form(u, f.buf, &r);
    sb_free(&f);
    if (rc || r.status != 200) {
        set_err(err, errn, TR("Google rejected the sign-in", "Google odrzucił logowanie"), rc, &r);
        log_w("%s", err);
        http_free(&r);
        return -1;
    }
    json_str(json_get(r.body, "device_code"), dev, dn);
    json_str(json_get(r.body, "user_code"), user, un);
    json_str(json_get(r.body, "verification_url"), url, urln);
    if (!url[0]) str_cpy(url, "https://www.google.com/device", urln);
    *interval = (int)json_int(json_get(r.body, "interval"), 5);
    *expires = (int)json_int(json_get(r.body, "expires_in"), 1800);
    http_free(&r);
    return 0;
}

int drive_device_wait(const char *dev, int interval, int expires, volatile int *cancel, char *err, size_t errn) {
    char cid[400], sec[200], dc[600], u[200];
    url_encode(g_cfg.client_id, cid, sizeof cid);
    url_encode(g_cfg.client_secret, sec, sizeof sec);
    url_encode(dev, dc, sizeof dc);
    fmt(u, sizeof u, "%s/token", g_cfg.oauth_base);
    uint32_t start = os_ticks();
    if (interval < 1) interval = 5;
    while ((os_ticks() - start) / 1000 < (uint32_t)expires) {
        for (int i = 0; i < interval * 10; i++) {
            if (*cancel) { str_cpy(err, TR("Cancelled", "Anulowano"), errn); return -1; }
            os_sleep(100);
        }
        sb_t f;
        sb_init(&f);
        sb_printf(&f, "client_id=%s&client_secret=%s&device_code=%s&grant_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Agrant-type%%3Adevice_code",
                  cid, sec, dc);
        http_resp_t r;
        int rc = post_form(u, f.buf, &r);
        sb_free(&f);
        if (!rc && r.status == 200) {
            char rt[300] = "", at[2048] = "";
            json_str(json_get(r.body, "refresh_token"), rt, sizeof rt);
            json_str(json_get(r.body, "access_token"), at, sizeof at);
            int ein = (int)json_int(json_get(r.body, "expires_in"), 3600);
            http_free(&r);
            if (!rt[0]) { str_cpy(err, TR("Google did not return a token", "Google nie zwrócił tokenu"), errn); return -1; }
            os_lock_on(g_cfg_lock);
            str_cpy(g_cfg.refresh_token, rt, sizeof g_cfg.refresh_token);
            g_cfg.folder_id[0] = 0;
            os_lock_off(g_cfg_lock);
            config_save();
            tok_init();
            os_lock_on(g_tok);
            str_cpy(g_access, at, sizeof g_access);
            g_access_exp = os_now() + ein - 60;
            os_lock_off(g_tok);
            return 0;
        }
        char e[64] = "";
        json_str(json_get(r.body, "error"), e, sizeof e);
        http_free(&r);
        if (!strcmp(e, "authorization_pending") || rc) continue;
        if (!strcmp(e, "slow_down")) { interval += 5; continue; }
        fmt(err, errn, TR("Sign-in failed: %s", "Logowanie nieudane: %s"), e[0] ? e : "?");
        return -1;
    }
    str_cpy(err, TR("The code expired - try again", "Kod wygasł - spróbuj ponownie"), errn);
    return -1;
}

/* ---------------- token dostępu ---------------- */
static int auth_header(char *out, size_t n, char *err, size_t errn) {
    tok_init();
    os_lock_on(g_tok);
    if (!g_access[0] || os_now() >= g_access_exp) {
        char rt[300];
        os_lock_on(g_cfg_lock);
        str_cpy(rt, g_cfg.refresh_token, sizeof rt);
        os_lock_off(g_cfg_lock);
        if (!rt[0]) { os_lock_off(g_tok); str_cpy(err, TR("Not signed in to Google Drive", "Nie zalogowano do Google Drive"), errn); return -1; }
        char cid[400], sec[200], rte[600], u[200];
        url_encode(g_cfg.client_id, cid, sizeof cid);
        url_encode(g_cfg.client_secret, sec, sizeof sec);
        url_encode(rt, rte, sizeof rte);
        sb_t f;
        sb_init(&f);
        sb_printf(&f, "client_id=%s&client_secret=%s&refresh_token=%s&grant_type=refresh_token", cid, sec, rte);
        fmt(u, sizeof u, "%s/token", g_cfg.oauth_base);
        http_resp_t r;
        int rc = post_form(u, f.buf, &r);
        sb_free(&f);
        if (rc || r.status != 200) {
            char e[64] = "";
            json_str(json_get(r.body, "error"), e, sizeof e);
            set_err(err, errn, TR("Google token", "Token Google"), rc, &r);
            log_w("%s", err);
            if (!strcmp(e, "invalid_grant")) {                      /* cofnięty dostęp - trzeba zalogować się ponownie */
                os_lock_on(g_cfg_lock);
                g_cfg.refresh_token[0] = 0;
                os_lock_off(g_cfg_lock);
                config_save();
            }
            http_free(&r);
            os_lock_off(g_tok);
            return -1;
        }
        json_str(json_get(r.body, "access_token"), g_access, sizeof g_access);
        g_access_exp = os_now() + json_int(json_get(r.body, "expires_in"), 3600) - 60;
        http_free(&r);
    }
    fmt(out, n, "Authorization: Bearer %s\r\n", g_access);
    os_lock_off(g_tok);
    return 0;
}

static void drop_access(void) {
    tok_init();
    os_lock_on(g_tok);
    g_access[0] = 0;
    os_lock_off(g_tok);
}

static int drive_get(const char *url, http_resp_t *r, char *err, size_t errn) {
    char auth[2200];
    memset(r, 0, sizeof *r);
    if (auth_header(auth, sizeof auth, err, errn)) return -1;
    http_req_t rq;
    memset(&rq, 0, sizeof rq);
    rq.method = "GET";
    rq.url = url;
    rq.headers = auth;
    int rc = http_request(&rq, r);
    if (!rc && r->status == 401) drop_access();
    return rc;
}

/* ---------------- folder "SaveSync Retro" ---------------- */
static int ensure_folder(char *out, size_t n, char *err, size_t errn) {
    os_lock_on(g_cfg_lock);
    str_cpy(out, g_cfg.folder_id, n);
    os_lock_off(g_cfg_lock);
    if (out[0]) return 0;
    char q[300], qe[900], url[1200];
    fmt(q, sizeof q, "name='%s' and mimeType='application/vnd.google-apps.folder' and trashed=false", DRIVE_FOLDER);
    url_encode(q, qe, sizeof qe);
    char path[1000];
    fmt(path, sizeof path, "/files?spaces=drive&fields=files(id)&q=%s", qe);
    api(url, sizeof url, path);
    http_resp_t r;
    if (drive_get(url, &r, err, errn) == 0 && r.status == 200)
        json_str(json_get(json_arr_first(json_get(r.body, "files")), "id"), out, n);
    http_free(&r);
    if (!out[0]) {
        char auth[2200];
        if (auth_header(auth, sizeof auth, err, errn)) return -1;
        sb_t h;
        sb_init(&h);
        sb_add(&h, auth);
        sb_add(&h, "Content-Type: application/json\r\n");
        const char *body = "{\"name\":\"" DRIVE_FOLDER "\",\"mimeType\":\"application/vnd.google-apps.folder\"}";
        http_req_t rq;
        memset(&rq, 0, sizeof rq);
        rq.method = "POST";
        api(url, sizeof url, "/files?fields=id");
        rq.url = url;
        rq.headers = h.buf;
        rq.body = body;
        rq.body_len = (uint32_t)strlen(body);
        int rc = http_request(&rq, &r);
        sb_free(&h);
        if (!rc && r.status == 200) json_str(json_get(r.body, "id"), out, n);
        else set_err(err, errn, TR("Creating the Drive folder", "Tworzenie folderu na Drive"), rc, &r);
        http_free(&r);
    }
    if (!out[0]) return -1;
    os_lock_on(g_cfg_lock);
    str_cpy(g_cfg.folder_id, out, sizeof g_cfg.folder_id);
    os_lock_off(g_cfg_lock);
    config_save();
    return 0;
}

/* ---------------- wysyłanie: kawałki po 8 MB w jednej sesji, wznawianie ---------------- */
static uint64_t range_end(const char *r) {               /* "bytes=0-1234" -> 1235 */
    const char *d = strchr(r, '-');
    return d ? parse_u64(d + 1, NULL, 10) + 1 : 0;
}

typedef struct { prog_fn prog; } upctx_t;
static void up_prog(void *ctx, uint64_t done, uint64_t total) { upctx_t *u = (upctx_t *)ctx; if (u->prog) u->prog(done, total); }

int drive_upload(const entry_t *e, const char *path, prog_fn prog, char *err, size_t errn) {
    char folder[128];
    err[0] = 0;
    if (ensure_folder(folder, sizeof folder, err, errn)) {
        if (!err[0]) str_cpy(err, TR("No access to the Drive folder", "Brak dostępu do folderu na Drive"), errn);
        return -1;
    }
    os_file f = os_open_read(path);
    if (!f) { str_cpy(err, TR("Cannot open the archive", "Nie mogę otworzyć archiwum"), errn); return -1; }
    uint64_t size = os_fsize(f);

    /* "<gra> 2026-11-29_08-15-00.tar" */
    char safe[100], ts[32], fname[200];
    str_cpy(safe, e->name, sizeof safe);
    for (char *c = safe; *c; c++) if ((unsigned char)*c < 32 || strchr("/\\:*?\"<>|", *c)) *c = '_';
    os_time_text(os_now(), ts, sizeof ts);
    for (char *c = ts; *c; c++) if (*c == ' ' || *c == ':') *c = *c == ' ' ? '_' : '-';
    fmt(fname, sizeof fname, "%s %s.tar", safe, ts);

    char loc[2048] = "", url[512];
    uint64_t off = 0;
    int fails = 0, sessions = 0;
    upctx_t uc = { prog };
    while (fails < 6) {
        char auth[2200];
        if (auth_header(auth, sizeof auth, err, errn)) { os_close(f); return -1; }
        http_resp_t r;
        int rc, st;
        if (!loc[0]) {                                          /* nowa sesja wysyłania */
            if (++sessions > 3) break;
            sb_t h, m;
            sb_init(&h);
            sb_init(&m);
            sb_add(&h, auth);
            sb_printf(&h, "Content-Type: application/json; charset=UTF-8\r\nX-Upload-Content-Type: application/x-tar\r\nX-Upload-Content-Length: %llu\r\n",
                      (unsigned long long)size);
            sb_add(&m, "{\"name\":");
            sb_json_str(&m, fname);
            sb_printf(&m, ",\"parents\":[\"%s\"],\"mimeType\":\"application/x-tar\",\"description\":", folder);
            {
                sb_t d;
                sb_init(&d);
                sb_printf(&d, "%s\n%s\nretro", e->name, e->path);
                sb_json_str(&m, d.buf);
                sb_free(&d);
            }
            sb_add(&m, ",\"appProperties\":{\"app\":\"savesyncretro\",\"id\":");
            sb_json_str(&m, e->id);
            sb_printf(&m, ",\"fp\":\"%llx\"}}", (unsigned long long)e->fp);
            http_req_t rq;
            memset(&rq, 0, sizeof rq);
            rq.method = "POST";
            fmt(url, sizeof url, "%s/upload/drive/v3/files?uploadType=resumable&fields=id", g_cfg.upload_base);
            rq.url = url;
            rq.headers = h.buf;
            rq.body = m.buf;
            rq.body_len = (uint32_t)m.len;
            rc = http_request(&rq, &r);
            sb_free(&h);
            sb_free(&m);
            st = r.status;
            if (!rc && st == 200 && r.location[0]) str_cpy(loc, r.location, sizeof loc);
            else set_err(err, errn, TR("Upload start", "Start wysyłania"), rc, &r);
            http_free(&r);
            if (!loc[0]) {
                fails++;
                log_w(TR("Upload: session start failed (%d), attempt %d", "Wysyłanie: start sesji nieudany (%d), próba %d"), st, fails);
                if (st == 401) drop_access();
                os_sleep(3000);
                continue;
            }
            off = 0;
        }
        uint64_t n = size - off < UPLOAD_CHUNK ? size - off : UPLOAD_CHUNK;
        char hdr[2400];
        if (size) fmt(hdr, sizeof hdr, "%sContent-Type: application/x-tar\r\nContent-Range: bytes %llu-%llu/%llu\r\n", auth,
                      (unsigned long long)off, (unsigned long long)(off + n - 1), (unsigned long long)size);
        else fmt(hdr, sizeof hdr, "%sContent-Type: application/x-tar\r\n", auth);
        http_req_t up;
        memset(&up, 0, sizeof up);
        up.method = "PUT";
        up.url = loc;
        up.headers = hdr;
        up.body_file = f;
        up.body_off = off;
        up.body_n = n;
        up.progress = up_prog;
        up.pctx = &uc;
        up.prog_base = off;
        up.prog_total = size;
        rc = http_request(&up, &r);
        st = r.status;
        if (!rc && (st == 200 || st == 201)) { http_free(&r); os_close(f); return 0; }
        if (!rc && st == 308) {                                  /* kawałek przyjęty */
            uint64_t prev = off;
            off = range_end(r.range);
            http_free(&r);
            if (off > prev) fails = 0; else fails++;
            continue;
        }
        set_err(err, errn, TR("File upload", "Wysyłanie pliku"), rc, &r);
        http_free(&r);
        fails++;
        log_w(TR("Upload interrupted at %llu MB (%s), attempt %d - resuming", "Wysyłanie przerwane na %llu MB (%s), próba %d - wznawiam"),
              (unsigned long long)(off >> 20), err, fails);
        if (st == 404 || st == 410) { loc[0] = 0; os_sleep(3000); continue; }
        if (st == 401) drop_access();
        os_sleep(fails < 3 ? 3000 : 10000);
        /* ile dotarło? */
        if (auth_header(auth, sizeof auth, err, errn)) continue;
        fmt(hdr, sizeof hdr, "%sContent-Range: bytes */%llu\r\n", auth, (unsigned long long)size);
        http_req_t q;
        memset(&q, 0, sizeof q);
        q.method = "PUT";
        q.url = loc;
        q.headers = hdr;
        rc = http_request(&q, &r);
        st = r.status;
        if (!rc && (st == 200 || st == 201)) { http_free(&r); os_close(f); return 0; }
        if (!rc && st == 308) off = range_end(r.range);
        else if (!rc && (st == 404 || st == 410)) loc[0] = 0;
        http_free(&r);
    }
    os_close(f);
    if (!err[0]) str_cpy(err, TR("Upload failed - check the connection", "Wysyłanie nieudane - sprawdź połączenie"), errn);
    return -1;
}

/* ---------------- lista kopii jednej gry (najnowsze pierwsze) ---------------- */
int drive_list(const char *id, drive_file_t *out, int max, char *err, size_t errn) {
    char folder[128];
    if (ensure_folder(folder, sizeof folder, err, errn)) return -1;
    char q[400], qe[1200], path[1500], url[1700];
    fmt(q, sizeof q, "'%s' in parents and trashed=false and appProperties has { key='id' and value='%s' }", folder, id);
    url_encode(q, qe, sizeof qe);
    fmt(path, sizeof path, "/files?spaces=drive&orderBy=createdTime%%20desc&pageSize=100&fields=files(id,name,size,createdTime)&q=%s", qe);
    api(url, sizeof url, path);
    http_resp_t r;
    if (drive_get(url, &r, err, errn) || r.status != 200) {
        set_err(err, errn, TR("Drive backup list", "Lista kopii z Drive"), 0, &r);
        http_free(&r);
        return -1;
    }
    int n = 0;
    for (const char *e = json_arr_first(json_get(r.body, "files")); e && n < max; e = json_arr_next(e)) {
        drive_file_t *f = &out[n];
        memset(f, 0, sizeof *f);
        json_str(json_get(e, "id"), f->id, sizeof f->id);
        json_str(json_get(e, "name"), f->name, sizeof f->name);
        f->size = (uint64_t)json_int(json_get(e, "size"), 0);
        char cr[40] = "";
        json_str(json_get(e, "createdTime"), cr, sizeof cr);
        os_time_text(iso_to_unix(cr), f->created, sizeof f->created);
        if (f->id[0]) n++;
    }
    http_free(&r);
    return n;
}

typedef struct { prog_fn prog; } dlctx_t;
static void dl_prog(void *ctx, uint64_t done, uint64_t total) { dlctx_t *d = (dlctx_t *)ctx; if (d->prog) d->prog(done, total); }

int drive_download(const char *file_id, const char *path, prog_fn prog, char *err, size_t errn) {
    char url[400], auth[2200], p[200];
    fmt(p, sizeof p, "/files/%s?alt=media", file_id);
    api(url, sizeof url, p);
    if (auth_header(auth, sizeof auth, err, errn)) return -1;
    os_file f = os_create(path);
    if (!f) { str_cpy(err, TR("Cannot create the temporary file", "Nie mogę utworzyć pliku tymczasowego"), errn); return -1; }
    dlctx_t dc = { prog };
    http_req_t rq;
    memset(&rq, 0, sizeof rq);
    rq.method = "GET";
    rq.url = url;
    rq.headers = auth;
    rq.out_file = f;
    rq.progress = dl_prog;
    rq.pctx = &dc;
    http_resp_t r;
    int rc = http_request(&rq, &r);
    os_close(f);
    if (rc || r.status != 200) {
        set_err(err, errn, TR("Download", "Pobieranie"), rc, &r);
        http_free(&r);
        os_remove(path);
        return -1;
    }
    http_free(&r);
    return 0;
}

int drive_delete(const char *file_id, char *err, size_t errn) {
    char url[400], auth[2200], p[200];
    fmt(p, sizeof p, "/files/%s", file_id);
    api(url, sizeof url, p);
    if (auth_header(auth, sizeof auth, err, errn)) return -1;
    http_req_t rq;
    memset(&rq, 0, sizeof rq);
    rq.method = "DELETE";
    rq.url = url;
    rq.headers = auth;
    http_resp_t r;
    int rc = http_request(&rq, &r);
    int ok = !rc && (r.status == 204 || r.status == 200 || r.status == 404);
    if (!ok) set_err(err, errn, TR("Drive delete", "Usuwanie z Drive"), rc, &r);
    http_free(&r);
    return ok ? 0 : -1;
}

/* ---------------- miejsce na Drive + gry z kopiami (także te, których nie ma na tym komputerze) ---------------- */
int drive_usage(usage_t **out, uint64_t *total, int *files, uint64_t *qused, uint64_t *qlimit, char *err, size_t errn) {
    *out = NULL;
    *total = 0;
    *files = 0;
    *qused = *qlimit = 0;
    char folder[128];
    if (ensure_folder(folder, sizeof folder, err, errn)) return -1;
    usage_t *v = NULL;
    int n = 0, cap = 0;
    char q[300], qe[900], token[600] = "", te[1800];
    fmt(q, sizeof q, "'%s' in parents and trashed=false", folder);
    url_encode(q, qe, sizeof qe);
    for (;;) {
        char path[3000], url[3200];
        url_encode(token, te, sizeof te);
        fmt(path, sizeof path, "/files?spaces=drive&pageSize=1000&fields=nextPageToken,files(id,size,createdTime,description,appProperties)&q=%s%s%s",
            qe, token[0] ? "&pageToken=" : "", te);
        api(url, sizeof url, path);
        http_resp_t r;
        if (drive_get(url, &r, err, errn) || r.status != 200) {
            set_err(err, errn, TR("Drive backup list", "Lista kopii z Drive"), 0, &r);
            http_free(&r);
            free(v);
            return -1;
        }
        for (const char *e = json_arr_first(json_get(r.body, "files")); e; e = json_arr_next(e)) {
            uint64_t sz = (uint64_t)json_int(json_get(e, "size"), 0);
            *total += sz;
            (*files)++;
            const char *ap = json_get(e, "appProperties");
            char id[IDLEN] = "";
            if (ap) json_str(json_get(ap, "id"), id, sizeof id);
            if (!id[0]) continue;
            usage_t *u = NULL;
            for (int i = 0; i < n; i++) if (!strcmp(v[i].id, id)) { u = &v[i]; break; }
            if (!u) {
                if (n == cap) {
                    int nc = cap ? cap * 2 : 32;
                    usage_t *nv = (usage_t *)realloc(v, sizeof(usage_t) * (size_t)nc);
                    if (!nv) continue;
                    v = nv;
                    cap = nc;
                }
                u = &v[n++];
                memset(u, 0, sizeof *u);
                str_cpy(u->id, id, sizeof u->id);
            }
            u->count++;
            u->bytes += sz;
            char cr[40] = "";
            json_str(json_get(e, "createdTime"), cr, sizeof cr);
            int64_t ct = iso_to_unix(cr);
            if (ct > u->newest) {
                u->newest = ct;
                char fp[32] = "", desc[PATHMAX + 200] = "";
                json_str(json_get(ap, "fp"), fp, sizeof fp);
                u->fp = parse_u64(fp, NULL, 16);
                json_str(json_get(e, "description"), desc, sizeof desc);   /* "nazwa\nścieżka\nretro" */
                char *nl = strchr(desc, '\n');
                if (nl) {
                    *nl = 0;
                    char *nl2 = strchr(nl + 1, '\n');
                    if (nl2) *nl2 = 0;
                    str_cpy(u->path, nl + 1, sizeof u->path);
                }
                str_cpy(u->name, desc, sizeof u->name);
            }
        }
        token[0] = 0;
        json_str(json_get(r.body, "nextPageToken"), token, sizeof token);
        http_free(&r);
        if (!token[0]) break;
    }
    http_resp_t r;
    char url[300];
    api(url, sizeof url, "/about?fields=storageQuota");
    if (drive_get(url, &r, err, errn) == 0 && r.status == 200) {
        const char *sq = json_get(r.body, "storageQuota");
        if (sq) {
            *qused = (uint64_t)json_int(json_get(sq, "usage"), 0);
            *qlimit = (uint64_t)json_int(json_get(sq, "limit"), 0);
        }
    }
    http_free(&r);
    *out = v;
    return n;
}
