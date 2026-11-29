// Windows implementation of platform.h
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <shellapi.h>
#include <wincrypt.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "platform.h"

// ---------------------------------------------------------------------------
// String helpers
// ---------------------------------------------------------------------------
static wchar_t *u8_to_w(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) n = 1;
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return NULL;
    if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n)) w[0] = 0;
    return w;
}

// UTF-8 -> wide with '/' converted to '\'
static wchar_t *u8_to_w_path(const char *s)
{
    wchar_t *w = u8_to_w(s);
    if (!w) return NULL;
    for (wchar_t *p = w; *p; p++) if (*p == L'/') *p = L'\\';
    return w;
}

static char *w_to_u8(const wchar_t *w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = (char *)malloc(n > 0 ? (size_t)n : 1);
    if (!s) return NULL;
    if (n <= 0 || !WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL)) s[0] = 0;
    return s;
}

static wchar_t *wconcat(const wchar_t *a, const wchar_t *b, const wchar_t *c)
{
    size_t na = wcslen(a), nb = b ? wcslen(b) : 0, nc = c ? wcslen(c) : 0;
    wchar_t *o = (wchar_t *)malloc((na + nb + nc + 1) * sizeof(wchar_t));
    if (!o) return NULL;
    memcpy(o, a, na * sizeof(wchar_t));
    if (nb) memcpy(o + na, b, nb * sizeof(wchar_t));
    if (nc) memcpy(o + na + nb, c, nc * sizeof(wchar_t));
    o[na + nb + nc] = 0;
    return o;
}

// Long-path aware wide path (\\?\ prefix) for file system calls.
// Unity builds can contain deeply nested folders that exceed MAX_PATH.
static wchar_t *wpath(const char *p)
{
    wchar_t *w = u8_to_w_path(p);
    if (!w) return NULL;
    size_t n = wcslen(w);
    while (n > 3 && w[n - 1] == L'\\') w[--n] = 0;

    if (n >= 3 && w[1] == L':' && w[2] == L'\\') {
        wchar_t *o = wconcat(L"\\\\?\\", w, NULL);
        free(w);
        return o;
    }
    if (n >= 2 && w[0] == L'\\' && w[1] == L'\\' && !(n >= 3 && (w[2] == L'?' || w[2] == L'.'))) {
        wchar_t *o = wconcat(L"\\\\?\\UNC\\", w + 2, NULL);
        free(w);
        return o;
    }
    return w;
}

// ---------------------------------------------------------------------------
// Threads / atomics
// ---------------------------------------------------------------------------
typedef struct { PlatThreadFn fn; void *arg; } Tramp;

static DWORD WINAPI thread_tramp(LPVOID p)
{
    Tramp t = *(Tramp *)p;
    free(p);
    t.fn(t.arg);
    return 0;
}

bool plat_thread_start(PlatThreadFn fn, void *arg)
{
    Tramp *t = (Tramp *)malloc(sizeof *t);
    if (!t) return false;
    t->fn = fn;
    t->arg = arg;
    HANDLE h = CreateThread(NULL, 0, thread_tramp, t, 0, NULL);
    if (!h) { free(t); return false; }
    CloseHandle(h);
    return true;
}

long plat_atomic_load(volatile long *p) { return InterlockedCompareExchange(p, 0, 0); }
void plat_atomic_store(volatile long *p, long v) { InterlockedExchange(p, v); }
void plat_sleep_ms(int ms) { Sleep((DWORD)ms); }

// ---------------------------------------------------------------------------
// Well-known folders
// ---------------------------------------------------------------------------
const char *plat_exe_dir(void)
{
    static char *dir = NULL;
    if (dir) return dir;
    static wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(NULL, buf, 32768);
    if (n == 0 || n >= 32768) {
        dir = w_to_u8(L".");
        return dir;
    }
    wchar_t *slash = wcsrchr(buf, L'\\');
    if (slash) *slash = 0;
    dir = w_to_u8(buf);
    return dir;
}

const char *plat_local_appdata(void)
{
    static char *dir = NULL;
    if (dir) return dir;
    const wchar_t *v = _wgetenv(L"LOCALAPPDATA");
    if (!v || !*v) return NULL;
    dir = w_to_u8(v);
    return dir;
}

