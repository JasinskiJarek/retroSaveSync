/* Test logiki SaveSync Retro na Linuksie (atrapa Google: tests/mock_google.py) */
#include "app.h"
#include <stdio.h>
#include <unistd.h>

static void cb(int w) { (void)w; }
static void wait_idle(void) { for (int i = 0; i < 600; i++) { usleep(50000); if (engine_idle()) { usleep(100000); if (engine_idle()) return; } } printf("TIMEOUT\n"); }

static void dump(const char *title) {
    entry_t *es; int n = engine_snapshot(&es);
    printf("-- %s\n", title);
    for (int i = 0; i < n; i++)
        printf("   %-10s src=%-14s remote=%d changed=%d drive=%d files=%d state=%d msg=%s\n   path=%s\n", es[i].name, es[i].source,
               es[i].remote, engine_changed(&es[i]), es[i].drive_count, es[i].files, es[i].state, es[i].msg, es[i].path);
    free(es);
}

static const char *idof(const char *name) {
    static char id[IDLEN]; entry_t *es; int n = engine_snapshot(&es); id[0] = 0;
    for (int i = 0; i < n; i++) if (!strcmp(es[i].name, name)) str_cpy(id, es[i].id, IDLEN);
    free(es); return id;
}

int main(int argc, char **argv) {
    const char *step = argc > 1 ? argv[1] : "all";
    config_load();
    http_init();
    engine_start(cb);
    wait_idle();
    dump("start");
    if (!strcmp(step, "detect")) {                                      /* czy proces z $SSR_PROCS uznano za grę */
        usleep(800000);
        status_t st; engine_status(&st); printf("game='%s'\n", st.game);
        return 0;
    }
    if (!strcmp(step, "game")) {
        char err[200]; drive_file_t f[10];
        usleep(800000);
        status_t st; engine_status(&st); printf("game=%s\n", st.game);
        FILE *x = fopen(getenv("SSR_CHANGE2"), "a"); fputs("ingame\n", x); fclose(x);
        engine_enqueue(JOB_SCAN, NULL, NULL); wait_idle();
        int before = drive_list(idof("Old Game"), f, 10, err, sizeof err);
        engine_enqueue(JOB_SYNC_CHANGED, NULL, NULL); usleep(500000);
        engine_status(&st); printf("while game: deferred=%d backups=%d\n", st.deferred, drive_list(idof("Old Game"), f, 10, err, sizeof err));
        x = fopen(getenv("SSR_PROCS"), "w"); fclose(x);                     /* gra zamknięta */
        usleep(2500000); wait_idle();
        engine_status(&st); printf("after exit: game='%s' deferred=%d backups %d -> %d\n", st.game, st.deferred, before,
                                   drive_list(idof("Old Game"), f, 10, err, sizeof err));
        dump("after game");
        return 0;
    }
    if (!strcmp(step, "vstore")) {
        char err[200]; drive_file_t f[10];
        dump("vstore start");
        char id[IDLEN]; str_cpy(id, idof("Old3"), IDLEN);
        engine_enqueue(JOB_SYNC_ONE, id, NULL); wait_idle();
        int n = drive_list(id, f, 10, err, sizeof err);
        printf("Old3 backups=%d\n", n);
        drive_download(f[0].id, "/tmp/ssr/old3.tar", NULL, err, sizeof err);
        system("tar tf /tmp/ssr/old3.tar | grep -v '/$'; echo -n 'save1 w kopii: '; tar xOf /tmp/ssr/old3.tar data/save1.dat");
        os_rm_rf(getenv("SSR_VS_DIR"));
        engine_enqueue(JOB_SCAN, NULL, NULL); wait_idle();
        engine_enqueue(JOB_RESTORE, id, f[0].id); wait_idle();
        dump("after vstore restore");
        return 0;
    }
    if (!strcmp(step, "login")) {
        engine_enqueue(JOB_LOGIN, NULL, NULL); usleep(300000);
        status_t st; engine_status(&st); printf("code=%s url=%s\n", st.user_code, st.verify_url);
        wait_idle(); printf("logged_in=%d\n", drive_logged_in());
        return 0;
    }
    engine_enqueue(JOB_SYNC_CHANGED, NULL, NULL); wait_idle();
    dump("after sync");
    status_t st; engine_status(&st);
    printf("usage ok=%d bytes=%llu files=%d quota=%llu/%llu err=%s\n", st.usage_ok, (unsigned long long)st.drive_bytes, st.drive_files,
           (unsigned long long)st.quota_used, (unsigned long long)st.quota_limit, st.error);
    char err[200]; drive_file_t f[10];
    int n = drive_list(idof("Old Game"), f, 10, err, sizeof err);
    printf("Old Game backups=%d first=%s %s size=%llu\n", n, n > 0 ? f[0].name : "-", n > 0 ? f[0].created : "", n > 0 ? (unsigned long long)f[0].size : 0ull);
    if (!strcmp(step, "sync")) return 0;
    /* zmiana jednego save'a -> jedna kopia */
    FILE *x = fopen(getenv("SSR_CHANGE"), "a"); fputs("more\n", x); fclose(x);
    engine_enqueue(JOB_SCAN, NULL, NULL); wait_idle();
    dump("after change");
    engine_enqueue(JOB_SYNC_CHANGED, NULL, NULL); wait_idle();
    printf("Old Game backups=%d\n", drive_list(idof("Old Game"), f, 10, err, sizeof err));
    /* usunięcie folderu -> tylko na Drive -> przywrócenie do innego folderu */
    char oid[IDLEN]; str_cpy(oid, idof("Old Game"), IDLEN);
    os_rm_rf(getenv("SSR_OLD"));
    engine_enqueue(JOB_SCAN, NULL, NULL); wait_idle();
    dump("after delete local");
    n = drive_list(oid, f, 10, err, sizeof err);
    engine_set_restore_target(oid, getenv("SSR_NEWTARGET"));
    engine_enqueue(JOB_RESTORE, oid, f[0].id); wait_idle();
    dump("after restore elsewhere");
    /* usuń wszystkie kopie gry */
    engine_enqueue(JOB_DELETE, idof("GameA"), "*"); wait_idle();
    printf("GameA backups after delete=%d\n", drive_list(idof("GameA"), f, 10, err, sizeof err));
    dump("end");
    return 0;
}
