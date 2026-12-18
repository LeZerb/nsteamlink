/* Host test of the webOS pointer logic (pointer.c) with mocked ihslib mouse
 * calls: video placement, pointer activity, OK/mouse dedupe, Down/Up pairing
 * across pauses and sessions, clicks within one frame, wheel. */
#include "pointer.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char kind; /* 'p' position, 'd' down, 'u' up, 'w' wheel, 'm' movement (x,y) */
    int value;
    float x, y;
    IHS_Session *session;
} sent_msg;
static sent_msg log_[64];
static int count;

static void add(sent_msg m) {
    assert(count < 64);
    log_[count++] = m;
}
bool IHS_SessionSendMousePosition(IHS_Session *s, float x, float y) {
    add((sent_msg){'p', 0, x, y, s});
    return true;
}
bool IHS_SessionSendMouseDown(IHS_Session *s, IHS_StreamInputMouseButton b) {
    add((sent_msg){'d', (int)b, 0, 0, s});
    return true;
}
bool IHS_SessionSendMouseUp(IHS_Session *s, IHS_StreamInputMouseButton b) {
    add((sent_msg){'u', (int)b, 0, 0, s});
    return true;
}
bool IHS_SessionSendMouseMovement(IHS_Session *s, int dx, int dy) {
    add((sent_msg){'m', 0, (float)dx, (float)dy, s});
    return true;
}
bool IHS_SessionSendMouseWheel(IHS_Session *s, IHS_StreamInputMouseWheelDirection d) {
    add((sent_msg){'w', (int)d, 0, 0, s});
    return true;
}
nsl_rect nsl_webos_video_area(void) {
    return nsl_pointer_video_fit(0, 0);
}

static IHS_Session *s1 = (IHS_Session *)0x1000, *s2 = (IHS_Session *)0x2000;
static const nsl_rect full = {0, 0, 1280, 720};

static void reset(void) {
    count = 0;
}
static bool near(float a, float b) {
    return fabsf(a - b) < 1e-4f;
}

static void video_fit(void) {
    /* 1728x1080 stream (16:10) in the 1280x720 layout: pillarbox. */
    nsl_rect r = nsl_pointer_video_fit(1728, 1080);
    assert(near(r.x, 64) && near(r.y, 0) && near(r.w, 1152) && near(r.h, 720));
    /* 1920x1080 fills the layout. */
    r = nsl_pointer_video_fit(1920, 1080);
    assert(near(r.x, 0) && near(r.y, 0) && near(r.w, 1280) && near(r.h, 720));
    r = nsl_pointer_video_fit(2560, 1080); /* 21:9: letterbox */
    assert(near(r.x, 0) && near(r.w, 1280) && near(r.h, 540) && near(r.y, 90));
    r = nsl_pointer_video_fit(0, 0);
    assert(near(r.w, 1280) && near(r.h, 720));

    nsl_rect v = nsl_pointer_video_fit(1728, 1080);
    reset();
    nsl_pointer_motion(640, 360, 1);
    nsl_pointer_flush(s1, v, 1);
    assert(count == 1 && log_[0].kind == 'p' && near(log_[0].x, 0.5f) && near(log_[0].y, 0.5f));
    reset();
    nsl_pointer_motion(64, 0, 2); /* left edge of the picture */
    nsl_pointer_flush(s1, v, 2);
    assert(count == 1 && near(log_[0].x, 0) && near(log_[0].y, 0));
    reset();
    nsl_pointer_motion(10, 719, 3); /* in the black bar: clamped to the edge */
    nsl_pointer_flush(s1, v, 3);
    assert(count == 1 && near(log_[0].x, 0) && near(log_[0].y, 719.f / 720.f));
    reset();
    nsl_pointer_motion(1300, -5, 4);
    nsl_pointer_flush(s1, v, 4);
    assert(count == 1 && near(log_[0].x, 1) && near(log_[0].y, 0));
    reset();
    nsl_pointer_flush(s1, v, 5); /* nothing moved: nothing sent */
    assert(count == 0);
}

static void activity(void) {
    nsl_pointer_motion(100, 100, 10000);
    assert(nsl_pointer_active(10000));
    assert(nsl_pointer_active(10000 + NSL_WEBOS_POINTER_IDLE_MS - 1));
    assert(!nsl_pointer_active(10000 + NSL_WEBOS_POINTER_IDLE_MS));
    nsl_pointer_flush(s1, full, 10000);
}

