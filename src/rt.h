/* SaveSync Retro - minimalne środowisko uruchomieniowe.
 * Na Windows (95 - Vista) program nie używa biblioteki C (msvcrt.dll nie ma na czystym Windows 95):
 * pamięć, napisy i formatowanie są tutaj. Na Linuksie (testy) używana jest zwykła biblioteka C.
 */
#ifndef RT_H
#define RT_H

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdbool.h>

#ifdef _WIN32
#define RT_FREESTANDING 1
void  *memcpy(void *d, const void *s, size_t n);
void  *memmove(void *d, const void *s, size_t n);
void  *memset(void *d, int c, size_t n);
int    memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int    strcmp(const char *a, const char *b);
int    strncmp(const char *a, const char *b, size_t n);
char  *strchr(const char *s, int c);
char  *strrchr(const char *s, int c);
char  *strstr(const char *h, const char *n);
void  *malloc(size_t n);
void  *calloc(size_t n, size_t m);
void  *realloc(void *p, size_t n);
void   free(void *p);
#else
#include <string.h>
#include <stdlib.h>
#endif

/* napisy */
size_t str_cpy(char *d, const char *s, size_t n);            /* zawsze kończy \0; zwraca długość */
size_t str_cat(char *d, const char *s, size_t n);
int    str_icmp(const char *a, const char *b);                /* bez rozróżniania wielkości liter (ASCII) */
int    str_nicmp(const char *a, const char *b, size_t n);
char  *str_dup(const char *s);
char  *str_istr(const char *h, const char *n);
int    chr_lower(int c);
bool   wild_match(const char *pat, const char *s);            /* * i ?, bez wielkości liter */
uint64_t parse_u64(const char *s, const char **end, int base);
long   parse_int(const char *s);

/* formatowanie: %s %c %d %i %u %ld %lu %lld %llu %x %llx %%, szerokość i 0 (np. %02d) */
int fmt(char *out, size_t n, const char *f, ...);
int vfmt(char *out, size_t n, const char *f, va_list ap);
void fmt_size(uint64_t b, char *out, size_t n);               /* "12.3 MB" bez liczb zmiennoprzecinkowych */

/* bufor napisu */
typedef struct { char *buf; size_t len, cap; } sb_t;
void sb_init(sb_t *s);
void sb_add(sb_t *s, const char *t);
void sb_addn(sb_t *s, const char *t, size_t n);
void sb_printf(sb_t *s, const char *f, ...);
void sb_json_str(sb_t *s, const char *t);                     /* "..." z ucieczkami */
void sb_free(sb_t *s);

/* JSON (wystarczający do odpowiedzi Google) */
const char *json_get(const char *obj, const char *key);       /* wskaźnik na wartość albo NULL */
int  json_str(const char *v, char *out, size_t n);            /* 0 = ok */
long long json_int(const char *v, long long def);
bool json_bool(const char *v);
const char *json_arr_first(const char *arr);
const char *json_arr_next(const char *v);

/* skróty */
uint64_t fnv1a(uint64_t h, const void *p, size_t n);
void url_encode(const char *s, char *out, size_t n);
int64_t days_from_civil(int y, int m, int d);                 /* dni od 1970-01-01 */
int64_t iso_to_unix(const char *iso);                         /* "2026-11-29T07:15:00.123Z" */

#endif
