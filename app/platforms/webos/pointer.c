/* webOS: Magic Remote pointer as the host's mouse while streaming (pointer.h).
 *
 * Event side and media side run on the same thread (SDL pump and stream hook
 * both run on the media thread), so the state needs no locking. Buttons are
 * kept as state plus a press latch: a press and its release can arrive in the
 * same event batch, between two flushes, and must still reach the host as a
 * click. The host's button state is tracked per session (`sent`), so every
 * Down gets its Up, also when input pauses (stream menu) and resumes. */
#include "pointer.h"
#include <stdio.h>

bool nsl_webos_inputlog;

static const IHS_StreamInputMouseButton buttons[] = {
    IHS_MOUSE_BUTTON_LEFT, IHS_MOUSE_BUTTON_RIGHT, IHS_MOUSE_BUTTON_MIDDLE,
    IHS_MOUSE_BUTTON_X1, IHS_MOUSE_BUTTON_X2};
#define WHEEL_MAX_PER_FLUSH 16

static float pos_x, pos_y;
static bool pos_dirty, moved;
static uint32_t moved_at;
static int left_sources;   /* NSL_POINTER_SRC_* holding the left button */
static unsigned held;      /* other buttons held (IHS bit values) */
static unsigned latched;   /* buttons pressed since the last flush */
static unsigned sent;      /* buttons down on the host */
static const IHS_Session *sent_session;
static int wheel_x, wheel_y;
static uint32_t pos_logged_at;
static unsigned pos_unlogged;
/* Controller touchpad: one finger moves the mouse (relative); a short tap
 * with one finger is a left click, with two fingers a right click. */
#define TOUCHPAD_ASPECT 0.49f /* height/width of the DS4/DualSense pad */
#define TOUCHPAD_FINGERS 2
static bool tp_on[TOUCHPAD_FINGERS];
static float tp_start_x[TOUCHPAD_FINGERS], tp_start_y[TOUCHPAD_FINGERS];
static bool tp_tracking; /* the one finger down moves the mouse from tp_x/tp_y */
static int tp_finger;
static float tp_x, tp_y, tp_rest_x, tp_rest_y;
static bool tp_gesture, tp_slid; /* a touch sequence, and whether it moved too far */
static int tp_most;                /* most fingers down at once in the sequence */
static uint32_t tp_gesture_at;
static bool tp_moved;
static uint32_t tp_moved_at;
static int move_dx, move_dy;
static uint32_t move_logged_at;

nsl_rect nsl_pointer_video_fit(int stream_w, int stream_h) {
    if (stream_w <= 0 || stream_h <= 0)
        return (nsl_rect){0, 0, 1280, 720};
    float w = 1280.0f, h = (float)stream_h * 1280.0f / (float)stream_w;
    if (h > 720.0f) {
        h = 720.0f;
        w = (float)stream_w * 720.0f / (float)stream_h;
    }
    return (nsl_rect){(1280.0f - w) / 2, (720.0f - h) / 2, w, h};
}

void nsl_pointer_motion(float x, float y, uint32_t now) {
    pos_x = x;
    pos_y = y;
    pos_dirty = true;
    moved = true;
    moved_at = now;
}

bool nsl_pointer_active(uint32_t now) {
    return moved && now - moved_at < NSL_WEBOS_POINTER_IDLE_MS;
}

bool nsl_pointer_remote_is_mouse(uint32_t host_moved_at) {
    return moved && (int32_t)(host_moved_at - moved_at) < NSL_WEBOS_POINTER_ECHO_MS &&
           !(tp_moved && (int32_t)(tp_moved_at - moved_at) > 0);
}

bool nsl_pointer_cursor_shown(bool host_visible, uint32_t host_active_at, uint32_t host_moved_at,
                              uint32_t now) {
    return host_visible && !nsl_pointer_remote_is_mouse(host_moved_at) &&
           (now - host_active_at < NSL_WEBOS_POINTER_IDLE_MS ||
            (tp_moved && now - tp_moved_at < NSL_WEBOS_POINTER_IDLE_MS));
}

static int tp_count(void) {
    int n = 0;
    for (int i = 0; i < TOUCHPAD_FINGERS; ++i)
        n += tp_on[i];
    return n;
}

