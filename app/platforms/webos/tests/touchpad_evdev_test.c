/* Host test of the evdev touchpad decoder (touchpad_evdev.c). */
#include "touchpad_evdev.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

static struct {
    int finger;
    nsl_touch_phase phase;
    float x, y;
} seen[16];
static int count;
static nsl_touchpad_decoder d;

static void sink(int finger, nsl_touch_phase phase, float x, float y) {
    assert(count < 16);
    seen[count].finger = finger;
    seen[count].phase = phase;
    seen[count].x = x;
    seen[count++].y = y;
}
static void ev(int type, int code, int value) {
    struct input_event e = {.type = (unsigned short)type, .code = (unsigned short)code,
                            .value = value};
    nsl_touchpad_decode(&d, &e, sink);
}
static void mt(int code, int value) {
    ev(EV_ABS, code, value);
}
static void sync_report(void) {
    count = 0;
    ev(EV_SYN, SYN_REPORT, 0);
}
static void expect(int i, int finger, nsl_touch_phase phase, float x, float y) {
    assert(i < count && seen[i].finger == finger && seen[i].phase == phase);
    assert(fabsf(seen[i].x - x) < .002f && fabsf(seen[i].y - y) < .002f);
}

int main(void) {
    d = (nsl_touchpad_decoder){.max_x = 1919, .max_y = 941}; /* DualShock 4 */
    /* One finger: down with its position, move, up. Nothing before the report. */
    count = 0;
    mt(ABS_MT_TRACKING_ID, 5);
    mt(ABS_MT_POSITION_X, 960);
    mt(ABS_MT_POSITION_Y, 471);
    ev(EV_KEY, BTN_TOUCH, 1);
    mt(ABS_X, 960); /* single-touch emulation is ignored */
    assert(count == 0);
    sync_report();
    assert(count == 1);
    expect(0, 0, NSL_TOUCH_DOWN, .5f, .5f);
    mt(ABS_MT_POSITION_X, 1919);
    sync_report();
    assert(count == 1);
    expect(0, 0, NSL_TOUCH_MOVE, 1.f, .5f);
    sync_report();
    assert(count == 0);
    /* Second finger in slot 1, first one unchanged; then both lift. */
    mt(ABS_MT_SLOT, 1);
    mt(ABS_MT_TRACKING_ID, 6);
    mt(ABS_MT_POSITION_X, 0);
    mt(ABS_MT_POSITION_Y, 0);
    sync_report();
    assert(count == 1);
    expect(0, 1, NSL_TOUCH_DOWN, 0.f, 0.f);
    mt(ABS_MT_TRACKING_ID, -1);
    mt(ABS_MT_SLOT, 0);
    mt(ABS_MT_TRACKING_ID, -1);
    sync_report();
    assert(count == 2);
    expect(0, 0, NSL_TOUCH_UP, 1.f, .5f);
    expect(1, 1, NSL_TOUCH_UP, 0.f, 0.f);
    /* Touching the same spot again: the kernel omits unchanged coordinates. */
    mt(ABS_MT_TRACKING_ID, 7);
    sync_report();
    assert(count == 1);
    expect(0, 0, NSL_TOUCH_DOWN, 1.f, .5f);
    /* A new touch replacing the old one within one report. */
    mt(ABS_MT_TRACKING_ID, 8);
    mt(ABS_MT_POSITION_X, 0);
    sync_report();
    assert(count == 2 && seen[0].phase == NSL_TOUCH_UP);
    expect(1, 0, NSL_TOUCH_DOWN, 0.f, .5f);
    /* Lost events lift the finger; it counts again from the next touch. */
    count = 0;
    ev(EV_SYN, SYN_DROPPED, 0);
    assert(count == 1 && seen[0].phase == NSL_TOUCH_UP);
    mt(ABS_MT_POSITION_X, 500);
    sync_report();
    assert(count == 0);
    mt(ABS_MT_POSITION_X, 600);
    sync_report();
    assert(count == 0);
    mt(ABS_MT_TRACKING_ID, 9);
    sync_report();
    assert(count == 1 && seen[0].phase == NSL_TOUCH_DOWN);
    /* Slots beyond the two used fingers are ignored. */
    mt(ABS_MT_SLOT, 2);
    mt(ABS_MT_TRACKING_ID, 10);
    sync_report();
    assert(count == 0);
    /* Device gone while touched. */
    nsl_touchpad_release(&d, sink);
    assert(count == 1 && seen[0].phase == NSL_TOUCH_UP);
    puts("touchpad_evdev: ok");
    return 0;
}