static void dedupe(void) {
    reset();
    /* One physical click reported as mouse button and as OK key. */
    nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_MOUSE, true);
    nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_OK, true);
    nsl_pointer_flush(s1, full, 1);
    assert(count == 1 && log_[0].kind == 'd' && log_[0].value == IHS_MOUSE_BUTTON_LEFT);
    nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_MOUSE, false);
    nsl_pointer_flush(s1, full, 2);
    assert(count == 1); /* OK still holds it */
    nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_OK, false);
    nsl_pointer_flush(s1, full, 3);
    assert(count == 2 && log_[1].kind == 'u' && log_[1].value == IHS_MOUSE_BUTTON_LEFT);
    nsl_pointer_flush(s1, full, 4);
    assert(count == 2);
}

static void click_within_frame(void) {
    reset();
    nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_OK, true);
    nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_OK, false);
    nsl_pointer_flush(s1, full, 1);
    assert(count == 2 && log_[0].kind == 'd' && log_[1].kind == 'u');
    /* Held, then a second click before the next flush: Up, Down, Up. */
    reset();
    nsl_pointer_button(IHS_MOUSE_BUTTON_RIGHT, NSL_POINTER_SRC_MOUSE, true);
    nsl_pointer_flush(s1, full, 2);
    nsl_pointer_button(IHS_MOUSE_BUTTON_RIGHT, NSL_POINTER_SRC_MOUSE, false);
    nsl_pointer_button(IHS_MOUSE_BUTTON_RIGHT, NSL_POINTER_SRC_MOUSE, true);
    nsl_pointer_button(IHS_MOUSE_BUTTON_RIGHT, NSL_POINTER_SRC_MOUSE, false);
    nsl_pointer_flush(s1, full, 3);
    assert(count == 4 && log_[0].kind == 'd' && log_[1].kind == 'u' && log_[2].kind == 'd' &&
           log_[3].kind == 'u' && log_[3].value == IHS_MOUSE_BUTTON_RIGHT);
}

static void pause_and_sessions(void) {
    /* Stream menu opens while the button is held: Up on resume. */
    reset();
    nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_OK, true);
    nsl_pointer_flush(s1, full, 1);
    nsl_pointer_pause();
    nsl_pointer_pause();
    nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_OK, false); /* late key up */
    nsl_pointer_flush(s1, full, 2);
    assert(count == 2 && log_[0].kind == 'd' && log_[1].kind == 'u' && log_[1].session == s1);
    nsl_pointer_flush(s1, full, 3);
    assert(count == 2);
    /* Stream ends while held: the next session starts with all buttons up and
     * gets no stray Up. */
    reset();
    nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_MOUSE, true);
    nsl_pointer_flush(s1, full, 4);
    nsl_pointer_pause();
    nsl_pointer_flush(s2, full, 5);
    assert(count == 1 && log_[0].kind == 'd');
    /* Wheel and position collected while paused are dropped. */
    reset();
    nsl_pointer_wheel(0, 3);
    nsl_pointer_motion(5, 5, 6);
    nsl_pointer_pause();
    nsl_pointer_flush(s2, full, 6);
    assert(count == 0);
    /* No session: nothing sent, state kept. */
    nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_OK, true);
    nsl_pointer_flush(NULL, full, 7);
    assert(count == 0);
    nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_OK, false);
    nsl_pointer_flush(s2, full, 8);
    assert(count == 2 && log_[0].kind == 'd' && log_[1].kind == 'u');
}

static void cursor(void) {
    const uint32_t idle = NSL_WEBOS_POINTER_IDLE_MS, echo = NSL_WEBOS_POINTER_ECHO_MS;
    /* Magic Remote moves: not drawn, nor for the echo of that movement, a new
     * shape or the host showing it again, also once the remote is still. */
    uint32_t t = 200000;
    nsl_pointer_motion(1, 1, t);
    nsl_pointer_flush(s1, full, t);
    assert(!nsl_pointer_cursor_shown(true, t, t - 1000, t));
    assert(!nsl_pointer_cursor_shown(true, t + echo - 1, t + echo - 1, t + echo - 1));
    assert(!nsl_pointer_cursor_shown(true, t + 3000, t + 100, t + 3000));
    assert(!nsl_pointer_cursor_shown(true, t + idle + 1, t + 100, t + idle + 1));
    /* Something else moves it on the host: drawn until idle. */
    uint32_t pc = t + echo;
    assert(nsl_pointer_cursor_shown(true, pc, pc, pc));
    assert(nsl_pointer_cursor_shown(true, pc, pc, pc + idle - 1));
    assert(!nsl_pointer_cursor_shown(true, pc, pc, pc + idle));
    /* The remote takes over again at once, then the touchpad does. */
    nsl_pointer_motion(2, 2, pc + 10);
    nsl_pointer_flush(s1, full, pc + 10);
    assert(!nsl_pointer_cursor_shown(true, pc, pc, pc + 10));
    t = pc + 20;
    nsl_pointer_touchpad(0, NSL_TOUCH_DOWN, .2f, .5f, 1000, t);
    assert(!nsl_pointer_cursor_shown(true, pc, pc, t)); /* resting finger */
    nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, .3f, .5f, 1000, t + 10);
    assert(nsl_pointer_cursor_shown(true, pc, pc, t + 10));
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, .3f, .5f, 1000, t + 20);
    nsl_pointer_flush(s1, full, t + 20);
    assert(nsl_pointer_cursor_shown(true, pc, pc, t + 10 + idle - 1));
    assert(!nsl_pointer_cursor_shown(true, pc, pc, t + 10 + idle));
    /* Hidden by the host stays hidden, whatever moved. */
    assert(!nsl_pointer_cursor_shown(false, t + 5000, t + 5000, t + 5000));
    /* Across the wrap of the millisecond clock. */
    t = 0xFFFFFFF0u;
    nsl_pointer_touchpad(0, NSL_TOUCH_DOWN, .2f, .5f, 1000, t - 1000);
    nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, .3f, .5f, 1000, t - 990);
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, .3f, .5f, 1000, t - 980);
    nsl_pointer_motion(3, 3, t);
    nsl_pointer_flush(s1, full, t);
    assert(!nsl_pointer_cursor_shown(true, t + 100, t + 100, t + 100));
    assert(nsl_pointer_cursor_shown(true, t + echo, t + echo, t + echo));
}

