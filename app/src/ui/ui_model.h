#pragma once
#include "build_identity.h"
#include "services/auth_store.h"
#include "services/i18n.h"
#include "services/network_test.h"
#include "services/video_settings.h"
#include "services/special_settings.h"

typedef enum sl_page {
    SL_HOME,
    SL_PAIRING,
    SL_SAVING,
    SL_CONNECTING,
    SL_NETWORK_TEST,
    SL_NETWORK_RESULT,
    SL_PIN,
    SL_STREAM,
    SL_MENU,
    SL_SHORTCUT,
    SL_INSTALLING,
    SL_INSTALL_RESULT,
    SL_UPDATE,
    SL_UPDATING,
    SL_UPDATE_RESULT,
    SL_SETTINGS,
    SL_AV_SETTINGS,
    SL_NETWORK_SETTINGS,
    SL_HOST_SETTINGS,
    SL_APP_SETTINGS,
    SL_GUIDE_KEY,
    SL_DIALOG_FOCUS,
    SL_HELP,
    SL_ABOUT,
    SL_TEST_HOST, /* which PC the network test is for */
    SL_MANUAL,
    SL_QUALITY,
    SL_RESOLUTION,
    SL_BANDWIDTH,
    SL_LANGUAGE,
    SL_FORGET,
    SL_END_GAME,
    SL_DISCONNECT,
    SL_EXIT,
    SL_STOPPING,
    SL_ERROR,
    SL_CLOSING
} sl_page;
typedef enum sl_action {
    SL_NONE,
    SL_ACCEPT,
    SL_BACK,
    SL_LEFT,
    SL_RIGHT,
    SL_UP,
    SL_DOWN,
    SL_PREV_HOST,
    SL_NEXT_HOST,
    SL_SELECT_HOST,
    SL_START,
    SL_RECENT,
    SL_OPEN_MENU,
    SL_DEBUG,
    SL_OPEN_SETTINGS,
    SL_OPEN_HELP,
    SL_OPEN_ABOUT,
    SL_OPEN_AV_SETTINGS,
    SL_OPEN_NETWORK_SETTINGS,
    SL_OPEN_HOST_SETTINGS,
    SL_OPEN_APP_SETTINGS,
    SL_OPEN_GUIDE_KEY,
    SL_OPEN_DIALOG_FOCUS,
    SL_OPEN_ADD,
    SL_OPEN_REMOTE_PAIR,
    SL_OPEN_SHORTCUT,
    SL_CONFIRM_SHORTCUT,
    SL_OPEN_MANUAL,
    SL_OPEN_QUALITY,
    SL_OPEN_RESOLUTION,
    SL_OPEN_BANDWIDTH,
    SL_OPEN_LANGUAGE,
    SL_SET_LANGUAGE,
    SL_OPEN_FORGET,
    SL_CONFIRM_FORGET,
    SL_OPEN_END_GAME,
    SL_CONFIRM_END_GAME,
    SL_OPEN_DISCONNECT,
    SL_CONFIRM_STOP,
    SL_CONFIRM_EXIT,
    SL_DIGIT,
    SL_ERASE,
    SL_SUBMIT,
    SL_SET_QUALITY,
    SL_SET_RESOLUTION,
    SL_SET_BANDWIDTH,
    SL_SOUND,
    SL_FEC,
    SL_RETRY,
    SL_UPDATE_CHECK,
    SL_SET_GUIDE_KEY,
    SL_SET_DIALOG_FOCUS,
    SL_CONFIRM_UPDATE,
    SL_SKIP_UPDATE,
    SL_FINISH_UPDATE,
    SL_RUN_NETWORK_TEST,
    SL_SELECT_TEST_HOST,
    SL_TEST_DECIDE,
    SL_RECONNECT /* stream menu: new session, the game keeps running */
} sl_action;
typedef enum sl_command_type {
    SL_CMD_NONE,
    SL_CMD_PAIR,
    SL_CMD_STREAM,
    SL_CMD_CANCEL,
    SL_CMD_END_GAME,
    SL_CMD_STOP,
    SL_CMD_EXIT,
    SL_CMD_SAVE,
    SL_CMD_SHORTCUT,
    SL_CMD_MANUAL,
    SL_CMD_UPDATE,
    SL_CMD_IGNORE_UPDATE,
    SL_CMD_REMOTE_PAIR,
    SL_CMD_TEST_CONFIRM,
    SL_CMD_FORGET
} sl_command_type;
typedef struct sl_command {
    sl_command_type type;
    uint64_t generation;
    sl_host host;
    uint64_t game_id;
    uint32_t quality;
    uint32_t bitrate_kbps;
    bool unreliable_fec;
    sl_resolution resolution;
    bool test_only, accept_recommendation, security_pin_retry;
    sl_language language;
    bool update_check, confirm_first;
    sl_guide_key guide_key;
    char text[64];
} sl_command;
typedef enum sl_control_kind {
    SL_CONTROL_ACTION,
    SL_CONTROL_SUBMENU,
    SL_CONTROL_TOGGLE,
    SL_CONTROL_RADIO,
    SL_CONTROL_CHECKBOX
} sl_control_kind;
typedef struct sl_control {
    int id, x, y, w, h;
    sl_action action;
    int arg;
    bool primary, disabled;
    sl_control_kind kind;
    char value[80];
    char label[160];
} sl_control;
typedef struct sl_label {
    int x, y, size;
    bool center;
    int center_x; /* Zero means the canvas centre; host status uses its tab centre. */
    bool muted, pairing, after_previous;
    char text[192];
} sl_label;
typedef struct sl_layout {
    sl_control controls[48];
    int count;
    sl_label labels[16];
    int label_count;
    bool fullscreen, dialog, drawer, compact;
    int panel_x, panel_y, panel_w, panel_h, offset_x, offset_y;
    float opacity;
    char title[128];
} sl_layout;
#define SL_CARD_WIDTH  440
#define SL_CARD_HEIGHT 270
#define SL_CARD_STEP   464
#define SL_CARD_Y      300
#define SL_GAMES_LEFT  52
#define SL_GAMES_WIDTH 1176

