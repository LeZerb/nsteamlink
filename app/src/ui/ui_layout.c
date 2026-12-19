#include "platform/shortcut.h"
#include "services/i18n.h"
#include "ui_model.h"
#include <stdio.h>
#include <string.h>
#if NSL_TEST_FORCE_1080
#define UI_BUILD_LABEL NSL_BUILD_LABEL " [1080p TEST]"
#else
#define UI_BUILD_LABEL NSL_BUILD_LABEL
#endif
static void text(sl_layout *l, int x, int y, int size, const char *s) {
    if (l->label_count == 16)
        return;
    sl_label *t = &l->labels[l->label_count++];
    t->x = x;
    t->y = y;
    t->size = size;
    snprintf(t->text, sizeof(t->text), "%s", s);
}
static sl_control_kind control_kind(sl_action action) {
    switch (action) {
    case SL_OPEN_SETTINGS:
    case SL_OPEN_AV_SETTINGS:
    case SL_OPEN_NETWORK_SETTINGS:
    case SL_OPEN_HOST_SETTINGS:
    case SL_OPEN_APP_SETTINGS:
    case SL_OPEN_GUIDE_KEY:
    case SL_OPEN_DIALOG_FOCUS:
    case SL_OPEN_ADD:
    case SL_OPEN_REMOTE_PAIR:
    case SL_OPEN_MANUAL:
    case SL_OPEN_QUALITY:
    case SL_OPEN_RESOLUTION:
    case SL_OPEN_BANDWIDTH:
    case SL_OPEN_LANGUAGE:
        return SL_CONTROL_SUBMENU;
    case SL_SOUND:
    case SL_FEC:
    case SL_UPDATE_CHECK:
        return SL_CONTROL_TOGGLE;
    case SL_SET_QUALITY:
    case SL_SET_RESOLUTION:
    case SL_SET_BANDWIDTH:
    case SL_SET_LANGUAGE:
    case SL_SET_GUIDE_KEY:
    case SL_SET_DIALOG_FOCUS:
        return SL_CONTROL_RADIO;
    case SL_SKIP_UPDATE:
        return SL_CONTROL_CHECKBOX;
    default:
        return SL_CONTROL_ACTION;
    }
}
static void button(sl_layout *l, int id, int x, int y, int w, int h, const char *s, sl_action a,
                   int arg, bool primary) {
    if (l->count == 48)
        return;
    sl_control *c = &l->controls[l->count++];
    *c = (sl_control){.id = id,
                      .x = x,
                      .y = y,
                      .w = w,
                      .h = h,
                      .action = a,
                      .arg = arg,
                      .primary = primary,
                      .kind = control_kind(a)};
    snprintf(c->label, sizeof(c->label), "%s", s);
}
static void row(sl_layout *l, int n, const char *s, sl_action a, int arg) {
    button(l, 100 + n, 320, 205 + n * 88, 640, 72, s, a, arg, false);
}
static void value_row(sl_layout *l, int n, const char *label, sl_action action, const char *value) {
    row(l, n, label, action, 0);
    snprintf(l->controls[l->count - 1].value, sizeof(l->controls[0].value), "%s", value);
}
/* A text that names its key ("B  Back"), without the key. */
static const char *unkeyed(sl_text_id id) {
    const char *s = sl_tr(id);
    return s[0] && s[1] == ' ' && s[2] == ' ' ? s + 3 : s;
}
/* What A / OK does on Home, for the footer: the function of the control under
 * the pointer, else of the selected one. NULL: nothing. */
