// Reads the build list from the Moonbaza server.
//
// <builds_url>builds.txt is written by the Unity Release Builder (ReleasePublish.py)
// and served by the website's launcher API, which requires the tester's access key
// (see net_set_key) and appends a "# tester: <name>" line.
// One build per line, newest first, tab separated:
//     name  file  size  sha256  version  notes
// Lines starting with '#' are comments. Unknown extra columns are ignored, so
// the format can grow without breaking older launchers.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net.h"
#include "server.h"

static void field_copy(char *dst, size_t cap, const char *s, size_t n)
{
    if (!cap) return;
    if (n >= cap) n = cap - 1;
    memcpy(dst, s, n);
    dst[n] = 0;
}

// Only plain file names: no paths, no "..", nothing Windows can't store.
static bool safe_name(const char *s)
{
    if (!s[0] || s[0] == '.') return false;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '-' || c == '_' || c == '.';
        if (!ok) return false;
    }
    return strstr(s, "..") == NULL;
}

void server_file_url(const char *base_url, const char *file, char *out, size_t n)
{
    size_t l = strlen(base_url);
    bool slash = l > 0 && base_url[l - 1] == '/';
    snprintf(out, n, "%s%s%s", base_url, slash ? "" : "/", file);
}

int server_list_builds(const char *base_url, RemoteBuild **out, int *count, char *tester, size_t testersz,
                       char *err, size_t errsz)
{
    *out = NULL;
    *count = 0;
    if (tester && testersz) tester[0] = 0;

    char url[640];
    server_file_url(base_url, "builds.txt", url, sizeof url);
    char *text = NULL;
    size_t len = 0;
    int r = net_get(url, &text, &len, err, errsz);
    if (r == NET_AUTH) return SERVER_AUTH;
    if (r != NET_OK) {
        size_t el = strlen(err);
        if (el + 40 < errsz) snprintf(err + el, errsz - el, " (%s)", url);
        return -1;
    }
    if (!strstr(text, "moonbaza-builds")) {
        snprintf(err, errsz, "The server's build list is not in the expected format (%s).", url);
        free(text);
        return -1;
    }

    int cap = 0, n = 0;
    RemoteBuild *list = NULL;
    char *line = text;
    while (line && *line) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        size_t ll = strlen(line);
        if (ll && line[ll - 1] == '\r') line[--ll] = 0;
        // "# tester: <name>" is added by the server for the key that made the request
        if (tester && testersz && !strncmp(line, "# tester: ", 10)) field_copy(tester, testersz, line + 10, ll - 10);
        if (!ll || line[0] == '#') { line = next; continue; }

        // split into up to 6 tab-separated fields
        const char *f[6] = { 0 };
        size_t fl[6] = { 0 };
        int nf = 0;
        const char *p = line;
        while (nf < 6) {
            const char *tab = strchr(p, '\t');
            f[nf] = p;
            fl[nf] = tab ? (size_t)(tab - p) : strlen(p);
            nf++;
            if (!tab) break;
            p = tab + 1;
        }
        if (nf < 2) { line = next; continue; }

        RemoteBuild b;
        memset(&b, 0, sizeof b);
        field_copy(b.name, sizeof b.name, f[0], fl[0]);
        field_copy(b.file, sizeof b.file, f[1], fl[1]);
        if (nf > 2) b.size = strtoll(f[2], NULL, 10);
        if (nf > 3) field_copy(b.sha256, sizeof b.sha256, f[3], fl[3]);
        if (nf > 4) field_copy(b.version, sizeof b.version, f[4], fl[4]);
        if (nf > 5) field_copy(b.notes, sizeof b.notes, f[5], fl[5]);
        if (!safe_name(b.name) || !safe_name(b.file)) { line = next; continue; }

        if (n == cap) {
            cap = cap ? cap * 2 : 16;
            RemoteBuild *nl = (RemoteBuild *)realloc(list, (size_t)cap * sizeof *list);
            if (!nl) break;
            list = nl;
        }
        list[n++] = b;
        line = next;
    }

    free(text);
    *out = list;
    *count = n;
    return 0;
}
