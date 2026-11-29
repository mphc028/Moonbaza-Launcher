// Moonbaza playtest launcher - raylib UI, styled after moonbaza.com
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raylib.h"

#include "config.h"
#include "launcher.h"
#include "pixelfont.h"
#include "platform.h"

#define BASE_W   1040
#define BASE_H   660
#define MIN_W    900
#define MIN_H    580
#define HEADER_H 64
#define BAR_H    108
#define BORDER   4      // every box on moonbaza.com has a 4px border...
#define SHADOW   4      // ...and a hard 4px offset shadow

// Font sizes: TinyUnicode is drawn on a 16px grid, so only multiples of 16 stay crisp.
#define FS_SM 16
#define FS    32        // body text (same as the website)
#define FS_LG 48
#define FS_XL 64

// ---------------------------------------------------------------------------
// Theme (CSS variables from moonbaza.com)
// ---------------------------------------------------------------------------
static const Color C_BG         = {  11,  13,  20, 255 };   // --color-bg
static const Color C_SURFACE    = {  20,  24,  36, 255 };   // --color-surface
static const Color C_SURFACE_HI = {  28,  33,  50, 255 };
static const Color C_LINE       = {  38,  44,  61, 255 };   // --color-line
static const Color C_INK        = { 238, 241, 248, 255 };   // --color-ink
static const Color C_MUTED      = { 154, 163, 184, 255 };   // --color-muted
static const Color C_ACCENT     = { 255,  60, 172, 255 };   // --color-accent
static const Color C_OK         = {  88, 214, 141, 255 };
static const Color C_WARN       = { 255, 200,  64, 255 };
static const Color C_ERR        = { 255,  84,  96, 255 };

static Launcher L;
static Font gFont;
static bool gFontOk;
static bool gHot;          // mouse over something clickable this frame
static int gScale = 1;     // integer UI scale keeps the pixel art crisp
static Texture2D tLogo, tLogoSm, tBg, tEnemy1, tEnemy2, tCaps1, tCaps2;
static Texture2D tBtn, tBtnHi;   // 9-slice main button art, pre-scaled 2x

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------
static float Spacing(float size) { return gFontOk ? 0.0f : size / 10.0f; }

static void T(const char *s, float x, float y, float size, Color c)
{
    DrawTextEx(gFont, s, (Vector2){ floorf(x), floorf(y) }, size, Spacing(size), c);
}

static float TW(const char *s, float size) { return MeasureTextEx(gFont, s, size, Spacing(size)).x; }

// Text with the site's "text-shadow: 2px 2px #000"
static void TShadow(const char *s, float x, float y, float size, Color c)
{
    T(s, x + 2, y + 2, size, BLACK);
    T(s, x, y, size, c);
}

// Top y so that capital letters are vertically centred on cy
static float TY(float cy, float size) { return floorf(cy - size * (7.5f / 16.0f)); }

// The site's loader: letters hop 8px in two steps, each one 40ms behind the last
static void TBounce(const char *s, float x, float y, float size, Color c, double t)
{
    char ch[8];
    float cx = x;
    int i = 0;
    for (const char *p = s; *p; i++) {
        int bytes = 1;
        GetCodepointNext(p, &bytes);
        if (bytes < 1 || bytes > 4) bytes = 1;
        memcpy(ch, p, (size_t)bytes);
        ch[bytes] = 0;
        double ph = fmod(t + 10.0 - i * 0.04, 0.32);
        T(ch, cx, y + (ph < 0.16 ? 0 : -size / 4), size, c);
        cx += TW(ch, size);
        p += bytes;
    }
}

// Returns s, or a copy shortened with "..." so it fits maxw.
static const char *Fit(const char *s, float size, float maxw)
{
    static char bufs[4][512];
    static int bi = 0;
    if (TW(s, size) <= maxw) return s;
    char *b = bufs[bi++ & 3];
    size_t n = strlen(s);
    if (n > 500) n = 500;
    while (n > 0) {
        n--;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
        memcpy(b, s, n);
        strcpy(b + n, "...");
        if (TW(b, size) <= maxw) return b;
    }
    return "...";
}

static int DrawWrapped(const char *s, float x, float y, float size, float maxw, float lineh, int maxLines, Color c)
{
    char line[512];
    int lines = 0;
    const char *p = s;
    while (*p && lines < maxLines) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (lines == maxLines - 1) {
            T(Fit(p, size, maxw), x, y + lines * lineh, size, c);
            return lines + 1;
        }
        size_t best = 0, i = 0;
        for (;;) {
            size_t j = i;
            while (p[j] == ' ') j++;
            while (p[j] && p[j] != ' ') j++;
            if (j == i || j >= sizeof line) break;
            memcpy(line, p, j);
            line[j] = 0;
            if (best > 0 && TW(line, size) > maxw) break;
            best = j;
            i = j;
            if (!p[j]) break;
        }
        if (best == 0) best = strlen(p) < sizeof line - 1 ? strlen(p) : sizeof line - 1;
        memcpy(line, p, best);
        line[best] = 0;
        T(Fit(line, size, maxw), x, y + lines * lineh, size, c);
        lines++;
        p += best;
    }
    return lines;
}

// ---------------------------------------------------------------------------
// Pixel boxes & buttons
// ---------------------------------------------------------------------------
static void Clip(Rectangle r)
{
    BeginScissorMode((int)r.x * gScale, (int)r.y * gScale, (int)r.width * gScale, (int)r.height * gScale);
}

static void Card(Rectangle r)
{
    DrawRectangleRec((Rectangle){ r.x + SHADOW, r.y + SHADOW, r.width, r.height }, C_LINE);
    DrawRectangleRec(r, C_SURFACE);
    DrawRectangleLinesEx(r, BORDER, C_LINE);
}

typedef enum { BS_PRIMARY, BS_GHOST, BS_OUTLINE, BS_DANGER } BStyle;

