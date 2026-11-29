// Build list served by the Moonbaza server (written by the Unity Release Builder).
#ifndef SERVER_H
#define SERVER_H

#include <stdbool.h>
#include <stddef.h>

typedef struct RemoteBuild {
    char name[128];      // "202611291241online": install folder name, sorts by date
    char file[160];      // "202611291241online.zip", relative to the builds URL
    char version[64];    // game version, e.g. "alpha 0.0.1" ("" if unknown)
    char sha256[65];     // lowercase hex ("" if unknown)
    char notes[256];     // release notes, one line
    long long size;      // zip size in bytes (0 if unknown)
} RemoteBuild;

#define SERVER_AUTH (-2)   // the access key is missing, wrong or revoked

// Downloads <base_url>builds.txt and parses it. Blocking.
// On success returns 0 and a malloc'd array in *out (may be NULL when empty), and
// the tester name the server matched the access key to in *tester.
// Returns SERVER_AUTH when the key was refused, -1 on other errors.
int server_list_builds(const char *base_url, RemoteBuild **out, int *count, char *tester, size_t testersz,
                       char *err, size_t errsz);

// <base_url> + file (adds the '/' between them when missing).
void server_file_url(const char *base_url, const char *file, char *out, size_t n);

#endif
