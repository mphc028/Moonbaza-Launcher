// Thin OS layer (Windows implementation in platform.c).
// All paths are UTF-8. Kept free of <windows.h> so it can be used next to raylib.
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef void (*PlatThreadFn)(void *arg);
bool plat_thread_start(PlatThreadFn fn, void *arg);   // detached thread
long plat_atomic_load(volatile long *p);
void plat_atomic_store(volatile long *p, long v);
void plat_sleep_ms(int ms);

const char *plat_exe_dir(void);        // folder containing the launcher exe
const char *plat_local_appdata(void);  // %LOCALAPPDATA% or NULL

bool    plat_dir_exists(const char *path);
bool    plat_file_exists(const char *path);
int64_t plat_file_size(const char *path);      // -1 if missing
bool    plat_mkdirs(const char *path);
bool    plat_remove_file(const char *path);
bool    plat_remove_tree(const char *path);    // recursive delete
bool    plat_rename(const char *from, const char *to);
FILE   *plat_fopen(const char *path, const char *mode);
char   *plat_read_file(const char *path, size_t *len);   // malloc'd, NUL-terminated
bool    plat_write_file(const char *path, const char *data, size_t len);

// Calls fn for every entry (except . and ..). Return false from fn to stop.
typedef bool (*PlatDirFn)(const char *name, bool is_dir, void *user);
bool plat_list_dir(const char *path, PlatDirFn fn, void *user);

// Extracts a .zip into dest (blocking). Uses Windows' bundled tar.exe,
// falling back to PowerShell's Expand-Archive.
bool plat_extract_zip(const char *zip, const char *dest, char *err, size_t errsz);

void *plat_launch(const char *exe, char *err, size_t errsz);  // returns process handle
bool  plat_process_running(void *proc);
void  plat_process_close(void *proc);

void plat_shell_open(const char *target);   // folder path or URL

// Encrypts a short secret for the current Windows user (DPAPI) as hex text, so a
// copied settings file is useless on another PC or account. Returns false on failure.
bool plat_protect(const char *plain, char *hex_out, size_t n);
bool plat_unprotect(const char *hex, char *plain_out, size_t n);

// Raw bytes of an RCDATA resource embedded in the exe (assets/resources.rc),
// or NULL. The memory lives as long as the process.
const unsigned char *plat_resource(const char *name, int *size);

#endif