// .btn-primary / .btn-ghost / .wishlist-button from the site: on hover the face
// lifts 2px (shadow grows to 6px), on press it sinks 2px (shadow shrinks to 2px).
static bool PixButton(Rectangle r, const char *label, BStyle st, bool en, float fs)
{
    Vector2 m = GetMousePosition();
    bool hov = en && CheckCollisionPointRec(m, r);
    bool down = hov && IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    if (hov) gHot = true;

    Color fill, text, border;
    switch (st) {
    case BS_PRIMARY: fill = C_ACCENT; text = C_BG; border = C_ACCENT; break;
    case BS_OUTLINE: fill = C_BG; text = C_ACCENT; border = C_ACCENT; break;
    case BS_DANGER:  fill = C_BG; text = C_ERR; border = C_ERR; break;
    default:         fill = hov ? C_SURFACE : C_BG; text = C_INK; border = C_LINE; break;
    }
    if (!en) {
        fill = C_BG;
        text = Fade(C_MUTED, 0.55f);
        border = C_LINE;
    } else if (hov && st != BS_GHOST) {
        fill = ColorBrightness(fill, 0.12f);
        border = ColorBrightness(border, 0.12f);
        if (st != BS_PRIMARY) text = ColorBrightness(text, 0.12f);
    }
    Color shadow = border;

    float off = down ? 2.0f : (hov ? -2.0f : 0.0f);
    DrawRectangleRec((Rectangle){ r.x + SHADOW, r.y + SHADOW, r.width, r.height }, shadow);
    Rectangle f = { r.x + off, r.y + off, r.width, r.height };
    DrawRectangleRec(f, fill);
    DrawRectangleLinesEx(f, BORDER, border);
    const char *lbl = Fit(label, fs, f.width - 16);
    T(lbl, f.x + (f.width - TW(lbl, fs)) / 2, TY(f.y + f.height / 2, fs), fs, text);
    return hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
}

static bool Checkbox(float x, float y, const char *label, bool on)
{
    Rectangle box = { x, y, 24, 24 };
    Rectangle hit = { x, y - 4, 24 + 12 + TW(label, FS), 32 };
    bool hov = CheckCollisionPointRec(GetMousePosition(), hit);
    if (hov) gHot = true;
    DrawRectangleRec(box, C_BG);
    DrawRectangleLinesEx(box, BORDER, hov ? C_ACCENT : C_LINE);
    if (on) DrawRectangleRec((Rectangle){ x + 8, y + 8, 8, 8 }, C_ACCENT);
    T(label, x + 36, TY(y + 12, FS), FS, hov ? C_INK : C_MUTED);
    return hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
}

static void FormatBytes(char *out, size_t n, double b)
{
    if (b >= 1024.0 * 1024 * 1024) snprintf(out, n, "%.2f GB", b / (1024.0 * 1024 * 1024));
    else if (b >= 1024.0 * 1024)   snprintf(out, n, "%.1f MB", b / (1024.0 * 1024));
    else                           snprintf(out, n, "%.0f KB", b / 1024.0);
}

static Color StatusColor(int kind)
{
    switch (kind) {
    case ST_OK:   return C_OK;
    case ST_WARN: return C_WARN;
    case ST_ERR:  return C_ERR;
    default:      return C_INK;
    }
}

// ---------------------------------------------------------------------------
// Background art (the website's hero: Background.png + drifting sprites)
// ---------------------------------------------------------------------------
// CSS: hero-drift, 0% -> -amp at 50% -> 0%, steps(n) over `period` seconds
static float Drift(double t, double period, double delay, int steps, float amp)
{
    double ph = fmod(t + delay + 1000.0 * period, period) / period;
    ph = floor(ph * steps) / steps;
    double v = ph < 0.5 ? ph * 2 : (1 - ph) * 2;
    return -2.0f * roundf((float)(v * amp) / 2.0f);   // whole art pixels
}

static void Sprite(Texture2D t, float x, float y, int s)
{
    if (t.id) DrawTextureEx(t, (Vector2){ floorf(x), floorf(y) }, 0, (float)s, WHITE);
}

static void DrawArt(Rectangle art, float contentX, double t)
{
    Clip(art);
    DrawRectangleRec(art, BLACK);
    if (tBg.id) {
        // object-fit: cover; object-position: center bottom; image-rendering: pixelated
        int s = (int)ceilf(fmaxf(art.width / tBg.width, art.height / tBg.height));
        if (s < 1) s = 1;
        float bw = (float)tBg.width * s, bh = (float)tBg.height * s;
        Sprite(tBg, art.x + (art.width - bw) / 2, art.y + art.height - bh, s);
    }
    const int s = 2;
    float bottom = art.y + art.height;
    float right = art.x + art.width;
    Sprite(tCaps1, right - tCaps1.width * s * 0.55f, art.y + art.height * 0.30f + Drift(t, 4, 1.6, 8, 8), s);
    Sprite(tEnemy1, right - tEnemy1.width * s - 8, bottom - tEnemy1.height * s + 30 + Drift(t, 4, 2.4, 8, 8), s);
    Sprite(tCaps2, contentX + 4, art.y + 30 + Drift(t, 5, 2.5, 3, 3), s);
    Sprite(tEnemy2, contentX - 40, bottom - tEnemy2.height * s - 18 + Drift(t, 4, 0.8, 8, 8), s);
    EndScissorMode();
}

// ---------------------------------------------------------------------------
// Header
// ---------------------------------------------------------------------------
static bool gKeyPanel;      // access-key panel opened from the header while signed in
static bool gTyping;        // a text field has the keyboard this frame (Enter must not press PLAY)
static char gKeyInput[48];

