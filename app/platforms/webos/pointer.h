#pragma once
/* webOS: the Magic Remote pointer as the host's mouse while streaming.
 *
 * Upstream turns the left mouse button into a touch (sdl_input.c -> media.c)
 * and drops pointer movement without a pressed button, so Steam sees taps but
 * no mouse. While a stream takes input (the stream menu is closed), events.c
 * routes the pointer here instead and sensors.c sends the result once per
 * frame on the media thread, which owns the session:
 *
 *   pointer movement -> absolute mouse position on the video (letterbox aware)
 *   mouse buttons    -> host mouse buttons
 *   OK               -> left button while the pointer is active, else A
 *   wheel            -> host mouse wheel, one message per detent
 *   controller touchpad -> one finger: relative mouse movement; tap with one
 *                       finger: left click, with two: right click (no wheel)
 *
 * "Active" means moved within NSL_WEBOS_POINTER_IDLE_MS, the delay after which
 * webOS hides the pointer (SDL_WEBOS_CURSOR_SLEEP_TIME, system.c).
 *
 * The state machine is plain C without SDL so a host test can drive it with
 * mocked IHS_SessionSendMouse* (app/platforms/webos/tests/pointer_test.c). */
#include "webos_config.h"
#include <ihslib.h>
#include <stdbool.h>
#include <stdint.h>

/* Sources of the left button; the button is down while any of them is. */
enum { NSL_POINTER_SRC_MOUSE = 1, NSL_POINTER_SRC_OK = 2 };

/* Rectangle in the 1280x720 layout. */
typedef struct nsl_rect {
    float x, y, w, h;
} nsl_rect;

/* Where upstream places a stream_w x stream_h picture: aspect fit, centred in
 * 1280x720 (media.c, gfx.c). Full layout if the size is unknown. */
nsl_rect nsl_pointer_video_fit(int stream_w, int stream_h);

/* Event side (events.c). Coordinates in the 1280x720 layout, times in ms. */
void nsl_pointer_motion(float x, float y, uint32_t now);
bool nsl_pointer_active(uint32_t now);
/* `button` is an IHS_StreamInputMouseButton; for the left button `source`
 * says whether it came from the mouse or from the OK key. */
void nsl_pointer_button(IHS_StreamInputMouseButton button, int source, bool down);
void nsl_pointer_wheel(int x, int y);
/* Controller touchpad (fingers 0 and 1), normalized 0..1 coordinates.
 * Movement is the difference between consecutive events while exactly one
 * finger is down, so putting a finger down never jumps; nothing moves while
 * two are down. Taps (NSL_WEBOS_TOUCHPAD_TAP_*) become clicks.
 * `speed`: host pixels per full pad width. */
typedef enum { NSL_TOUCH_DOWN, NSL_TOUCH_MOVE, NSL_TOUCH_UP } nsl_touch_phase;
void nsl_pointer_touchpad(int finger, nsl_touch_phase phase, float x, float y, float speed,
                          uint32_t now);

/* Media thread, once per frame while the stream takes input (sensors.c):
 * sends what changed. `video` is the picture's place in the layout. */
void nsl_pointer_flush(IHS_Session *session, nsl_rect video, uint32_t now);
/* Input to the host paused (stream menu open, or stream over): buttons count
 * as released; the release is sent with the next flush on the same session. */
void nsl_pointer_pause(void);

/* Whether the Magic Remote moved the host's mouse last, rather than the
 * controller touchpad or something on the host. `host_moved_at`: when the host
 * cursor last changed position; see NSL_WEBOS_POINTER_ECHO_MS. */
bool nsl_pointer_remote_is_mouse(uint32_t host_moved_at);
/* Whether to draw the host cursor (cursor.c): the host shows it, the Magic
 * Remote is not the mouse (webOS already draws its pointer at that place), and
 * it was active within NSL_WEBOS_POINTER_IDLE_MS: moved, shown or reshaped by
 * the host (`host_active_at`), or moved or clicked by the touchpad. */
bool nsl_pointer_cursor_shown(bool host_visible, uint32_t host_active_at, uint32_t host_moved_at,
                              uint32_t now);

/* The last stream picture's place in the layout (gfx.c). */
nsl_rect nsl_webos_video_area(void);

/* NSL_WEBOS_INPUTLOG=1: "[nsteamlink] input:" lines (set by events.c). */
extern bool nsl_webos_inputlog;
