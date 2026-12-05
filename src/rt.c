/* SaveSync Retro - pamięć, napisy, formatowanie, JSON (bez biblioteki C na Windows) */
#include "rt.h"

#ifdef RT_FREESTANDING
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* ---- funkcje biblioteki C, których używa też BearSSL ---- */
void *memcpy(void *d, const void *s, size_t n) {
    unsigned char *a = (unsigned char *)d;
    const unsigned char *b = (const unsigned char *)s;
    while (n >= 4 && !(((uintptr_t)a | (uintptr_t)b) & 3)) {
        *(uint32_t *)a = *(const uint32_t *)b;
        a += 4; b += 4; n -= 4;
    }
    while (n--) *a++ = *b++;
    return d;
}

void *memmove(void *d, const void *s, size_t n) {
    unsigned char *a = (unsigned char *)d;
    const unsigned char *b = (const unsigned char *)s;
    if (a == b || !n) return d;
    if (a < b || a >= b + n) return memcpy(d, s, n);
    a += n; b += n;
    while (n--) *--a = *--b;
    return d;
}

void *memset(void *d, int c, size_t n) {
    unsigned char *a = (unsigned char *)d;
    while (n--) *a++ = (unsigned char)c;
    return d;
}

int memcmp(const void *x, const void *y, size_t n) {
    const unsigned char *a = (const unsigned char *)x, *b = (const unsigned char *)y;
    for (; n; n--, a++, b++) if (*a != *b) return *a - *b;
    return 0;
}

size_t strlen(const char *s) { const char *p = s; while (*p) p++; return (size_t)(p - s); }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
int strncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) { if (*a != *b || !*a) return (unsigned char)*a - (unsigned char)*b; }
    return 0;
}
char *strchr(const char *s, int c) { for (;; s++) { if (*s == (char)c) return (char *)s; if (!*s) return NULL; } }
char *strrchr(const char *s, int c) { const char *r = NULL; for (;; s++) { if (*s == (char)c) r = s; if (!*s) return (char *)r; } }
char *strstr(const char *h, const char *n) {
    size_t l = strlen(n);
    if (!l) return (char *)h;
    for (; *h; h++) if (*h == *n && !strncmp(h, n, l)) return (char *)h;
    return NULL;
}

/* gdy nagłówki MinGW zadeklarują te funkcje jako importowane z DLL */
void *(*_imp__memcpy)(void *, const void *, size_t) = memcpy;
void *(*_imp__memmove)(void *, const void *, size_t) = memmove;
void *(*_imp__memset)(void *, int, size_t) = memset;
int (*_imp__memcmp)(const void *, const void *, size_t) = memcmp;
size_t (*_imp__strlen)(const char *) = strlen;

static HANDLE heap(void) {
    static HANDLE h;
    if (!h) h = GetProcessHeap();
    return h;
}
void *malloc(size_t n) { return HeapAlloc(heap(), 0, n ? n : 1); }
void *calloc(size_t n, size_t m) {
    if (m && n > (size_t)-1 / m) return NULL;
    return HeapAlloc(heap(), HEAP_ZERO_MEMORY, n * m ? n * m : 1);
}
void *realloc(void *p, size_t n) { return p ? HeapReAlloc(heap(), 0, p, n ? n : 1) : malloc(n); }
void free(void *p) { if (p) HeapFree(heap(), 0, p); }

void *(*_imp__malloc)(size_t) = malloc;
void *(*_imp__calloc)(size_t, size_t) = calloc;
void *(*_imp__realloc)(void *, size_t) = realloc;
void (*_imp__free)(void *) = free;
int (*_imp__strcmp)(const char *, const char *) = strcmp;
int (*_imp__strncmp)(const char *, const char *, size_t) = strncmp;
char *(*_imp__strchr)(const char *, int) = strchr;
char *(*_imp__strrchr)(const char *, int) = strrchr;
char *(*_imp__strstr)(const char *, const char *) = strstr;
#endif

/* ---- napisy ---- */
size_t str_cpy(char *d, const char *s, size_t n) {
    size_t i = 0;
    if (!n) return 0;
    for (; s && s[i] && i + 1 < n; i++) d[i] = s[i];
    d[i] = 0;
    return i;
}

size_t str_cat(char *d, const char *s, size_t n) {
    size_t l = strlen(d);
    if (l >= n) return l;
    return l + str_cpy(d + l, s, n - l);
}

