#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "launcher.h"
#include "platform.h"

#define MANIFEST_NAME "launcher_build.txt"
#define SETTINGS_NAME "launcher.ini"
#define DOWNLOADS_DIR ".downloads"

enum { JOB_REFRESH = 1, JOB_INSTALL };
enum { RES_OK = 0, RES_ERR, RES_CANCEL, RES_AUTH };

struct Job {
    int kind;
    volatile long done;
    int result;
    char err[512];

    // refresh
    char builds_url[512];
    RemoteBuild *files;
    int nfiles;
    char tester[64];

    // install
    char name[128];
    char file[160];
    char version[64];
    long long size;
    char versions_dir[LPATH];
    bool play_after;

    // auto-cleanup: older builds removed after a successful install
    char cleanup[32][128];
    int ncleanup;
    int cleaned;

    volatile int *phase;
    NetProgress *progress;
};
typedef struct Job Job;

// ---------------------------------------------------------------------------
// Small string helpers
// ---------------------------------------------------------------------------
static void scopy(char *d, size_t n, const char *s)
{
    if (!n) return;
    size_t l = strlen(s);
    if (l >= n) l = n - 1;
    memcpy(d, s, l);
    d[l] = 0;
}

static bool ci_eq(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == *b;
}

static bool ci_prefix(const char *s, const char *p)
{
    while (*p) {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*p)) return false;
        s++;
        p++;
    }
    return true;
}

static bool ci_suffix(const char *s, const char *x)
{
    size_t a = strlen(s), b = strlen(x);
    return a >= b && ci_eq(s + a - b, x);
}

static void pjoin(char *out, size_t n, const char *a, const char *b)
{
    snprintf(out, n, "%s\\%s", a, b);
}

static void set_status(Launcher *L, int kind, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(L->status, sizeof L->status, fmt, ap);
    va_end(ap);
    L->status_kind = kind;
    L->status_serial++;
}

// "Copia de 202611291241online.zip" -> "202611291241online"
static void clean_name(const char *file, char *out, size_t n)
{
    static const char *prefixes[] = { "Copia de ", "Copy of ", "Copie de ", "Kopie von ", NULL };
    const char *s = file;
    for (bool again = true; again;) {
        again = false;
        for (int i = 0; prefixes[i]; i++) {
            if (ci_prefix(s, prefixes[i])) { s += strlen(prefixes[i]); again = true; }
        }
    }
    while (*s == ' ') s++;
    scopy(out, n, s);
    if (ci_suffix(out, ".zip")) out[strlen(out) - 4] = 0;
    for (char *p = out; *p; p++) {
        if (strchr("<>:\"/\\|?*", *p) || (unsigned char)*p < 32) *p = '_';
    }
    size_t l = strlen(out);
    while (l > 0 && (out[l - 1] == ' ' || out[l - 1] == '.')) out[--l] = 0;
    if (!out[0]) scopy(out, n, "build");
}

