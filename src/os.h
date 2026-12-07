/* SaveSync Retro - warstwa systemu (Windows 95-Vista: os_win.c, Linux - testy: os_posix.c)
 * Wszystkie napisy i ścieżki w programie są w UTF-8; os_win.c zamienia je na stronę kodową systemu. */
#ifndef OS_H
#define OS_H
#include "rt.h"

#ifdef _WIN32
#define OS_SEP '\\'
#define OS_SEPS "\\"
#else
#define OS_SEP '/'
#define OS_SEPS "/"
#endif
#define PATHMAX 520

/* czas */
int64_t  os_now(void);                                   /* sekundy od 1970 (UTC) */
void     os_time_text(int64_t t, char *out, size_t n);    /* "2026-11-29 08:15" czasu lokalnego */
uint32_t os_ticks(void);                                  /* ms */
void     os_sleep(int ms);

/* pliki */
typedef void *os_file;
os_file  os_open_read(const char *p);
os_file  os_create(const char *p);
int      os_read(os_file f, void *buf, uint32_t n);       /* bajty, 0 = koniec, -1 błąd */
int      os_write(os_file f, const void *buf, uint32_t n);
int      os_seek(os_file f, uint64_t off);
uint64_t os_fsize(os_file f);
void     os_close(os_file f);
bool     os_is_dir(const char *p);
bool     os_exists(const char *p);
int      os_mkdirs(const char *p);
int      os_remove(const char *p);
int      os_rename(const char *a, const char *b);
int      os_rm_rf(const char *p);
uint64_t os_disk_free(const char *p);                     /* (uint64_t)-1 = nie wiadomo */
typedef struct { char name[260]; bool dir; uint64_t size; int64_t mtime; } os_dirent;
typedef int (*os_dir_cb)(void *ctx, const char *dir, const os_dirent *e);   /* != 0 przerywa */
int      os_list(const char *dir, os_dir_cb cb, void *ctx);
void     path_join(char *out, size_t n, const char *a, const char *b);
const char *path_name(const char *p);
bool     path_inside(const char *child, const char *parent);  /* bez wielkości liter */
char    *read_file(const char *p, size_t *len);           /* malloc, +\0 */
int      write_file_atomic(const char *p, const void *d, size_t n);

/* strona kodowa systemu (ANSI, np. okna Windows 9x) <-> UTF-8 */
void     os_to_utf8(const char *s, char *out, size_t n);
void     os_from_utf8(const char *s, char *out, size_t n);

/* wątki */
typedef void *os_lock;
typedef void *os_event;
os_lock  os_lock_new(void);
void     os_lock_on(os_lock l);
void     os_lock_off(os_lock l);
os_event os_event_new(void);
void     os_event_set(os_event e);
bool     os_event_wait(os_event e, int ms);               /* false = upłynął czas */
int      os_thread(void (*fn)(void *), void *arg);

/* sieć (TCP, IPv4) */
typedef intptr_t os_sock;
int      os_net_init(void);
os_sock  os_connect(const char *host, int port, int timeout_ms);   /* -1 = błąd */
int      os_send(os_sock s, const void *b, int n, int timeout_ms); /* wysłane bajty, -1 błąd */
int      os_recv(os_sock s, void *b, int n, int timeout_ms);       /* 0 = koniec, -1 błąd/czas */
void     os_closesock(os_sock s);

/* szyfrowanie tokenu kontem Windows (2000/XP/Vista: CryptProtectData); -1 = niedostępne (9x) */
int      os_protect(const char *plain, char *hex, size_t n);
int      os_unprotect(const char *hex, char *plain, size_t n);
void     os_exe_dir(char *out, size_t n);
/* foldery powłoki z rejestru (Shell Folders): "Personal" = Moje dokumenty, "AppData", "Local AppData",
 * "{4C5C32FF-BB9D-43b0-B5B4-2D72E54EAAA4}" = Saved Games (Vista) */
bool     os_shell_folder(const char *name, char *out, size_t n);
void     os_autostart(bool on, bool minimized);

/* uruchomione programy: pełna ścieżka exe (UTF-8) i id procesu; cb != 0 przerywa */
typedef int (*os_proc_cb)(void *ctx, uint32_t pid, const char *exe);
int      os_processes(os_proc_cb cb, void *ctx);          /* -1 = system nie pozwala (np. NT4) */
void     os_low_priority(bool low);
/* Vista+: wirtualizacja UAC. Stare gry piszące do Program Files/Windows faktycznie zapisują do
 * %LOCALAPPDATA%\VirtualStore\<ścieżka bez litery dysku>. true = ścieżka podlega wirtualizacji (out = folder VirtualStore) */
bool     os_virtual_store(const char *path, char *out, size_t n);
/* typowe foldery z zainstalowanymi grami (biblioteki Steam, X:\Games, Program Files\EA Games...), rozdzielone ";" (UTF-8) */
void     os_game_roots(char *out, size_t n);
bool     os_can_write(const char *path);                 /* czy można tu pisać (najbliższy istniejący folder) */                       /* wątek bieżący: najniższy priorytet, gdy działa gra */

/* losowość do TLS */
void     os_entropy(void *buf, size_t n);
#endif