int chr_lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

int str_icmp(const char *a, const char *b) {
    while (*a && chr_lower((unsigned char)*a) == chr_lower((unsigned char)*b)) { a++; b++; }
    return chr_lower((unsigned char)*a) - chr_lower((unsigned char)*b);
}

int str_nicmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        int x = chr_lower((unsigned char)*a), y = chr_lower((unsigned char)*b);
        if (x != y || !x) return x - y;
    }
    return 0;
}

char *str_dup(const char *s) {
    size_t l = strlen(s);
    char *d = (char *)malloc(l + 1);
    if (d) memcpy(d, s, l + 1);
    return d;
}

char *str_istr(const char *h, const char *n) {
    size_t l = strlen(n);
    if (!l) return (char *)h;
    for (; *h; h++) if (!str_nicmp(h, n, l)) return (char *)h;
    return NULL;
}

bool wild_match(const char *p, const char *s) {
    const char *star = NULL, *ss = NULL;
    while (*s) {
        if (*p == '*') { star = p++; ss = s; continue; }
        if (*p == '?' || chr_lower((unsigned char)*p) == chr_lower((unsigned char)*s)) { p++; s++; continue; }
        if (star) { p = star + 1; s = ++ss; continue; }
        return false;
    }
    while (*p == '*') p++;
    return !*p;
}

uint64_t parse_u64(const char *s, const char **end, int base) {
    uint64_t v = 0;
    while (*s == ' ') s++;
    for (;; s++) {
        int d;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (base == 16 && chr_lower(*s) >= 'a' && chr_lower(*s) <= 'f') d = chr_lower(*s) - 'a' + 10;
        else break;
        v = v * (uint64_t)base + (uint64_t)d;
    }
    if (end) *end = s;
    return v;
}

long parse_int(const char *s) {
    while (*s == ' ') s++;
    bool neg = *s == '-';
    if (neg || *s == '+') s++;
    long v = (long)parse_u64(s, NULL, 10);
    return neg ? -v : v;
}

/* ---- formatowanie ---- */
typedef struct { char *o; size_t n, len; } fo_t;

static void put(fo_t *f, char c) {
    if (f->len + 1 < f->n) f->o[f->len] = c;
    f->len++;
}

