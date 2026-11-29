// WinHTTP implementation of net.h
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <winhttp.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "net.h"
#include "platform.h"

#define USER_AGENT  L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) MoonbazaLauncher/1.0"
#define READ_BUF    (256 * 1024)
#define MAX_RETRIES 6

typedef struct { HINTERNET s, c, r; } Http;

// Tester access key, sent with every request as "X-Moonbaza-Key: <key>".
// Only changed from the main thread while no request is running.
static char g_key[96];

void net_set_key(const char *key)
{
    size_t n = 0;
    for (const char *p = key ? key : ""; *p && n < sizeof g_key - 1; p++) {
        char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') g_key[n++] = c;
    }
    g_key[n] = 0;
}

// 401/403 from the Moonbaza API mean the key is wrong or was revoked.
static bool auth_error(DWORD st, char *err, size_t errsz)
{
    if (st == 401) {
        snprintf(err, errsz, g_key[0] ? "This access key is not valid." : "An access key is required.");
        return true;
    }
    if (st == 403) {
        snprintf(err, errsz, "This key was revoked. Ask the Moonbaza team.");
        return true;
    }
    return false;
}

static wchar_t *to_w(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static void http_close(Http *h)
{
    if (h->r) WinHttpCloseHandle(h->r);
    if (h->c) WinHttpCloseHandle(h->c);
    if (h->s) WinHttpCloseHandle(h->s);
    h->r = h->c = h->s = NULL;
}

static void net_error(char *err, size_t n, const char *what, DWORD e)
{
    const char *hint = NULL;
    switch (e) {
    case ERROR_WINHTTP_NAME_NOT_RESOLVED:  hint = "no internet connection"; break;
    case ERROR_WINHTTP_TIMEOUT:            hint = "the connection timed out"; break;
    case ERROR_WINHTTP_CANNOT_CONNECT:     hint = "could not reach the server"; break;
    case ERROR_WINHTTP_CONNECTION_ERROR:   hint = "the connection was reset"; break;
    case ERROR_WINHTTP_SECURE_FAILURE:     hint = "secure connection failed"; break;
    default: break;
    }
    if (hint) snprintf(err, n, "%s: %s.", what, hint);
    else      snprintf(err, n, "%s (network error %lu).", what, (unsigned long)e);
}

static bool query_str(HINTERNET r, DWORD what, wchar_t *buf, DWORD cap)
{
    DWORD sz = cap * sizeof(wchar_t);
    return WinHttpQueryHeaders(r, what, WINHTTP_HEADER_NAME_BY_INDEX, buf, &sz, WINHTTP_NO_HEADER_INDEX) != 0;
}

static bool http_open(Http *h, const char *url, const char *extra_header, DWORD *status, char *err, size_t errsz)
{
    memset(h, 0, sizeof *h);
    *status = 0;

    wchar_t *wurl = to_w(url);
    if (!wurl) { snprintf(err, errsz, "Invalid URL"); return false; }

    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.dwSchemeLength = (DWORD)-1;
    uc.dwHostNameLength = (DWORD)-1;
    uc.dwUrlPathLength = (DWORD)-1;
    uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc) || uc.dwHostNameLength == 0 || uc.dwHostNameLength > 255) {
        snprintf(err, errsz, "Invalid URL");
        free(wurl);
        return false;
    }
    wchar_t host[256];
    memcpy(host, uc.lpszHostName, uc.dwHostNameLength * sizeof(wchar_t));
    host[uc.dwHostNameLength] = 0;
    // Path pointer runs to the end of the string, so it already includes ?query
    const wchar_t *path = (uc.lpszUrlPath && uc.dwUrlPathLength) ? uc.lpszUrlPath : L"/";

    bool ok = false;
    h->s = WinHttpOpen(USER_AGENT, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (h->s) {
        WinHttpSetTimeouts(h->s, 15000, 15000, 30000, 60000);
        h->c = WinHttpConnect(h->s, host, uc.nPort, 0);
    }
    if (h->c) {
        h->r = WinHttpOpenRequest(h->c, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                  uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    }
    if (h->r) {
        char headers[512];
        int hn = 0;
        if (g_key[0]) hn = snprintf(headers, sizeof headers, "X-Moonbaza-Key: %s", g_key);
        if (extra_header && hn >= 0 && hn < (int)sizeof headers)
            snprintf(headers + hn, sizeof headers - (size_t)hn, "%s%s", hn ? "\r\n" : "", extra_header);
        wchar_t *wh = (g_key[0] || extra_header) ? to_w(headers) : NULL;
        ok = WinHttpSendRequest(h->r, wh ? wh : WINHTTP_NO_ADDITIONAL_HEADERS, wh ? (DWORD)-1L : 0,
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
             WinHttpReceiveResponse(h->r, NULL);
        free(wh);
    }
    if (!ok) {
        net_error(err, errsz, "Could not connect", GetLastError());
        http_close(h);
        free(wurl);
        return false;
    }

    DWORD sc = 0, sz = sizeof sc;
    WinHttpQueryHeaders(h->r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &sc, &sz, WINHTTP_NO_HEADER_INDEX);
    *status = sc;
    free(wurl);
    return true;
}

int net_get(const char *url, char **out, size_t *out_len, char *err, size_t errsz)
{
    Http h;
    DWORD st;
    if (!http_open(&h, url, NULL, &st, err, errsz)) return NET_ERR;
    if (auth_error(st, err, errsz)) {
        http_close(&h);
        return NET_AUTH;
    }
    if (st == 429) {
        snprintf(err, errsz, "Too many attempts. Wait a few minutes and try again.");
        http_close(&h);
        return NET_ERR;
    }
    if (st != 200) {
        snprintf(err, errsz, "Server returned HTTP %lu.", (unsigned long)st);
        http_close(&h);
        return NET_ERR;
    }

    size_t cap = 64 * 1024, len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) { http_close(&h); snprintf(err, errsz, "Out of memory"); return NET_ERR; }
    for (;;) {
        if (cap - len < 16 * 1024 + 1) {
            char *nb = (char *)realloc(buf, cap * 2);
            if (!nb) { free(buf); http_close(&h); snprintf(err, errsz, "Out of memory"); return NET_ERR; }
            buf = nb;
            cap *= 2;
        }
        DWORD got = 0;
        if (!WinHttpReadData(h.r, buf + len, (DWORD)(cap - len - 1), &got)) {
            net_error(err, errsz, "Connection lost", GetLastError());
            free(buf);
            http_close(&h);
            return NET_ERR;
        }
        if (got == 0) break;
        len += got;
    }
    buf[len] = 0;
    http_close(&h);
    *out = buf;
    if (out_len) *out_len = len;
    return NET_OK;
}

static void sleep_cancelable(NetProgress *p, int ms)
{
    for (int t = 0; t < ms && !p->cancel; t += 100) plat_sleep_ms(100);
}

int net_download(const char *url, const char *path, NetProgress *p, char *err, size_t errsz)
{
    char *buf = (char *)malloc(READ_BUF);
    if (!buf) { snprintf(err, errsz, "Out of memory"); return NET_ERR; }

    int rc = NET_ERR;
    int failures = 0;
    for (;;) {
        if (p->cancel) { rc = NET_CANCELLED; break; }

        int64_t have = plat_file_size(path);
        if (have < 0) have = 0;
        p->downloaded = have;

        char range[64];
        snprintf(range, sizeof range, "Range: bytes=%" PRId64 "-", have);

        Http h;
        DWORD st = 0;
        if (!http_open(&h, url, have > 0 ? range : NULL, &st, err, errsz)) {
            if (++failures <= MAX_RETRIES) { sleep_cancelable(p, 2000); continue; }
            break;
        }
        if (auth_error(st, err, errsz)) {
            http_close(&h);
            rc = NET_AUTH;
            break;
        }
        if (st == 416) {   // our partial file is bigger than the remote file: start over
            http_close(&h);
            plat_remove_file(path);
            if (++failures <= MAX_RETRIES) continue;
            snprintf(err, errsz, "Download failed (HTTP 416).");
            break;
        }
        if (st == 429 || st >= 500) {
            http_close(&h);
            if (++failures <= MAX_RETRIES) { sleep_cancelable(p, 3000); continue; }
            snprintf(err, errsz, "The server is busy (HTTP %lu). Try again in a few minutes.", (unsigned long)st);
            break;
        }
        if (st != 200 && st != 206) {
            http_close(&h);
            snprintf(err, errsz, "Download failed (HTTP %lu). The build may have been removed: press Refresh.", (unsigned long)st);
            break;
        }

        wchar_t ct[256];
        if (query_str(h.r, WINHTTP_QUERY_CONTENT_TYPE, ct, 256) && wcsstr(ct, L"text/html")) {
            http_close(&h);
            snprintf(err, errsz, "The server sent a web page instead of the file. Press Refresh and try again.");
            break;
        }

        int64_t len = -1;
        wchar_t cl[64];
        if (query_str(h.r, WINHTTP_QUERY_CONTENT_LENGTH, cl, 64)) len = _wcstoi64(cl, NULL, 10);

        bool append = (st == 206 && have > 0);
        if (!append) have = 0;
        p->downloaded = have;
        p->total = len >= 0 ? have + len : -1;

        FILE *f = plat_fopen(path, append ? "ab" : "wb");
        if (!f) {
            http_close(&h);
            snprintf(err, errsz, "Could not write the download to disk.");
            break;
        }

        bool read_fail = false, disk_fail = false;
        DWORD read_err = 0;
        int64_t start = p->downloaded;
        for (;;) {
            if (p->cancel) break;
            DWORD got = 0;
            if (!WinHttpReadData(h.r, buf, READ_BUF, &got)) { read_err = GetLastError(); read_fail = true; break; }
            if (got == 0) break;
            if (fwrite(buf, 1, got, f) != got) { disk_fail = true; break; }
            p->downloaded += got;
        }
        if (fclose(f) != 0) disk_fail = true;
        http_close(&h);

        if (p->cancel) { rc = NET_CANCELLED; break; }
        if (disk_fail) { snprintf(err, errsz, "Could not write to disk. Is the drive full?"); break; }

        bool incomplete = read_fail || (p->total >= 0 && p->downloaded < p->total);
        if (incomplete) {
            if (p->downloaded > start) failures = 0;   // made progress: keep trying
            if (++failures <= MAX_RETRIES) { sleep_cancelable(p, 1500); continue; }
            net_error(err, errsz, "Connection lost (press the button again to resume)", read_err);
            break;
        }
        rc = NET_OK;
        break;
    }
    free(buf);
    return rc;
}
