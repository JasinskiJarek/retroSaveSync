/* SaveSync Retro - kopie save'ów gier na Google Drive dla Windows 95 / 98 / ME / 2000 / XP / Vista */
#ifndef APP_H
#define APP_H
#include "os.h"
#include "http.h"

#define APP_NAME    "SaveSync Retro"
#define APP_VERSION "0.3.1"
#define DRIVE_FOLDER "SaveSync Retro"
#define IDLEN       20
#define MAX_GAMES   256
#define EXCL_DEFAULT "*.log;*.dmp;*.tmp;*.bak~;Thumbs.db;Cache\\;ShaderCache\\;Logs\\;CrashDumps\\"

/* ---- teksty: angielski domyślnie, polski z przełącznika (UTF-8, okna zamieniają na ANSI) ---- */
#define IS_PL (g_cfg.lang[0] == 'p')
#define TR(en, pl) (IS_PL ? (pl) : (en))

/* ---- ustawienia (SaveSync.ini obok programu) ---- */
typedef struct { char name[96]; char path[PATHMAX]; char id[IDLEN]; } game_t;      /* foldery dodane ręcznie */
typedef struct { char id[IDLEN]; uint64_t fp; int64_t ts; } synced_t;              /* ostatnio wysłany stan */

typedef struct {
    char client_id[160], client_secret[96], refresh_token[300], folder_id[96];
    char lang[4];
    int  keep;                  /* kopie każdej gry na Drive */
    int  max_mb;                /* limit rozmiaru folderu (0 = brak) */
    int  auto_min;              /* co ile minut sprawdzać zmiany (0 = tylko ręcznie) */
    int  start_win, start_min;  /* autostart, start w zasobniku */
    int  auto_exit;             /* kopia zmienionych save'ów po zamknięciu gry */
    int  pause_gaming;          /* nie wysyłaj, gdy działa gra (na słabym komputerze TLS zabiera procesor) */
    char gamedirs[512];         /* foldery z zainstalowanymi grami, rozdzielone ";" */
    char exclude[512];
    game_t   games[MAX_GAMES];   int ngames;
    char     hidden[MAX_GAMES][IDLEN]; int nhidden;
    char     renamed_id[MAX_GAMES][IDLEN]; char renamed[MAX_GAMES][96]; int nrenamed;
    synced_t synced[MAX_GAMES];  int nsynced;
    char api_base[128], upload_base[128], oauth_base[128];     /* zmiana tylko do testów */
} config_t;

extern config_t g_cfg;
extern os_lock  g_cfg_lock;
extern char     g_dir[PATHMAX];          /* folder programu (ustawienia, dziennik, kopie bezpieczeństwa) */

void config_load(void);
void config_save(void);
void make_id(const char *path, char out[IDLEN]);
synced_t *cfg_synced(const char *id, bool create);           /* pod g_cfg_lock */
const char *cfg_renamed(const char *id);
void cfg_set_renamed(const char *id, const char *name);
bool cfg_hidden(const char *id);
void cfg_hide(const char *id, bool hide);
void cfg_add_game(const char *name, const char *path, const char *fixed_id);
void cfg_remove_game(const char *id);
void log_w(const char *f, ...);
void log_path(char *out, size_t n);

/* ---- gry ---- */
enum { ST_IDLE, ST_QUEUED, ST_WORKING, ST_OK, ST_ERROR };
typedef struct {
    char id[IDLEN];
    char name[96];
    char source[48];
    char path[PATHMAX];
    char vpath[PATHMAX];        /* Vista+: VirtualStore z nowszymi save'ami (nakładka na path); puste = brak */
    bool remote;                /* tylko na Drive */
    bool manual;                /* dodana ręcznie */
    uint64_t fp, size;
    int  files;
    int64_t mtime;              /* ostatni zapis (albo najnowsza kopia dla gier tylko na Drive) */
    int  drive_count;
    uint64_t drive_bytes;
    int  state;
    char msg[128];
} entry_t;

int  locate_saves(entry_t **out);            /* malloc */
void entry_fingerprint(entry_t *e);
bool path_excluded(const char *excl, const char *name, bool dir);
bool path_is_standard(const char *path);
bool overlay_has(const char *overlay, const char *rel);    /* Moje dokumenty\My Games, Saved Games - przywracanie bez pytania */

/* ---- archiwum tar (zgodne z 7-Zip/WinRAR) ---- */
typedef void (*prog_fn)(uint64_t done, uint64_t total);
int  tar_pack(const entry_t *e, const char *tar_path, prog_fn prog, char *err, size_t errn);
int  tar_restore(const entry_t *e, const char *tar_path, const char *safety, prog_fn prog, char *err, size_t errn);

/* ---- Google Drive ---- */
typedef struct { char id[96]; char name[200]; char created[24]; uint64_t size; } drive_file_t;
typedef struct { char id[IDLEN]; char name[96]; char path[PATHMAX]; int count; uint64_t bytes; int64_t newest; uint64_t fp; } usage_t;
bool drive_logged_in(void);
bool drive_has_creds(void);
void drive_logout(void);
int  drive_device_start(char *dev, size_t dn, char *user, size_t un, char *url, size_t urln, int *interval, int *expires, char *err, size_t errn);
int  drive_device_wait(const char *dev, int interval, int expires, volatile int *cancel, char *err, size_t errn);
int  drive_upload(const entry_t *e, const char *path, prog_fn prog, char *err, size_t errn);
int  drive_list(const char *id, drive_file_t *out, int max, char *err, size_t errn);
int  drive_download(const char *file_id, const char *path, prog_fn prog, char *err, size_t errn);
int  drive_delete(const char *file_id, char *err, size_t errn);
int  drive_usage(usage_t **out, uint64_t *total, int *files, uint64_t *qused, uint64_t *qlimit, char *err, size_t errn);

/* ---- silnik (wątek roboczy) ---- */
typedef enum { JOB_SCAN, JOB_SYNC_ONE, JOB_SYNC_CHANGED, JOB_SYNC_ALL, JOB_RESTORE, JOB_DELETE,
               JOB_DELETE_LOCAL, JOB_USAGE, JOB_LOGIN } jobtype_t;
typedef struct {
    bool busy;
    char op[160];
    uint64_t done, total;
    char error[200];
    char user_code[32], verify_url[96];
    bool usage_ok;
    uint64_t drive_bytes, quota_used, quota_limit;
    int drive_files;
    char game[96];              /* uruchomiona gra (nazwa exe) */
    int deferred;               /* zadania czekające na zamknięcie gry */
} status_t;

void engine_start(void (*notify_ui)(int what));   /* what: 1 = status, 2 = lista, 3 = komunikat w zasobniku */
void engine_enqueue(jobtype_t t, const char *id, const char *arg);
void engine_set_restore_target(const char *id, const char *path);
void engine_status(status_t *st);
int  engine_snapshot(entry_t **out);
bool engine_changed(const entry_t *e);
int64_t engine_last_sync(const entry_t *e);
void engine_cancel_login(void);
bool engine_idle(void);
const char *engine_last_notice(char *buf, size_t n);
#endif