static void tp_activity(uint32_t now) {
    tp_moved = true;
    tp_moved_at = now;
}

/* All fingers lifted: a short sequence without sliding is a tap. */
static void tp_end(uint32_t now) {
    uint32_t held = now - tp_gesture_at;
    IHS_StreamInputMouseButton click = 0;
    if (tp_gesture && !tp_slid) {
        if (tp_most == 1 && held <= NSL_WEBOS_TOUCHPAD_TAP_MS)
            click = IHS_MOUSE_BUTTON_LEFT;
        else if (tp_most >= 2 && held <= NSL_WEBOS_TOUCHPAD_TAP2_MS)
            click = IHS_MOUSE_BUTTON_RIGHT;
    }
    if (click) {
        latched |= click; /* the next flush sends Down and, as nothing holds it, Up */
        tp_activity(now);
        if (nsl_webos_inputlog)
            fprintf(stderr, "[nsteamlink] input: touchpad tap %s\n",
                    click == IHS_MOUSE_BUTTON_LEFT ? "left" : "right");
    }
    tp_gesture = false;
}

void nsl_pointer_touchpad(int finger, nsl_touch_phase phase, float x, float y, float speed,
                          uint32_t now) {
    if (finger < 0 || finger >= TOUCHPAD_FINGERS)
        return;
    if (phase == NSL_TOUCH_UP) {
        if (!tp_on[finger])
            return;
        tp_on[finger] = false;
        tp_tracking = false; /* a finger left over moves on from its next event */
        if (!tp_count())
            tp_end(now);
        return;
    }
    if (!tp_on[finger]) { /* down (or a move after a pause): no jump */
        if (!tp_count()) {
            tp_gesture = phase == NSL_TOUCH_DOWN; /* only a real touch-down can tap */
            tp_slid = false;
            tp_most = 0;
            tp_gesture_at = now;
        }
        tp_on[finger] = true;
        tp_start_x[finger] = x;
        tp_start_y[finger] = y;
        int n = tp_count();
        tp_most = n > tp_most ? n : tp_most;
        tp_tracking = false;
        if (n == 1) {
            tp_tracking = true;
            tp_finger = finger;
            tp_x = x;
            tp_y = y;
            tp_rest_x = tp_rest_y = 0;
        }
        return;
    }
    float sx = x - tp_start_x[finger], sy = y - tp_start_y[finger];
    if (sx > NSL_WEBOS_TOUCHPAD_TAP_SLOP || sx < -NSL_WEBOS_TOUCHPAD_TAP_SLOP ||
        sy > NSL_WEBOS_TOUCHPAD_TAP_SLOP || sy < -NSL_WEBOS_TOUCHPAD_TAP_SLOP)
        tp_slid = true;
    if (tp_count() != 1)
        return; /* two fingers: no movement */
    if (!tp_tracking || tp_finger != finger) { /* back to one finger: restart here */
        tp_tracking = true;
        tp_finger = finger;
        tp_x = x;
        tp_y = y;
        tp_rest_x = tp_rest_y = 0;
        return;
    }
    tp_rest_x += (x - tp_x) * speed;
    tp_rest_y += (y - tp_y) * speed * TOUCHPAD_ASPECT;
    tp_x = x;
    tp_y = y;
    int dx = (int)tp_rest_x, dy = (int)tp_rest_y; /* keep fractions for slow moves */
    tp_rest_x -= (float)dx;
    tp_rest_y -= (float)dy;
    if (dx || dy) {
        move_dx += dx;
        move_dy += dy;
        tp_activity(now);
    }
}

void nsl_pointer_button(IHS_StreamInputMouseButton button, int source, bool down) {
    if (button == IHS_MOUSE_BUTTON_LEFT) {
        /* OK and the mouse button may both report one physical click: the
         * button stays a single Down/Up pair while either holds it. */
        bool was = left_sources != 0;
        left_sources = down ? left_sources | source : left_sources & ~source;
        if (down && !was)
            latched |= IHS_MOUSE_BUTTON_LEFT;
        return;
    }
    if (down) {
        if (!(held & button))
            latched |= button;
        held |= button;
    } else
        held &= ~(unsigned)button;
}