/* Switch-only questions (HOME shortcut, update) that keep one fixed A and one
 * fixed B action, shown with their symbols. Every other dialog has plain
 * choices: move between them, A confirms, B closes the dialog. */
static inline bool sl_ui_fixed_keys(sl_page p) {
    return p == SL_SHORTCUT || p == SL_UPDATE || p == SL_UPDATE_RESULT;
}
typedef enum sl_ui_cue {
    SL_CUE_NONE,
    SL_CUE_MOVE,
    SL_CUE_CONFIRM,
    SL_CUE_BACK,
    SL_CUE_TOGGLE,
    SL_CUE_COUNT
} sl_ui_cue;
/* Live discovery evidence only; never stored in the pairing profile. */
typedef enum sl_discovery_source {
    SL_DISCOVERY_NONE,
    SL_DISCOVERY_LAN,
    SL_DISCOVERY_INTERNET,
    SL_DISCOVERY_UNKNOWN
} sl_discovery_source;
typedef struct sl_host_discovery {
    uint64_t host_id;
    sl_discovery_source source;
} sl_host_discovery;
typedef struct sl_ui_model {
    sl_resolution resolution;
    sl_network_test_view network_test;
    uint64_t settings_revision;
    sl_ui_cue cue;
    uint64_t cue_serial, move_sound_at;
    sl_auth_store store;
    sl_host_discovery discoveries[SL_HOST_LIMIT];
    sl_page page, stack[8];
    int focus_stack[8];
    int depth;
    bool streaming, debug, network_ok, closing, leaving, ending_game;
    bool cloud_ready; /* Live anonymous CM session, never persisted in the profile. */
    bool adding_host; /* UI-only final tab; never a registry entry or persisted selection. */
    int add_focus;
    uint64_t leave_at;
    float leave_opacity;
    int focus;
    int hover; /* control under a moving pointer, 0: none (sl_ui_hover) */
    uint64_t hover_at;
    bool had_stream, cancel_only_error;
    bool reconnecting; /* SL_RECONNECT: the old session's stop is not the end */
    uint64_t launch_at;
    sl_control launch_card; /* Captured before the HOME layout is replaced. */
    float games_scroll, games_target;
    int hosts_top; /* SL_TEST_HOST: first PC shown */
    bool games_dragging;
    uint64_t games_host;
    uint64_t now, generation, entered_at, stream_started_at, pair_code_at;
    bool awaiting_frame; /* stream mode entered on connect, first frame still missing */
    sl_command intent, command;
    char input[64], pairing_code[5], error[192];
    /* Startup update check (D-060): offered once on HOME per launch. */
    bool update_check, update_offered, update_succeeded;
    bool skip_update; /* Pending checkbox; persisted only by the confirm action. */
    sl_guide_key guide_key;
    bool help; /* Home offers Help (NSL_HELP_OPTION) */
    bool confirm_first; /* setting: dialogs start on their action, not on Cancel */
    char update_version[16];
    char ignored_update_version[16];
    sl_layout layout;
} sl_ui_model;
void sl_ui_init(sl_ui_model *m, const sl_auth_store *store);
/* Selects the saved host with this clientId (sl_last_host_load), online or
 * not; an unknown or 0 id keeps the default selection. */
void sl_ui_select_last_host(sl_ui_model *m, uint64_t client_id);
void sl_ui_layout(sl_ui_model *m);
void sl_ui_action(sl_ui_model *m, sl_action action, int arg);
void sl_ui_tick(sl_ui_model *m, uint64_t now);
void sl_ui_error(sl_ui_model *m, const char *message);
void sl_ui_connected(sl_ui_model *m);
void sl_ui_stopped(sl_ui_model *m, bool unexpected);
bool sl_ui_take_command(sl_ui_model *m, sl_command *out);
int sl_ui_hit(const sl_layout *layout, int x, int y);
void sl_ui_activate(sl_ui_model *m, int id);
/* A pointer without a pressed button moved to x/y: highlights the control there
 * (`hover`) and, where the directions could choose it too, selects it. Ends by
 * itself after SL_HOVER_MS without movement; the selection stays. */
#define SL_HOVER_MS 5000
void sl_ui_hover(sl_ui_model *m, int x, int y, uint64_t now);
void sl_ui_unhover(sl_ui_model *m);
bool sl_ui_remote(const sl_ui_model *m);
sl_discovery_source sl_ui_host_source(const sl_ui_model *, const sl_host *);

bool sl_ui_pair_prompt_visible(const sl_ui_model *model);

float sl_ui_overlay_opacity(const sl_ui_model *model);

int sl_ui_game_count(const sl_ui_model *);
bool sl_ui_adding_host(const sl_ui_model *);
float sl_ui_scroll_limit(const sl_ui_model *);
void sl_ui_drag_games(sl_ui_model *, float delta);
void sl_ui_release_games(sl_ui_model *, float velocity);

/* The PC list of SL_TEST_HOST: rows shown at once, their distance, and the id of
 * the first PC's control. Scrolls by whole rows (wheel, dragging). */
#define SL_HOST_ROWS    5
#define SL_HOST_ROW_Y   196
#define SL_HOST_STEP    76
#define SL_HOST_ID      300
void sl_ui_scroll_hosts(sl_ui_model *, int rows);
