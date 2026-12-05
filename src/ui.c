/* SaveSync Retro - okna (Win32 ANSI: działa od Windows 95 do Visty) */
#include "app.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include "resource.h"

#define WM_APP_REFRESH (WM_APP + 1)
#define WM_APP_TRAY    (WM_APP + 2)
#define WM_APP_LISTED  (WM_APP + 3)
#define TIMER_AUTH 1
#define NCOLS 7

static HINSTANCE g_inst;
static HWND g_hwnd, g_list;
static HICON g_icon, g_icon_small;
static NOTIFYICONDATAA g_nid;
static UINT g_nid_size;
static volatile LONG g_dirty, g_posted;
static char (*g_view)[IDLEN];
static int g_nview;
static int g_init_w, g_init_h;
static RECT g_r_list, g_r_status, g_r_prog;

/* ---------------- napisy: UTF-8 w programie, ANSI w oknach ---------------- */
static void set_text(HWND h, int id, const char *u) {
    char a[1024];
    os_from_utf8(u, a, sizeof a);
    if (id) SetDlgItemTextA(h, id, a);
    else SetWindowTextA(h, a);
}

static void get_text(HWND h, int id, char *out, size_t n) {
    char a[1024];
    GetDlgItemTextA(h, id, a, sizeof a);
    os_to_utf8(a, out, n);
}

static int msg_box(HWND owner, const char *u, UINT flags) {
    char a[1500], t[64];
    os_from_utf8(u, a, sizeof a);
    os_from_utf8(APP_NAME, t, sizeof t);
    return MessageBoxA(owner, a, t, flags);
}

static bool confirm(HWND owner, const char *u) { return msg_box(owner, u, MB_YESNO | MB_ICONQUESTION) == IDYES; }

static void lv_text(HWND lv, int item, int sub, const char *u) {
    char a[600];
    os_from_utf8(u, a, sizeof a);
    ListView_SetItemText(lv, item, sub, a);
}

static int lv_insert(HWND lv, int item, const char *u, LPARAM param) {
    char a[600];
    os_from_utf8(u, a, sizeof a);
    LVITEMA it;
    memset(&it, 0, sizeof it);
    it.mask = LVIF_TEXT | LVIF_PARAM;
    it.iItem = item;
    it.pszText = a;
    it.lParam = param;
    return (int)SendMessageA(lv, LVM_INSERTITEMA, 0, (LPARAM)&it);
}

static void lv_column(HWND lv, int i, const char *u, int width, bool insert) {
    char a[64];
    os_from_utf8(u, a, sizeof a);
    LVCOLUMNA c;
    memset(&c, 0, sizeof c);
    c.mask = LVCF_TEXT | LVCF_WIDTH;
    c.pszText = a;
    c.cx = width;
    SendMessageA(lv, insert ? LVM_INSERTCOLUMNA : LVM_SETCOLUMNA, (WPARAM)i, (LPARAM)&c);
}

static LPARAM lv_param(HWND lv, int item) {
    LVITEMA it;
    memset(&it, 0, sizeof it);
    it.mask = LVIF_PARAM;
    it.iItem = item;
    return SendMessageA(lv, LVM_GETITEMA, 0, (LPARAM)&it) ? it.lParam : -1;
}

static void open_path(const char *u) {
    char a[PATHMAX];
    os_from_utf8(u, a, sizeof a);
    ShellExecuteA(NULL, "open", a, NULL, NULL, SW_SHOWNORMAL);
}

static bool pick_folder(HWND owner, const char *title, char *out) {
    char a[MAX_PATH], t[200];
    os_from_utf8(title, t, sizeof t);
    BROWSEINFOA bi;
    memset(&bi, 0, sizeof bi);
    bi.hwndOwner = owner;
    bi.pszDisplayName = a;
    bi.lpszTitle = t;
    bi.ulFlags = BIF_RETURNONLYFSDIRS;
    LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
    if (!pidl) return false;
    bool ok = SHGetPathFromIDListA(pidl, a) != 0;
    LPMALLOC m;
    if (SHGetMalloc(&m) == NOERROR) { m->lpVtbl->Free(m, pidl); m->lpVtbl->Release(m); }   /* bez ole32 - jak w Windows 95 */
    if (ok) os_to_utf8(a, out, PATHMAX);
    return ok;
}

typedef struct { const char *label; char *val; size_t n; } prompt_t;

static INT_PTR CALLBACK prompt_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    prompt_t *p = (prompt_t *)GetWindowLongA(h, GWL_USERDATA);
    switch (m) {
    case WM_INITDIALOG:
        SetWindowLongA(h, GWL_USERDATA, (LONG)l);
        p = (prompt_t *)l;
        set_text(h, IDC_PLABEL, p->label);
        set_text(h, IDC_PEDIT, p->val);
        set_text(h, IDCANCEL, TR("Cancel", "Anuluj"));
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) { get_text(h, IDC_PEDIT, p->val, p->n); EndDialog(h, IDOK); return TRUE; }
        if (LOWORD(w) == IDCANCEL) { EndDialog(h, IDCANCEL); return TRUE; }
        break;
    }
    return FALSE;
}

/* -1 anulowano, 0 puste, 1 tekst */
static int prompt(HWND owner, const char *label, char *val, size_t n) {
    prompt_t p = { label, val, n };
    if (DialogBoxParamA(g_inst, MAKEINTRESOURCEA(IDD_PROMPT), owner, prompt_proc, (LPARAM)&p) != IDOK) return -1;
    return val[0] ? 1 : 0;
}

/* ---------------- lista gier ---------------- */
static const char *COLS_EN[NCOLS] = { "Game", "Source", "Size", "Last saved", "Last backup", "On Drive", "Status" };
static const char *COLS_PL[NCOLS] = { "Gra", "Źródło", "Rozmiar", "Ostatni zapis", "Ostatni backup", "Na Drive", "Stan" };
static const int COL_W[NCOLS] = { 150, 80, 60, 95, 95, 60, 200 };

