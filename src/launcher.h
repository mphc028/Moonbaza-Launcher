// Launcher core: version list (server + local installs), install jobs, play.
// UI-agnostic: no raylib or windows.h in here.
#ifndef LAUNCHER_H
#define LAUNCHER_H

#include <stdbool.h>
#include <stdint.h>

#include "server.h"
#include "net.h"

#define LPATH        1024
#define MAX_VERSIONS 256

typedef struct {
    char name[128];       // identifier & install folder name, e.g. "202611291241online"
    char title[128];      // human readable, e.g. "29 Nov 2026 · 12:41"
    char tag[96];         // suffix after the timestamp, e.g. "online"
    char file[160];       // zip on the server, relative to the builds URL ("" if not listed)
    char version[64];     // game version, e.g. "alpha 0.0.1" ("" if unknown)
    char notes[256];      // release notes from the server
    long long size;       // zip size in bytes (0 if unknown)
    char dir[LPATH];      // install directory
    char exe[LPATH];      // game executable ("" if not installed / not found)
    bool remote;          // listed on the server
    bool installed;       // present on disk
    bool partial;         // a paused/partial download exists
} Version;

typedef enum { PHASE_IDLE, PHASE_REFRESH, PHASE_DOWNLOAD, PHASE_EXTRACT, PHASE_CLEANUP } Phase;

typedef enum {
    ACT_NONE,        // nothing to play
    ACT_LOADING,     // waiting for the build list
    ACT_PLAY,
    ACT_INSTALL,
    ACT_UPDATE,      // "latest" selected, newer build than what's installed
    ACT_RESUME,      // partial download exists
    ACT_INSTALLING,  // download / extraction in progress
    ACT_RUNNING,     // game is running
} Action;

typedef enum { ST_INFO, ST_OK, ST_WARN, ST_ERR } StatusKind;

typedef enum {
    AUTH_NONE,      // no access key yet: the UI asks for one
    AUTH_CHECKING,  // a key was entered and is being checked
    AUTH_OK,        // the server accepted the key
    AUTH_REFUSED,   // the server refused the key (wrong or revoked)
} AuthState;

struct Job;

typedef struct {
    char data_dir[LPATH];       // launcher.ini lives here
    char versions_dir[LPATH];   // builds are installed here
    char builds_url[512];

    Version versions[MAX_VERSIONS];   // sorted newest first
    int count;

    RemoteBuild *remote;        // last successful server listing
    int nremote;
    bool online;
    bool refreshed_once;

    char selected[128];         // "" = always play the latest build
    bool auto_cleanup;          // delete older builds after installing the newest one

    char access_key[64];        // tester key (saved DPAPI-encrypted in launcher.ini)
    char tester[64];            // name the server matched the key to
    int auth;                   // AuthState
    bool key_saved;             // access_key is the one stored in launcher.ini

    volatile int phase;         // Phase
    NetProgress progress;
    char job_name[128];         // build being installed
    struct Job *job;

    void *game;                 // running game process
    char game_name[128];

    char status[512];
    int status_kind;            // StatusKind
    unsigned status_serial;     // bumps on every new message
} Launcher;

void launcher_init(Launcher *L);
void launcher_update(Launcher *L);     // call once per frame
void launcher_shutdown(Launcher *L);

bool launcher_refresh(Launcher *L);
bool launcher_install(Launcher *L, int idx, bool play_after);
void launcher_cancel(Launcher *L);
bool launcher_play(Launcher *L, int idx);
bool launcher_delete(Launcher *L, int idx);
void launcher_open_folder(Launcher *L, int idx);   // idx < 0: builds folder
void launcher_open_site(Launcher *L);

bool launcher_sign_in(Launcher *L, const char *key);   // checks the key with the server
void launcher_sign_out(Launcher *L);                   // forgets the key on this PC

void launcher_select(Launcher *L, const char *name);   // "" = latest
void launcher_set_auto_cleanup(Launcher *L, bool on);
int  launcher_find(const Launcher *L, const char *name);
int  launcher_latest(const Launcher *L);
int  launcher_target(const Launcher *L);               // what PLAY acts on
bool launcher_update_available(const Launcher *L);
bool launcher_busy(const Launcher *L);
bool launcher_can_delete(const Launcher *L, int idx);

Action launcher_action(const Launcher *L);
void   launcher_do_action(Launcher *L);

#endif
