// Launcher configuration. Edit these values and rebuild.
#ifndef CONFIG_H
#define CONFIG_H

#define LAUNCHER_TITLE    "Moonbaza Launcher"
#define LAUNCHER_VERSION  "1.0.0"
#define GAME_NAME         "MOONBAZA"

// Executable to launch inside each build (falls back to any .exe that is not
// UnityCrashHandler if this one is missing).
#define GAME_EXE_NAME     "Moonbaza.exe"

// Website API serving builds.txt and the build zips (uploaded by the Unity
// Release Builder: Moonbaza > Build > Release Builder). Every request needs a
// tester access key (php artisan tester:add "Name" on the server).
// Can also be overridden at runtime with "builds_url=..." in launcher.ini.
#define BUILDS_URL        "https://moonbaza.com/api/launcher/"

// Opened by the header's "Website" button.
#define SITE_URL          "https://moonbaza.com"

// Used under %LOCALAPPDATA% when the launcher's own folder is not writable.
#define DATA_FOLDER_NAME  "MoonbazaLauncher"

#endif