static void rebuild_list(void) {
    int cnt = ListView_GetItemCount(g_list);
    char sel[64][IDLEN];
    int nsel = 0;
    for (int i = 0; i < cnt && nsel < 64; i++)
        if (ListView_GetItemState(g_list, i, LVIS_SELECTED)) {
            LPARAM p = lv_param(g_list, i);
            if (p >= 0 && p < g_nview) str_cpy(sel[nsel++], g_view[p], IDLEN);
        }
    entry_t *es = NULL;
    int n = engine_snapshot(&es);
    /* najnowszy zapis na górze */
    for (int i = 1; i < n; i++) {
        entry_t t = es[i];
        int j = i - 1;
        while (j >= 0 && es[j].mtime < t.mtime) { es[j + 1] = es[j]; j--; }
        es[j + 1] = t;
    }
    free(g_view);
    g_view = (char (*)[IDLEN])malloc(sizeof(*g_view) * (size_t)(n ? n : 1));
    g_nview = 0;
    SendMessageA(g_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_list);
    for (int i = 0; g_view && i < n; i++) {
        entry_t *e = &es[i];
        bool changed = engine_changed(e);
        int64_t last = engine_last_sync(e);
        char st[200], sz[32], ms[32], ls[32], dr[48];
        switch (e->state) {
        case ST_QUEUED: case ST_WORKING: str_cpy(st, e->msg, sizeof st); break;
        case ST_ERROR: fmt(st, sizeof st, TR("Error: %s", "Błąd: %s"), e->msg); break;
        default:
            if (e->remote) str_cpy(st, TR("Only on Drive - use Restore", "Tylko na Drive - użyj Przywróć"), sizeof st);
            else if (changed) str_cpy(st, last ? TR("Changes to upload", "Zmiany do wysłania") : TR("No backup", "Brak kopii"), sizeof st);
            else if (e->state == ST_OK && e->msg[0]) fmt(st, sizeof st, "%s - %s", TR("Up to date", "Aktualny"), e->msg);
            else str_cpy(st, TR("Up to date", "Aktualny"), sizeof st);
        }
        if (e->remote) { str_cpy(sz, "-", sizeof sz); str_cpy(ms, "-", sizeof ms); }
        else {
            fmt_size(e->size, sz, sizeof sz);
            if (e->mtime) os_time_text(e->mtime, ms, sizeof ms); else str_cpy(ms, "-", sizeof ms);
        }
        if (last) os_time_text(last, ls, sizeof ls); else str_cpy(ls, TR("never", "nigdy"), sizeof ls);
        if (e->drive_count) { char b[32]; fmt_size(e->drive_bytes, b, sizeof b); fmt(dr, sizeof dr, "%d x %s", e->drive_count, b); }
        else str_cpy(dr, "-", sizeof dr);
        str_cpy(g_view[g_nview], e->id, IDLEN);
        int idx = lv_insert(g_list, i, e->name, g_nview);
        if (idx < 0) continue;
        g_nview++;
        lv_text(g_list, idx, 1, e->source);
        lv_text(g_list, idx, 2, sz);
        lv_text(g_list, idx, 3, ms);
        lv_text(g_list, idx, 4, ls);
        lv_text(g_list, idx, 5, dr);
        lv_text(g_list, idx, 6, st);
        for (int k = 0; k < nsel; k++) if (!strcmp(sel[k], e->id)) ListView_SetItemState(g_list, idx, LVIS_SELECTED, LVIS_SELECTED);
    }
    SendMessageA(g_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_list, NULL, TRUE);
    free(es);
}

/* zaznaczone gry (wiele - Ctrl/Shift) */
static int selected_ids(char (**out)[IDLEN]) {
    int cnt = ListView_GetItemCount(g_list), n = 0;
    char (*ids)[IDLEN] = (char (*)[IDLEN])malloc(sizeof(*ids) * (size_t)(cnt + 1));
    for (int i = 0; ids && i < cnt; i++)
        if (ListView_GetItemState(g_list, i, LVIS_SELECTED)) {
            LPARAM p = lv_param(g_list, i);
            if (p >= 0 && p < g_nview) str_cpy(ids[n++], g_view[p], IDLEN);
        }
    *out = ids;
    return n;
}

static bool entry_by_id(const char *id, entry_t *out) {
    entry_t *es;
    int n = engine_snapshot(&es);
    bool ok = false;
    for (int i = 0; i < n && !ok; i++) if (!strcmp(es[i].id, id)) { *out = es[i]; ok = true; }
    free(es);
    return ok;
}

static bool selected_entry(entry_t *out) {
    char (*ids)[IDLEN];
    int n = selected_ids(&ids);
    bool ok = n > 0 && entry_by_id(ids[0], out);
    free(ids);
    if (!ok) msg_box(g_hwnd, TR("Click a game in the list.", "Kliknij grę na liście."), MB_OK);
    return ok;
}