static void DrawHeader(float W, double t)
{
    DrawRectangleRec((Rectangle){ 0, 0, W, HEADER_H }, C_BG);
    DrawRectangleRec((Rectangle){ 0, HEADER_H - BORDER, W, BORDER }, C_LINE);   // border-bottom: 4px
    float midY = (HEADER_H - BORDER) / 2.0f;

    bool busy = launcher_busy(&L);
    bool signedIn = L.auth == AUTH_OK;
    Rectangle rb = { W - 24 - SHADOW - 120, 10, 120, 40 };
    if (PixButton(rb, L.phase == PHASE_REFRESH ? "..." : "Refresh", BS_GHOST, !busy && L.access_key[0], FS)) launcher_refresh(&L);
    Rectangle db = { rb.x - 16 - 130, 10, 130, 40 };
    if (PixButton(db, "Website", BS_GHOST, true, FS)) launcher_open_site(&L);
    float right = db.x;

    // signed in: the tester's name opens the access-key panel
    if (signedIn) {
        const char *who = L.tester[0] ? L.tester : "Account";
        float aw = fminf(fmaxf(TW(who, FS) + 32, 110), 190);
        Rectangle ab = { db.x - 16 - aw, 10, aw, 40 };
        if (PixButton(ab, who, gKeyPanel ? BS_OUTLINE : BS_GHOST, true, FS)) gKeyPanel = !gKeyPanel;
        right = ab.x;
    }

    const char *st;
    Color sc;
    if (L.auth == AUTH_CHECKING)                        { st = "Connecting"; sc = C_WARN; }
    else if (!signedIn)                                 { st = "Locked";     sc = C_WARN; }
    else if (L.online)                                  { st = "Online";     sc = C_OK; }
    else                                                { st = "Offline";    sc = C_ERR; }
    float sw = TW(st, FS);
    float sx = right - 24 - sw;
    bool blink = L.phase == PHASE_REFRESH && fmod(t, 0.64) > 0.32;
    DrawRectangleRec((Rectangle){ sx - 16, midY - 4, 8, 8 }, blink ? C_LINE : sc);
    T(st, sx, TY(midY, FS), FS, sc);

    float lx = 24;
    if (tLogoSm.id) {
        Sprite(tLogoSm, lx, (HEADER_H - BORDER - tLogoSm.height * 2) / 2.0f, 2);
        lx += tLogoSm.width * 2 + 18;
    }
    const char *sub = "Playtest launcher";
    if (lx + TW(sub, FS) + 24 < sx - 16) T(sub, lx, TY(midY, FS), FS, C_MUTED);
}

// ---------------------------------------------------------------------------
// Sidebar: build list
// ---------------------------------------------------------------------------
static float gScroll, gScrollTarget;
static double gConfirmUntil;
static char gConfirmName[128];

static void SelectItem(int k)
{
    gConfirmUntil = 0;
    launcher_select(&L, k < 0 ? "" : L.versions[k].name);
}

static void DrawSidebar(Rectangle sb)
{
    Card(sb);
    T("Builds", sb.x + 20, sb.y + 14, FS, C_INK);
    char cnt[16];
    snprintf(cnt, sizeof cnt, "%d", L.count);
    T(cnt, sb.x + sb.width - 20 - TW(cnt, FS), sb.y + 14, FS, C_MUTED);

    // footer: auto-cleanup toggle
    const float footH = 56;
    float footY = sb.y + sb.height - footH;
    DrawRectangleRec((Rectangle){ sb.x, footY, sb.width, BORDER }, C_LINE);
    if (Checkbox(sb.x + 20, footY + 18, "Auto-delete old builds", L.auto_cleanup))
        launcher_set_auto_cleanup(&L, !L.auto_cleanup);

    Rectangle area = { sb.x + 12, sb.y + 52, sb.width - 24, footY - (sb.y + 52) - 8 };
    const float ih = 64, gap = 8;
    float content = (L.count + 1) * (ih + gap) - gap;
    float maxScroll = fmaxf(0, content - area.height);
    Vector2 m = GetMousePosition();
    if (CheckCollisionPointRec(m, area)) gScrollTarget -= GetMouseWheelMove() * (ih + gap);
    gScrollTarget = fminf(fmaxf(gScrollTarget, 0), maxScroll);
    gScroll += (gScrollTarget - gScroll) * fminf(1, GetFrameTime() * 16);
    if (fabsf(gScrollTarget - gScroll) < 0.5f) gScroll = gScrollTarget;

    int latest = launcher_latest(&L);
    bool upd = launcher_update_available(&L);
    bool installing = L.phase == PHASE_DOWNLOAD || L.phase == PHASE_EXTRACT;

    Clip(area);
    for (int k = -1; k < L.count; k++) {
        float y = floorf(area.y + (k + 1) * (ih + gap) - gScroll);
        if (y + ih < area.y || y > area.y + area.height) continue;
        Rectangle r = { area.x, y, area.width - (maxScroll > 0 ? 12 : 0), ih };
        bool hov = CheckCollisionPointRec(m, r) && CheckCollisionPointRec(m, area);
        bool sel = k < 0 ? L.selected[0] == 0 : !strcmp(L.selected, L.versions[k].name);

        if (sel) {
            DrawRectangleRec(r, C_SURFACE_HI);
            DrawRectangleLinesEx(r, BORDER, C_ACCENT);
        } else if (hov) {
            DrawRectangleLinesEx(r, BORDER, C_LINE);
        }
        if (hov) {
            gHot = true;
            if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) SelectItem(k);
        }

        const char *t1, *t2, *badge = NULL;
        Color c1 = C_INK, bc = C_MUTED;
        if (k < 0) {
            t1 = "Latest build";
            c1 = C_ACCENT;
            t2 = latest >= 0 ? L.versions[latest].title : "Nothing yet";
            if (upd)                                               { badge = "Update"; bc = C_ACCENT; }
            else if (latest >= 0 && L.versions[latest].installed)  { badge = "Ready";  bc = C_OK; }
        } else {
            Version *v = &L.versions[k];
            t1 = v->title;
            t2 = v->tag[0] ? v->tag : (strcmp(v->title, v->name) ? v->name : (v->remote ? "Server" : "Local build"));
            if (installing && !strcmp(L.job_name, v->name)) { badge = "Installing"; bc = C_ACCENT; }
            else if (v->installed && !v->remote)              { badge = "Local";      bc = C_MUTED; }
            else if (v->installed)                            { badge = "Installed";  bc = C_OK; }
            else if (v->partial)                              { badge = "Paused";     bc = C_WARN; }
            else                                              { badge = "Cloud";      bc = C_MUTED; }
        }

        float x0 = r.x + 16, xr = r.x + r.width - 16;
        float bw = badge ? TW(badge, FS) : 0;
        if (badge) T(badge, xr - bw, r.y + 34, FS, bc);
        T(Fit(t1, FS, xr - x0), x0, r.y + 6, FS, c1);
        T(Fit(t2, FS, xr - x0 - bw - 12), x0, r.y + 34, FS, C_MUTED);
    }
    EndScissorMode();

    if (maxScroll > 0) {
        float th = fmaxf(32, area.height * area.height / content);
        float ty = area.y + (area.height - th) * (gScroll / maxScroll);
        DrawRectangleRec((Rectangle){ area.x + area.width - 6, floorf(ty), 6, floorf(th) }, C_LINE);
    }

    int cur = L.selected[0] ? launcher_find(&L, L.selected) : -1;
    if (IsKeyPressed(KEY_DOWN) && cur < L.count - 1) SelectItem(cur + 1);
    if (IsKeyPressed(KEY_UP) && cur > -1) SelectItem(cur - 1);
}