void nsl_pointer_wheel(int x, int y) {
    wheel_x += x;
    wheel_y += y;
}

static float clamp01(float v) {
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

static bool send_button(IHS_Session *session, IHS_StreamInputMouseButton b, bool down) {
    bool ok = down ? IHS_SessionSendMouseDown(session, b) : IHS_SessionSendMouseUp(session, b);
    if (nsl_webos_inputlog)
        fprintf(stderr, "[nsteamlink] input: sent mouse %s button %d%s\n", down ? "down" : "up",
                (int)b, ok ? "" : " (failed)");
    if (ok)
        sent = down ? sent | b : sent & ~(unsigned)b;
    return ok;
}

static void send_wheel(IHS_Session *session, int *amount, IHS_StreamInputMouseWheelDirection plus,
                       IHS_StreamInputMouseWheelDirection minus, const char *axis) {
    int n = *amount;
    *amount = 0;
    if (n > WHEEL_MAX_PER_FLUSH)
        n = WHEEL_MAX_PER_FLUSH;
    if (n < -WHEEL_MAX_PER_FLUSH)
        n = -WHEEL_MAX_PER_FLUSH;
    for (int i = 0; i < (n < 0 ? -n : n); ++i)
        IHS_SessionSendMouseWheel(session, n > 0 ? plus : minus);
    if (n && nsl_webos_inputlog)
        fprintf(stderr, "[nsteamlink] input: sent mouse wheel %s %+d\n", axis, n);
}

void nsl_pointer_flush(IHS_Session *session, nsl_rect video, uint32_t now) {
    if (!session)
        return;
    if (session != sent_session) {
        sent = 0; /* a new session starts with every host button up */
        sent_session = session;
    }
    if (pos_dirty && video.w > 0 && video.h > 0) {
        float x = clamp01((pos_x - video.x) / video.w), y = clamp01((pos_y - video.y) / video.h);
        if (IHS_SessionSendMousePosition(session, x, y)) {
            pos_dirty = false;
            /* Movement is frequent: at most four log lines a second. */
            ++pos_unlogged;
            if (nsl_webos_inputlog && now - pos_logged_at >= 250) {
                fprintf(stderr, "[nsteamlink] input: sent mouse pos %.3f %.3f (%u since last line)\n",
                        x, y, pos_unlogged);
                pos_logged_at = now;
                pos_unlogged = 0;
            }
        }
    }
    for (unsigned i = 0; i < sizeof buttons / sizeof buttons[0]; ++i) {
        IHS_StreamInputMouseButton b = buttons[i];
        bool want = b == IHS_MOUSE_BUTTON_LEFT ? left_sources != 0 : (held & b) != 0;
        if (latched & b) {
            /* A press since the last flush: release a held one first, so a
             * second click is not merged into the first. */
            if ((sent & b) && !send_button(session, b, false))
                continue;
            if (!(sent & b) && !send_button(session, b, true))
                continue;
            latched &= ~(unsigned)b;
        }
        if (want && !(sent & b))
            send_button(session, b, true);
        else if (!want && (sent & b))
            send_button(session, b, false);
    }
    if ((move_dx || move_dy) && IHS_SessionSendMouseMovement(session, move_dx, move_dy)) {
        if (nsl_webos_inputlog && now - move_logged_at >= 250) {
            fprintf(stderr, "[nsteamlink] input: sent mouse move %+d,%+d\n", move_dx, move_dy);
            move_logged_at = now;
        }
        move_dx = move_dy = 0;
    }
    send_wheel(session, &wheel_y, IHS_MOUSE_WHEEL_UP, IHS_MOUSE_WHEEL_DOWN, "y");
    send_wheel(session, &wheel_x, IHS_MOUSE_WHEEL_RIGHT, IHS_MOUSE_WHEEL_LEFT, "x");
}

void nsl_pointer_pause(void) {
    left_sources = 0;
    held = latched = 0;
    wheel_x = wheel_y = 0;
    pos_dirty = false;
    move_dx = move_dy = 0;
    /* The next touch starts without a jump; a sequence cut by the pause
     * (stream menu, stream end) is no tap. */
    for (int i = 0; i < TOUCHPAD_FINGERS; ++i)
        tp_on[i] = false;
    tp_tracking = tp_gesture = false;
}