/* ---------------- stan ---------------- */
static void update_status(void) {
    status_t st;
    engine_status(&st);
    char t[400];
    bool ok = drive_logged_in();
    set_text(g_hwnd, IDC_LBL_DRIVE, ok ? TR("Google Drive: connected", "Google Drive: połączono")
                                       : TR("Google Drive: not connected (Settings)", "Google Drive: niepołączono (Ustawienia)"));
    if (ok && st.usage_ok) {
        char a[32], b[32];
        fmt_size(st.drive_bytes, a, sizeof a);
        fmt(t, sizeof t, TR("Backups: %s in %d files", "Kopie: %s w %d plikach"), a, st.drive_files);
        if (st.quota_limit) {
            char c[32];
            fmt_size(st.quota_used, b, sizeof b);
            fmt_size(st.quota_limit, c, sizeof c);
            char u[80];
            fmt(u, sizeof u, TR(" (account %s / %s)", " (konto %s / %s)"), b, c);
            str_cat(t, u, sizeof t);
        }
    } else t[0] = 0;
    set_text(g_hwnd, IDC_LBL_USAGE, t);
    EnableWindow(GetDlgItem(g_hwnd, IDC_SYNC_SEL), ok);
    EnableWindow(GetDlgItem(g_hwnd, IDC_SYNC_CHG), ok);
    EnableWindow(GetDlgItem(g_hwnd, IDC_SYNC_ALL), ok);
    EnableWindow(GetDlgItem(g_hwnd, IDC_RESTORE), ok && !st.busy);
    HWND pr = GetDlgItem(g_hwnd, IDC_PROGRESS);
    char gm[200] = "";
    if (st.game[0]) {
        fmt(gm, sizeof gm, TR("Game running: %s", "Działa gra: %s"), st.game);
        if (st.deferred) {
            char d[80];
            fmt(d, sizeof d, TR(" - %d job(s) wait for it to close", " - %d zad. czeka na jej zamknięcie"), st.deferred);
            str_cat(gm, d, sizeof gm);
        }
    }
    if (st.busy) {
        if (st.total) {
            char d[32], tt[32];
            if (st.total > 100000) { fmt_size(st.done, d, sizeof d); fmt_size(st.total, tt, sizeof tt); }
            else { fmt(d, sizeof d, "%llu", (unsigned long long)st.done); fmt(tt, sizeof tt, "%llu", (unsigned long long)st.total); }
            fmt(t, sizeof t, "%s  %s / %s", st.op, d, tt);
            SendMessageA(pr, PBM_SETRANGE, 0, MAKELPARAM(0, 1000));
            SendMessageA(pr, PBM_SETPOS, (WPARAM)(st.done * 1000 / st.total), 0);
        } else {
            str_cpy(t, st.op, sizeof t);
            SendMessageA(pr, PBM_SETPOS, 0, 0);
        }
        ShowWindow(pr, SW_SHOWNA);
    } else {
        char nb[256];
        if (st.error[0]) fmt(t, sizeof t, TR("Error: %s", "Błąd: %s"), st.error);
        else if (gm[0]) str_cpy(t, gm, sizeof t);
        else if (engine_last_notice(nb, sizeof nb)[0]) str_cpy(t, nb, sizeof t);
        else str_cpy(t, TR("Ready", "Gotowe"), sizeof t);
        ShowWindow(pr, SW_HIDE);
    }
    set_text(g_hwnd, IDC_STATUS, t);
    /* podpowiedź w zasobniku */
    char tip[128];
    if (st.busy && st.op[0]) fmt(tip, sizeof tip, "SaveSync Retro - %s", st.op);
    else str_cpy(tip, APP_NAME, sizeof tip);
    char ta[64];
    os_from_utf8(tip, ta, sizeof ta);
    if (strcmp(ta, g_nid.szTip)) {
        str_cpy(g_nid.szTip, ta, 64);
        g_nid.uFlags = NIF_TIP;
        Shell_NotifyIconA(NIM_MODIFY, &g_nid);
    }
}

/* komunikat w dymku (Windows ME/2000 i nowsze; w 95/98 tylko pasek stanu i podpowiedź) */
static void show_notice(void) {
    char nb[256], a[256];
    engine_last_notice(nb, sizeof nb);
    if (!nb[0] || g_nid_size < 488) return;
    os_from_utf8(nb, a, sizeof a);
    g_nid.uFlags = NIF_INFO;
    str_cpy(g_nid.szInfo, a, sizeof g_nid.szInfo);
    str_cpy(g_nid.szInfoTitle, APP_NAME, sizeof g_nid.szInfoTitle);
    g_nid.dwInfoFlags = NIIF_INFO;
    Shell_NotifyIconA(NIM_MODIFY, &g_nid);
}

/* wątek roboczy -> okno (zbiorczo, bez zalewania kolejki komunikatów) */
static void ui_notify(int what) {
    __sync_fetch_and_or(&g_dirty, 1 << what);                      /* instrukcje procesora - bez funkcji systemu */
    if (__sync_lock_test_and_set(&g_posted, 1) == 0) PostMessageA(g_hwnd, WM_APP_REFRESH, 0, 0);
}

/* ---------------- lista kopii z Drive (w tle) ---------------- */
typedef struct { char id[IDLEN]; HWND dlg; } list_job_t;
typedef struct { entry_t e; bool del; drive_file_t *files; int n; } bctx_t;

static void list_thread(void *arg) {
    list_job_t *j = (list_job_t *)arg;
    drive_file_t *f = (drive_file_t *)calloc(100, sizeof(drive_file_t));
    char err[200];
    int n = f ? drive_list(j->id, f, 100, err, sizeof err) : -1;
    if (!PostMessageA(j->dlg, WM_APP_LISTED, (WPARAM)n, (LPARAM)f)) free(f);
    free(j);
}

static void restore_chosen(HWND h, bctx_t *c, int i) {
    char q[PATHMAX * 2 + 300], target[PATHMAX] = "";
    if (c->e.path[0] && !path_is_standard(c->e.path)) {
        /* save'y w niestandardowym miejscu (np. folder starej gry): oryginalne miejsce czy inny folder? */
        fmt(q, sizeof q, TR("This game kept its saves in its own folder:\n%s\n\nRestore to this original location?\n\n"
                            "Yes = original location\nNo = choose another folder (e.g. the game was installed elsewhere)",
                            "Ta gra trzymała save'y we własnym folderze:\n%s\n\nPrzywrócić do tego oryginalnego miejsca?\n\n"
                            "Tak = oryginalne miejsce\nNie = wskaż inny folder (np. gra jest zainstalowana gdzie indziej)"), c->e.path);
        int r = msg_box(h, q, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDCANCEL) return;
        if (r == IDNO) {
            char pick[PATHMAX];
            if (!pick_folder(h, TR("Choose the new game folder (or the save folder itself)", "Wskaż nowy folder gry (albo sam folder save'ów)"), pick)) return;
            const char *orig = path_name(c->e.path);
            if (!str_icmp(path_name(pick), orig)) str_cpy(target, pick, sizeof target);
            else path_join(target, sizeof target, pick, orig);
        }
    }
    if (target[0])
        fmt(q, sizeof q, TR("Restore the backup of %s into:\n%s ?\n\nFiles already there go to the safety folder first.",
                            "Przywrócić kopię z %s do:\n%s ?\n\nPliki, które tam są, najpierw trafią do folderu safety."), c->files[i].created, target);
    else
        fmt(q, sizeof q, TR("Restore the backup of %s into:\n%s ?\n\nThe current saves go to the safety folder first. Close the game.",
                            "Przywrócić kopię z %s do:\n%s ?\n\nObecne save'y najpierw trafią do folderu safety. Zamknij grę."), c->files[i].created, c->e.path);
    if (!confirm(h, q)) return;
    if (target[0]) engine_set_restore_target(c->e.id, target);
    engine_enqueue(JOB_RESTORE, c->e.id, c->files[i].id);
    EndDialog(h, IDOK);
}

