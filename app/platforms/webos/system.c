/* webOS platform layer: system services.
 *
 * Strategy (keep upstream merges trivial): the desktop Linux implementation is
 * compiled in-place with its public symbols renamed to sl_desktop_*; only the
 * functions that differ on an LG TV are re-implemented here and the rest
 * forward to desktop. New functions upstream adds to desktop/system.c are
 * picked up automatically; only a new *webOS-relevant* difference needs code
 * here.
 */
#define sl_system_init sl_desktop_system_init
#define sl_system_docked sl_desktop_system_docked
#define sl_system_data_dir sl_desktop_system_data_dir
#define sl_system_font sl_desktop_system_font
#define sl_system_log sl_desktop_system_log
#define sl_system_locale sl_desktop_system_locale
#define sl_system_shutdown sl_desktop_system_shutdown
#define sl_system_streaming_info sl_desktop_system_streaming_info
#include "../desktop/system.c"
#undef sl_system_init
#undef sl_system_docked
#undef sl_system_data_dir
#undef sl_system_font
#undef sl_system_log
#undef sl_system_locale
#undef sl_system_shutdown
#undef sl_system_streaming_info

#include "webos_config.h"
#include "webos_video.h"
#include <SDL.h>
#include <errno.h>
#include <limits.h>
#include <string.h>

/* Hint names of the webOS SDL2 backport (webosbrew/SDL-webOS). Spelled as
 * strings so this file also compiles against vanilla SDL2 for host checks;
 * unknown hints are ignored there. */
#define WEBOS_HINT_KEYS_BACK "SDL_WEBOS_ACCESS_POLICY_KEYS_BACK"
#define WEBOS_HINT_KEYS_EXIT "SDL_WEBOS_ACCESS_POLICY_KEYS_EXIT"
#define WEBOS_HINT_CURSOR_SLEEP "SDL_WEBOS_CURSOR_SLEEP_TIME"
#define WEBOS_HINT_REGISTER_APP "SDL_WEBOS_REGISTER_APP"
#define POINTER_IDLE_TEXT_(ms) #ms
#define POINTER_IDLE_TEXT(ms) POINTER_IDLE_TEXT_(ms)

static char app_root[PATH_MAX];
static char data_dir[PATH_MAX];

/* Package layout: <root>/bin/nsteamlink, <root>/fonts, <root>/appinfo.json. */
static void resolve_app_root(void) {
    if (app_root[0])
        return;
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) {
        snprintf(app_root, sizeof(app_root), ".");
        return;
    }
    exe[n] = 0;
    char *slash = strrchr(exe, '/');
    if (slash)
        *slash = 0; /* .../bin */
    slash = strrchr(exe, '/');
    if (slash && !strcmp(slash, "/bin"))
        *slash = 0; /* package root */
    snprintf(app_root, sizeof(app_root), "%s", exe);
}

bool sl_system_init(void) {
    resolve_app_root();
    /* Must precede SDL_Init (media init runs after platform init). Back/Exit
     * are delivered to the app instead of being handled by the system. */
    SDL_SetHint(WEBOS_HINT_KEYS_BACK, "true");
    SDL_SetHint(WEBOS_HINT_KEYS_EXIT, "true");
    /* Pointer hides after this idle time; OK is a mouse click while it shows
     * during a stream (pointer.h). */
    SDL_SetHint(WEBOS_HINT_CURSOR_SLEEP, POINTER_IDLE_TEXT(NSL_WEBOS_POINTER_IDLE_MS));
    SDL_SetHint(WEBOS_HINT_REGISTER_APP, "true");
    /* A TV must not dim while streaming; SDL-webOS maps this to the TV's
     * screensaver policy. */
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "0");
    return sl_desktop_system_init();
}

void sl_system_shutdown(void) {
    sl_desktop_system_shutdown();
}

/* "Docked" selects the Auto resolution (720p handheld / 1080p docked). With
 * the TV's hardware decoder Auto is 1080p; software decoding may not sustain
 * 1080p60 on every SoC, so there the default is a build option. */
bool sl_system_docked(void) {
    const char *env = getenv("NSL_WEBOS_AUTO_1080");
    if (env && *env)
        return *env == '1';
    return nsl_webos_ndl_available() || NSL_WEBOS_AUTO_1080;
}

/* $HOME is the app's own writable directory for webOS native apps. Fall back
 * to /tmp (non-persistent) so a missing HOME never blocks startup. */
const char *sl_system_data_dir(void) {
    const char *env = getenv("NSL_DATA_DIR");
    if (env && *env)
        return env;
    if (data_dir[0])
        return data_dir;
    const char *home = getenv("HOME");
    if (home && *home) {
        snprintf(data_dir, sizeof(data_dir), "%s/data", home);
        if (!mkdir(data_dir, 0700) || errno == EEXIST)
            return data_dir;
    }
    snprintf(data_dir, sizeof(data_dir), "/tmp/nsteamlink");
    mkdir(data_dir, 0700);
    return data_dir;
}

/* Fonts are shipped in the IPK (see scripts/webos/package.sh); index 0 is the
 * Latin UI font, index 1 the CJK font. */
const void *sl_system_font(int index, size_t *size, const char **path) {
    static char font_path[2][PATH_MAX + 32];
    *size = 0;
    *path = NULL;
    if (index > 1)
        return NULL;
    const char *custom = getenv(index == 0 ? "NSL_FONT" : "NSL_FONT_CJK");
    if (custom && *custom) {
        *path = custom;
        return NULL;
    }
    resolve_app_root();
    static const char *const names[2][2] = {{"ui.ttf", "ui.otf"}, {"cjk.ttc", "cjk.otf"}};
    for (int i = 0; i < 2; ++i) {
        snprintf(font_path[index], sizeof(font_path[index]), "%s/fonts/%s", app_root,
                 names[index][i]);
        if (!access(font_path[index], R_OK)) {
            *path = font_path[index];
            return NULL;
        }
    }
    /* Last resort: whatever the desktop build would try. */
    return sl_desktop_system_font(index, size, path);
}

/* stderr ends up in the TV's app log (journal / PmLog via the jailer). */
void sl_system_log(const char *message) {
#if NSL_DIAGNOSTICS
    if (message)
        fprintf(stderr, "[nsteamlink] %s\n", message);
#else
    (void)message;
#endif
}

/* The jailer usually provides no LANG. An explicit setting wins; otherwise
 * fall back to the desktop lookup (which ends in "en"). */
const char *sl_system_locale(void) {
    const char *env = getenv("NSL_LOCALE");
    if (env && *env)
        return env;
    return sl_desktop_system_locale();
}

sl_system_stream_info sl_system_streaming_info(void) {
    sl_system_stream_info info = sl_desktop_system_streaming_info();
    info.decoder_info = nsl_webos_ndl_available() ? "webOS NDL hardware decoding"
                                                  : "FFmpeg software decoding (webOS)";
    return info;
}
