/* SaveSync Retro - warstwa systemu dla Windows 95 / 98 / ME / 2000 / XP / Vista.
 * Tylko funkcje dostępne w Windows 95 (wersje "A"); nowsze wczytywane dynamicznie.
 * Program wewnętrznie używa UTF-8; tutaj ścieżki są zamieniane na stronę kodową systemu (ANSI). */
#ifdef _WIN32
#include "os.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock.h>
#include "bearssl_hash.h"

/* ---- czas ---- */
static int64_t ft_unix(const FILETIME *ft) {
    uint64_t v = ((uint64_t)ft->dwHighDateTime << 32) | ft->dwLowDateTime;
    if (v < 116444736000000000ull) return 0;
    return (int64_t)((v - 116444736000000000ull) / 10000000ull);
}

int64_t os_now(void) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ft_unix(&ft);
}

void os_time_text(int64_t t, char *out, size_t n) {
    uint64_t v = (uint64_t)t * 10000000ull + 116444736000000000ull;
    FILETIME ft, lft;
    SYSTEMTIME st;
    ft.dwLowDateTime = (DWORD)v;
    ft.dwHighDateTime = (DWORD)(v >> 32);
    if (!FileTimeToLocalFileTime(&ft, &lft) || !FileTimeToSystemTime(&lft, &st)) { str_cpy(out, "?", n); return; }
    fmt(out, n, "%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
}

uint32_t os_ticks(void) { return GetTickCount(); }
void os_sleep(int ms) { Sleep((DWORD)ms); }

/* ---- pliki ---- */
#define A(u, a) char a[PATHMAX]; os_from_utf8((u), a, sizeof a)

os_file os_open_read(const char *pu) {
    A(pu, p);
    HANDLE h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    return h == INVALID_HANDLE_VALUE ? NULL : (os_file)h;
}

os_file os_create(const char *pu) {
    A(pu, p);
    HANDLE h = CreateFileA(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    return h == INVALID_HANDLE_VALUE ? NULL : (os_file)h;
}

int os_read(os_file f, void *b, uint32_t n) {
    DWORD rd = 0;
    return ReadFile((HANDLE)f, b, n, &rd, NULL) ? (int)rd : -1;
}

int os_write(os_file f, const void *b, uint32_t n) {
    DWORD wr = 0;
    return (WriteFile((HANDLE)f, b, n, &wr, NULL) && wr == n) ? (int)wr : -1;
}

int os_seek(os_file f, uint64_t off) {
    LONG hi = (LONG)(off >> 32);
    DWORD r = SetFilePointer((HANDLE)f, (LONG)(DWORD)off, &hi, FILE_BEGIN);
    return (r == 0xFFFFFFFF && GetLastError() != NO_ERROR) ? -1 : 0;
}

uint64_t os_fsize(os_file f) {
    DWORD hi = 0, lo = GetFileSize((HANDLE)f, &hi);
    if (lo == 0xFFFFFFFF && GetLastError() != NO_ERROR) return 0;
    return ((uint64_t)hi << 32) | lo;
}

void os_close(os_file f) { if (f) CloseHandle((HANDLE)f); }

bool os_is_dir(const char *pu) {
    A(pu, p);
    DWORD a = GetFileAttributesA(p);
    return a != 0xFFFFFFFF && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool os_exists(const char *pu) { A(pu, p); return GetFileAttributesA(p) != 0xFFFFFFFF; }

static bool dir_a(const char *a) {
    DWORD x = GetFileAttributesA(a);
    return x != 0xFFFFFFFF && (x & FILE_ATTRIBUTE_DIRECTORY);
}

int os_mkdirs(const char *pu) {
    char t[PATHMAX];
    os_from_utf8(pu, t, sizeof t);
    char *c = t;
    if (c[0] && c[1] == ':') c += 2;                               /* C: */
    else if (c[0] == '\\' && c[1] == '\\') {                       /* \\serwer\udział */
        c += 2;
        for (int k = 0; k < 2 && *c; c++) if (*c == '\\') k++;
    }
    for (; *c; c++)
        if ((*c == '\\' || *c == '/') && c > t && c[-1] != ':') {
            char s = *c;
            *c = 0;
            if (t[0] && !dir_a(t)) CreateDirectoryA(t, NULL);
            *c = s;
        }
    if (!dir_a(t) && !CreateDirectoryA(t, NULL)) return -1;
    return 0;
}

int os_remove(const char *pu) {
    A(pu, p);
    DWORD a = GetFileAttributesA(p);
    if (a == 0xFFFFFFFF) return 0;
    if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesA(p, a & ~FILE_ATTRIBUTE_READONLY);
    if (a & FILE_ATTRIBUTE_DIRECTORY) return RemoveDirectoryA(p) ? 0 : -1;
    return DeleteFileA(p) ? 0 : -1;
}

int os_rename(const char *au, const char *bu) {      /* MoveFileEx nie ma w 9x */
    A(au, a);
    A(bu, b);
    return MoveFileA(a, b) ? 0 : -1;
}

uint64_t os_disk_free(const char *p) {
    char root[PATHMAX];
    os_from_utf8(p, root, sizeof root);
    typedef BOOL (WINAPI *fn_t)(LPCSTR, PULARGE_INTEGER, PULARGE_INTEGER, PULARGE_INTEGER);
    fn_t fn = (fn_t)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetDiskFreeSpaceExA");   /* 95 OSR2+ */
    if (fn) {
        ULARGE_INTEGER fr, tot, all;
        if (fn(root, &fr, &tot, &all)) return fr.QuadPart;
    }
    if (root[0] && root[1] == ':') { root[2] = '\\'; root[3] = 0; }
    DWORD spc, bps, nfree, ntot;
    if (GetDiskFreeSpaceA(root, &spc, &bps, &nfree, &ntot)) return (uint64_t)spc * bps * nfree;
    return (uint64_t)-1;
}

int os_list(const char *dir, os_dir_cb cb, void *ctx) {
    char patu[PATHMAX], pat[PATHMAX];
    path_join(patu, sizeof patu, dir, "*");
    os_from_utf8(patu, pat, sizeof pat);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return -1;
    int r = 0;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        if (fd.dwFileAttributes & 0x400) continue;                 /* dowiązanie/junction (2000+) */
        os_dirent e;
        os_to_utf8(fd.cFileName, e.name, sizeof e.name);
        e.dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e.size = e.dir ? 0 : (((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow);
        e.mtime = ft_unix(&fd.ftLastWriteTime);
        if ((r = cb(ctx, dir, &e))) break;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return r;
}

/* ---- strona kodowa systemu <-> UTF-8 (CP_UTF8 nie ma w czystym Windows 95 - konwersja własna) ---- */
void os_to_utf8(const char *s, char *out, size_t n) {
    int wl = MultiByteToWideChar(CP_ACP, 0, s, -1, NULL, 0);
    WCHAR *w = wl > 0 ? (WCHAR *)malloc(sizeof(WCHAR) * (size_t)wl) : NULL;
    size_t o = 0;
    if (w && MultiByteToWideChar(CP_ACP, 0, s, -1, w, wl)) {
        for (int i = 0; w[i] && o + 4 < n; i++) {
            unsigned c = w[i];
            if (c >= 0xD800 && c < 0xDC00 && w[i + 1] >= 0xDC00 && w[i + 1] < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (w[i + 1] - 0xDC00);
                i++;
            }
            if (c < 0x80) out[o++] = (char)c;
            else if (c < 0x800) { out[o++] = (char)(0xC0 | (c >> 6)); out[o++] = (char)(0x80 | (c & 63)); }
            else if (c < 0x10000) { out[o++] = (char)(0xE0 | (c >> 12)); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
            else { out[o++] = (char)(0xF0 | (c >> 18)); out[o++] = (char)(0x80 | ((c >> 12) & 63)); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
        }
    } else o = str_cpy(out, s, n);
    free(w);
    if (n) out[o < n ? o : n - 1] = 0;
}

void os_from_utf8(const char *s, char *out, size_t n) {
    size_t l = strlen(s);
    WCHAR *w = (WCHAR *)malloc(sizeof(WCHAR) * (l + 1));
    if (!w) { str_cpy(out, s, n); return; }
    size_t k = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        unsigned c = *p++;
        int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= (0x3F >> more);
        for (; more && (*p & 0xC0) == 0x80; more--) c = (c << 6) | (*p++ & 63);
        if (c >= 0x10000) { c -= 0x10000; w[k++] = (WCHAR)(0xD800 + (c >> 10)); w[k++] = (WCHAR)(0xDC00 + (c & 1023)); }
        else w[k++] = (WCHAR)c;
        if (k >= l) break;
    }
    w[k] = 0;
    if (!WideCharToMultiByte(CP_ACP, 0, w, -1, out, (int)n, "_", NULL)) str_cpy(out, s, n);
    free(w);
}

/* ---- wątki ---- */
os_lock os_lock_new(void) {
    CRITICAL_SECTION *c = (CRITICAL_SECTION *)malloc(sizeof *c);
    if (c) InitializeCriticalSection(c);
    return c;
}
void os_lock_on(os_lock l) { EnterCriticalSection((CRITICAL_SECTION *)l); }
void os_lock_off(os_lock l) { LeaveCriticalSection((CRITICAL_SECTION *)l); }
os_event os_event_new(void) { return CreateEventA(NULL, FALSE, FALSE, NULL); }
void os_event_set(os_event e) { SetEvent((HANDLE)e); }
bool os_event_wait(os_event e, int ms) { return WaitForSingleObject((HANDLE)e, (DWORD)ms) == WAIT_OBJECT_0; }

typedef struct { void (*fn)(void *); void *arg; } th_t;
static DWORD WINAPI th_main(LPVOID p) { th_t t = *(th_t *)p; free(p); t.fn(t.arg); return 0; }
int os_thread(void (*fn)(void *), void *arg) {
    th_t *t = (th_t *)malloc(sizeof *t);
    if (!t) return -1;
    t->fn = fn;
    t->arg = arg;
    DWORD tid;                                                     /* Windows 9x wymaga niepustego wskaźnika */
    HANDLE h = CreateThread(NULL, 256 * 1024, th_main, t, 0, &tid);
    if (!h) { free(t); return -1; }
    CloseHandle(h);
    return 0;
}

/* ---- sieć: Winsock 1.1 (wsock32.dll jest w każdym Windows 95) ---- */
int os_net_init(void) {
    WSADATA w;
    return WSAStartup(MAKEWORD(1, 1), &w) ? -1 : 0;
}

static bool wait_sock(SOCKET s, bool wr, int ms) {
    fd_set fs, es;
    FD_ZERO(&fs);
    FD_ZERO(&es);
    FD_SET(s, &fs);
    FD_SET(s, &es);
    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    int r = select(0, wr ? NULL : &fs, wr ? &fs : NULL, &es, &tv);
    return r > 0 && FD_ISSET(s, &fs);
}

os_sock os_connect(const char *host, int port, int timeout_ms) {
    struct hostent *he = gethostbyname(host);
    if (!he || he->h_addrtype != AF_INET) return -1;
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((u_short)port);
    memcpy(&a.sin_addr, he->h_addr_list[0], 4);
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    int r = connect(s, (struct sockaddr *)&a, sizeof a);
    if (r == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) r = wait_sock(s, true, timeout_ms) ? 0 : -1;
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
    if (r) { closesocket(s); return -1; }
    return (os_sock)s;
}

int os_send(os_sock s, const void *b, int n, int timeout_ms) {
    if (!wait_sock((SOCKET)s, true, timeout_ms)) return -1;
    int w = send((SOCKET)s, (const char *)b, n, 0);
    return w == SOCKET_ERROR ? -1 : w;
}

int os_recv(os_sock s, void *b, int n, int timeout_ms) {
    if (!wait_sock((SOCKET)s, false, timeout_ms)) return -1;
    int r = recv((SOCKET)s, (char *)b, n, 0);
    return r == SOCKET_ERROR ? -1 : r;
}

void os_closesock(os_sock s) { if (s != -1) closesocket((SOCKET)s); }

/* ---- token: CryptProtectData (crypt32.dll jest od Windows 2000) ---- */
typedef struct { DWORD cbData; BYTE *pbData; } blob_t;
typedef BOOL (WINAPI *prot_t)(blob_t *, LPCWSTR, blob_t *, void *, void *, DWORD, blob_t *);

static FARPROC crypt_fn(const char *name) {
    static HMODULE m;
    if (!m) m = LoadLibraryA("crypt32.dll");
    return m ? GetProcAddress(m, name) : NULL;
}

int os_protect(const char *plain, char *hex, size_t n) {
    prot_t fn = (prot_t)(void *)crypt_fn("CryptProtectData");
    if (!fn) return -1;
    blob_t in = { (DWORD)strlen(plain), (BYTE *)plain }, out = { 0, NULL };
    if (!fn(&in, NULL, NULL, NULL, NULL, 1 /* UI_FORBIDDEN */, &out)) return -1;
    static const char hx[] = "0123456789abcdef";
    size_t o = 0;
    for (DWORD i = 0; i < out.cbData && o + 2 < n; i++) { hex[o++] = hx[out.pbData[i] >> 4]; hex[o++] = hx[out.pbData[i] & 15]; }
    hex[o] = 0;
    LocalFree(out.pbData);
    return o / 2 == out.cbData ? 0 : -1;
}

int os_unprotect(const char *hex, char *plain, size_t n) {
    prot_t fn = (prot_t)(void *)crypt_fn("CryptUnprotectData");
    if (!fn) return -1;
    size_t l = strlen(hex) / 2;
    BYTE *bin = (BYTE *)malloc(l + 1);
    if (!bin) return -1;
    for (size_t i = 0; i < l; i++) {
        char t[3] = { hex[2 * i], hex[2 * i + 1], 0 };
        bin[i] = (BYTE)parse_u64(t, NULL, 16);
    }
    blob_t in = { (DWORD)l, bin }, out = { 0, NULL };
    int r = -1;
    if (fn(&in, NULL, NULL, NULL, NULL, 1, &out)) {
        size_t k = out.cbData < n - 1 ? out.cbData : n - 1;
        memcpy(plain, out.pbData, k);
        plain[k] = 0;
        LocalFree(out.pbData);
        r = 0;
    }
    free(bin);
    return r;
}

void os_exe_dir(char *out, size_t n) {
    char a[PATHMAX];
    DWORD l = GetModuleFileNameA(NULL, a, sizeof a);
    if (!l || l >= sizeof a) a[0] = 0;
    char *s = strrchr(a, '\\');
    if (s) *s = 0;
    os_to_utf8(a, out, n);
}

bool os_shell_folder(const char *name, char *out, size_t n) {
    HKEY k;
    char a[PATHMAX];
    DWORD sz = sizeof a, type = 0;
    bool ok = false;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders", 0,
                      KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExA(k, name, NULL, &type, (BYTE *)a, &sz) == ERROR_SUCCESS && type == REG_SZ && a[0]) {
            a[sizeof a - 1] = 0;
            os_to_utf8(a, out, n);
            ok = true;
        }
        RegCloseKey(k);
    }
    return ok;
}

void os_autostart(bool on, bool minimized) {
    HKEY k;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS)
        return;
    if (on) {
        char exe[PATHMAX], v[PATHMAX + 32];
        GetModuleFileNameA(NULL, exe, sizeof exe);
        fmt(v, sizeof v, "\"%s\"%s", exe, minimized ? " /minimized" : "");
        RegSetValueExA(k, "SaveSyncRetro", 0, REG_SZ, (const BYTE *)v, (DWORD)strlen(v) + 1);
    } else RegDeleteValueA(k, "SaveSyncRetro");
    RegCloseKey(k);
}

/* ---- procesy: Toolhelp32 (Windows 95/98/ME/2000/XP/Vista; nie ma go w NT4) ---- */
typedef struct {
    DWORD dwSize, cntUsage, th32ProcessID;
    ULONG_PTR th32DefaultHeapID;
    DWORD th32ModuleID, cntThreads, th32ParentProcessID;
    LONG pcPriClassBase;
    DWORD dwFlags;
    CHAR szExeFile[MAX_PATH];
} pe32_t;
typedef HANDLE (WINAPI *snap_t)(DWORD, DWORD);
typedef BOOL (WINAPI *pnext_t)(HANDLE, pe32_t *);
typedef BOOL (WINAPI *qfpin_t)(HANDLE, DWORD, LPSTR, PDWORD);
typedef DWORD (WINAPI *gmfn_t)(HANDLE, HMODULE, LPSTR, DWORD);

/* pełna ścieżka exe w Windows 2000/XP/Vista (w 9x jest już w szExeFile) */
static bool full_exe_path(DWORD pid, char *out, DWORD n) {
    static qfpin_t qf;
    static gmfn_t gm;
    static int init;
    if (!init) {
        init = 1;
        qf = (qfpin_t)(void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "QueryFullProcessImageNameA");   /* Vista */
        HMODULE ps = LoadLibraryA("psapi.dll");                                                               /* 2000/XP */
        if (ps) gm = (gmfn_t)(void *)GetProcAddress(ps, "GetModuleFileNameExA");
    }
    HANDLE h = OpenProcess(qf ? 0x1000 /* QUERY_LIMITED_INFORMATION */ : (PROCESS_QUERY_INFORMATION | PROCESS_VM_READ), FALSE, pid);
    if (!h) return false;
    bool ok = false;
    DWORD len = n;
    if (qf && qf(h, 0, out, &len)) ok = true;
    else if (gm && gm(h, NULL, out, n)) ok = true;
    CloseHandle(h);
    return ok;
}

int os_processes(os_proc_cb cb, void *ctx) {
    HMODULE k = GetModuleHandleA("kernel32.dll");
    snap_t snap = (snap_t)(void *)GetProcAddress(k, "CreateToolhelp32Snapshot");
    pnext_t first = (pnext_t)(void *)GetProcAddress(k, "Process32First");
    pnext_t next = (pnext_t)(void *)GetProcAddress(k, "Process32Next");
    if (!snap || !first || !next) return -1;
    HANDLE s = snap(2 /* TH32CS_SNAPPROCESS */, 0);
    if (s == INVALID_HANDLE_VALUE) return -1;
    pe32_t pe;
    memset(&pe, 0, sizeof pe);
    pe.dwSize = sizeof pe;
    for (BOOL ok = first(s, &pe); ok; ok = next(s, &pe)) {
        char a[MAX_PATH], u[PATHMAX];
        if (strchr(pe.szExeFile, '\\')) str_cpy(a, pe.szExeFile, sizeof a);            /* Windows 9x */
        else if (!full_exe_path(pe.th32ProcessID, a, sizeof a)) continue;
        os_to_utf8(a, u, sizeof u);
        if (cb(ctx, pe.th32ProcessID, u)) break;
    }
    CloseHandle(s);
    return 0;
}

void os_low_priority(bool low) { SetThreadPriority(GetCurrentThread(), low ? THREAD_PRIORITY_IDLE : THREAD_PRIORITY_BELOW_NORMAL); }

/* ---- wirtualizacja UAC (Vista i nowsze) ---- */
static bool reg_hklm(const char *key, const char *name, char *out, DWORD n) {
    HKEY k;
    DWORD type = 0, sz = n;
    bool ok = false;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, key, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        ok = RegQueryValueExA(k, name, NULL, &type, (BYTE *)out, &sz) == ERROR_SUCCESS && type == REG_SZ && out[0];
        RegCloseKey(k);
    }
    return ok;
}

bool os_virtual_store(const char *path, char *out, size_t n) {
    static int vista = -1;
    if (vista < 0) vista = (LOBYTE(LOWORD(GetVersion())) >= 6) && !(GetVersion() & 0x80000000);
    if (!vista) return false;
    /* chronione foldery dysku systemowego: Program Files (oba) i Windows */
    char prot[5][MAX_PATH], u[PATHMAX];
    int np = 0;
    if (reg_hklm("SOFTWARE\\Microsoft\\Windows\\CurrentVersion", "ProgramFilesDir", prot[np], MAX_PATH)) np++;
    if (reg_hklm("SOFTWARE\\Microsoft\\Windows\\CurrentVersion", "ProgramFilesDir (x86)", prot[np], MAX_PATH)) np++;
    if (GetWindowsDirectoryA(prot[np], MAX_PATH)) {
        char drv = prot[np][0];
        np++;
        fmt(prot[np++], MAX_PATH, "%c:\\Program Files", drv);          /* 32-bitowy program widzi z rejestru tylko (x86) */
        fmt(prot[np++], MAX_PATH, "%c:\\Program Files (x86)", drv);
    }
    bool hit = false;
    for (int i = 0; i < np && !hit; i++) {
        os_to_utf8(prot[i], u, sizeof u);
        hit = path_inside(path, u) || !str_icmp(path, u);
    }
    if (!hit || !path[0] || path[1] != ':') return false;
    char la[PATHMAX];
    if (!os_shell_folder("Local AppData", la, sizeof la)) return false;
    char vs[PATHMAX];
    path_join(vs, sizeof vs, la, "VirtualStore");
    path_join(out, n, vs, path + 3);                   /* "C:\Program Files\Gra" -> ...\VirtualStore\Program Files\Gra */
    return true;
}

/* ---- foldery z grami (wykrywanie uruchomionej gry) ---- */
static bool reg_str(HKEY root, const char *key, const char *name, char *out, DWORD n) {
    HKEY k;
    DWORD type = 0, sz = n;
    bool ok = false;
    if (RegOpenKeyExA(root, key, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        ok = RegQueryValueExA(k, name, NULL, &type, (BYTE *)out, &sz) == ERROR_SUCCESS && type == REG_SZ && out[0];
        RegCloseKey(k);
    }
    return ok;
}

static void root_add(char *out, size_t n, const char *base, const char *sub) {     /* base i sub w UTF-8 */
    char p[PATHMAX];
    if (sub) path_join(p, sizeof p, base, sub); else str_cpy(p, base, sizeof p);
    for (char *c = p; *c; c++) if (*c == '/') *c = '\\';
    size_t l = strlen(p);
    while (l > 3 && p[l - 1] == '\\') p[--l] = 0;
    if (!os_is_dir(p)) return;
    for (const char *q = out; *q; ) {                                   /* bez powtórzeń */
        const char *e = strchr(q, ';');
        size_t ql = e ? (size_t)(e - q) : strlen(q);
        if (ql == l && !str_nicmp(q, p, l)) return;
        q += ql + (e ? 1 : 0);
    }
    size_t ol = strlen(out);
    if (ol + l + 2 >= n) return;
    if (ol) out[ol++] = ';';
    memcpy(out + ol, p, l + 1);
}

static void steam_roots(char *out, size_t n, const char *steam) {              /* steam w UTF-8 */
    root_add(out, n, steam, "steamapps\\common");
    char vdf[PATHMAX];
    path_join(vdf, sizeof vdf, steam, "steamapps\\libraryfolders.vdf");
    size_t len;
    char *t = read_file(vdf, &len);
    if (!t) return;
    /* stary format: "1" "D:\\Gry\\Steam", nowy: "path" "D:\\SteamLibrary" - bierzemy każdą wartość "X:\\..." */
    for (char *q = t; (q = strchr(q, '"')) != NULL; ) {
        char *e = strchr(q + 1, '"');
        if (!e) break;
        if (e - q > 4 && q[2] == ':' && q[3] == '\\') {
            char lib[PATHMAX];
            size_t o = 0;
            for (char *c = q + 1; c < e && o + 1 < sizeof lib; c++) {
                if (c[0] == '\\' && c[1] == '\\') c++;
                lib[o++] = *c;
            }
            lib[o] = 0;
            root_add(out, n, lib, "steamapps\\common");
        }
        q = e + 1;
    }
    free(t);
}

void os_game_roots(char *out, size_t n) {
    out[0] = 0;
    char a[MAX_PATH], u[PATHMAX];
    /* Steam (32-bitowy program na 64-bitowym systemie i tak czyta z WOW6432Node) */
    if (reg_str(HKEY_LOCAL_MACHINE, "SOFTWARE\\Valve\\Steam", "InstallPath", a, sizeof a)) { os_to_utf8(a, u, sizeof u); steam_roots(out, n, u); }
    if (reg_str(HKEY_CURRENT_USER, "Software\\Valve\\Steam", "SteamPath", a, sizeof a)) { os_to_utf8(a, u, sizeof u); steam_roots(out, n, u); }
    /* typowe foldery na dyskach stałych */
    DWORD mask = GetLogicalDrives();
    for (int d = 2; d < 26; d++) {
        if (!(mask & (1u << d))) continue;
        char root[4] = { (char)('A' + d), ':', '\\', 0 };
        if (GetDriveTypeA(root) != DRIVE_FIXED) continue;
        static const char *const SUBS[] = { "Games", "GOG Games", "SteamLibrary\\steamapps\\common" };
        for (size_t s = 0; s < sizeof SUBS / sizeof SUBS[0]; s++) root_add(out, n, root, SUBS[s]);
    }
    /* Program Files: foldery wydawców i launcherów */
    char pf[2][MAX_PATH];
    int np = 0;
    if (reg_str(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion", "ProgramFilesDir", pf[np], MAX_PATH)) np++;
    if (reg_str(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion", "ProgramFilesDir (x86)", pf[np], MAX_PATH)) np++;
    static const char *const PF_SUBS[] = {
        "EA Games", "Electronic Arts", "Origin Games", "Rockstar Games", "GOG Galaxy\\Games", "GOG.com",
        "Ubisoft\\Ubisoft Game Launcher\\games",
    };
    for (int i = 0; i < np; i++) {
        os_to_utf8(pf[i], u, sizeof u);
        for (size_t s = 0; s < sizeof PF_SUBS / sizeof PF_SUBS[0]; s++) root_add(out, n, u, PF_SUBS[s]);
    }
}

/* ---- losowość: CryptoAPI, jeśli jest, plus liczniki i stan systemu, przepuszczone przez SHA-256 ---- */
void os_entropy(void *buf, size_t n) {
    br_sha256_context h;
    br_sha256_init(&h);
    unsigned char rnd[64];
    memset(rnd, 0, sizeof rnd);
    HMODULE adv = LoadLibraryA("advapi32.dll");
    if (adv) {
        typedef BOOL (WINAPI *acq_t)(ULONG_PTR *, LPCSTR, LPCSTR, DWORD, DWORD);
        typedef BOOL (WINAPI *gen_t)(ULONG_PTR, DWORD, BYTE *);
        typedef BOOL (WINAPI *rel_t)(ULONG_PTR, DWORD);
        acq_t acq = (acq_t)(void *)GetProcAddress(adv, "CryptAcquireContextA");
        gen_t gen = (gen_t)(void *)GetProcAddress(adv, "CryptGenRandom");
        rel_t rel = (rel_t)(void *)GetProcAddress(adv, "CryptReleaseContext");
        ULONG_PTR prov;
        if (acq && gen && rel && acq(&prov, NULL, NULL, 1 /* PROV_RSA_FULL */, 0xF0000000 /* VERIFYCONTEXT */)) {
            gen(prov, sizeof rnd, rnd);
            rel(prov, 0);
        }
    }
    br_sha256_update(&h, rnd, sizeof rnd);
    for (int round = 0; round < 64; round++) {
        struct {
            LARGE_INTEGER pc;
            DWORD tick, pid, tid;
            FILETIME ft;
            POINT pt;
            MEMORYSTATUS ms;
        } s;
        memset(&s, 0, sizeof s);
        QueryPerformanceCounter(&s.pc);
        s.tick = GetTickCount();
        s.pid = GetCurrentProcessId();
        s.tid = GetCurrentThreadId();
        GetSystemTimeAsFileTime(&s.ft);
        GetCursorPos(&s.pt);
        s.ms.dwLength = sizeof s.ms;
        GlobalMemoryStatus(&s.ms);
        br_sha256_update(&h, &s, sizeof s);
        for (volatile int k = 0; k < (round & 7) * 100; k++) { }   /* drgania czasu wykonania */
    }
    unsigned char out[32];
    for (size_t o = 0; o < n; o += 32) {
        br_sha256_context c = h;
        br_sha256_update(&c, &o, sizeof o);
        br_sha256_out(&c, out);
        size_t k = n - o < 32 ? n - o : 32;
        memcpy((char *)buf + o, out, k);
    }
}
#endif