static INT_PTR CALLBACK backups_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    bctx_t *c = (bctx_t *)GetWindowLongA(h, GWL_USERDATA);
    HWND lv = GetDlgItem(h, IDC_BLIST);
    switch (m) {
    case WM_INITDIALOG: {
        SetWindowLongA(h, GWL_USERDATA, (LONG)l);
        c = (bctx_t *)l;
        char t[PATHMAX + 200];
        fmt(t, sizeof t, "%s\n%s", c->e.name, c->e.path);
        set_text(h, IDC_BINFO, t);
        set_text(h, 0, c->del ? TR("Delete", "Usuń") : TR("Restore", "Przywróć"));
        set_text(h, IDC_BDO, c->del ? TR("Delete selected", "Usuń zaznaczone") : TR("Restore selected", "Przywróć zaznaczoną"));
        set_text(h, IDC_BALL, TR("Delete all", "Usuń wszystkie"));
        set_text(h, IDC_BLOCAL, TR("Delete from PC", "Usuń z PC"));
        set_text(h, IDCANCEL, TR("Close", "Zamknij"));
        ShowWindow(GetDlgItem(h, IDC_BALL), c->del ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(h, IDC_BLOCAL), c->del && !c->e.remote ? SW_SHOW : SW_HIDE);
        if (!c->del) SetWindowLongA(lv, GWL_STYLE, GetWindowLongA(lv, GWL_STYLE) | LVS_SINGLESEL);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT);
        lv_column(lv, 0, TR("Backup date", "Data kopii"), 140, true);
        lv_column(lv, 1, TR("Size", "Rozmiar"), 90, true);
        lv_insert(lv, 0, TR("Getting the list from Google Drive...", "Pobieranie listy z Google Drive..."), -1);
        EnableWindow(GetDlgItem(h, IDC_BDO), FALSE);
        EnableWindow(GetDlgItem(h, IDC_BALL), FALSE);
        list_job_t *j = (list_job_t *)calloc(1, sizeof *j);
        if (j) { str_cpy(j->id, c->e.id, IDLEN); j->dlg = h; if (os_thread(list_thread, j)) free(j); }
        return TRUE;
    }
    case WM_APP_LISTED: {
        free(c->files);
        c->files = (drive_file_t *)l;
        c->n = (int)w > 0 ? (int)w : 0;
        ListView_DeleteAllItems(lv);
        if ((int)w <= 0) lv_insert(lv, 0, (int)w < 0 ? TR("Could not get the list (see the log)", "Błąd pobierania listy (szczegóły w dzienniku)")
                                                      : TR("No backups on Google Drive", "Brak kopii na Google Drive"), -1);
        for (int i = 0; i < c->n; i++) {
            int idx = lv_insert(lv, i, c->files[i].created, i);
            char sz[32];
            fmt_size(c->files[i].size, sz, sizeof sz);
            lv_text(lv, idx, 1, sz);
        }
        if (c->n) ListView_SetItemState(lv, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        EnableWindow(GetDlgItem(h, IDC_BDO), c->n > 0);
        EnableWindow(GetDlgItem(h, IDC_BALL), c->n > 0);
        return TRUE;
    }
    case WM_NOTIFY:
        if (((NMHDR *)l)->idFrom == IDC_BLIST && ((NMHDR *)l)->code == NM_DBLCLK && !c->del) SendMessageA(h, WM_COMMAND, IDC_BDO, 0);
        break;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_BDO: {
            if (!c->del) {
                int i = ListView_GetNextItem(lv, -1, LVNI_SELECTED);
                LPARAM p = i >= 0 ? lv_param(lv, i) : -1;
                if (p >= 0 && p < c->n) restore_chosen(h, c, (int)p);
                return TRUE;
            }
            int k = 0;
            for (int i = 0; i < ListView_GetItemCount(lv); i++) if (ListView_GetItemState(lv, i, LVIS_SELECTED)) k++;
            if (!k) return TRUE;
            char q[300];
            fmt(q, sizeof q, TR("Delete %d of %d backups of \"%s\" from Google Drive?\nThis cannot be undone.",
                                "Usunąć %d z %d kopii gry \"%s\" z Google Drive?\nTego nie można cofnąć."), k, c->n, c->e.name);
            if (!confirm(h, q)) return TRUE;
            if (k == c->n) engine_enqueue(JOB_DELETE, c->e.id, "*");
            else for (int i = 0; i < ListView_GetItemCount(lv); i++)
                if (ListView_GetItemState(lv, i, LVIS_SELECTED)) {
                    LPARAM p = lv_param(lv, i);
                    if (p >= 0 && p < c->n) engine_enqueue(JOB_DELETE, c->e.id, c->files[p].id);
                }
            EndDialog(h, IDOK);
            return TRUE;
        }
        case IDC_BALL: {
            char q[300];
            fmt(q, sizeof q, TR("Delete ALL %d backups of \"%s\" from Google Drive?\nThis cannot be undone.",
                                "Usunąć WSZYSTKIE kopie (%d) gry \"%s\" z Google Drive?\nTego nie można cofnąć."), c->n, c->e.name);
            if (confirm(h, q)) { engine_enqueue(JOB_DELETE, c->e.id, "*"); EndDialog(h, IDOK); }
            return TRUE;
        }
        case IDC_BLOCAL: {
            char q[PATHMAX + 300];
            fmt(q, sizeof q, TR("Delete the save folder of \"%s\" from this computer?\n%s\n\nBackups on Google Drive stay.",
                                "Usunąć folder save'ów gry \"%s\" z tego komputera?\n%s\n\nKopie na Google Drive zostaną."), c->e.name, c->e.path);
            if (!confirm(h, q)) return TRUE;
            entry_fingerprint(&c->e);
            bool risky = engine_changed(&c->e);
            if (risky && msg_box(h, TR("This save has NO current backup on Google Drive.\nDelete it anyway?",
                                       "Ten save NIE MA aktualnej kopii na Google Drive.\nUsunąć mimo to?"),
                                 MB_YESNO | MB_ICONEXCLAMATION | MB_DEFBUTTON2) != IDYES) return TRUE;
            engine_enqueue(JOB_DELETE_LOCAL, c->e.id, risky ? "1" : "0");
            EndDialog(h, IDOK);
            return TRUE;
        }
        case IDCANCEL: EndDialog(h, IDCANCEL); return TRUE;
        }
        break;
    case WM_DESTROY:
        if (c) { free(c->files); c->files = NULL; }
        break;
    }
    return FALSE;
}