static const char *home_function(const sl_ui_model *m, const sl_host *h, bool online) {
    const sl_control *c = NULL;
    int id = m->hover ? m->hover : m->focus;
    for (int i = 0; i < m->layout.count; ++i)
        if (m->layout.controls[i].id == id && !m->layout.controls[i].disabled)
            c = &m->layout.controls[i];
    const char *start = h && !h->paired ? unkeyed(SL_T_PAIR_CONNECT_KEY)
                                        : unkeyed(SL_T_OPEN_STEAM_KEY);
    /* Without games, or with a PC still to pair, A starts whatever is selected. */
    if (!m->hover && h && (!h->paired || !sl_ui_game_count(m)))
        return online ? start : NULL;
    switch (c ? c->action : SL_NONE) {
    case SL_RECENT:
        return unkeyed(SL_T_PLAY_KEY);
    case SL_START:
        return start;
    case SL_SELECT_HOST:
        return sl_tr(c->arg == m->store.registry.count ? SL_T_ADD_A_PC : SL_T_SELECT_PC);
    case SL_PREV_HOST:
        return sl_tr(SL_T_PREVIOUS_PC);
    case SL_NEXT_HOST:
        return sl_tr(SL_T_NEXT_PC);
    case SL_OPEN_MANUAL:
        return sl_tr(SL_T_ENTER_ADDRESS);
    case SL_OPEN_REMOTE_PAIR:
        return sl_tr(SL_T_SHOW_PAIR_CODE);
    case SL_OPEN_SETTINGS:
    case SL_OPEN_HELP:
    case SL_BACK:
        return c->label[0] && c->label[1] == ' ' ? c->label + 3 : c->label;
    default:
        return NULL;
    }
}
static bool any_online(const sl_ui_model *m) {
    for (int i = 0; i < m->store.registry.count; ++i)
        if (sl_host_online(&m->store.registry.hosts[i], m->now))
            return true;
    return false;
}
static void center(sl_layout *l, int y, int size, const char *s) {
    text(l, 64, y, size, s);
    l->labels[l->label_count - 1].center = true;
}
void sl_ui_layout(sl_ui_model *m) {
    sl_layout *l = &m->layout;
    memset(l, 0, sizeof(*l));
    sl_host_registry *r = &m->store.registry;
    bool adding = sl_ui_adding_host(m);
    sl_host *h =
        !adding && r->selected >= 0 && r->selected < r->count ? &r->hosts[r->selected] : NULL;
    l->fullscreen = m->streaming;
    bool connecting = m->page == SL_CONNECTING || m->page == SL_NETWORK_TEST ||
                      m->page == SL_SAVING ||
                      (m->page == SL_PAIRING && !sl_ui_pair_prompt_visible(m));
    l->dialog = m->page != SL_HOME && m->page != SL_STREAM && !connecting;
    if (m->page == SL_HOME) {
        snprintf(l->title, sizeof(l->title), "%s", sl_tr(SL_T_BRAND));
        {
            int selected = adding ? r->count : r->selected;
            int total = r->count + 1;
            int begin = selected / 3 * 3, end = begin + 3;
            if (end > total)
                end = total;
            if (total > 1)
                button(l, 1, 40, 86, 64, 72, "LB", SL_PREV_HOST, 0, false);
            int width = 326;
            int step = width + 16;
            int origin = (1280 - (end - begin) * step + 16) / 2;
            for (int i = begin; i < end; ++i)
                button(l, 10 + i, origin + (i - begin) * step, 86, width, 72,
                       i == r->count         ? sl_tr(SL_T_ADD_PC)
                       : r->hosts[i].name[0] ? r->hosts[i].name
                                             : r->hosts[i].address,
                       SL_SELECT_HOST, i, i == selected);
            if (total > 1)
                button(l, 2, 1176, 86, 64, 72, "RB", SL_NEXT_HOST, 0, false);
            if (h) {
                char status[192];
                bool online = sl_host_online(h, m->now);
                if (online && h->paired && sl_ui_host_source(m, h) == SL_DISCOVERY_INTERNET)
                    snprintf(status, sizeof(status), "%s · %s", sl_tr(SL_T_INTERNET_CONNECTION),
                             sl_tr(SL_T_PAIRED));
                else
                    snprintf(status, sizeof(status), "%s%s · %s",
                             online ? "" : sl_tr(SL_T_LAST_ADDRESS), h->address,
                             sl_tr(h->paired ? SL_T_PAIRED : SL_T_UNPAIRED));
                center(l, 170, 24, status);
                sl_label *label = &l->labels[l->label_count - 1];
                label->center_x = origin + (selected - begin) * step + width / 2;
                label->muted = !online;
                label->pairing = online && !h->paired;
            }
        }
        bool online = sl_host_online(h, m->now);
        bool ready = h && h->paired && online;
        int games = sl_ui_game_count(m);
        if (adding) {
            if (!r->count)
                center(l, 248, 30, sl_tr(SL_T_SEARCHING));
            button(l, 31, 320, 320, 640, 72, sl_tr(SL_T_ENTER_IP), SL_OPEN_MANUAL, 0, false);
            button(l, 30, 320, 408, 640, 72, sl_tr(SL_T_SHOW_PAIR_CODE), SL_OPEN_REMOTE_PAIR, 0,
                   false);
            if (!m->cloud_ready) {
                sl_control *pair = &l->controls[l->count - 1];
                pair->disabled = true;
                snprintf(pair->value, sizeof(pair->value), "%s",
                         sl_tr(SL_T_CLOUD_SERVICE_UNAVAILABLE));
            }
        } else if (h) {
            if (games) {
                text(l, 52, 236, 36, sl_tr(SL_T_RECENT));
                if (!ready) {
                    text(l, 52, 248, 24,
                         sl_tr(!m->network_ok ? SL_T_NO_NETWORK : SL_T_HOST_UNAVAILABLE_SEARCHING));
                    l->labels[l->label_count - 1].after_previous = true;
                    l->labels[l->label_count - 1].muted = true;
                }
                if (online)
                    button(l, 30, 956, 220, 272, 72,
                           h->paired ? sl_tr(SL_T_OPEN_STEAM) : sl_tr(SL_T_PAIR_CONNECT), SL_START,
                           0, !h->paired);
                for (int i = 0; i < sl_ui_game_count(m); ++i) {
                    button(l, 40 + i, SL_GAMES_LEFT + i * SL_CARD_STEP - (int)m->games_scroll,
                           SL_CARD_Y, SL_CARD_WIDTH, SL_CARD_HEIGHT, h->games[i].name, SL_RECENT, i,
                           false);
                    l->controls[l->count - 1].disabled = !ready;
                }
            } else {
                center(l, 360, 44,
                       sl_tr(!m->network_ok ? SL_T_NO_NETWORK
                             : !online      ? SL_T_HOST_OFFLINE
                             : h->paired    ? SL_T_READY
                                            : SL_T_CONNECT_PC));
                l->labels[l->label_count - 1].pairing = online && !h->paired;
                l->labels[l->label_count - 1].muted = !online;
                if (!online && m->network_ok)
                    center(l, 432, 24, sl_tr(SL_T_SEARCHING_AUTO));
                if (online)
                    button(l, 30, 448, 472, 384, 80,
                           h->paired ? sl_tr(SL_T_OPEN_STEAM) : sl_tr(SL_T_PAIR_CONNECT), SL_START,
                           0, true);
            }
        }
        button(l, 3, 1060, 632, 180, 64, sl_tr(SL_T_SETTINGS_KEY), SL_OPEN_SETTINGS, 0, false);
        if (m->help)
            button(l, 4, 900, 632, 150, 64, sl_tr(SL_T_HELP_KEY), SL_OPEN_HELP, 0, false);
        button(l, 5, 40, 632, 180, 64, sl_tr(adding && r->count ? SL_T_BACK_KEY : SL_T_EXIT_KEY),
               SL_BACK, 0, false);
    } else if (m->page == SL_STREAM) {
        /* Full video, no persistent local touch target. */
    } else if (connecting) {
        snprintf(l->title, sizeof(l->title), "%s", sl_tr(SL_T_BRAND));
        center(l, 276, 44, sl_tr(m->page == SL_NETWORK_TEST ? SL_T_NETWORK_TEST : SL_T_CONNECTING));
        center(l, 354, 30, m->intent.host.name[0] ? m->intent.host.name : m->intent.text);
        if (m->page == SL_NETWORK_TEST) {
            char progress[160];
            if (m->network_test.phase == SL_TEST_REQUESTING)
                snprintf(progress, sizeof(progress), "%s", sl_tr(SL_T_TEST_REQUESTING));
            else if (m->network_test.bandwidth_test)
                snprintf(progress, sizeof(progress), sl_tr(SL_T_TEST_RATE),
                         m->network_test.target_kbps / 1000.0);
            else
                snprintf(progress, sizeof(progress), sl_tr(SL_T_TEST_PROGRESS),
                         m->network_test.progress > 100 ? 100.0 : m->network_test.progress);
            center(l, 480, 28, progress);
        }
        button(l, 9, 40, 632, 180, 64, unkeyed(SL_T_CANCEL_KEY), SL_BACK, 0, false);
    } else {
        switch (m->page) {
        case SL_MENU:
            strcpy(l->title, sl_tr(SL_T_STREAM_MENU));
            row(l, 0, sl_tr(SL_T_RESUME), SL_BACK, 0);
            row(l, 1, sl_tr(SL_T_RECONNECT), SL_RECONNECT, 0);
            row(l, 2, sl_tr(SL_T_END_GAME), SL_OPEN_END_GAME, 0);
            row(l, 3, sl_tr(SL_T_DISCONNECT), SL_OPEN_DISCONNECT, 0);
            break;
        case SL_NETWORK_RESULT: {
            strcpy(l->title, sl_tr(SL_T_TEST_RESULT));
            char line[192];
            if (m->network_test.bandwidth_test)
                snprintf(line, sizeof(line), sl_tr(SL_T_TEST_RATE),
                         m->network_test.previous_target_kbps / 1000.0);
            else
                snprintf(line, sizeof(line), sl_tr(SL_T_TEST_LOSS), m->network_test.loss_percent);
            text(l, 320, 226, 30, line);
            snprintf(line, sizeof(line), sl_tr(SL_T_TEST_TIMING), m->network_test.mean_ms,
                     m->network_test.deviation_ms);
            text(l, 320, 294, 26, line);
            const char *description =
                sl_tr(m->network_test.recommendation == 1   ? SL_T_TEST_RECOMMEND_FAST
                      : m->network_test.recommendation == 2 ? SL_T_TEST_RECOMMEND_ENHANCED
                      /* Rating 0: much loss or variation, or no timing at all. */
                      : m->network_test.rating ? SL_T_TEST_CONNECTION_FINE
                                               : SL_T_TEST_KEEP_SETTINGS);
            text(l, 320, 362, 26, description);
            row(l, 3, sl_tr(m->network_test.recommendation ? SL_T_TEST_APPLY : SL_T_TEST_CONTINUE),
                SL_TEST_DECIDE, 1);
            break;
        }
        case SL_SHORTCUT:
            strcpy(l->title, sl_tr(SL_T_SHORTCUT_QUESTION));
            text(l, 320, 272, 28, sl_tr(SL_T_SHORTCUT_DESCRIPTION));
            text(l, 320, 344, 24, SL_SHORTCUT_PATH);
            row(l, 3, sl_tr(SL_T_SHORTCUT_INSTALL), SL_CONFIRM_SHORTCUT, 0);
            break;
        case SL_INSTALLING:
            strcpy(l->title, sl_tr(SL_T_SHORTCUT_INSTALLING));
            break;
        case SL_INSTALL_RESULT:
            strcpy(l->title, sl_tr(SL_T_SHORTCUT_RESULT));
            text(l, 320, 264, 28, m->error);
            text(l, 320, 360, 24, SL_SHORTCUT_PATH);
            break;
        case SL_UPDATE: {
            char line[192];
            strcpy(l->title, sl_tr(SL_T_UPDATE_QUESTION));
            snprintf(line, sizeof(line), sl_tr(SL_T_UPDATE_DESCRIPTION), m->update_version,
                     NSL_SEMANTIC_VERSION);
            /* Two lines each; the strings break explicitly (no word wrap). */
            text(l, 320, 264, 28, line);
            text(l, 320, 336, 24, sl_tr(SL_T_UPDATE_RESTART));
            row(l, 3, sl_tr(m->skip_update ? SL_T_UPDATE_IGNORE : SL_T_UPDATE_INSTALL),
                SL_CONFIRM_UPDATE, 0);
            button(l, 104, 320, 396, 640, 64, sl_tr(SL_T_UPDATE_IGNORE_VERSION), SL_SKIP_UPDATE,
                   0, false);
            break;
        }
        case SL_UPDATING:
            strcpy(l->title, sl_tr(SL_T_UPDATE_INSTALLING));
            break;
        case SL_UPDATE_RESULT:
            strcpy(l->title, sl_tr(SL_T_UPDATE_RESULT));
            text(l, 320, 264, 28, m->error);
            row(l, 3, m->update_succeeded ? sl_tr(SL_T_EXIT) : sl_tr(SL_T_RETRY),
                m->update_succeeded ? SL_FINISH_UPDATE : SL_CONFIRM_UPDATE, 0);
            break;
        case SL_SETTINGS:
            strcpy(l->title, sl_tr(SL_T_SETTINGS));
            row(l, 0, sl_tr(SL_T_AV_SETTINGS), SL_OPEN_AV_SETTINGS, 0);
            row(l, 1, sl_tr(SL_T_NETWORK_SETTINGS), SL_OPEN_NETWORK_SETTINGS, 0);
            row(l, 2, sl_tr(SL_T_HOST_SETTINGS), SL_OPEN_HOST_SETTINGS, 0);
            row(l, 3, sl_tr(SL_T_APP_SETTINGS), SL_OPEN_APP_SETTINGS, 0);
            break;
        case SL_AV_SETTINGS: {
            strcpy(l->title, sl_tr(SL_T_AV_SETTINGS));
            const sl_text_id qualities[] = {SL_T_BALANCED, SL_T_FAST, SL_T_SHARP};
            value_row(l, 0, sl_tr(SL_T_QUALITY), SL_OPEN_QUALITY,
                      sl_tr(qualities[m->store.quality <= 2 ? m->store.quality : 0]));
            value_row(l, 1, sl_tr(SL_T_RESOLUTION), SL_OPEN_RESOLUTION,
                      m->resolution == SL_RESOLUTION_1080  ? "1080p"
                      : m->resolution == SL_RESOLUTION_720 ? "720p"
                                                           : sl_tr(SL_T_RESOLUTION_AUTO));
            row(l, 2, sl_tr(SL_T_SOUND), SL_SOUND, 0);
            break;
        }
        case SL_NETWORK_SETTINGS: {
            strcpy(l->title, sl_tr(SL_T_NETWORK_SETTINGS));
            char rate[80];
            if (m->store.bitrate_kbps == UINT32_MAX)
                snprintf(rate, sizeof(rate), "%s", sl_tr(SL_T_BANDWIDTH_AUTO));
            else if (!m->store.bitrate_kbps)
                snprintf(rate, sizeof(rate), "%s", sl_tr(SL_T_BANDWIDTH_UNLIMITED));
            else
                snprintf(rate, sizeof(rate), "%g Mbps", m->store.bitrate_kbps / 1000.0);
            value_row(l, 0, sl_tr(SL_T_BANDWIDTH), SL_OPEN_BANDWIDTH, rate);
            row(l, 1, sl_tr(SL_T_ERROR_CORRECTION), SL_FEC, 0);
            row(l, 2, sl_tr(SL_T_NETWORK_TEST), SL_RUN_NETWORK_TEST, 0);
            break;
        }
        case SL_TEST_HOST: {
            strcpy(l->title, sl_tr(SL_T_SELECT_PC));
            if (!any_online(m)) {
                text(l, 320, 236, 30, sl_tr(SL_T_NO_PC_ONLINE));
                m->focus = 9;
                break;
            }
            bool scrolls = r->count > SL_HOST_ROWS, chosen = m->focus == 9;
            for (int i = m->hosts_top; i < r->count && i < m->hosts_top + SL_HOST_ROWS; ++i) {
                const sl_host *pc = &r->hosts[i];
                button(l, SL_HOST_ID + i, 312, SL_HOST_ROW_Y + (i - m->hosts_top) * SL_HOST_STEP,
                       scrolls ? 632 : 656, 68, pc->name[0] ? pc->name : pc->address,
                       SL_SELECT_TEST_HOST, i, false);
                sl_control *c = &l->controls[l->count - 1];
                c->disabled = !sl_host_online(pc, m->now);
                snprintf(c->value, sizeof(c->value), "%s",
                         sl_tr(c->disabled  ? SL_T_OFFLINE
                               : pc->paired ? SL_T_ONLINE
                                            : SL_T_UNPAIRED));
                chosen = chosen || (c->id == m->focus && !c->disabled);
            }
            if (!chosen) /* went offline: do not slip to another PC */
                m->focus = 9;
            break;
        }
        case SL_HOST_SETTINGS:
            strcpy(l->title, sl_tr(SL_T_HOST_SETTINGS));
            row(l, 0, sl_tr(SL_T_MANUAL), SL_OPEN_ADD, 0);
            row(l, 1, sl_tr(SL_T_REMOVE_PC), SL_OPEN_FORGET, 0);
            l->controls[l->count - 1].disabled = !h;
            if (h)
                text(l, 784, 404, 24, h->name[0] ? h->name : h->address);
            break;
        case SL_APP_SETTINGS:
            strcpy(l->title, sl_tr(SL_T_APP_SETTINGS));
            value_row(l, 0, sl_tr(SL_T_LANGUAGE), SL_OPEN_LANGUAGE,
                      sl_tr(sl_i18n_language() == SL_LANG_ZH_CN ? SL_T_CHINESE
                            : sl_i18n_language() == SL_LANG_EN  ? SL_T_ENGLISH
                                                                : SL_T_SYSTEM_LANGUAGE));
            if (NSL_UPDATE_OPTION)
                row(l, 1, sl_tr(SL_T_UPDATE_CHECK), SL_UPDATE_CHECK, 0);
            if (NSL_SHORTCUT_OPTION)
                row(l, 2, sl_tr(SL_T_SHORTCUT), SL_OPEN_SHORTCUT, 0);
            if (NSL_GUIDE_KEY_OPTION)
                value_row(l, 3, sl_tr(SL_T_GUIDE_KEY), SL_OPEN_GUIDE_KEY,
                          sl_tr(m->guide_key == SL_GUIDE_KEY_CAPTURE ? SL_T_GUIDE_KEY_CAPTURE
                                                                   : SL_T_GUIDE_KEY_OFF));
            /* Below the last entry this platform has. */
            value_row(l, NSL_GUIDE_KEY_OPTION ? 4 : NSL_SHORTCUT_OPTION ? 3 : NSL_UPDATE_OPTION ? 2 : 1,
                      sl_tr(SL_T_DIALOG_FOCUS), SL_OPEN_DIALOG_FOCUS,
                      m->confirm_first ? sl_tr(SL_T_CONFIRM) : unkeyed(SL_T_CANCEL_KEY));
            /* The renderer puts a link symbol in place of "https://". */
            const char *url = strstr(sl_tr(SL_T_PROJECT_URL), "://");
            button(l, 8, 776, 552, 472, 64, url ? url + 3 : sl_tr(SL_T_PROJECT_URL), SL_OPEN_ABOUT,
                   0, false);
            break;
        case SL_ABOUT: {
            char about[192];
            strcpy(l->title, sl_tr(SL_T_ABOUT_TITLE));
            snprintf(about, sizeof(about), sl_tr(SL_T_ABOUT_TEXT), UI_BUILD_LABEL,
                     sl_tr(SL_T_PROJECT_URL));
            text(l, 320, 236, 30, about);
            break;
        }
        case SL_HELP: /* the content is drawn by ui_renderer.c (draw_help) */
            strcpy(l->title, sl_tr(SL_T_HELP_TITLE));
            break;
        case SL_DIALOG_FOCUS:
            strcpy(l->title, sl_tr(SL_T_DIALOG_FOCUS));
            row(l, 0, unkeyed(SL_T_CANCEL_KEY), SL_SET_DIALOG_FOCUS, 0);
            row(l, 1, sl_tr(SL_T_CONFIRM), SL_SET_DIALOG_FOCUS, 1);
            break;
        case SL_GUIDE_KEY:
            strcpy(l->title, sl_tr(SL_T_GUIDE_KEY));
            row(l, 0, sl_tr(SL_T_GUIDE_KEY_OFF), SL_SET_GUIDE_KEY, SL_GUIDE_KEY_OFF);
            row(l, 1, sl_tr(SL_T_GUIDE_KEY_CAPTURE), SL_SET_GUIDE_KEY, SL_GUIDE_KEY_CAPTURE);
            break;
        case SL_LANGUAGE:
            strcpy(l->title, sl_tr(SL_T_LANGUAGE));
            row(l, 0, sl_tr(SL_T_SYSTEM_LANGUAGE), SL_SET_LANGUAGE, SL_LANG_SYSTEM);
            row(l, 1, sl_tr(SL_T_CHINESE), SL_SET_LANGUAGE, SL_LANG_ZH_CN);
            row(l, 2, sl_tr(SL_T_ENGLISH), SL_SET_LANGUAGE, SL_LANG_EN);
            break;
        case SL_BANDWIDTH:
            if (!sl_bitrate_valid(m->store.bitrate_kbps)) {
                char rate[96];
                int32_t value = (int32_t)m->store.bitrate_kbps;
                if (value == -1)
                    snprintf(rate, sizeof(rate), "%s", sl_tr(SL_T_BANDWIDTH_AUTO));
                else if (value == 0)
                    snprintf(rate, sizeof(rate), "%s", sl_tr(SL_T_BANDWIDTH_UNLIMITED));
                else
                    snprintf(rate, sizeof(rate), "%d kbps", value);
                text(l, 320, 126, 24, rate);
            }
            strcpy(l->title, sl_tr(SL_T_BANDWIDTH));
            row(l, 0, "4 Mbps", SL_SET_BANDWIDTH, 4000);
            row(l, 1, "6 Mbps", SL_SET_BANDWIDTH, 6000);
            row(l, 2, "10 Mbps", SL_SET_BANDWIDTH, 10000);
            row(l, 3, "20 Mbps", SL_SET_BANDWIDTH, 20000);
            row(l, 4, sl_tr(SL_T_BANDWIDTH_AUTO), SL_SET_BANDWIDTH, -1);
            row(l, 5, sl_tr(SL_T_BANDWIDTH_UNLIMITED), SL_SET_BANDWIDTH, 0);
            break;
        case SL_QUALITY:
            strcpy(l->title, sl_tr(SL_T_QUALITY));
            row(l, 0, sl_tr(SL_T_BALANCED), SL_SET_QUALITY, 0);
            row(l, 1, sl_tr(SL_T_FAST), SL_SET_QUALITY, 1);
            row(l, 2, sl_tr(SL_T_SHARP), SL_SET_QUALITY, 2);
            break;
        case SL_RESOLUTION:
            strcpy(l->title, sl_tr(SL_T_RESOLUTION));
            row(l, 0, sl_tr(SL_T_RESOLUTION_AUTO), SL_SET_RESOLUTION, SL_RESOLUTION_AUTO);
            row(l, 1, "720p", SL_SET_RESOLUTION, SL_RESOLUTION_720);
            row(l, 2, "1080p", SL_SET_RESOLUTION, SL_RESOLUTION_1080);
            break;
        case SL_PAIRING:
        case SL_SAVING:
            strcpy(l->title, m->page == SL_SAVING ? sl_tr(SL_T_SAVING_PAIR) : sl_tr(SL_T_PAIR_PC));
            text(l, 320, 240, 30, sl_tr(SL_T_ENTER_PAIR_CODE));
            center(l, 330, 72, m->pairing_code[0] ? m->pairing_code : "····");
            break;
        case SL_CONNECTING:
            strcpy(l->title, sl_tr(SL_T_CONNECTING));
            text(l, 320, 282, 36, m->intent.host.name[0] ? m->intent.host.name : m->intent.text);
            text(l, 320, 360, 28, sl_tr(SL_T_WAIT_VIDEO));
            break;
        case SL_STOPPING:
            strcpy(l->title, sl_tr(m->ending_game ? SL_T_ENDING_GAME : SL_T_DISCONNECTING));
            if (m->ending_game) {
                button(l, 9, 320, 596, 640, 64, sl_tr(SL_T_STOP_WAITING_KEY), SL_BACK, 0, false);
            }
            break;
        case SL_CLOSING:
            strcpy(l->title, sl_tr(SL_T_EXITING));
            break;
        case SL_PIN:
        case SL_MANUAL: {
            bool pin = m->page == SL_PIN;
            strcpy(l->title, pin ? sl_tr(SL_T_SECURITY_PIN) : sl_tr(SL_T_PC_IP));
            text(l, 320, 204, 36,
                 m->input[0] ? m->input
                 : pin       ? sl_tr(SL_T_ENTER_PIN)
                             : sl_tr(SL_T_IP_EXAMPLE));
            for (int i = 0; i < 12; ++i) {
                int digit = i < 9 ? '1' + i : i == 9 ? '.' : i == 10 ? '0' : 0;
                if (pin && i == 9)
                    continue;
                char label[32] = {digit ? digit : 0, 0};
                if (!digit)
                    strcpy(label, sl_tr(SL_T_DELETE));
                button(l, 200 + i, 320 + (i % 3) * 136, 274 + (i / 3) * 72, 120, 64, label,
                       digit ? SL_DIGIT : SL_ERASE, digit, false);
            }
            button(l, 220, 756, 274, 204, 136, sl_tr(SL_T_CONFIRM), SL_SUBMIT, 0, true);
            break;
        }
        case SL_END_GAME:
            strcpy(l->title, sl_tr(SL_T_END_GAME_QUESTION));
            text(l, 320, 236, 30, sl_tr(SL_T_END_GAME_EXPLANATION));
            row(l, 2, sl_tr(SL_T_END_GAME_CONFIRM), SL_CONFIRM_END_GAME, 0);
            break;
        case SL_DISCONNECT:
            strcpy(l->title, sl_tr(SL_T_DISCONNECT_QUESTION));
            text(l, 320, 236, 30, sl_tr(SL_T_GAME_CONTINUES));
            row(l, 2, sl_tr(SL_T_DISCONNECT), SL_CONFIRM_STOP, 0);
            break;
        case SL_FORGET:
            strcpy(l->title, sl_tr(SL_T_REMOVE_QUESTION));
            text(l, 320, 236, 30, sl_tr(SL_T_REMOVE_EXPLANATION));
            row(l, 2, sl_tr(SL_T_REMOVE), SL_CONFIRM_FORGET, 0);
            break;
        case SL_EXIT:
            strcpy(l->title, sl_tr(SL_T_EXIT_QUESTION));
            row(l, 1, sl_tr(SL_T_EXIT), SL_CONFIRM_EXIT, 0);
            break;
        case SL_ERROR:
            strcpy(l->title, m->cancel_only_error && !m->network_test.control_error
                                 ? sl_tr(SL_T_TEST_FAILED)
                             : m->ending_game ? sl_tr(SL_T_END_GAME_CONFIRM)
                             : m->had_stream  ? sl_tr(SL_T_STREAM_INTERRUPTED)
                                              : sl_tr(SL_T_CONNECT_FAILED));
            text(l, 320, 232, 30, m->error);
            if (!m->cancel_only_error && (m->intent.host.id || m->intent.type == SL_CMD_REMOTE_PAIR) &&
                !m->ending_game)
                row(l, 2, sl_tr(SL_T_RETRY), SL_RETRY, 0);
            break;
        default:
            break;
        }
        if (m->page != SL_STOPPING && m->page != SL_INSTALLING && m->page != SL_UPDATING &&
            m->page != SL_CLOSING &&
            /* Without a recommendation "Continue" already keeps the settings. */
            !(m->page == SL_NETWORK_RESULT && !m->network_test.recommendation))
            button(l, 9, 320, 596, 640, 64,
                   m->page == SL_NETWORK_RESULT ? sl_tr(SL_T_TEST_KEEP)
                   : m->page == SL_CONNECTING || m->page == SL_PAIRING || m->page == SL_SAVING ||
                           m->page == SL_TEST_HOST
                       ? unkeyed(SL_T_CANCEL_KEY)
                       : unkeyed(SL_T_BACK_KEY),
                   SL_BACK, 0, false);
    }
    if (l->dialog) {
        l->drawer = m->page == SL_MENU || m->page == SL_SETTINGS || m->page == SL_AV_SETTINGS ||
                    m->page == SL_NETWORK_SETTINGS || m->page == SL_HOST_SETTINGS ||
                    m->page == SL_APP_SETTINGS || m->page == SL_GUIDE_KEY ||
                    m->page == SL_DIALOG_FOCUS ||
                    m->page == SL_QUALITY ||
                    m->page == SL_RESOLUTION || m->page == SL_BANDWIDTH || m->page == SL_LANGUAGE;
        l->compact = m->page == SL_END_GAME || m->page == SL_DISCONNECT || m->page == SL_FORGET ||
                     m->page == SL_EXIT || m->page == SL_ERROR || m->page == SL_STOPPING ||
                     m->page == SL_INSTALLING || m->page == SL_UPDATING ||
                     m->page == SL_ABOUT || (m->page == SL_TEST_HOST && !any_online(m));
        l->panel_x = 272;
        l->panel_y = 96;
        l->panel_w = 736;
        l->panel_h = 588;
        if (l->drawer) {
            l->panel_x = 744;
            l->panel_y = 0;
            l->panel_w = 536;
            l->panel_h = 720;
            for (int i = 0; i < l->count; ++i) {
                sl_control *c = &l->controls[i];
                c->x = 776;
                c->w = 472;
                c->y = c->id == 9 ? 624 : 172 + (c->id - 100) * (m->page == SL_MENU ? 104 : 88);
                c->h = m->page == SL_MENU && c->id != 9 ? 88 : 72;
                if (m->page == SL_APP_SETTINGS) {
                    if (NSL_GUIDE_KEY_OPTION && c->id >= 100) /* five entries */
                        c->y = 164 + (c->id - 100) * 76;
                    else if (c->id == 8) { /* the project link, right above Back */
                        c->y = 552;
                        c->h = 64;
                    }
                }
                if (m->page == SL_BANDWIDTH && c->id != 9) {
                    c->y = 156 + (c->id - 100) * 68;
                    c->h = 64;
                }
            }
            for (int i = 0; i < l->label_count; ++i)
                l->labels[i].x = 784;
        } else if (l->compact) {
            l->panel_x = 304;
            l->panel_y = 188;
            l->panel_w = 672;
            l->panel_h = 344;
            for (int i = 0; i < l->label_count; ++i) {
                l->labels[i].x = 344;
                l->labels[i].y = 292;
            }
            for (int i = 0; i < l->count; ++i) {
                sl_control *c = &l->controls[i];
                c->x = l->count == 1 ? 496 : c->id == 9 ? 344 : 648;
                c->y = 420;
                c->w = 288;
                c->h = 72;
                if (c->id == 9) /* alone, there is nothing to cancel */
                    strcpy(c->label, l->count == 1 ? sl_tr(SL_T_TEST_CLOSE)
                                                   : unkeyed(SL_T_CANCEL_KEY));
            }
            if (m->page == SL_STOPPING || m->page == SL_INSTALLING || m->page == SL_UPDATING) {
                l->panel_x = 360;
                l->panel_y = 256;
                l->panel_w = 560;
                l->panel_h = 208;
                if (m->page == SL_STOPPING && m->ending_game) {
                    l->panel_y = 208;
                    l->panel_h = 304;
                    sl_control *c = &l->controls[0];
                    c->x = l->panel_x + (l->panel_w - c->w) / 2;
                    c->y = l->panel_y + 192;
                    strcpy(c->label, sl_tr(SL_T_STOP_WAITING_KEY));
                }
            }
            if (m->page == SL_EXIT) {
                l->panel_y = 230;
                l->panel_h = 260;
                for (int i = 0; i < l->count; ++i)
                    l->controls[i].y = 378;
            }
        } else if (m->page == SL_SHORTCUT) {
            l->panel_y = 164;
            l->panel_h = 392;
            for (int i = 0; i < l->count; ++i) {
                sl_control *c = &l->controls[i];
                c->x = c->id == 9 ? 320 : 652;
                c->y = 444;
                c->w = 308;
                c->h = 72;
                c->primary = c->id != 9;
                if (c->primary)
                    snprintf(c->label, sizeof(c->label), "A  %s", sl_tr(SL_T_SHORTCUT_INSTALL));
                else
                    snprintf(c->label, sizeof(c->label), "%s", sl_tr(SL_T_CANCEL_KEY));
            }
        } else if (m->page == SL_UPDATE || m->page == SL_UPDATE_RESULT) {
            /* Like the shortcut question: B on the left, the A action on the
             * right, or B centred when there is nothing to confirm. */
            l->panel_y = 164;
            l->panel_h = m->page == SL_UPDATE ? 440 : 392;
            for (int i = 0; i < l->count; ++i) {
                sl_control *c = &l->controls[i];
                if (c->kind == SL_CONTROL_CHECKBOX) {
                    c->x = l->panel_x + 40;
                    c->w = l->panel_w - 80;
                    continue;
                }
                c->x = l->count == 1 ? l->panel_x + (l->panel_w - 308) / 2 : c->id == 9 ? 320 : 652;
                c->y = m->page == SL_UPDATE ? 492 : 444;
                c->w = 308;
                c->h = 72;
                c->primary = c->id != 9;
                char label[160];
                snprintf(label, sizeof(label), "%s%.150s", c->primary ? "A  " : "", c->label);
                if (!c->primary)
                    snprintf(label, sizeof(label), "%s",
                             m->page == SL_UPDATE ? sl_tr(SL_T_CANCEL_KEY) : sl_tr(SL_T_BACK_KEY));
                snprintf(c->label, sizeof(c->label), "%s", label);
            }
        } else if (m->page == SL_INSTALL_RESULT) {
            l->panel_y = 164;
            l->panel_h = 420;
            l->labels[0].y = 272;
            l->labels[1].y = 376;
            l->controls[0].y = 472;
        } else if (m->page == SL_PAIRING) {
            l->panel_y = 160;
            l->panel_h = 420;
            l->controls[l->count - 1].y = 484;
            l->labels[0].y = 260;
        }
        if (!l->drawer && !l->compact) {
            for (int i = 0; i < l->label_count; ++i)
                if (!l->labels[i].center)
                    l->labels[i].x = l->panel_x + 40;
            for (int i = 0; i < l->count; ++i)
                if (l->controls[i].id == 9) {
                    l->controls[i].x = l->panel_x + 40;
                    l->controls[i].w = m->page == SL_NETWORK_RESULT ? l->panel_w - 80 : 180;
                }
        }
        if (m->page == SL_HELP) {
            l->panel_x = 64;
            l->panel_y = 24;
            l->panel_w = 1152;
            l->panel_h = 672;
            sl_control *close = &l->controls[0];
            close->x = 496;
            close->y = 612;
            close->w = 288;
            close->h = 64;
            strcpy(close->label, sl_tr(SL_T_TEST_CLOSE));
        }
        l->opacity = sl_ui_overlay_opacity(m);
        l->offset_x = l->drawer ? (int)(536 * (1.f - l->opacity)) : 0;
        l->offset_y = l->drawer ? 0 : (int)(20 * (1.f - l->opacity));
    } else
        l->opacity = 1.f;
    if (m->page == SL_HOME) {
        int count = sl_ui_game_count(m);
        if (adding) {
            if (!m->cloud_ready && m->focus == 30)
                m->focus = 31;
            if (m->focus != 30 && m->focus != 31)
                m->focus = m->cloud_ready && m->add_focus == 30 ? 30 : 31;
            m->add_focus = m->focus;
        } else if (m->focus == 30 && count && sl_host_online(h, m->now)) {
            /* Open Steam, above the games; h->focus keeps the game below. */
        } else if (m->focus < 40 || m->focus >= 40 + count)
            m->focus = count ? (h->focus >= 40 && h->focus < 40 + count ? h->focus : 40) : 0;
        if (h && m->focus != 30)
            h->focus = m->focus;
        if (m->games_host != (h ? h->id : 0)) {
            m->games_host = h ? h->id : 0;
            m->games_dragging = false;
            m->games_target = m->focus >= 40 ? (m->focus - 40) * SL_CARD_STEP : 0.f;
            float limit = sl_ui_scroll_limit(m);
            if (m->games_target > limit)
                m->games_target = limit;
            m->games_scroll = m->games_target;
        }
        float limit = sl_ui_scroll_limit(m);
        if (m->games_target > limit)
            m->games_target = limit;
        if (m->games_scroll > limit)
            m->games_scroll = limit;
        if (!count) {
            m->games_scroll = m->games_target = 0.f;
            m->games_dragging = false;
        }
        for (int i = 0; i < l->count; ++i)
            if (l->controls[i].action == SL_RECENT)
                l->controls[i].x =
                    SL_GAMES_LEFT + l->controls[i].arg * SL_CARD_STEP - (int)m->games_scroll;
        const char *function = home_function(m, h, sl_host_online(h, m->now));
        if (function) {
            char label[168];
            snprintf(label, sizeof(label), "A  %s", function);
            text(l, 260, 648, 24, label);
        }
        return;
    }
    bool found = false;
    for (int i = 0; i < l->count; ++i)
        if (l->controls[i].id == m->focus && !l->controls[i].disabled)
            found = true;
    if (!found) {
        m->focus = 0;
        for (int i = 0; i < l->count; ++i)
            if (!l->controls[i].disabled) {
                m->focus = l->controls[i].id;
                break;
            }
        /* Unless set otherwise, questions start on Cancel: a stray A must not
         * end, remove or change anything. */
        for (int i = 0; i < l->count && !m->confirm_first; ++i)
            if (l->controls[i].id == 9 && (l->compact || m->page == SL_NETWORK_RESULT))
                m->focus = 9;
    }
    if (m->page == SL_SHORTCUT) {
        m->focus = 0;
        for (int i = 0; i < l->count; ++i)
            if (l->controls[i].primary)
                m->focus = l->controls[i].id;
    }
}