// ---------------------------------------------------------------------------
// Main column: logo, tagline, build card
// ---------------------------------------------------------------------------
static void Row(float x, float y, float w, const char *label, const char *value, Color vc)
{
    T(label, x, y, FS, C_MUTED);
    T(Fit(value, FS, w - 110), x + 110, y, FS, vc);
}

static void AppendKeyChars(char *buf, size_t cap, const char *src)
{
    size_t n = strlen(buf);
    for (const char *p = src; *p && n < cap - 1; p++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') buf[n++] = c;
    }
    buf[n] = 0;
}

// Single-line field for the access key: A-Z, 0-9 and '-', Ctrl+V pastes,
// Ctrl+Backspace clears. Returns true when Enter is pressed.
static bool KeyField(Rectangle r, char *buf, size_t cap, bool enabled, double now)
{
    gTyping = true;
    if (enabled) {
        int c;
        while ((c = GetCharPressed()) > 0) {
            char s[2] = { (char)(c < 128 ? c : 0), 0 };
            AppendKeyChars(buf, cap, s);
        }
        bool ctrl = IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL);
        if (ctrl && IsKeyPressed(KEY_V)) {
            const char *clip = GetClipboardText();
            if (clip) AppendKeyChars(buf, cap, clip);
        }
        if (IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) {
            if (ctrl) buf[0] = 0;
            else if (buf[0]) buf[strlen(buf) - 1] = 0;
        }
    }

    DrawRectangleRec(r, C_BG);
    DrawRectangleLinesEx(r, BORDER, enabled ? C_ACCENT : C_LINE);
    Clip((Rectangle){ r.x + BORDER, r.y, r.width - 2 * BORDER, r.height });
    float ty = TY(r.y + r.height / 2, FS);
    float tw = TW(buf, FS);
    float tx = r.x + 14;
    if (tw > r.width - 44) tx -= tw - (r.width - 44);   // keep the end visible
    if (buf[0]) T(buf, tx, ty, FS, C_INK);
    else T("MBZ-XXXXX-XXXXX-XXXXX-XXXXX", tx, ty, FS, Fade(C_MUTED, 0.45f));
    if (enabled && fmod(now, 1.0) < 0.5) DrawRectangleRec((Rectangle){ tx + tw + 2, ty + 22, 12, 4 }, C_ACCENT);
    EndScissorMode();

    return enabled && (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER));
}

// Access key: asked for until the server accepts one; afterwards opened from the header.
static void DrawKeyCard(float colX, float y, float colW, double now)
{
    const float pad = 20;
    float iw = colW - 2 * pad;
    bool signedIn = L.auth == AUTH_OK;
    bool checking = L.auth == AUTH_CHECKING;

    Rectangle r = { colX, y, colW, signedIn ? 196 : 270 };
    Card(r);
    float cy = r.y + 14;
    T("Access key", r.x + pad, cy, FS, C_ACCENT);
    cy += 30;

    if (signedIn) {
        char who[96];
        snprintf(who, sizeof who, "Signed in as %s", L.tester[0] ? L.tester : "tester");
        T(Fit(who, TW(who, FS_LG) <= iw ? FS_LG : FS, iw), r.x + pad, cy, TW(who, FS_LG) <= iw ? FS_LG : FS, C_INK);
        cy += 54;
        DrawWrapped("Your key is saved for this Windows account only. Signing out removes it from this PC.",
                    r.x + pad, cy, FS, iw, 28, 2, C_MUTED);
        cy += 62;
        if (PixButton((Rectangle){ r.x + pad, cy, 140, 40 }, "Sign out", BS_DANGER, !launcher_busy(&L), FS)) {
            launcher_sign_out(&L);
            gKeyPanel = false;
        }
        if (PixButton((Rectangle){ r.x + pad + 156, cy, 110, 40 }, "Back", BS_GHOST, true, FS)) gKeyPanel = false;
        return;
    }

    const char *title = "Enter your playtest key";
    float tfs = TW(title, FS_LG) <= iw ? FS_LG : FS;
    T(title, r.x + pad, cy, tfs, C_INK);
    cy += tfs + 10;
    DrawWrapped("Ask the Moonbaza team for your personal key. Paste it with Ctrl+V.",
                r.x + pad, cy, FS, iw, 28, 2, C_MUTED);
    cy += 64;

    Rectangle field = { r.x + pad, cy, iw - 150, 48 };
    bool submit = KeyField(field, gKeyInput, sizeof gKeyInput, !checking, now);
    Rectangle sb = { r.x + r.width - pad - 134 - SHADOW, cy + 4, 134, 40 };
    if (checking) {
        DrawRectangleRec((Rectangle){ sb.x + SHADOW, sb.y + SHADOW, sb.width, sb.height }, C_LINE);
        DrawRectangleRec(sb, C_BG);
        DrawRectangleLinesEx(sb, BORDER, C_LINE);
        TBounce("...", sb.x + (sb.width - TW("...", FS)) / 2, TY(sb.y + sb.height / 2, FS), FS, C_ACCENT, now);
    } else if (PixButton(sb, "Sign in", BS_OUTLINE, gKeyInput[0] != 0, FS) || (submit && gKeyInput[0])) {
        launcher_sign_in(&L, gKeyInput);
    }
    cy += 60;

    if (checking) T("Checking your key...", r.x + pad, cy, FS, C_MUTED);
    else if (L.auth == AUTH_REFUSED && L.status_kind == ST_ERR) T(Fit(L.status, FS, iw), r.x + pad, cy, FS, C_ERR);
}