static void open_backups(bool del) {
    bctx_t *c = (bctx_t *)calloc(1, sizeof *c);
    if (!c) return;
    c->del = del;
    if (selected_entry(&c->e)) DialogBoxParamA(g_inst, MAKEINTRESOURCEA(IDD_BACKUPS), g_hwnd, backups_proc, (LPARAM)c);
    free(c->files);
    free(c);
}

/* ---------------- ustawienia ---------------- */
static void settings_texts(HWND h) {
    static const struct { int id; const char *en, *pl; } T[] = {
        { IDC_S_GRP2, "Behaviour", "Działanie" },
        { IDC_S_KEEP, "Backups of each game:", "Kopie każdej gry:" },
        { IDC_S_MAXMB, "Size limit (MB, 0 = none):", "Limit rozmiaru (MB, 0 = brak):" },
        { IDC_S_AUTO, "Check changes every (min, 0 = off):", "Sprawdzaj zmiany co (min, 0 = wył.):" },
        { IDC_S_EXCL, "Skip in backups (patterns separated by ;  Name\\ = whole folder):",
                      "Pomijaj w kopiach (wzorce rozdzielone ;  Nazwa\\ = cały folder):" },
        { IDC_S_GDIRS, "Folders with installed games (separated by ;) - a program started from them counts as a game:",
                       "Foldery z zainstalowanymi grami (rozdzielone ;) - program uruchomiony z nich to gra:" },
        { IDC_CB_EXIT, "Back up after a game closes", "Kopia po zamknięciu gry" },
        { IDC_CB_PAUSE, "Don't upload while a game runs", "Nie wysyłaj, gdy działa gra" },
        { IDC_CB_START, "Start with Windows", "Uruchamiaj z Windows" },
        { IDC_CB_MIN, "Start hidden in the tray", "Uruchamiaj ukryty w zasobniku" },
        { IDC_UNHIDE, "Show hidden", "Pokaż ukryte" },
        { IDC_SAFETY, "Safety copies", "Kopie bezp." },
        { IDC_LOGFILE, "Log", "Dziennik" },
        { IDC_LOGOUT, "Sign out", "Wyloguj" },
        { IDOK, "Save", "Zapisz" },
        { IDCANCEL, "Cancel", "Anuluj" },
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) set_text(h, T[i].id, IS_PL ? T[i].pl : T[i].en);
    set_text(h, 0, TR("Settings - SaveSync Retro", "Ustawienia - SaveSync Retro"));
}

static void settings_auth(HWND h) {
    status_t st;
    engine_status(&st);
    char t[400];
    if (st.user_code[0]) {
        fmt(t, sizeof t, TR("On a phone or another computer go to %s and enter the code:",
                            "Na telefonie albo innym komputerze wejdź na %s i wpisz kod:"), st.verify_url);
        set_text(h, IDC_AUTHTXT, t);
        set_text(h, IDC_S_CODE, st.user_code);
        set_text(h, IDC_LOGIN, TR("Cancel sign-in", "Anuluj logowanie"));
    } else {
        if (drive_logged_in()) str_cpy(t, TR("Connected to Google Drive.", "Połączono z Google Drive."), sizeof t);
        else if (st.error[0]) str_cpy(t, st.error, sizeof t);
        else str_cpy(t, TR("Enter the Client ID and secret (type \"TVs and Limited Input devices\") and click Connect.",
                           "Wpisz Client ID i secret (typ \"TV i urządzenia z ograniczonym wprowadzaniem\") i kliknij Połącz."), sizeof t);
        set_text(h, IDC_AUTHTXT, t);
        set_text(h, IDC_S_CODE, "");
        set_text(h, IDC_LOGIN, TR("Connect", "Połącz"));
    }
    EnableWindow(GetDlgItem(h, IDC_LOGOUT), drive_logged_in());
}

static void save_creds(HWND h) {
    char a[200], b[200];
    get_text(h, IDC_CID, a, sizeof a);
    get_text(h, IDC_CSEC, b, sizeof b);
    os_lock_on(g_cfg_lock);
    str_cpy(g_cfg.client_id, a, sizeof g_cfg.client_id);
    str_cpy(g_cfg.client_secret, b, sizeof g_cfg.client_secret);
    os_lock_off(g_cfg_lock);
    config_save();
}