static void touchpad(void) {
    nsl_pointer_pause();
    reset();
    /* Putting the finger down never moves the mouse. */
    nsl_pointer_touchpad(0, NSL_TOUCH_DOWN, 0.9f, 0.9f, 1000, 1000);
    nsl_pointer_flush(s1, full, 1000);
    assert(count == 0);
    /* Delta between events: 0.1 of the width = 100 px, 0.2 of the height = 98 px. */
    nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, 0.8f, 0.7f, 1000, 1010);
    nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, 0.7f, 0.7f, 1000, 1020); /* summed per frame */
    nsl_pointer_flush(s1, full, 1020);
    assert(count == 1 && log_[0].kind == 'm' && fabsf(log_[0].x + 200) <= 1 &&
           fabsf(log_[0].y + 98) <= 1);
    /* Movement is no tap, even when quick. */
    reset();
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, 0.7f, 0.7f, 1000, 1050);
    nsl_pointer_flush(s1, full, 1050);
    assert(count == 0);
    /* Lifted and put down elsewhere: no jump. Slow movement adds up. */
    nsl_pointer_touchpad(0, NSL_TOUCH_DOWN, 0.1f, 0.1f, 1000, 2000);
    for (int i = 1; i <= 10; ++i)
        nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, 0.1f + 0.0003f * i, 0.1f, 1000, 2000 + i);
    nsl_pointer_flush(s1, full, 2010);
    assert(count == 1 && fabsf(log_[0].x - 3) <= 1 && log_[0].y == 0);
    /* Held long (no slide) is no tap. */
    reset();
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, 0.103f, 0.1f, 1000, 2000 + NSL_WEBOS_TOUCHPAD_TAP_MS + 1);
    nsl_pointer_flush(s1, full, 2300);
    assert(count == 0);

    /* One-finger tap: left Down + Up. A tiny wobble is allowed. */
    reset();
    nsl_pointer_touchpad(0, NSL_TOUCH_DOWN, 0.5f, 0.5f, 1000, 3000);
    nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, 0.505f, 0.5f, 1000, 3040);
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, 0.505f, 0.5f, 1000, 3100);
    nsl_pointer_flush(s1, full, 3100);
    int downs = 0, ups = 0;
    for (int i = 0; i < count; ++i) {
        downs += log_[i].kind == 'd' && log_[i].value == IHS_MOUSE_BUTTON_LEFT;
        ups += log_[i].kind == 'u' && log_[i].value == IHS_MOUSE_BUTTON_LEFT;
    }
    assert(downs == 1 && ups == 1);
    assert(nsl_pointer_cursor_shown(true, 0, 0, 3100)); /* a tap is cursor activity */

    /* Two-finger tap: right click only, no left click, no movement. */
    reset();
    nsl_pointer_touchpad(0, NSL_TOUCH_DOWN, 0.4f, 0.5f, 1000, 4000);
    nsl_pointer_touchpad(1, NSL_TOUCH_DOWN, 0.6f, 0.5f, 1000, 4030);
    nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, 0.41f, 0.51f, 1000, 4060);
    nsl_pointer_touchpad(1, NSL_TOUCH_MOVE, 0.61f, 0.5f, 1000, 4060);
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, 0.41f, 0.51f, 1000, 4150);
    nsl_pointer_touchpad(1, NSL_TOUCH_UP, 0.61f, 0.5f, 1000, 4200);
    nsl_pointer_flush(s1, full, 4200);
    assert(count == 2 && log_[0].kind == 'd' && log_[0].value == IHS_MOUSE_BUTTON_RIGHT &&
           log_[1].kind == 'u' && log_[1].value == IHS_MOUSE_BUTTON_RIGHT);

    /* Two fingers sliding: no movement and no click. */
    reset();
    nsl_pointer_touchpad(0, NSL_TOUCH_DOWN, 0.2f, 0.5f, 1000, 5000);
    nsl_pointer_touchpad(1, NSL_TOUCH_DOWN, 0.3f, 0.5f, 1000, 5010);
    nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, 0.4f, 0.5f, 1000, 5050);
    nsl_pointer_touchpad(1, NSL_TOUCH_MOVE, 0.5f, 0.5f, 1000, 5050);
    nsl_pointer_flush(s1, full, 5050);
    assert(count == 0);
    /* Second finger lifts: the first moves on without a jump. */
    nsl_pointer_touchpad(1, NSL_TOUCH_UP, 0.5f, 0.5f, 1000, 5100);
    nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, 0.45f, 0.5f, 1000, 5110); /* new baseline */
    nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, 0.46f, 0.5f, 1000, 5120);
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, 0.46f, 0.5f, 1000, 5130);
    nsl_pointer_flush(s1, full, 5130);
    assert(count == 1 && log_[0].kind == 'm' && fabsf(log_[0].x - 10) <= 1);

    /* Two-finger tap held too long: nothing. */
    reset();
    nsl_pointer_touchpad(0, NSL_TOUCH_DOWN, 0.4f, 0.5f, 1000, 6000);
    nsl_pointer_touchpad(1, NSL_TOUCH_DOWN, 0.6f, 0.5f, 1000, 6010);
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, 0.4f, 0.5f, 1000, 6200);
    nsl_pointer_touchpad(1, NSL_TOUCH_UP, 0.6f, 0.5f, 1000, 6000 + NSL_WEBOS_TOUCHPAD_TAP2_MS + 1);
    nsl_pointer_flush(s1, full, 6300);
    assert(count == 0);

    /* Paused mid-tap (stream menu, stream end): no click, no stuck button;
     * a move after resuming without a new DOWN starts afresh. */
    reset();
    nsl_pointer_touchpad(0, NSL_TOUCH_DOWN, 0.5f, 0.5f, 1000, 7000);
    nsl_pointer_pause();
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, 0.5f, 0.5f, 1000, 7050);
    nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, 0.9f, 0.9f, 1000, 7060);
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, 0.9f, 0.9f, 1000, 7070); /* move-started: no tap */
    nsl_pointer_flush(s1, full, 7070);
    assert(count == 0);
    /* A tap whose Up is pending when input pauses never leaves a button down. */
    nsl_pointer_touchpad(0, NSL_TOUCH_DOWN, 0.5f, 0.5f, 1000, 8000);
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, 0.5f, 0.5f, 1000, 8050);
    nsl_pointer_pause(); /* before any flush: the click is dropped */
    nsl_pointer_flush(s1, full, 8060);
    assert(count == 0);

    /* Touchpad movement counts as cursor activity, then idles out. */
    nsl_pointer_touchpad(0, NSL_TOUCH_DOWN, 0.5f, 0.5f, 1000, 100000);
    nsl_pointer_touchpad(0, NSL_TOUCH_MOVE, 0.6f, 0.5f, 1000, 100000);
    nsl_pointer_touchpad(0, NSL_TOUCH_UP, 0.6f, 0.5f, 1000, 100000);
    nsl_pointer_flush(s1, full, 100000);
    assert(nsl_pointer_cursor_shown(true, 0, 0, 100000));
    assert(!nsl_pointer_cursor_shown(true, 0, 0, 100000 + NSL_WEBOS_POINTER_IDLE_MS));
}

static void wheel(void) {
    reset();
    nsl_pointer_wheel(0, 1);
    nsl_pointer_wheel(0, 1);
    nsl_pointer_flush(s1, full, 1);
    assert(count == 2 && log_[0].kind == 'w' && log_[0].value == IHS_MOUSE_WHEEL_UP &&
           log_[1].value == IHS_MOUSE_WHEEL_UP);
    reset();
    nsl_pointer_wheel(0, -1);
    nsl_pointer_wheel(1, 0);
    nsl_pointer_flush(s1, full, 2);
    assert(count == 2 && log_[0].value == IHS_MOUSE_WHEEL_DOWN &&
           log_[1].value == IHS_MOUSE_WHEEL_RIGHT);
    reset();
    nsl_pointer_wheel(0, -1000); /* bounded per frame */
    nsl_pointer_flush(s1, full, 3);
    assert(count == 16);
}

int main(void) {
    video_fit();
    dedupe();
    click_within_frame();
    pause_and_sessions();
    touchpad();
    wheel();
    activity();
    cursor(); /* last: the latest times */
    puts("webos pointer tests passed");
    return 0;
}