static void DrawMain(Rectangle art, float colX, float colW, double now)
{
    float y = art.y + 20;

    // logo (pixelated, integer scale) + tagline
    int ls = (art.height >= 460 && colW >= tLogo.width * 2) ? 2 : 1;
    if (tLogo.id) {
        Sprite(tLogo, colX + (colW - tLogo.width * ls) / 2, y, ls);
        y += tLogo.height * ls + 12;
    }
    const char *tag = "A game by wade028";
    TShadow(tag, colX + (colW - TW(tag, FS)) / 2, y, FS, C_INK);
    y += 44;

    if (L.auth != AUTH_OK || gKeyPanel) {
        DrawKeyCard(colX, y, colW, now);
        return;
    }

    int t = launcher_target(&L);
    const float pad = 20;
    float iw = colW - 2 * pad;

    if (t < 0) {
        bool loading = L.phase == PHASE_REFRESH || !L.refreshed_once;
        Rectangle r = { colX, y, colW, 130 };
        Card(r);
        if (loading) {
            TBounce("Loading", r.x + pad, r.y + 18, FS_LG, C_ACCENT, now);
            T("Looking for builds on the server.", r.x + pad, r.y + 76, FS, C_MUTED);
        } else {
            T("Nothing to play yet", r.x + pad, r.y + 18, FS_LG, C_INK);
            DrawWrapped(L.online ? "No builds published yet. Press Refresh in a moment."
                                 : "Could not reach the server. Check your connection and press Refresh.",
                        r.x + pad, r.y + 70, FS, iw, 28, 2, C_MUTED);
        }
        return;
    }

    Version *v = &L.versions[t];
    bool latestSel = L.selected[0] == 0;
    int latest = launcher_latest(&L);
    bool newer = !latestSel && latest >= 0 && latest != t && L.versions[latest].remote;
    bool isJob = L.job_name[0] && !strcmp(L.job_name, v->name);
    bool running = L.game && !strcmp(L.game_name, v->name);
    bool hasButtons = v->installed || v->partial || newer;
    int rows = 1 + (v->version[0] ? 1 : 0) + (v->installed ? 1 : 0) + (newer ? 1 : 0);
    float titleFs = TW(v->title, FS_LG) <= iw ? FS_LG : FS;

    float h = 16 + 30 + (titleFs + 6) + 34 + rows * 32 + 8 + (hasButtons ? 56 : 0) + 12;
    Rectangle r = { colX, y, colW, h };
    Card(r);
    float cy = r.y + 14;

    T(latestSel ? "Latest build" : "Selected build", r.x + pad, cy, FS, C_ACCENT);
    cy += 30;
    T(Fit(v->title, titleFs, iw), r.x + pad, cy, titleFs, C_INK);
    cy += titleFs + 6;

    float tx = r.x + pad;
    if (v->tag[0]) {
        T(v->tag, tx, cy, FS, C_ACCENT);
        tx += TW(v->tag, FS) + 16;
    }
    if (strcmp(v->title, v->name)) T(Fit(v->name, FS, r.x + r.width - pad - tx), tx, cy, FS, C_MUTED);
    cy += 34;

    char st[160];
    Color sc = C_INK;
    if (isJob && L.phase == PHASE_DOWNLOAD) {
        if (L.progress.total > 0) snprintf(st, sizeof st, "Downloading %d%%", (int)(100.0 * L.progress.downloaded / L.progress.total));
        else snprintf(st, sizeof st, "Downloading...");
        sc = C_ACCENT;
    }
    else if (isJob && L.phase == PHASE_EXTRACT) { snprintf(st, sizeof st, "Installing..."); sc = C_ACCENT; }
    else if (isJob && L.phase == PHASE_CLEANUP) { snprintf(st, sizeof st, "Removing old builds..."); sc = C_ACCENT; }
    else if (running)                  { snprintf(st, sizeof st, "Running"); sc = C_OK; }
    else if (v->installed && v->exe[0]) { snprintf(st, sizeof st, v->remote ? "Installed" : "Installed (not on server)"); sc = C_OK; }
    else if (v->installed)             { snprintf(st, sizeof st, "No game .exe found"); sc = C_ERR; }
    else if (v->partial)               { snprintf(st, sizeof st, "Download paused"); sc = C_WARN; }
    else if (latestSel && launcher_update_available(&L)) { snprintf(st, sizeof st, "Update available"); sc = C_ACCENT; }
    else                               { snprintf(st, sizeof st, "Not installed"); sc = C_MUTED; }

    if (v->version[0]) {
        Row(r.x + pad, cy, iw, "Version", v->version, C_INK);
        cy += 32;
    }
    Row(r.x + pad, cy, iw, "Status", st, sc);
    cy += 32;
    if (v->installed) {
        Row(r.x + pad, cy, iw, "Folder", v->dir, C_INK);
        cy += 32;
    }
    if (newer) {
        Row(r.x + pad, cy, iw, "Newer", L.versions[latest].title, C_WARN);
        cy += 32;
    }
    cy += 8;

    if (hasButtons) {
        float bx = r.x + pad;
        if (v->installed) {
            if (PixButton((Rectangle){ bx, cy, 150, 40 }, "Open folder", BS_GHOST, true, FS)) launcher_open_folder(&L, t);
            bx += 150 + 16;
        }
        if (v->installed || v->partial) {
            bool can = launcher_can_delete(&L, t);
            bool confirming = gConfirmUntil > now && !strcmp(gConfirmName, v->name);
            const char *lbl = confirming ? "Sure?" : (v->installed ? "Delete" : "Discard");
            if (PixButton((Rectangle){ bx, cy, 110, 40 }, lbl, confirming ? BS_DANGER : BS_GHOST, can, FS)) {
                if (confirming) {
                    gConfirmUntil = 0;
                    launcher_delete(&L, t);
                } else {
                    gConfirmUntil = now + 3.0;
                    snprintf(gConfirmName, sizeof gConfirmName, "%s", v->name);
                }
            }
            bx += 110 + 16;
        }
        if (newer && bx + 140 <= r.x + r.width - pad) {
            if (PixButton((Rectangle){ bx, cy, 140, 40 }, "Use latest", BS_OUTLINE, true, FS)) SelectItem(-1);
        }
    }
}

// ---------------------------------------------------------------------------
// Bottom bar: version, PLAY, progress/status
// ---------------------------------------------------------------------------
static double gSpeed, gSampleT;
static int64_t gSampleB;
static bool gSampling;

static void UpdateSpeed(double now)
{
    if (L.phase != PHASE_DOWNLOAD) { gSampling = false; gSpeed = 0; return; }
    int64_t b = L.progress.downloaded;
    if (!gSampling) {
        if (b > 0) { gSampling = true; gSampleT = now; gSampleB = b; }
        return;
    }
    if (now - gSampleT >= 0.5) {
        double inst = (double)(b - gSampleB) / (now - gSampleT);
        gSpeed = gSpeed <= 0 ? inst : gSpeed * 0.75 + inst * 0.25;
        gSampleT = now;
        gSampleB = b;
    }
}