static INT_PTR CALLBACK settings_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    (void)l;
    switch (m) {
    case WM_INITDIALOG: {
        settings_texts(h);
        HFONT f = CreateFontA(-20, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, FIXED_PITCH, "Courier New");
        if (f) SendDlgItemMessageA(h, IDC_S_CODE, WM_SETFONT, (WPARAM)f, FALSE);
        set_text(h, IDC_CID, g_cfg.client_id);
        set_text(h, IDC_CSEC, g_cfg.client_secret);
        SetDlgItemInt(h, IDC_KEEP, (UINT)g_cfg.keep, FALSE);
        SetDlgItemInt(h, IDC_MAXMB, (UINT)g_cfg.max_mb, FALSE);
        SetDlgItemInt(h, IDC_AUTOMIN, (UINT)g_cfg.auto_min, FALSE);
        set_text(h, IDC_EXCLUDE, g_cfg.exclude);
        set_text(h, IDC_GAMEDIRS, g_cfg.gamedirs);
        CheckDlgButton(h, IDC_CB_EXIT, g_cfg.auto_exit ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(h, IDC_CB_PAUSE, g_cfg.pause_gaming ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(h, IDC_CB_START, g_cfg.start_win ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(h, IDC_CB_MIN, g_cfg.start_min ? BST_CHECKED : BST_UNCHECKED);
        settings_auth(h);
        SetTimer(h, TIMER_AUTH, 700, NULL);
        return TRUE;
    }
    case WM_TIMER: settings_auth(h); return TRUE;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_LOGIN: {
            status_t st;
            engine_status(&st);
            if (st.user_code[0]) { engine_cancel_login(); return TRUE; }
            save_creds(h);
            if (!drive_has_creds()) { msg_box(h, TR("Enter the Client ID and Client secret.", "Wpisz Client ID i Client secret."), MB_OK); return TRUE; }
            engine_enqueue(JOB_LOGIN, NULL, NULL);
            return TRUE;
        }
        case IDC_LOGOUT:
            if (confirm(h, TR("Sign out of Google Drive?", "Wylogować z Google Drive?"))) { drive_logout(); ui_notify(1); }
            return TRUE;
        case IDC_UNHIDE:
            os_lock_on(g_cfg_lock);
            g_cfg.nhidden = 0;
            os_lock_off(g_cfg_lock);
            config_save();
            engine_enqueue(JOB_SCAN, NULL, NULL);
            return TRUE;
        case IDC_SAFETY: {
            char p[PATHMAX];
            path_join(p, sizeof p, g_dir, "safety");
            os_mkdirs(p);
            open_path(p);
            return TRUE;
        }
        case IDC_LOGFILE: {
            char p[PATHMAX];
            log_path(p, sizeof p);
            open_path(p);
            return TRUE;
        }
        case IDOK: {
            save_creds(h);
            BOOL o1, o2, o3;
            UINT keep = GetDlgItemInt(h, IDC_KEEP, &o1, FALSE), mb = GetDlgItemInt(h, IDC_MAXMB, &o2, FALSE),
                 am = GetDlgItemInt(h, IDC_AUTOMIN, &o3, FALSE);
            char ex[512], gd[512];
            get_text(h, IDC_EXCLUDE, ex, sizeof ex);
            get_text(h, IDC_GAMEDIRS, gd, sizeof gd);
            os_lock_on(g_cfg_lock);
            if (o1 && keep >= 1 && keep <= 50) g_cfg.keep = (int)keep;
            if (o2) g_cfg.max_mb = (int)mb;
            if (o3) g_cfg.auto_min = am > 1440 ? 1440 : (int)am;
            bool excl_changed = strcmp(ex, g_cfg.exclude) != 0;
            str_cpy(g_cfg.exclude, ex[0] ? ex : EXCL_DEFAULT, sizeof g_cfg.exclude);
            str_cpy(g_cfg.gamedirs, gd, sizeof g_cfg.gamedirs);
            g_cfg.auto_exit = IsDlgButtonChecked(h, IDC_CB_EXIT) == BST_CHECKED;
            g_cfg.pause_gaming = IsDlgButtonChecked(h, IDC_CB_PAUSE) == BST_CHECKED;
            g_cfg.start_win = IsDlgButtonChecked(h, IDC_CB_START) == BST_CHECKED;
            g_cfg.start_min = IsDlgButtonChecked(h, IDC_CB_MIN) == BST_CHECKED;
            bool sw = g_cfg.start_win, sm = g_cfg.start_min;
            os_lock_off(g_cfg_lock);
            config_save();
            os_autostart(sw, sm);
            if (excl_changed) engine_enqueue(JOB_SCAN, NULL, NULL);
            EndDialog(h, IDOK);
            return TRUE;
        }
        case IDCANCEL: EndDialog(h, IDCANCEL); return TRUE;
        }
        break;
    case WM_DESTROY: {
        KillTimer(h, TIMER_AUTH);
        HFONT f = (HFONT)SendDlgItemMessageA(h, IDC_S_CODE, WM_GETFONT, 0, 0);
        if (f) DeleteObject(f);
        break;
    }
    }
    return FALSE;
}

/* ---------------- akcje ---------------- */
static void main_texts(void) {
    static const struct { int id; const char *en, *pl; } T[] = {
        { IDC_SYNC_SEL, "Sync selected", "Synchronizuj zazn." }, { IDC_SYNC_CHG, "Sync changed", "Synchr. zmienione" },
        { IDC_SYNC_ALL, "Sync all", "Synchr. wszystkie" }, { IDC_RESTORE, "Restore...", "Przywróć..." },
        { IDC_DELETE, "Delete...", "Usuń..." }, { IDC_SETTINGS, "Settings...", "Ustawienia..." },
        { IDC_REFRESH, "Refresh", "Odśwież" }, { IDC_ADD, "Add folder...", "Dodaj folder..." },
        { IDC_RENAME, "Rename", "Zmień nazwę" }, { IDC_HIDE, "Hide", "Ukryj" }, { IDC_OPEN, "Open folder", "Otwórz folder" },
        { IDC_LBL_LANG, "Language:", "Język:" },
    };
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) set_text(g_hwnd, T[i].id, IS_PL ? T[i].pl : T[i].en);
    for (int i = 0; i < NCOLS; i++) lv_column(g_list, i, IS_PL ? COLS_PL[i] : COLS_EN[i], COL_W[i], false);
}

static void act_sync_selected(void) {
    char (*ids)[IDLEN];
    int n = selected_ids(&ids);
    if (!n) msg_box(g_hwnd, TR("Select games in the list (Ctrl/Shift for several).", "Zaznacz gry na liście (Ctrl/Shift - kilka)."), MB_OK);
    for (int i = 0; i < n; i++) engine_enqueue(JOB_SYNC_ONE, ids[i], NULL);
    free(ids);
}

