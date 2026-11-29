// HTTPS client (WinHTTP). Blocking; call from a worker thread.
#ifndef NET_H
#define NET_H

#include <stddef.h>
#include <stdint.h>

enum { NET_OK = 0, NET_ERR = 1, NET_CANCELLED = 2, NET_AUTH = 3 /* key missing, wrong or revoked */ };

// Sets the tester access key sent with every request ("" = none).
// Call only while no request is running.
void net_set_key(const char *key);

typedef struct {
    volatile int64_t downloaded;   // bytes on disk so far (includes resumed part)
    volatile int64_t total;        // -1 if unknown
    volatile long    cancel;       // set to 1 to abort
} NetProgress;

// GET url into a malloc'd, NUL-terminated buffer.
int net_get(const char *url, char **out, size_t *out_len, char *err, size_t errsz);

// Download url into path. If path already exists it is resumed with a Range
// request. Retries automatically on dropped connections.
int net_download(const char *url, const char *path, NetProgress *p, char *err, size_t errsz);

#endif