static void put_num(fo_t *f, uint64_t v, bool neg, int base, int width, char padc) {
    char tmp[24];
    int i = 0;
    do { int d = (int)(v % (uint64_t)base); tmp[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= (uint64_t)base; } while (v);
    int len = i + (neg ? 1 : 0);
    if (neg && padc == '0') put(f, '-');
    for (; len < width; len++) put(f, padc);
    if (neg && padc != '0') put(f, '-');
    while (i) put(f, tmp[--i]);
}

int vfmt(char *out, size_t n, const char *s, va_list ap) {
    fo_t f = { out, n, 0 };
    for (; *s; s++) {
        if (*s != '%') { put(&f, *s); continue; }
        s++;
        char padc = ' ';
        int width = 0, longs = 0;
        bool left = false;
        if (*s == '-') { left = true; s++; }
        if (*s == '0') { padc = '0'; s++; }
        while (*s >= '0' && *s <= '9') width = width * 10 + (*s++ - '0');
        while (*s == 'l') { longs++; s++; }
        switch (*s) {
        case 's': {
            const char *t = va_arg(ap, const char *);
            if (!t) t = "(null)";
            int l = (int)strlen(t);
            if (!left) for (; l < width; l++) put(&f, ' ');
            while (*t) put(&f, *t++);
            if (left) for (; l < width; l++) put(&f, ' ');
            break;
        }
        case 'c': put(&f, (char)va_arg(ap, int)); break;
        case 'd': case 'i': {
            long long v = longs >= 2 ? va_arg(ap, long long) : longs ? (long long)va_arg(ap, long) : (long long)va_arg(ap, int);
            put_num(&f, v < 0 ? (uint64_t)(-(v + 1)) + 1 : (uint64_t)v, v < 0, 10, width, padc);
            break;
        }
        case 'u': case 'x': {
            uint64_t v = longs >= 2 ? va_arg(ap, unsigned long long) : longs ? (uint64_t)va_arg(ap, unsigned long)
                                                                                : (uint64_t)va_arg(ap, unsigned int);
            put_num(&f, v, false, *s == 'x' ? 16 : 10, width, padc);
            break;
        }
        case '%': put(&f, '%'); break;
        case 0: s--; break;
        default: put(&f, '%'); put(&f, *s);
        }
    }
    if (n) out[f.len < n ? f.len : n - 1] = 0;
    return (int)f.len;
}

int fmt(char *out, size_t n, const char *f, ...) {
    va_list ap;
    va_start(ap, f);
    int r = vfmt(out, n, f, ap);
    va_end(ap);
    return r;
}

void fmt_size(uint64_t b, char *out, size_t n) {
    if (b >= 1073741824ull) {
        uint64_t t = b * 100 / 1073741824ull;
        fmt(out, n, "%llu.%02llu GB", (unsigned long long)(t / 100), (unsigned long long)(t % 100));
    } else if (b >= 1048576ull) {
        uint64_t t = b * 10 / 1048576ull;
        fmt(out, n, "%llu.%llu MB", (unsigned long long)(t / 10), (unsigned long long)(t % 10));
    } else fmt(out, n, "%llu KB", (unsigned long long)(b == 0 ? 0 : b / 1024 ? b / 1024 : 1));   /* puste = 0 KB */
}

/* ---- bufor napisu ---- */
void sb_init(sb_t *s) { s->buf = NULL; s->len = s->cap = 0; }

void sb_addn(sb_t *s, const char *t, size_t n) {
    if (s->len + n + 1 > s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 256;
        while (nc < s->len + n + 1) nc *= 2;
        char *nb = (char *)realloc(s->buf, nc);
        if (!nb) return;
        s->buf = nb;
        s->cap = nc;
    }
    memcpy(s->buf + s->len, t, n);
    s->len += n;
    s->buf[s->len] = 0;
}

void sb_add(sb_t *s, const char *t) { sb_addn(s, t, strlen(t)); }

void sb_printf(sb_t *s, const char *f, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, f);
    int n = vfmt(tmp, sizeof tmp, f, ap);
    va_end(ap);
    if (n < (int)sizeof tmp) { sb_addn(s, tmp, (size_t)n); return; }
    char *big = (char *)malloc((size_t)n + 1);
    if (!big) return;
    va_start(ap, f);
    vfmt(big, (size_t)n + 1, f, ap);
    va_end(ap);
    sb_addn(s, big, (size_t)n);
    free(big);
}

void sb_json_str(sb_t *s, const char *t) {
    sb_add(s, "\"");
    for (; *t; t++) {
        unsigned char c = (unsigned char)*t;
        if (c == '"' || c == '\\') { char e[2] = { '\\', (char)c }; sb_addn(s, e, 2); }
        else if (c == '\n') sb_add(s, "\\n");
        else if (c == '\r') sb_add(s, "\\r");
        else if (c == '\t') sb_add(s, "\\t");
        else if (c < 0x20) sb_printf(s, "\\u%04x", c);
        else sb_addn(s, (const char *)&c, 1);
    }
    sb_add(s, "\"");
}

void sb_free(sb_t *s) { free(s->buf); sb_init(s); }