static float DownloadFrac(void)
{
    if (L.phase != PHASE_DOWNLOAD || L.progress.total <= 0) return 0;
    return (float)((double)L.progress.downloaded / (double)L.progress.total);
}

// Draws the 9-slice button art (2x scale: 2px corners -> 4, 4px base -> 8)
static void ButtonArt(Texture2D tex, Rectangle r, Color tint)
{
    NPatchInfo np = { (Rectangle){ 0, 0, (float)tex.width, (float)tex.height }, 4, 4, 4, 8, NPATCH_NINE_PATCH };
    DrawTextureNPatch(tex, np, r, (Vector2){ 0, 0 }, 0, tint);
}

static void DrawPlay(Rectangle pb, double now)
{
    Action a = launcher_action(&L);
    const Color shade = { 130, 34, 74, 255 };   // #82224a, the art's darkest pink
    // the face is everything above the 3px "3D" base; centre text on it
    float faceCy = pb.y + (pb.height - 6) / 2;

    if (tBtn.id) {
        if (a == ACT_INSTALLING || a == ACT_LOADING) {
            // the button itself is the progress bar: dimmed art, filled in full colour
            ButtonArt(tBtn, pb, (Color){ 70, 60, 90, 255 });
            float frac = 0;
            if (a == ACT_INSTALLING) frac = L.phase == PHASE_DOWNLOAD ? DownloadFrac() : 1.0f;
            float w = floorf(pb.width * frac / 4) * 4;
            bool pulse = a == ACT_INSTALLING && L.phase != PHASE_DOWNLOAD && fmod(now, 0.64) > 0.32;
            if (w > 0) {
                Clip((Rectangle){ pb.x, pb.y, w, pb.height });
                ButtonArt(pulse ? tBtnHi : tBtn, pb, WHITE);
                EndScissorMode();
            }
            if (a == ACT_LOADING) {
                const char *lbl = "Loading";
                TBounce(lbl, pb.x + (pb.width - TW(lbl, FS_LG)) / 2, TY(faceCy, FS_LG), FS_LG, C_INK, now);
            } else {
                char lbl[32];
                if (L.phase == PHASE_DOWNLOAD && L.progress.total > 0) snprintf(lbl, sizeof lbl, "%d%%", (int)(frac * 100));
                else snprintf(lbl, sizeof lbl, "%s", L.phase == PHASE_DOWNLOAD ? "Connecting" : L.phase == PHASE_CLEANUP ? "Cleaning" : "Installing");
                float fs = TW(lbl, FS_XL) <= pb.width - 24 ? FS_XL : FS_LG;
                float tx = pb.x + (pb.width - TW(lbl, fs)) / 2, ty = TY(faceCy, fs);
                T(lbl, tx, ty + 2, fs, shade);
                T(lbl, tx, ty, fs, WHITE);
            }
            return;
        }

        const char *label = "Play";
        bool en = true;
        switch (a) {
        case ACT_PLAY:    label = "Play"; break;
        case ACT_INSTALL: label = "Install"; break;
        case ACT_UPDATE:  label = "Update"; break;
        case ACT_RESUME:  label = "Resume"; break;
        case ACT_RUNNING: label = "Running"; en = false; break;
        default:          label = "No builds"; en = false; break;
        }
        bool hov = en && CheckCollisionPointRec(GetMousePosition(), pb);
        bool down = hov && IsMouseButtonDown(MOUSE_BUTTON_LEFT);
        if (hov) gHot = true;

        Rectangle r = pb;
        if (down) r.y += 2;   // pressed: sink into the base
        ButtonArt(hov ? tBtnHi : tBtn, r, en ? WHITE : (Color){ 90, 90, 110, 255 });

        float fs = TW(label, FS_XL) <= pb.width - 24 ? FS_XL : FS_LG;
        float tx = r.x + (r.width - TW(label, fs)) / 2, ty = TY(faceCy + (down ? 2 : 0), fs);
        T(label, tx, ty + 2, fs, en ? shade : C_BG);
        T(label, tx, ty, fs, en ? WHITE : C_MUTED);

        if (en && ((hov && IsMouseButtonReleased(MOUSE_BUTTON_LEFT)) || (IsKeyPressed(KEY_ENTER) && !gTyping))) launcher_do_action(&L);
        return;
    }

    // Fallback if the button art is missing: flat site-style button
    if (a == ACT_INSTALLING || a == ACT_LOADING) {
        // Busy: dark face with a blocky pink fill, like a pixel progress bar
        DrawRectangleRec((Rectangle){ pb.x + SHADOW, pb.y + SHADOW, pb.width, pb.height }, C_LINE);
        DrawRectangleRec(pb, C_BG);
        DrawRectangleLinesEx(pb, BORDER, a == ACT_LOADING ? C_LINE : C_ACCENT);
        Rectangle in = { pb.x + 8, pb.y + 8, pb.width - 16, pb.height - 16 };
        if (a == ACT_INSTALLING) {
            float frac = L.phase == PHASE_DOWNLOAD ? DownloadFrac() : 1.0f;
            float w = floorf(in.width * frac / 8) * 8;
            bool pulse = L.phase != PHASE_DOWNLOAD && fmod(now, 0.64) > 0.32;
            if (w > 0) DrawRectangleRec((Rectangle){ in.x, in.y, w, in.height }, pulse ? ColorBrightness(C_ACCENT, -0.25f) : C_ACCENT);
            char lbl[32];
            if (L.phase == PHASE_DOWNLOAD && L.progress.total > 0) snprintf(lbl, sizeof lbl, "%d%%", (int)(frac * 100));
            else snprintf(lbl, sizeof lbl, "%s", L.phase == PHASE_DOWNLOAD ? "Connecting" : L.phase == PHASE_CLEANUP ? "Cleaning" : "Installing");
            float fs = TW(lbl, FS_LG) <= in.width - 16 ? FS_LG : FS;
            TShadow(lbl, pb.x + (pb.width - TW(lbl, fs)) / 2, TY(pb.y + pb.height / 2, fs), fs, C_INK);
        } else {
            const char *lbl = "Loading";
            TBounce(lbl, pb.x + (pb.width - TW(lbl, FS_LG)) / 2, TY(pb.y + pb.height / 2, FS_LG), FS_LG, C_ACCENT, now);
        }
        return;
    }

    const char *label = "PLAY";
    bool en = true;
    switch (a) {
    case ACT_PLAY:    label = "PLAY"; break;
    case ACT_INSTALL: label = "INSTALL"; break;
    case ACT_UPDATE:  label = "UPDATE"; break;
    case ACT_RESUME:  label = "RESUME"; break;
    case ACT_RUNNING: label = "RUNNING"; en = false; break;
    default:          label = "NO BUILDS"; en = false; break;
    }
    float fs = TW(label, FS_XL) <= pb.width - 32 ? FS_XL : FS_LG;
    if (PixButton(pb, label, BS_PRIMARY, en, fs)) launcher_do_action(&L);
    if (en && IsKeyPressed(KEY_ENTER) && !gTyping) launcher_do_action(&L);
}

