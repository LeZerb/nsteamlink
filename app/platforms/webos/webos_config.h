#pragma once
/* Compile-time defaults of the webOS port; overridable from CMake. */

/* Auto resolution: 0 = 720p (safe for software decoding), 1 = 1080p. */
#ifndef NSL_WEBOS_AUTO_1080
#define NSL_WEBOS_AUTO_1080 0
#endif

/* The Magic Remote pointer hides after this idle time (SDL-webOS hint
 * SDL_WEBOS_CURSOR_SLEEP_TIME, system.c). While it shows during a stream, OK
 * is the host's left mouse button (pointer.h). */
#ifndef NSL_WEBOS_POINTER_IDLE_MS
#define NSL_WEBOS_POINTER_IDLE_MS 5000
#endif

/* The host echoes the mouse positions we send as movement of its own cursor.
 * Host cursor movement up to this long after the last Magic Remote movement
 * counts as that echo; later movement comes from something else (a mouse on
 * the PC, a controller in mouse mode), which shows the host cursor again. */
#ifndef NSL_WEBOS_POINTER_ECHO_MS
#define NSL_WEBOS_POINTER_ECHO_MS 500
#endif

/* Controller touchpad (DualShock 4 / DualSense) as relative mouse movement
 * while streaming: host pixels for one swipe across the whole pad width
 * (vertical in proportion to the pad's shape). Runtime override:
 * NSL_WEBOS_TOUCHPAD_SPEED=<pixels>. */
#ifndef NSL_WEBOS_TOUCHPAD_SPEED
#define NSL_WEBOS_TOUCHPAD_SPEED 1280
#endif

/* Touchpad taps while streaming: one finger down and up within TAP_MS is a
 * left click, two fingers within TAP2_MS (from the first touch) a right
 * click; sliding further than TAP_SLOP (fraction of the pad) is no tap. */
#ifndef NSL_WEBOS_TOUCHPAD_TAP_MS
#define NSL_WEBOS_TOUCHPAD_TAP_MS 200
#endif
#ifndef NSL_WEBOS_TOUCHPAD_TAP2_MS
#define NSL_WEBOS_TOUCHPAD_TAP2_MS 250
#endif
#ifndef NSL_WEBOS_TOUCHPAD_TAP_SLOP
#define NSL_WEBOS_TOUCHPAD_TAP_SLOP 0.03f
#endif

/* Pausing the game when a controller change opens the stream menu (pause.h):
 * length of each press, pause between Start and the Steam button, time the host
 * gets to set up the new controller once it takes its reports (runtime override:
 * NSL_WEBOS_PAUSE_SETTLE_MS=<ms>), and how long to wait for a controller. */
#ifndef NSL_WEBOS_PAUSE_PRESS_MS
#define NSL_WEBOS_PAUSE_PRESS_MS 100
#endif
#ifndef NSL_WEBOS_PAUSE_GAP_MS
#define NSL_WEBOS_PAUSE_GAP_MS 1000
#endif
#ifndef NSL_WEBOS_PAUSE_SETTLE_MS
#define NSL_WEBOS_PAUSE_SETTLE_MS 500
#endif
#ifndef NSL_WEBOS_PAUSE_READY_MS
#define NSL_WEBOS_PAUSE_READY_MS 5000
#endif

/* Scancodes of the webOS SDL2 backport (SDL-webOS include/SDL_scancode.h).
 * Numeric so the port also builds against vanilla SDL2 headers. */
enum {
    NSL_WEBOS_SC_HOME = 384,
    NSL_WEBOS_SC_CH_UP = 480,
    NSL_WEBOS_SC_CH_DOWN = 481,
    NSL_WEBOS_SC_BACK = 482,
    NSL_WEBOS_SC_RED = 486,
    NSL_WEBOS_SC_GREEN = 487,
    NSL_WEBOS_SC_YELLOW = 488,
    NSL_WEBOS_SC_BLUE = 489,
    NSL_WEBOS_SC_EXIT = 505,
};