// ---------------------------------------------------------------------------
// File system
// ---------------------------------------------------------------------------
static DWORD attrs_of(const char *path)
{
    wchar_t *w = wpath(path);
    if (!w) return INVALID_FILE_ATTRIBUTES;
    DWORD a = GetFileAttributesW(w);
    free(w);
    return a;
}

bool plat_dir_exists(const char *path)
{
    DWORD a = attrs_of(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool plat_file_exists(const char *path)
{
    DWORD a = attrs_of(path);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

int64_t plat_file_size(const char *path)
{
    wchar_t *w = wpath(path);
    if (!w) return -1;
    WIN32_FILE_ATTRIBUTE_DATA d;
    BOOL ok = GetFileAttributesExW(w, GetFileExInfoStandard, &d);
    free(w);
    if (!ok || (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return -1;
    return ((int64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

bool plat_mkdirs(const char *path)
{
    size_t len = strlen(path);
    char *buf = (char *)malloc(len + 1);
    if (!buf) return false;
    memcpy(buf, path, len + 1);
    for (size_t i = 0; i < len; i++) if (buf[i] == '/') buf[i] = '\\';

    for (size_t i = 1; i <= len; i++) {
        if (buf[i] != '\\' && buf[i] != 0) continue;
        char c = buf[i];
        buf[i] = 0;
        bool is_drive = (i == 2 && buf[1] == ':');
        if (!is_drive && buf[0]) {
            wchar_t *w = wpath(buf);
            if (w) { CreateDirectoryW(w, NULL); free(w); }
        }
        buf[i] = c;
    }
    free(buf);
    return plat_dir_exists(path);
}

static bool delete_file_w(const wchar_t *w)
{
    for (int i = 0; i < 5; i++) {
        SetFileAttributesW(w, FILE_ATTRIBUTE_NORMAL);
        if (DeleteFileW(w)) return true;
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return true;
        Sleep(60);   // antivirus scanners often hold freshly written files
    }
    return false;
}

bool plat_remove_file(const char *path)
{
    wchar_t *w = wpath(path);
    if (!w) return false;
    bool ok = delete_file_w(w);
    free(w);
    return ok;
}

static bool remove_tree_w(const wchar_t *dir)
{
    bool ok = true;
    wchar_t *pat = wconcat(dir, L"\\*", NULL);
    if (!pat) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(pat, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    free(pat);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            wchar_t *child = wconcat(dir, L"\\", fd.cFileName);
            if (!child) { ok = false; continue; }
            bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            bool is_link = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            if (is_dir && !is_link) {
                if (!remove_tree_w(child)) ok = false;
            } else if (is_dir) {
                if (!RemoveDirectoryW(child)) ok = false;   // junction: remove link only
            } else {
                if (!delete_file_w(child)) ok = false;
            }
            free(child);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    SetFileAttributesW(dir, FILE_ATTRIBUTE_NORMAL);
    bool removed = false;
    for (int i = 0; i < 5 && !removed; i++) {
        removed = RemoveDirectoryW(dir) != 0;
        if (!removed) Sleep(60);
    }
    return ok && removed;
}

bool plat_remove_tree(const char *path)
{
    if (!plat_dir_exists(path)) return true;
    wchar_t *w = wpath(path);
    if (!w) return false;
    bool ok = remove_tree_w(w);
    free(w);
    return ok;
}

bool plat_rename(const char *from, const char *to)
{
    wchar_t *a = wpath(from), *b = wpath(to);
    bool ok = false;
    if (a && b) {
        for (int i = 0; i < 25 && !ok; i++) {
            ok = MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING) != 0;
            if (!ok) Sleep(200);   // retry while antivirus finishes scanning
        }
    }
    free(a);
    free(b);
    return ok;
}

FILE *plat_fopen(const char *path, const char *mode)
{
    wchar_t *w = wpath(path), *m = u8_to_w(mode);
    FILE *f = (w && m) ? _wfopen(w, m) : NULL;
    free(w);
    free(m);
    return f;
}

char *plat_read_file(const char *path, size_t *len)
{
    FILE *f = plat_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return NULL; }
    char *buf = (char *)malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    if (len) *len = got;
    return buf;
}

bool plat_write_file(const char *path, const char *data, size_t len)
{
    FILE *f = plat_fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0) ok = false;
    return ok;
}

bool plat_list_dir(const char *path, PlatDirFn fn, void *user)
{
    wchar_t *w = wpath(path);
    if (!w) return false;
    wchar_t *pat = wconcat(w, L"\\*", NULL);
    free(w);
    if (!pat) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(pat, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
    free(pat);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        char *name = w_to_u8(fd.cFileName);
        if (!name) continue;
        bool cont = fn(name, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0, user);
        free(name);
        if (!cont) break;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
}

// ---------------------------------------------------------------------------
// Processes
// ---------------------------------------------------------------------------
static bool run_hidden(wchar_t *cmdline, DWORD *exit_code)
{
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    ZeroMemory(&pi, sizeof pi);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (!CreateProcessW(NULL, cmdline, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return false;
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, exit_code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// Doubles single quotes for a PowerShell single-quoted string.
static wchar_t *ps_escape(const wchar_t *s)
{
    size_t n = 0;
    for (const wchar_t *p = s; *p; p++) n += (*p == L'\'') ? 2 : 1;
    wchar_t *o = (wchar_t *)malloc((n + 1) * sizeof(wchar_t));
    if (!o) return NULL;
    wchar_t *q = o;
    for (const wchar_t *p = s; *p; p++) {
        *q++ = *p;
        if (*p == L'\'') *q++ = L'\'';
    }
    *q = 0;
    return o;
}

bool plat_extract_zip(const char *zip, const char *dest, char *err, size_t errsz)
{
    wchar_t *wz = u8_to_w_path(zip), *wd = u8_to_w_path(dest);
    if (!wz || !wd) {
        free(wz);
        free(wd);
        snprintf(err, errsz, "Out of memory");
        return false;
    }

    wchar_t sys[MAX_PATH];
    UINT sl = GetSystemDirectoryW(sys, MAX_PATH);
    if (sl == 0 || sl >= MAX_PATH) wcscpy(sys, L"C:\\Windows\\System32");

    bool ok = false;
    DWORD code = 1;

    // 1) bsdtar shipped with Windows 10 (1803+) / 11
    wchar_t *tar = wconcat(sys, L"\\tar.exe", NULL);
    if (tar && GetFileAttributesW(tar) != INVALID_FILE_ATTRIBUTES) {
        size_t len = wcslen(tar) + wcslen(wz) + wcslen(wd) + 32;
        wchar_t *cmd = (wchar_t *)malloc(len * sizeof(wchar_t));
        if (cmd) {
            wcscpy(cmd, L"\"");
            wcscat(cmd, tar);
            wcscat(cmd, L"\" -xf \"");
            wcscat(cmd, wz);
            wcscat(cmd, L"\" -C \"");
            wcscat(cmd, wd);
            wcscat(cmd, L"\"");
            ok = run_hidden(cmd, &code) && code == 0;
            free(cmd);
        }
    }
    free(tar);

    // 2) PowerShell fallback
    if (!ok) {
        wchar_t *ps = wconcat(sys, L"\\WindowsPowerShell\\v1.0\\powershell.exe", NULL);
        wchar_t *ez = ps_escape(wz), *ed = ps_escape(wd);
        if (ps && ez && ed) {
            size_t len = wcslen(ps) + wcslen(ez) + wcslen(ed) + 200;
            wchar_t *cmd = (wchar_t *)malloc(len * sizeof(wchar_t));
            if (cmd) {
                wcscpy(cmd, L"\"");
                wcscat(cmd, ps);
                wcscat(cmd, L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "
                            L"\"$ProgressPreference='SilentlyContinue'; Expand-Archive -LiteralPath '");
                wcscat(cmd, ez);
                wcscat(cmd, L"' -DestinationPath '");
                wcscat(cmd, ed);
                wcscat(cmd, L"' -Force\"");
                ok = run_hidden(cmd, &code) && code == 0;
                free(cmd);
            }
        }
        free(ps);
        free(ez);
        free(ed);
    }

    if (!ok) snprintf(err, errsz, "Could not extract the build (exit code %lu). The download may be corrupt - try again.", (unsigned long)code);
    free(wz);
    free(wd);
    return ok;
}

void *plat_launch(const char *exe, char *err, size_t errsz)
{
    wchar_t *we = u8_to_w_path(exe);
    if (!we) { snprintf(err, errsz, "Out of memory"); return NULL; }
    wchar_t *dir = _wcsdup(we);
    wchar_t *slash = dir ? wcsrchr(dir, L'\\') : NULL;
    if (slash) *slash = 0;
    wchar_t *cmd = wconcat(L"\"", we, L"\"");

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof si);
    ZeroMemory(&pi, sizeof pi);
    si.cb = sizeof si;
    BOOL ok = cmd && CreateProcessW(we, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi);
    DWORD e = GetLastError();
    free(we);
    free(dir);
    free(cmd);
    if (!ok) {
        snprintf(err, errsz, "Could not start the game (Windows error %lu).", (unsigned long)e);
        return NULL;
    }
    CloseHandle(pi.hThread);
    return (void *)pi.hProcess;
}

bool plat_process_running(void *proc)
{
    return proc && WaitForSingleObject((HANDLE)proc, 0) == WAIT_TIMEOUT;
}

void plat_process_close(void *proc)
{
    if (proc) CloseHandle((HANDLE)proc);
}

// ---------------------------------------------------------------------------
// DPAPI (per-user encryption of the access key)
// ---------------------------------------------------------------------------
static const BYTE DPAPI_ENTROPY[] = "MoonbazaLauncher.access_key.v1";

bool plat_protect(const char *plain, char *hex_out, size_t n)
{
    DATA_BLOB in = { (DWORD)strlen(plain), (BYTE *)plain }, out = { 0, NULL };
    DATA_BLOB ent = { sizeof DPAPI_ENTROPY - 1, (BYTE *)DPAPI_ENTROPY };
    if (!CryptProtectData(&in, L"Moonbaza access key", &ent, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out)) return false;
    bool ok = (size_t)out.cbData * 2 + 1 <= n;
    if (ok) {
        static const char hx[] = "0123456789abcdef";
        for (DWORD i = 0; i < out.cbData; i++) {
            hex_out[i * 2] = hx[out.pbData[i] >> 4];
            hex_out[i * 2 + 1] = hx[out.pbData[i] & 15];
        }
        hex_out[out.cbData * 2] = 0;
    }
    LocalFree(out.pbData);
    return ok;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool plat_unprotect(const char *hex, char *plain_out, size_t n)
{
    size_t len = strlen(hex);
    if (len == 0 || len % 2 || len > 16384) return false;
    BYTE *buf = (BYTE *)malloc(len / 2);
    if (!buf) return false;
    for (size_t i = 0; i < len / 2; i++) {
        int a = hexval(hex[i * 2]), b = hexval(hex[i * 2 + 1]);
        if (a < 0 || b < 0) { free(buf); return false; }
        buf[i] = (BYTE)(a << 4 | b);
    }
    DATA_BLOB in = { (DWORD)(len / 2), buf }, out = { 0, NULL };
    DATA_BLOB ent = { sizeof DPAPI_ENTROPY - 1, (BYTE *)DPAPI_ENTROPY };
    BOOL ok = CryptUnprotectData(&in, NULL, &ent, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out);
    free(buf);
    if (!ok) return false;
    bool fits = out.cbData < n;
    if (fits) {
        memcpy(plain_out, out.pbData, out.cbData);
        plain_out[out.cbData] = 0;
    }
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return fits;
}

const unsigned char *plat_resource(const char *name, int *size)
{
    *size = 0;
    HRSRC r = FindResourceA(NULL, name, MAKEINTRESOURCEA(10) /* RT_RCDATA */);
    if (!r) return NULL;
    HGLOBAL g = LoadResource(NULL, r);
    if (!g) return NULL;
    *size = (int)SizeofResource(NULL, r);
    return (const unsigned char *)LockResource(g);
}

void plat_shell_open(const char *target)
{
    bool is_url = strstr(target, "://") != NULL;
    wchar_t *w = is_url ? u8_to_w(target) : u8_to_w_path(target);
    if (!w) return;
    ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    free(w);
}