static void DrawBottomBar(float W, float H, double now)
{
    float top = H - BAR_H;
    DrawRectangleRec((Rectangle){ 0, top, W, BAR_H }, C_BG);
    DrawRectangleRec((Rectangle){ 0, top, W, BORDER }, C_LINE);   // border-top: 4px

    // progress along the top border
    if (L.phase == PHASE_DOWNLOAD && L.progress.total > 0) {
        DrawRectangleRec((Rectangle){ 0, top, floorf(W * DownloadFrac() / 8) * 8, BORDER }, C_ACCENT);
    } else if (L.phase != PHASE_IDLE) {
        float seg = 96;
        float pos = floorf(((float)fmod(now * 0.8, 1.0) * (W + seg) - seg) / 16) * 16;
        DrawRectangleRec((Rectangle){ pos, top, seg, BORDER }, C_ACCENT);
    }

    // 2x the button art's native 132x35
    Rectangle pb = { floorf(W / 2 - 132), top + 19, 264, 70 };

    int t = launcher_target(&L);
    float lx = 24, lw = pb.x - lx - 28;
    T(L.selected[0] ? "Version" : "Version - latest", lx, top + 16, FS, C_MUTED);
    if (t >= 0) {
        T(Fit(L.versions[t].title, FS, lw), lx, top + 44, FS, C_INK);
        const char *tag = L.versions[t].tag[0] ? L.versions[t].tag : L.versions[t].name;
        T(Fit(tag, FS, lw), lx, top + 72, FS, C_ACCENT);
    } else {
        T("-", lx, top + 44, FS, C_MUTED);
    }

    DrawPlay(pb, now);

    float rx0 = pb.x + pb.width + SHADOW + 28, rx1 = W - 24;
    float rw = rx1 - rx0;
    if (L.phase == PHASE_DOWNLOAD) {
        Rectangle cb = { rx1 - SHADOW - 100, top + 34, 100, 40 };
        if (PixButton(cb, "Cancel", BS_GHOST, true, FS)) launcher_cancel(&L);
        float tw = cb.x - 16 - rx0;
        char l1[96], l2[96], l3[96], a[32], b[32], s[32];
        int64_t d = L.progress.downloaded, tot = L.progress.total;
        snprintf(l1, sizeof l1, "%s", d > 0 ? "Downloading" : "Connecting...");
        FormatBytes(a, sizeof a, (double)d);
        if (tot > 0) {
            FormatBytes(b, sizeof b, (double)tot);
            snprintf(l2, sizeof l2, "%s / %s", a, b);
        } else {
            snprintf(l2, sizeof l2, "%s", a);
        }
        l3[0] = 0;
        if (tot > 0 && gSpeed > 1) {
            FormatBytes(s, sizeof s, gSpeed);
            int eta = (int)((double)(tot - d) / gSpeed);
            snprintf(l3, sizeof l3, "%s/s - %d:%02d left", s, eta / 60, eta % 60);
        }
        T(Fit(l1, FS, tw), rx0, top + 16, FS, C_INK);
        T(Fit(l2, FS, tw), rx0, top + 44, FS, C_MUTED);
        T(Fit(l3, FS, tw), rx0, top + 72, FS, C_MUTED);
    } else if (L.phase == PHASE_EXTRACT || L.phase == PHASE_CLEANUP) {
        TBounce(L.phase == PHASE_EXTRACT ? "Installing" : "Cleaning up", rx0, top + 24, FS, C_ACCENT, now);
        T(Fit(L.phase == PHASE_EXTRACT ? "Unpacking files..." : "Removing old builds...", FS, rw), rx0, top + 56, FS, C_MUTED);
    } else if (L.phase == PHASE_REFRESH) {
        TBounce("Loading", rx0, top + 24, FS, C_ACCENT, now);
        T(Fit("Checking for new builds...", FS, rw), rx0, top + 56, FS, C_MUTED);
    } else if (L.status[0]) {
        Color c = StatusColor(L.status_kind);
        DrawRectangleRec((Rectangle){ rx0, top + 24, 8, 8 }, L.status_kind == ST_INFO ? C_ACCENT : c);
        DrawWrapped(L.status, rx0 + 20, top + 14, FS, rw - 20, 28, 3, L.status_kind == ST_ERR ? C_ERR : C_INK);
    }
}

// ---------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------
static Texture2D LoadResTexture(const char *name)
{
    Texture2D t = { 0 };
    int n = 0;
    const unsigned char *d = plat_resource(name, &n);
    if (!d || n <= 0) return t;
    Image im = LoadImageFromMemory(".png", d, n);
    if (!im.data) return t;
    t = LoadTextureFromImage(im);
    UnloadImage(im);
    SetTextureFilter(t, TEXTURE_FILTER_POINT);
    return t;
}

// Pre-scales pixel art 2x (nearest neighbour) so 9-slice borders keep chunky pixels
static Texture2D LoadResTexture2x(const char *name)
{
    Texture2D t = { 0 };
    int n = 0;
    const unsigned char *d = plat_resource(name, &n);
    if (!d || n <= 0) return t;
    Image im = LoadImageFromMemory(".png", d, n);
    if (!im.data) return t;
    ImageResizeNN(&im, im.width * 2, im.height * 2);
    t = LoadTextureFromImage(im);
    UnloadImage(im);
    SetTextureFilter(t, TEXTURE_FILTER_POINT);
    return t;
}