// Parses names like "202611291241online" into a date title + tag.
static void describe(Version *v)
{
    static const char *mon[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    const char *s = v->name;
    int d = 0;
    while (isdigit((unsigned char)s[d])) d++;

    v->tag[0] = 0;
    scopy(v->title, sizeof v->title, v->name);
    if (d < 8) return;

    int Y = 0, M = 0, D = 0, h = -1, m = -1;
    sscanf(s, "%4d%2d%2d", &Y, &M, &D);
    if (M < 1 || M > 12 || D < 1 || D > 31) return;
    if (d >= 12) {
        sscanf(s + 8, "%2d%2d", &h, &m);
        if (h > 23 || m > 59) h = -1;
    }
    if (h >= 0) snprintf(v->title, sizeof v->title, "%d %s %d \xC2\xB7 %02d:%02d", D, mon[M - 1], Y, h, m);
    else        snprintf(v->title, sizeof v->title, "%d %s %d", D, mon[M - 1], Y);

    const char *rest = s + d;
    while (*rest == '_' || *rest == '-' || *rest == ' ' || *rest == '.') rest++;
    scopy(v->tag, sizeof v->tag, rest);
}

// Natural order compare ("build10" > "build9").
static int natcmp(const char *a, const char *b)
{
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0') a++;
            while (*b == '0') b++;
            size_t la = 0, lb = 0;
            while (isdigit((unsigned char)a[la])) la++;
            while (isdigit((unsigned char)b[lb])) lb++;
            if (la != lb) return la < lb ? -1 : 1;
            int c = strncmp(a, b, la);
            if (c) return c;
            a += la;
            b += lb;
        } else {
            int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
            if (ca != cb) return ca - cb;
            a++;
            b++;
        }
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int cmp_versions_desc(const void *a, const void *b)
{
    return natcmp(((const Version *)b)->name, ((const Version *)a)->name);
}

// ---------------------------------------------------------------------------
// Version list
// ---------------------------------------------------------------------------
int launcher_find(const Launcher *L, const char *name)
{
    for (int i = 0; i < L->count; i++)
        if (!strcmp(L->versions[i].name, name)) return i;
    return -1;
}

static Version *find_or_add(Launcher *L, const char *name)
{
    int i = launcher_find(L, name);
    if (i >= 0) return &L->versions[i];
    if (L->count >= MAX_VERSIONS) return NULL;
    Version *v = &L->versions[L->count++];
    memset(v, 0, sizeof *v);
    scopy(v->name, sizeof v->name, name);
    pjoin(v->dir, sizeof v->dir, L->versions_dir, name);
    return v;
}

typedef struct { char best[260]; bool preferred; } ExeFind;

static bool exe_cb(const char *name, bool is_dir, void *user)
{
    ExeFind *f = (ExeFind *)user;
    if (is_dir || !ci_suffix(name, ".exe") || ci_prefix(name, "UnityCrashHandler")) return true;
    if (ci_eq(name, GAME_EXE_NAME)) {
        scopy(f->best, sizeof f->best, name);
        f->preferred = true;
        return false;
    }
    if (!f->best[0]) scopy(f->best, sizeof f->best, name);
    return true;
}

static void find_exe(const char *dir, char *out, size_t n)
{
    ExeFind f;
    memset(&f, 0, sizeof f);
    plat_list_dir(dir, exe_cb, &f);
    if (f.best[0]) pjoin(out, n, dir, f.best);
    else out[0] = 0;
}

// "version=..." from an installed build's launcher_build.txt (written at install time).
static void read_installed_version(Version *v)
{
    char path[LPATH];
    pjoin(path, sizeof path, v->dir, MANIFEST_NAME);
    char *data = plat_read_file(path, NULL);
    if (!data) return;
    for (char *line = strtok(data, "\n"); line; line = strtok(NULL, "\n")) {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\r' || line[l - 1] == ' ')) line[--l] = 0;
        if (!strncmp(line, "version=", 8)) { scopy(v->version, sizeof v->version, line + 8); break; }
    }
    free(data);
}

static bool scan_cb(const char *name, bool is_dir, void *user)
{
    Launcher *L = (Launcher *)user;
    if (!is_dir || name[0] == '.') return true;
    Version *v = find_or_add(L, name);
    if (!v) return false;
    v->installed = true;
    find_exe(v->dir, v->exe, sizeof v->exe);
    if (!v->version[0]) read_installed_version(v);
    return true;
}

static void download_paths(const char *versions_dir, const char *name, char *part, char *zip)
{
    if (part) snprintf(part, LPATH, "%s\\%s\\%s.zip.part", versions_dir, DOWNLOADS_DIR, name);
    if (zip)  snprintf(zip, LPATH, "%s\\%s\\%s.zip", versions_dir, DOWNLOADS_DIR, name);
}

static void rebuild(Launcher *L)
{
    L->count = 0;
    for (int i = 0; i < L->nremote; i++) {
        const RemoteBuild *f = &L->remote[i];
        if (!ci_suffix(f->file, ".zip")) continue;
        char nm[128];
        clean_name(f->name, nm, sizeof nm);
        if (launcher_find(L, nm) >= 0) continue;   // duplicate entry: keep the first
        Version *v = find_or_add(L, nm);
        if (!v) break;
        v->remote = true;
        scopy(v->file, sizeof v->file, f->file);
        scopy(v->version, sizeof v->version, f->version);
        scopy(v->notes, sizeof v->notes, f->notes);
        v->size = f->size;
    }

    plat_list_dir(L->versions_dir, scan_cb, L);

    for (int i = 0; i < L->count; i++) {
        Version *v = &L->versions[i];
        describe(v);
        if (v->remote && !v->installed) {
            char part[LPATH], zip[LPATH];
            download_paths(L->versions_dir, v->name, part, zip);
            v->partial = plat_file_size(part) > 0 || plat_file_exists(zip);
        }
    }
    qsort(L->versions, (size_t)L->count, sizeof L->versions[0], cmp_versions_desc);

    if (L->selected[0] && launcher_find(L, L->selected) < 0 && L->refreshed_once) L->selected[0] = 0;
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------
static void load_settings(Launcher *L)
{
    char path[LPATH];
    pjoin(path, sizeof path, L->data_dir, SETTINGS_NAME);
    char *data = plat_read_file(path, NULL);
    if (!data) return;
    for (char *line = strtok(data, "\n"); line; line = strtok(NULL, "\n")) {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\r' || line[l - 1] == ' ')) line[--l] = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char *key = line, *val = eq + 1;
        if (!strcmp(key, "selected")) scopy(L->selected, sizeof L->selected, val);
        else if (!strcmp(key, "auto_cleanup")) L->auto_cleanup = strcmp(val, "0") != 0;
        else if (!strcmp(key, "builds_url") && val[0]) scopy(L->builds_url, sizeof L->builds_url, val);
        else if (!strcmp(key, "access_key") && !strncmp(val, "dpapi:", 6)) {
            // only decrypts for the Windows user that saved it
            if (plat_unprotect(val + 6, L->access_key, sizeof L->access_key)) L->key_saved = true;
            else L->access_key[0] = 0;
        }
    }
    free(data);
}

static void save_settings(Launcher *L)
{
    char path[LPATH], buf[4096];
    pjoin(path, sizeof path, L->data_dir, SETTINGS_NAME);
    int n = snprintf(buf, sizeof buf, "selected=%s\r\nauto_cleanup=%d\r\n", L->selected, L->auto_cleanup ? 1 : 0);
    if (strcmp(L->builds_url, BUILDS_URL) != 0 && n > 0 && n < (int)sizeof buf)
        n += snprintf(buf + n, sizeof buf - (size_t)n, "builds_url=%s\r\n", L->builds_url);
    if (L->key_saved && L->access_key[0] && n > 0 && n < (int)sizeof buf) {
        char hex[2048];
        if (plat_protect(L->access_key, hex, sizeof hex))
            n += snprintf(buf + n, sizeof buf - (size_t)n, "access_key=dpapi:%s\r\n", hex);
    }
    if (n > 0) plat_write_file(path, buf, strlen(buf));
}

// Key refused by the server: forget it everywhere and lock the build list.
static void key_refused(Launcher *L, const char *msg)
{
    L->access_key[0] = 0;
    L->tester[0] = 0;
    L->auth = AUTH_REFUSED;
    net_set_key("");
    if (L->key_saved) {
        L->key_saved = false;
        save_settings(L);
    }
    free(L->remote);
    L->remote = NULL;
    L->nremote = 0;
    L->online = false;
    rebuild(L);
    set_status(L, ST_ERR, "%s", msg);
}

static bool dir_writable(const char *dir)
{
    if (!plat_mkdirs(dir)) return false;
    char probe[LPATH];
    pjoin(probe, sizeof probe, dir, ".write_test");
    if (!plat_write_file(probe, "ok", 2)) return false;
    plat_remove_file(probe);
    return true;
}

// ---------------------------------------------------------------------------
// Workers (run on background threads; only touch their Job + progress/phase)
// ---------------------------------------------------------------------------
static void refresh_worker(void *arg)
{
    Job *j = (Job *)arg;
    *j->phase = PHASE_REFRESH;
    int r = server_list_builds(j->builds_url, &j->files, &j->nfiles, j->tester, sizeof j->tester, j->err, sizeof j->err);
    j->result = r == 0 ? RES_OK : r == SERVER_AUTH ? RES_AUTH : RES_ERR;
    plat_atomic_store(&j->done, 1);
}

typedef struct { int dirs, files; char dir[260]; } RootFind;

static bool root_cb(const char *name, bool is_dir, void *user)
{
    RootFind *r = (RootFind *)user;
    if (is_dir) { r->dirs++; scopy(r->dir, sizeof r->dir, name); }
    else r->files++;
    return true;
}

static void install_worker(void *arg)
{
    Job *j = (Job *)arg;
    char dl_dir[LPATH], part[LPATH], zip[LPATH], tmp[LPATH], src[LPATH], final_dir[LPATH];

    pjoin(dl_dir, sizeof dl_dir, j->versions_dir, DOWNLOADS_DIR);
    download_paths(j->versions_dir, j->name, part, zip);
    if (!plat_mkdirs(dl_dir)) {
        snprintf(j->err, sizeof j->err, "Could not create the downloads folder.");
        j->result = RES_ERR;
        goto done;
    }

    // 1) Download (resumable). A complete zip from an earlier failed extraction is reused.
    if (!plat_file_exists(zip)) {
        *j->phase = PHASE_DOWNLOAD;
        char url[768];
        server_file_url(j->builds_url, j->file, url, sizeof url);
        int r = net_download(url, part, j->progress, j->err, sizeof j->err);
        if (r == NET_CANCELLED) { j->result = RES_CANCEL; goto done; }
        if (r == NET_AUTH) { j->result = RES_AUTH; goto done; }
        if (r != NET_OK) { j->result = RES_ERR; goto done; }
        if (j->size > 0 && plat_file_size(part) != j->size) {
            plat_remove_file(part);   // wrong size: start over next time
            snprintf(j->err, sizeof j->err, "The download is incomplete or damaged. Press PLAY to download it again.");
            j->result = RES_ERR;
            goto done;
        }
        if (!plat_rename(part, zip)) {
            snprintf(j->err, sizeof j->err, "Could not finalize the download.");
            j->result = RES_ERR;
            goto done;
        }
    }

    // 2) Extract into a temp folder
    *j->phase = PHASE_EXTRACT;
    snprintf(tmp, sizeof tmp, "%s\\.extract_%s", j->versions_dir, j->name);
    plat_remove_tree(tmp);
    if (!plat_mkdirs(tmp)) {
        snprintf(j->err, sizeof j->err, "Could not create a temporary folder.");
        j->result = RES_ERR;
        goto done;
    }
    if (!plat_extract_zip(zip, tmp, j->err, sizeof j->err)) {
        plat_remove_file(zip);   // likely corrupt: download again next time
        plat_remove_tree(tmp);
        j->result = RES_ERR;
        goto done;
    }

    // 3) Zips usually wrap everything in one top folder; unwrap it.
    RootFind rf;
    memset(&rf, 0, sizeof rf);
    plat_list_dir(tmp, root_cb, &rf);
    bool wrapped = (rf.dirs == 1 && rf.files == 0);
    if (wrapped) pjoin(src, sizeof src, tmp, rf.dir);
    else scopy(src, sizeof src, tmp);

    // 4) Move into place
    pjoin(final_dir, sizeof final_dir, j->versions_dir, j->name);
    plat_remove_tree(final_dir);
    if (!plat_rename(src, final_dir)) {
        snprintf(j->err, sizeof j->err, "Could not move the build into place. Close any Explorer window showing the builds folder and try again.");
        plat_remove_tree(tmp);
        j->result = RES_ERR;
        goto done;
    }
    if (wrapped) plat_remove_tree(tmp);

    char manifest[LPATH], text[512];
    pjoin(manifest, sizeof manifest, final_dir, MANIFEST_NAME);
    snprintf(text, sizeof text, "name=%s\r\nfile=%s\r\nversion=%s\r\n", j->name, j->file, j->version);
    plat_write_file(manifest, text, strlen(text));

    plat_remove_file(zip);
    j->result = RES_OK;

    // 5) Auto-cleanup of older builds (list decided on the main thread)
    if (j->ncleanup > 0) {
        *j->phase = PHASE_CLEANUP;
        for (int i = 0; i < j->ncleanup; i++) {
            char dir[LPATH], opart[LPATH], ozip[LPATH];
            pjoin(dir, sizeof dir, j->versions_dir, j->cleanup[i]);
            download_paths(j->versions_dir, j->cleanup[i], opart, ozip);
            plat_remove_file(opart);
            plat_remove_file(ozip);
            if (plat_remove_tree(dir)) j->cleaned++;
        }
    }

done:
    plat_atomic_store(&j->done, 1);
}

static Job *job_new(Launcher *L, int kind)
{
    Job *j = (Job *)calloc(1, sizeof *j);
    if (!j) return NULL;
    j->kind = kind;
    j->phase = &L->phase;
    j->progress = &L->progress;
    return j;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
void launcher_init(Launcher *L)
{
    memset(L, 0, sizeof *L);
    scopy(L->builds_url, sizeof L->builds_url, BUILDS_URL);
    L->auto_cleanup = true;

    // Portable by default: builds live next to the launcher. If that folder is
    // read-only (e.g. Program Files) fall back to %LOCALAPPDATA%.
    scopy(L->data_dir, sizeof L->data_dir, plat_exe_dir());
    pjoin(L->versions_dir, sizeof L->versions_dir, L->data_dir, "versions");
    if (!dir_writable(L->versions_dir)) {
        const char *la = plat_local_appdata();
        if (la) {
            pjoin(L->data_dir, sizeof L->data_dir, la, DATA_FOLDER_NAME);
            pjoin(L->versions_dir, sizeof L->versions_dir, L->data_dir, "versions");
            plat_mkdirs(L->versions_dir);
        }
    }

    load_settings(L);
    rebuild(L);
    net_set_key(L->access_key);
    if (L->access_key[0]) {
        L->auth = AUTH_CHECKING;
        launcher_refresh(L);
    } else {
        // No key yet: installed builds stay playable, the UI asks for a key.
        L->auth = AUTH_NONE;
        L->refreshed_once = true;
        set_status(L, ST_INFO, "Enter your access key to download playtest builds.");
    }
}

bool launcher_sign_in(Launcher *L, const char *key)
{
    if (L->job) return false;
    char k[64];
    size_t n = 0;
    for (const char *p = key; *p && n < sizeof k - 1; p++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') k[n++] = c;
    }
    k[n] = 0;
    if (n < 16) {
        L->auth = AUTH_REFUSED;
        set_status(L, ST_ERR, "That doesn't look like an access key (MBZ-XXXXX-XXXXX-XXXXX-XXXXX).");
        return false;
    }
    scopy(L->access_key, sizeof L->access_key, k);
    L->key_saved = false;   // saved once the server accepts it
    net_set_key(L->access_key);
    L->auth = AUTH_CHECKING;
    return launcher_refresh(L);
}

void launcher_sign_out(Launcher *L)
{
    if (L->job) return;
    L->access_key[0] = 0;
    L->tester[0] = 0;
    L->key_saved = false;
    L->auth = AUTH_NONE;
    net_set_key("");
    free(L->remote);
    L->remote = NULL;
    L->nremote = 0;
    L->online = false;
    save_settings(L);
    rebuild(L);
    set_status(L, ST_INFO, "Signed out. Your key was removed from this PC.");
}

void launcher_update(Launcher *L)
{
    if (L->game && !plat_process_running(L->game)) {
        plat_process_close(L->game);
        L->game = NULL;
        L->game_name[0] = 0;
        set_status(L, ST_INFO, "Game closed. Thanks for playtesting!");
    }

    Job *j = L->job;
    if (!j || !plat_atomic_load(&j->done)) return;
    L->job = NULL;
    L->phase = PHASE_IDLE;

    if (j->kind == JOB_REFRESH) {
        L->refreshed_once = true;
        if (j->result == RES_AUTH) {
            key_refused(L, j->err);
        } else if (j->result == RES_OK) {
            free(L->remote);
            L->remote = j->files;
            L->nremote = j->nfiles;
            j->files = NULL;
            L->online = true;
            bool first = L->auth != AUTH_OK;
            L->auth = AUTH_OK;
            scopy(L->tester, sizeof L->tester, j->tester);
            if (!L->key_saved) {   // a newly entered key was accepted: remember it
                L->key_saved = true;
                save_settings(L);
            }
            rebuild(L);
            int n = 0, installed = 0;
            for (int i = 0; i < L->count; i++) {
                n += L->versions[i].remote;
                installed += L->versions[i].installed;
            }
            if (n == 0) set_status(L, ST_WARN, "No builds on the server yet.");
            else if (launcher_update_available(L)) set_status(L, ST_OK, "A new build is available!");
            else if (installed == 0) set_status(L, ST_INFO, "%d build%s available.", n, n == 1 ? "" : "s");
            else set_status(L, ST_OK, "Up to date. %d build%s on the server.", n, n == 1 ? "" : "s");
            if (first && L->tester[0] && n > 0 && !launcher_update_available(L))
                set_status(L, ST_OK, "Welcome, %s! %d build%s available.", L->tester, n, n == 1 ? "" : "s");
        } else {
            // Server unreachable: keep the key; a saved key stays "signed in" offline.
            L->online = false;
            if (L->auth == AUTH_CHECKING) L->auth = L->key_saved ? AUTH_OK : AUTH_NONE;
            if (!L->key_saved && L->auth != AUTH_OK) {
                L->access_key[0] = 0;
                net_set_key("");
            }
            rebuild(L);
            set_status(L, ST_ERR, "%s", j->err);
        }
    } else {
        char name[128];
        scopy(name, sizeof name, j->name);
        L->job_name[0] = 0;
        rebuild(L);
        int idx = launcher_find(L, name);
        const char *title = idx >= 0 ? L->versions[idx].title : name;
        if (j->result == RES_OK) {
            if (j->cleaned > 0)
                set_status(L, ST_OK, "Installed %s. Removed %d old build%s.", title, j->cleaned, j->cleaned == 1 ? "" : "s");
            else
                set_status(L, ST_OK, "Installed %s.", title);
            if (j->play_after && idx >= 0) launcher_play(L, idx);
        } else if (j->result == RES_CANCEL) {
            set_status(L, ST_INFO, "Download paused. Press RESUME to continue where it left off.");
        } else if (j->result == RES_AUTH) {
            key_refused(L, j->err);
        } else {
            set_status(L, ST_ERR, "%s", j->err);
        }
    }
    free(j->files);
    free(j);
}

void launcher_shutdown(Launcher *L)
{
    if (L->job) {
        L->progress.cancel = 1;
        // give a download a moment to close its file so it can be resumed later
        for (int i = 0; i < 30 && !plat_atomic_load(&L->job->done); i++) plat_sleep_ms(50);
    }
    if (L->game) {
        plat_process_close(L->game);   // the game keeps running
        L->game = NULL;
    }
    save_settings(L);
}

bool launcher_busy(const Launcher *L) { return L->job != NULL; }

bool launcher_refresh(Launcher *L)
{
    if (L->job || !L->access_key[0]) return false;
    Job *j = job_new(L, JOB_REFRESH);
    if (!j) return false;
    scopy(j->builds_url, sizeof j->builds_url, L->builds_url);
    L->job = j;
    L->phase = PHASE_REFRESH;
    if (!plat_thread_start(refresh_worker, j)) {
        L->job = NULL;
        L->phase = PHASE_IDLE;
        free(j);
        set_status(L, ST_ERR, "Could not start a worker thread.");
        return false;
    }
    return true;
}

bool launcher_install(Launcher *L, int idx, bool play_after)
{
    if (idx < 0 || idx >= L->count) return false;
    if (L->job) {
        set_status(L, ST_WARN, "Please wait for the current task to finish.");
        return false;
    }
    Version *v = &L->versions[idx];
    if (!v->remote) {
        set_status(L, ST_ERR, "This build is no longer on the server.");
        return false;
    }
    Job *j = job_new(L, JOB_INSTALL);
    if (!j) return false;
    scopy(j->name, sizeof j->name, v->name);
    scopy(j->file, sizeof j->file, v->file);
    scopy(j->version, sizeof j->version, v->version);
    scopy(j->builds_url, sizeof j->builds_url, L->builds_url);
    j->size = v->size;
    scopy(j->versions_dir, sizeof j->versions_dir, L->versions_dir);
    j->play_after = play_after;

    // Updating to the newest build: queue everything older for removal
    // (installed builds and paused downloads), except a build that is running.
    if (L->auto_cleanup && idx == launcher_latest(L)) {
        for (int i = 0; i < L->count && j->ncleanup < 32; i++) {
            const Version *o = &L->versions[i];
            if (i == idx || (!o->installed && !o->partial)) continue;
            if (natcmp(o->name, v->name) >= 0) continue;
            if (L->game && !strcmp(L->game_name, o->name)) continue;
            scopy(j->cleanup[j->ncleanup++], sizeof j->cleanup[0], o->name);
        }
    }

    L->progress.downloaded = 0;
    L->progress.total = -1;
    L->progress.cancel = 0;
    scopy(L->job_name, sizeof L->job_name, v->name);
    L->job = j;
    L->phase = PHASE_DOWNLOAD;
    if (!plat_thread_start(install_worker, j)) {
        L->job = NULL;
        L->phase = PHASE_IDLE;
        L->job_name[0] = 0;
        free(j);
        set_status(L, ST_ERR, "Could not start a worker thread.");
        return false;
    }
    set_status(L, ST_INFO, "Downloading %s...", v->title);
    return true;
}

void launcher_cancel(Launcher *L)
{
    if (L->job && L->phase == PHASE_DOWNLOAD) L->progress.cancel = 1;
}

bool launcher_play(Launcher *L, int idx)
{
    if (idx < 0 || idx >= L->count) return false;
    Version *v = &L->versions[idx];
    if (L->game) {
        set_status(L, ST_WARN, "The game is already running.");
        return false;
    }
    if (!v->installed) return launcher_install(L, idx, true);
    if (!v->exe[0]) {
        set_status(L, ST_ERR, "No game executable found in this build. Try deleting and reinstalling it.");
        return false;
    }
    char err[256];
    void *h = plat_launch(v->exe, err, sizeof err);
    if (!h) {
        set_status(L, ST_ERR, "%s", err);
        return false;
    }
    L->game = h;
    scopy(L->game_name, sizeof L->game_name, v->name);
    set_status(L, ST_OK, "Launched %s. Have fun!", v->title);
    return true;
}

bool launcher_can_delete(const Launcher *L, int idx)
{
    if (idx < 0 || idx >= L->count) return false;
    const Version *v = &L->versions[idx];
    if (!v->installed && !v->partial) return false;
    if (L->job && !strcmp(L->job_name, v->name)) return false;
    if (L->game && !strcmp(L->game_name, v->name)) return false;
    return true;
}

bool launcher_delete(Launcher *L, int idx)
{
    if (!launcher_can_delete(L, idx)) return false;
    Version *v = &L->versions[idx];
    char title[128], name[128], part[LPATH], zip[LPATH];
    scopy(title, sizeof title, v->title);
    scopy(name, sizeof name, v->name);
    bool ok = plat_remove_tree(v->dir);
    download_paths(L->versions_dir, name, part, zip);
    plat_remove_file(part);
    plat_remove_file(zip);
    rebuild(L);
    if (ok) set_status(L, ST_INFO, "Deleted %s.", title);
    else set_status(L, ST_ERR, "Could not fully delete %s. Close the game or any open Explorer windows and try again.", title);
    if (L->selected[0] && launcher_find(L, L->selected) < 0) launcher_select(L, "");
    return ok;
}

void launcher_open_folder(Launcher *L, int idx)
{
    if (idx >= 0 && idx < L->count && L->versions[idx].installed) {
        plat_shell_open(L->versions[idx].dir);
    } else {
        plat_mkdirs(L->versions_dir);
        plat_shell_open(L->versions_dir);
    }
}

void launcher_open_site(Launcher *L)
{
    (void)L;
    plat_shell_open(SITE_URL);
}

void launcher_select(Launcher *L, const char *name)
{
    scopy(L->selected, sizeof L->selected, name ? name : "");
    save_settings(L);
}

void launcher_set_auto_cleanup(Launcher *L, bool on)
{
    L->auto_cleanup = on;
    save_settings(L);
}

int launcher_latest(const Launcher *L)
{
    for (int i = 0; i < L->count; i++) if (L->versions[i].remote) return i;
    for (int i = 0; i < L->count; i++) if (L->versions[i].installed) return i;
    return -1;
}

int launcher_target(const Launcher *L)
{
    if (L->selected[0]) {
        int i = launcher_find(L, L->selected);
        if (i >= 0) return i;
    }
    return launcher_latest(L);
}

bool launcher_update_available(const Launcher *L)
{
    int latest = launcher_latest(L);
    if (latest < 0 || L->versions[latest].installed || !L->versions[latest].remote) return false;
    for (int i = 0; i < L->count; i++) if (L->versions[i].installed) return true;
    return false;
}

Action launcher_action(const Launcher *L)
{
    if (L->phase == PHASE_DOWNLOAD || L->phase == PHASE_EXTRACT || L->phase == PHASE_CLEANUP) return ACT_INSTALLING;
    int t = launcher_target(L);
    if (t < 0) return (L->phase == PHASE_REFRESH || !L->refreshed_once) ? ACT_LOADING : ACT_NONE;
    if (L->game) return ACT_RUNNING;
    const Version *v = &L->versions[t];
    if (v->installed) return ACT_PLAY;
    if (!v->remote) return ACT_NONE;
    if (L->phase == PHASE_REFRESH) return ACT_LOADING;
    if (v->partial) return ACT_RESUME;
    if (!L->selected[0] && launcher_update_available(L)) return ACT_UPDATE;
    return ACT_INSTALL;
}

void launcher_do_action(Launcher *L)
{
    int t = launcher_target(L);
    switch (launcher_action(L)) {
    case ACT_PLAY:    launcher_play(L, t); break;
    case ACT_INSTALL:
    case ACT_UPDATE:
    case ACT_RESUME:  launcher_install(L, t, true); break;
    default: break;
    }
}
