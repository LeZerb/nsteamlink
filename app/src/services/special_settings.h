#pragma once
#include <stdbool.h>
/* Only sources with a working input path belong in the current schema/UI. */
/* 0 on platforms without a Capture button to send the Steam button (set by
 * the platform's cmake): no "Steam Guide button" entry, always Off. */
#ifndef NSL_GUIDE_KEY_OPTION
#define NSL_GUIDE_KEY_OPTION 1
#endif
/* Likewise for the Switch's in-place updater ("Check for updates") and HOME
 * Menu shortcut ("Add to HOME Menu"): 0 hides the entries. */
#ifndef NSL_UPDATE_OPTION
#define NSL_UPDATE_OPTION 1
#endif
#ifndef NSL_SHORTCUT_OPTION
#define NSL_SHORTCUT_OPTION 1
#endif
/* 1 on platforms whose input the Help page describes (webOS): "Help" on Home. */
#ifndef NSL_HELP_OPTION
#define NSL_HELP_OPTION 0
#endif
typedef enum sl_guide_key {
    SL_GUIDE_KEY_OFF = 0,
    SL_GUIDE_KEY_CAPTURE = 1,
} sl_guide_key;
static inline bool sl_guide_key_valid(sl_guide_key key) {
    return key == SL_GUIDE_KEY_OFF || key == SL_GUIDE_KEY_CAPTURE;
}
/* Independent application policy. Missing files default to Capture; v1 bool
 * preferences migrate without changing an explicit Off selection. */
sl_guide_key sl_special_settings_load(const char *directory);
bool sl_special_settings_save(const char *directory, sl_guide_key key);