static void LoadPixelFont(void)
{
    int cps[256];
    int n = 0;
    for (int c = 32; c <= 126; c++) cps[n++] = c;
    for (int c = 160; c <= 255; c++) cps[n++] = c;

    int size = 0;
    const unsigned char *d = plat_resource("FONT_NORMAL", &size);
    if (d && size > 0) {
        gFont = LoadPixelFontFromMemory(d, size, 16, cps, n);
        gFontOk = gFont.texture.id != 0 && gFont.glyphCount > 0;
    }
    if (!gFontOk) gFont = GetFontDefault();
}

static void SetupWindow(void)
{
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(BASE_W, BASE_H, LAUNCHER_TITLE);
    SetExitKey(KEY_NULL);
    SetTargetFPS(60);

    // Integer UI scale for high-DPI screens so pixel art stays sharp
    float dpi = GetWindowScaleDPI().x;
    int mon = GetCurrentMonitor();
    int mw = GetMonitorWidth(mon), mh = GetMonitorHeight(mon);
    int s = (int)floorf(dpi + 0.25f);   // 1.75x and up -> 2x
    while (s > 1 && (BASE_W * s > mw * 0.95f || BASE_H * s > mh * 0.9f)) s--;
    if (s < 1) s = 1;
    gScale = s;
    SetWindowMinSize(MIN_W * s, MIN_H * s);
    if (s > 1) {
        SetWindowSize(BASE_W * s, BASE_H * s);
        Vector2 mp = GetMonitorPosition(mon);
        SetWindowPosition((int)mp.x + (mw - BASE_W * s) / 2, (int)mp.y + (mh - BASE_H * s) / 2);
    }
    SetMouseScale(1.0f / s, 1.0f / s);

    int n = 0;
    const unsigned char *d = plat_resource("IMG_ICON", &n);
    if (d) {
        Image icon = LoadImageFromMemory(".png", d, n);
        if (icon.data) {
            ImageFormat(&icon, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
            ImageResizeNN(&icon, 64, 64);
            SetWindowIcon(icon);
            UnloadImage(icon);
        }
    }
}

int main(void)
{
    SetupWindow();
    LoadPixelFont();
    tLogo   = LoadResTexture("IMG_LOGO");
    tLogoSm = LoadResTexture("IMG_LOGO_SM");
    tBg     = LoadResTexture("IMG_BG");
    tEnemy1 = LoadResTexture("IMG_ENEMY1");
    tEnemy2 = LoadResTexture("IMG_ENEMY2");
    tCaps1  = LoadResTexture("IMG_CAPS1");
    tCaps2  = LoadResTexture("IMG_CAPS2");
    tBtn    = LoadResTexture2x("IMG_BTN");
    tBtnHi  = LoadResTexture2x("IMG_BTN_HI");

    launcher_init(&L);

#ifdef LAUNCHER_DEBUG_HOOKS
    // Test-only: LAUNCHER_SCREENSHOT=file.png saves a screenshot and exits;
    // LAUNCHER_TEST_INSTALL=1 starts installing the target build (without playing).
    const char *shot = getenv("LAUNCHER_SCREENSHOT");
    bool testInstall = getenv("LAUNCHER_TEST_INSTALL") != NULL;
    if (getenv("LAUNCHER_TEST_KEY")) launcher_sign_in(&L, getenv("LAUNCHER_TEST_KEY"));
    int shotFrame = getenv("LAUNCHER_SCREENSHOT_FRAME") ? atoi(getenv("LAUNCHER_SCREENSHOT_FRAME")) : 240;
    int frame = 0;
#endif
    bool wasRunning = false;
    MouseCursor cursor = MOUSE_CURSOR_DEFAULT;

    while (!WindowShouldClose()) {
        launcher_update(&L);
        double now = GetTime();
        UpdateSpeed(now);

        bool running = L.game != NULL;
        if (running && !wasRunning) MinimizeWindow();
        if (!running && wasRunning) RestoreWindow();
        wasRunning = running;

        if (IsKeyPressed(KEY_F5) && !launcher_busy(&L)) launcher_refresh(&L);

        float W = floorf((float)GetScreenWidth() / gScale), H = floorf((float)GetScreenHeight() / gScale);
        Rectangle art = { 0, HEADER_H, W, H - HEADER_H - BAR_H };
        Rectangle sb = { 24, HEADER_H + 24, 316, art.height - 24 - 24 - SHADOW };
        float colX0 = sb.x + sb.width + SHADOW + 28;
        float colW = fminf(560, W - colX0 - 28);
        float colX = floorf(colX0 + (W - 28 - colX0 - colW) / 2);

        gHot = false;
        gTyping = false;
        if (L.auth == AUTH_OK && gKeyInput[0]) memset(gKeyInput, 0, sizeof gKeyInput);   // accepted: wipe the copy
        BeginDrawing();
        ClearBackground(C_BG);
        Camera2D cam = { 0 };
        cam.zoom = (float)gScale;
        BeginMode2D(cam);

        DrawArt(art, colX0, now);
        DrawSidebar(sb);
        DrawMain(art, colX, colW, now);
        DrawHeader(W, now);
        DrawBottomBar(W, H, now);

        EndMode2D();
        EndDrawing();

        MouseCursor want = gHot ? MOUSE_CURSOR_POINTING_HAND : MOUSE_CURSOR_DEFAULT;
        if (want != cursor) { SetMouseCursor(want); cursor = want; }

#ifdef LAUNCHER_DEBUG_HOOKS
        frame++;
        if (testInstall && L.refreshed_once && !launcher_busy(&L)) {
            testInstall = false;
            launcher_install(&L, launcher_target(&L), false);
        }
        if (shot && frame == shotFrame) { TakeScreenshot(shot); break; }
#endif
    }

    launcher_shutdown(&L);
    Texture2D *texs[] = { &tLogo, &tLogoSm, &tBg, &tEnemy1, &tEnemy2, &tCaps1, &tCaps2, &tBtn, &tBtnHi };
    for (size_t i = 0; i < sizeof texs / sizeof texs[0]; i++) if (texs[i]->id) UnloadTexture(*texs[i]);
    if (gFontOk) UnloadFont(gFont);
    CloseWindow();
    return 0;
}