static void act_add(void) {
    char path[PATHMAX], name[96];
    if (!pick_folder(g_hwnd, TR("Choose the folder with the game's saves", "Wskaż folder z save'ami gry"), path)) return;
    str_cpy(name, path_name(path), sizeof name);
    if (prompt(g_hwnd, TR("Game name:", "Nazwa gry:"), name, sizeof name) <= 0) return;
    os_lock_on(g_cfg_lock);
    cfg_add_game(name, path, NULL);
    os_lock_off(g_cfg_lock);
    config_save();
    engine_enqueue(JOB_SCAN, NULL, NULL);
}

static void act_rename(void) {
    entry_t e;
    if (!selected_entry(&e)) return;
    char name[96];
    str_cpy(name, e.name, sizeof name);
    int r = prompt(g_hwnd, TR("Game name (empty = automatic):", "Nazwa gry (puste = automatyczna):"), name, sizeof name);
    if (r < 0) return;
    os_lock_on(g_cfg_lock);
    cfg_set_renamed(e.id, r ? name : "");
    for (int i = 0; i < g_cfg.ngames; i++) if (!strcmp(g_cfg.games[i].id, e.id) && r) str_cpy(g_cfg.games[i].name, name, sizeof g_cfg.games[i].name);
    os_lock_off(g_cfg_lock);
    config_save();
    engine_enqueue(JOB_SCAN, NULL, NULL);
}

static void act_hide(void) {
    char (*ids)[IDLEN];
    int n = selected_ids(&ids);
    char q[200];
    fmt(q, sizeof q, TR("Hide %d item(s)? Folders added manually are removed from the list. (Settings - Show hidden)",
                        "Ukryć %d poz.? Foldery dodane ręcznie znikną z listy. (Ustawienia - Pokaż ukryte)"), n);
    if (n && confirm(g_hwnd, q)) {
        os_lock_on(g_cfg_lock);
        for (int i = 0; i < n; i++) { cfg_hide(ids[i], true); cfg_remove_game(ids[i]); }
        os_lock_off(g_cfg_lock);
        config_save();
        engine_enqueue(JOB_SCAN, NULL, NULL);
    }
    free(ids);
}

static void act_open(void) {
    entry_t e;
    if (!selected_entry(&e)) return;
    if (os_is_dir(e.path)) open_path(e.path);
    else msg_box(g_hwnd, TR("This folder does not exist on this computer.", "Tego folderu nie ma na tym komputerze."), MB_OK);
}

static void show_main(void) {
    ShowWindow(g_hwnd, IsIconic(g_hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(g_hwnd);
}

static void tray_add(void) {
    memset(&g_nid, 0, sizeof g_nid);
    /* rozmiar struktury zależny od wersji powłoki: dymki dopiero od shell32 5.0 (ME/2000) */
    g_nid_size = 88;
    HMODULE sh = GetModuleHandleA("shell32.dll");
    typedef HRESULT (CALLBACK *dgv_t)(DLLVERSIONINFO *);
    dgv_t dgv = sh ? (dgv_t)(void *)GetProcAddress(sh, "DllGetVersion") : NULL;
    if (dgv) {
        DLLVERSIONINFO vi;
        memset(&vi, 0, sizeof vi);
        vi.cbSize = sizeof vi;
        if (dgv(&vi) == NOERROR && vi.dwMajorVersion >= 5) g_nid_size = 488;
    }
    g_nid.cbSize = g_nid_size;
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_APP_TRAY;
    g_nid.hIcon = g_icon_small;
    str_cpy(g_nid.szTip, APP_NAME, 64);
    Shell_NotifyIconA(NIM_ADD, &g_nid);
}

static void tray_menu(void) {
    HMENU m = CreatePopupMenu();
    char a[64], b[64], c[64];
    os_from_utf8(TR("Open SaveSync Retro", "Otwórz SaveSync Retro"), a, sizeof a);
    os_from_utf8(TR("Sync changed", "Synchronizuj zmienione"), b, sizeof b);
    os_from_utf8(TR("Quit", "Zakończ"), c, sizeof c);
    AppendMenuA(m, MF_STRING, 1, a);
    AppendMenuA(m, MF_STRING | (drive_logged_in() ? 0 : MF_GRAYED), 2, b);
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m, MF_STRING, 3, c);
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, NULL);
    DestroyMenu(m);
    if (cmd == 1) show_main();
    else if (cmd == 2) engine_enqueue(JOB_SYNC_CHANGED, NULL, NULL);
    else if (cmd == 3) {
        status_t st;
        engine_status(&st);
        if (st.busy && !confirm(g_hwnd, TR("A backup or restore is in progress. Quit anyway?", "Trwa kopia lub przywracanie. Zakończyć mimo to?"))) return;
        DestroyWindow(g_hwnd);
    }
}

static void child_rect(int id, RECT *r) {
    GetWindowRect(GetDlgItem(g_hwnd, id), r);
    MapWindowPoints(NULL, g_hwnd, (POINT *)r, 2);
}

static void layout(int cx, int cy) {
    if (!g_init_w) return;
    int dx = cx - g_init_w, dy = cy - g_init_h;
    MoveWindow(g_list, g_r_list.left, g_r_list.top, g_r_list.right - g_r_list.left + dx, g_r_list.bottom - g_r_list.top + dy, TRUE);
    MoveWindow(GetDlgItem(g_hwnd, IDC_STATUS), g_r_status.left, g_r_status.top + dy, g_r_status.right - g_r_status.left + dx,
               g_r_status.bottom - g_r_status.top, TRUE);
    MoveWindow(GetDlgItem(g_hwnd, IDC_PROGRESS), g_r_prog.left + dx, g_r_prog.top + dy, g_r_prog.right - g_r_prog.left,
               g_r_prog.bottom - g_r_prog.top, TRUE);
}