/* ---- JSON ---- */
static const char *ws(const char *p) { while (p && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; return p; }

static const char *skip_str(const char *p) {
    if (*p != '"') return NULL;
    for (p++; *p; p++) {
        if (*p == '\\') { if (!*++p) return NULL; }
        else if (*p == '"') return p + 1;
    }
    return NULL;
}

static const char *skip_val(const char *p) {
    p = ws(p);
    if (!p || !*p) return NULL;
    if (*p == '"') return skip_str(p);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        for (; *p; p++) {
            if (*p == '"') { p = skip_str(p); if (!p) return NULL; p--; continue; }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') { if (--depth == 0) return p + 1; }
        }
        return NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r') p++;
    return p;
}

const char *json_get(const char *obj, const char *key) {
    const char *p = ws(obj);
    if (!p || *p != '{') return NULL;
    size_t kl = strlen(key);
    p++;
    for (;;) {
        p = ws(p);
        if (!p || *p != '"') return NULL;
        const char *k = p + 1, *ke = skip_str(p);
        if (!ke) return NULL;
        p = ws(ke);
        if (*p != ':') return NULL;
        p = ws(p + 1);
        if ((size_t)(ke - 1 - k) == kl && !memcmp(k, key, kl)) return p;
        p = skip_val(p);
        if (!p) return NULL;
        p = ws(p);
        if (*p == ',') { p++; continue; }
        return NULL;
    }
}

static void put_utf8(char *o, size_t *i, size_t n, unsigned cp) {
    char t[4];
    int l;
    if (cp < 0x80) { t[0] = (char)cp; l = 1; }
    else if (cp < 0x800) { t[0] = (char)(0xC0 | (cp >> 6)); t[1] = (char)(0x80 | (cp & 63)); l = 2; }
    else if (cp < 0x10000) { t[0] = (char)(0xE0 | (cp >> 12)); t[1] = (char)(0x80 | ((cp >> 6) & 63)); t[2] = (char)(0x80 | (cp & 63)); l = 3; }
    else { t[0] = (char)(0xF0 | (cp >> 18)); t[1] = (char)(0x80 | ((cp >> 12) & 63)); t[2] = (char)(0x80 | ((cp >> 6) & 63)); t[3] = (char)(0x80 | (cp & 63)); l = 4; }
    for (int k = 0; k < l; k++) { if (*i + 1 < n) o[*i] = t[k]; (*i)++; }
}

int json_str(const char *v, char *out, size_t n) {
    if (!n) return -1;
    out[0] = 0;
    v = ws(v);
    if (!v || *v != '"') return -1;
    size_t i = 0;
    for (v++; *v && *v != '"'; v++) {
        if (*v == '\\') {
            v++;
            switch (*v) {
            case 'n': put_utf8(out, &i, n, '\n'); break;
            case 'r': put_utf8(out, &i, n, '\r'); break;
            case 't': put_utf8(out, &i, n, '\t'); break;
            case 'b': case 'f': break;
            case 'u': {
                const char *e;
                char hx[5];
                str_cpy(hx, v + 1, 5);
                unsigned cp = (unsigned)parse_u64(hx, &e, 16);
                v += 4;
                if (cp >= 0xD800 && cp < 0xDC00 && v[1] == '\\' && v[2] == 'u') {
                    str_cpy(hx, v + 3, 5);
                    unsigned lo = (unsigned)parse_u64(hx, &e, 16);
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    v += 6;
                }
                put_utf8(out, &i, n, cp);
                break;
            }
            case 0: v--; break;
            default: put_utf8(out, &i, n, (unsigned char)*v);
            }
        } else { if (i + 1 < n) out[i] = *v; i++; }
    }
    out[i < n ? i : n - 1] = 0;
    return 0;
}

long long json_int(const char *v, long long def) {
    v = ws(v);
    if (!v) return def;
    if (*v == '"') v++;
    if (*v == '-') return -(long long)parse_u64(v + 1, NULL, 10);
    if (*v < '0' || *v > '9') return def;
    return (long long)parse_u64(v, NULL, 10);
}

bool json_bool(const char *v) { v = ws(v); return v && !strncmp(v, "true", 4); }

const char *json_arr_first(const char *arr) {
    const char *p = ws(arr);
    if (!p || *p != '[') return NULL;
    p = ws(p + 1);
    return (*p && *p != ']') ? p : NULL;
}

const char *json_arr_next(const char *v) {
    const char *p = skip_val(v);
    if (!p) return NULL;
    p = ws(p);
    if (*p != ',') return NULL;
    return ws(p + 1);
}

/* ---- różne ---- */
uint64_t fnv1a(uint64_t h, const void *p, size_t n) {
    const unsigned char *b = (const unsigned char *)p;
    if (!h) h = 1469598103934665603ull;
    while (n--) { h ^= *b++; h *= 1099511628211ull; }
    return h;
}

void url_encode(const char *s, char *out, size_t n) {
    static const char hx[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; *s && o + 4 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
            out[o++] = (char)c;
        else { out[o++] = '%'; out[o++] = hx[c >> 4]; out[o++] = hx[c & 15]; }
    }
    if (n) out[o < n ? o : n - 1] = 0;
}

int64_t days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

int64_t iso_to_unix(const char *iso) {
    const char *p = iso;
    int v[6] = { 0 };
    for (int i = 0; i < 6; i++) {
        v[i] = (int)parse_u64(p, &p, 10);
        if (!*p) break;
        p++;
    }
    if (!v[0]) return 0;
    return days_from_civil(v[0], v[1], v[2]) * 86400 + v[3] * 3600 + v[4] * 60 + v[5];
}