static INT_PTR CALLBACK main_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_INITDIALOG: {
        g_hwnd = h;
        g_list = GetDlgItem(h, IDC_LIST);
        g_icon = LoadIconA(g_inst, MAKEINTRESOURCEA(IDI_APP));
        g_icon_small = (HICON)LoadImageA(g_inst, MAKEINTRESOURCEA(IDI_APP), IMAGE_ICON, 16, 16, 0);
        SendMessageA(h, WM_SETICON, ICON_BIG, (LPARAM)g_icon);
        SendMessageA(h, WM_SETICON, ICON_SMALL, (LPARAM)g_icon_small);
        ListView_SetExtendedListViewStyle(g_list, LVS_EX_FULLROWSELECT);   /* bez skutku na czystym 95 - nie szkodzi */
        for (int i = 0; i < NCOLS; i++) lv_column(g_list, i, COLS_EN[i], COL_W[i], true);
        HWND lc = GetDlgItem(h, IDC_LANG);
        SendMessageA(lc, CB_ADDSTRING, 0, (LPARAM)"English");
        SendMessageA(lc, CB_ADDSTRING, 0, (LPARAM)"Polski");
        SendMessageA(lc, CB_SETCURSEL, IS_PL ? 1 : 0, 0);
        main_texts();
        ShowWindow(GetDlgItem(h, IDC_PROGRESS), SW_HIDE);
        RECT rc;
        GetClientRect(h, &rc);
        g_init_w = rc.right;
        g_init_h = rc.bottom;
        child_rect(IDC_LIST, &g_r_list);
        child_rect(IDC_STATUS, &g_r_status);
        child_rect(IDC_PROGRESS, &g_r_prog);
        tray_add();
        return TRUE;
    }
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) layout(LOWORD(l), HIWORD(l));
        return TRUE;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)l;
        mm->ptMinTrackSize.x = 560;
        mm->ptMinTrackSize.y = 300;
        return TRUE;
    }
    case WM_APP_REFRESH: {
        __sync_lock_release(&g_posted);
        LONG bits = __sync_fetch_and_and(&g_dirty, 0);
        update_status();
        if (bits & (1 << 2)) rebuild_list();
        if (bits & (1 << 3)) show_notice();
        return TRUE;
    }
    case WM_APP_TRAY:
        if (l == WM_LBUTTONDBLCLK || l == WM_LBUTTONUP) show_main();
        else if (l == WM_RBUTTONUP) tray_menu();
        return TRUE;
    case WM_NOTIFY:
        if (((NMHDR *)l)->idFrom == IDC_LIST && ((NMHDR *)l)->code == NM_DBLCLK) { act_open(); return TRUE; }
        break;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_SYNC_SEL: act_sync_selected(); return TRUE;
        case IDC_SYNC_CHG: engine_enqueue(JOB_SYNC_CHANGED, NULL, NULL); return TRUE;
        case IDC_SYNC_ALL:
            if (confirm(h, TR("Upload the saves of ALL games, including unchanged ones?", "Wysłać save'y WSZYSTKICH gier, także bez zmian?")))
                engine_enqueue(JOB_SYNC_ALL, NULL, NULL);
            return TRUE;
        case IDC_RESTORE: open_backups(false); return TRUE;
        case IDC_DELETE: open_backups(true); return TRUE;
        case IDC_SETTINGS: DialogBoxParamA(g_inst, MAKEINTRESOURCEA(IDD_SETTINGS), h, settings_proc, 0); update_status(); return TRUE;
        case IDC_REFRESH:
            engine_enqueue(JOB_SCAN, NULL, NULL);
            if (drive_logged_in()) engine_enqueue(JOB_USAGE, NULL, NULL);
            return TRUE;
        case IDC_ADD: act_add(); return TRUE;
        case IDC_RENAME: act_rename(); return TRUE;
        case IDC_HIDE: act_hide(); return TRUE;
        case IDC_OPEN: act_open(); return TRUE;
        case IDC_LANG:
            if (HIWORD(w) == CBN_SELCHANGE) {
                os_lock_on(g_cfg_lock);
                str_cpy(g_cfg.lang, SendDlgItemMessageA(h, IDC_LANG, CB_GETCURSEL, 0, 0) == 1 ? "pl" : "en", sizeof g_cfg.lang);
                os_lock_off(g_cfg_lock);
                config_save();
                main_texts();
                engine_enqueue(JOB_SCAN, NULL, NULL);
                update_status();
            }
            return TRUE;
        case IDCANCEL: ShowWindow(h, SW_HIDE); return TRUE;
        }
        break;
    case WM_CLOSE:
        ShowWindow(h, SW_HIDE);                 /* działa dalej w zasobniku */
        return TRUE;
    case WM_DESTROY:
        Shell_NotifyIconA(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return TRUE;
    }
    return FALSE;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    (void)prev;
    (void)show;
    HANDLE mtx = CreateMutexA(NULL, TRUE, "SaveSyncRetro_SingleInstance");
    if (mtx && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowA(NULL, APP_NAME);
        if (other) { ShowWindow(other, SW_SHOW); SetForegroundWindow(other); }
        return 0;
    }
    g_inst = inst;
    InitCommonControls();
    config_load();
    log_w("Start %s %s", APP_NAME, APP_VERSION);
    if (http_init()) msg_box(NULL, TR("Could not start networking (Winsock).", "Nie udało się uruchomić sieci (Winsock)."), MB_ICONERROR);
    {   /* dodatkowe certyfikaty główne, gdyby Google zmienił urząd certyfikacji */
        char p[PATHMAX];
        size_t len;
        path_join(p, sizeof p, g_dir, "certs.pem");
        char *pem = read_file(p, &len);
        if (pem) { log_w("certs.pem: %d", http_add_anchors_pem(pem, len)); free(pem); }
    }
    HWND h = CreateDialogParamA(inst, MAKEINTRESOURCEA(IDD_MAIN), NULL, main_proc, 0);
    if (!h) return 1;
    if (!(cmd && strstr(cmd, "/minimized"))) ShowWindow(h, SW_SHOW);
    engine_start(ui_notify);
    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0)
        if (!IsDialogMessageA(h, &msg)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    return 0;
}
