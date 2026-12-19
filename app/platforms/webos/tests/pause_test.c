/* Host test of the pause sequence after a controller change (pause.h). */
#undef NDEBUG
#include "../pause.h"
#include "../webos_config.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint64_t now = 1000; /* never reset: the module's clock only runs forward */
static bool accept = true;
static struct {
    nsl_pause_button button;
    bool pressed;
    uint64_t at;
} sent[16];
static int count;

static bool submit(nsl_pause_button b, bool pressed) {
    if (!accept)
        return false;
    assert(count < 16);
    sent[count].button = b;
    sent[count].pressed = pressed;
    sent[count++].at = now;
    return true;
}
static void run(unsigned ms, bool ready) {
    for (unsigned i = 0; i < ms; i += 10) {
        nsl_pause_tick(now, ready, submit);
        now += 10;
    }
}
static void expect(int i, nsl_pause_button b, bool pressed) {
    assert(i < count && sent[i].button == b && sent[i].pressed == pressed);
}
static void begin(void) {
    count = 0;
    accept = true;
    nsl_pause_begin(now);
}
static void expect_all(void) {
    assert(count == 4);
    expect(0, NSL_PAUSE_START, true);
    expect(1, NSL_PAUSE_START, false);
    expect(2, NSL_PAUSE_STEAM, true);
    expect(3, NSL_PAUSE_STEAM, false);
}

int main(void) {
    run(3000, true); /* nothing without a controller change */
    assert(!count);

    begin(); /* the host opens the new controller after a while */
    run(700, false);
    assert(!count);
    uint64_t ready = now;
    run(5000, true);
    expect_all();
    assert(sent[0].at - ready >= NSL_WEBOS_PAUSE_SETTLE_MS);
    assert(sent[0].at - ready < NSL_WEBOS_PAUSE_SETTLE_MS + 50);
    assert(sent[1].at - sent[0].at >= NSL_WEBOS_PAUSE_PRESS_MS);
    assert(sent[2].at - sent[1].at >= NSL_WEBOS_PAUSE_GAP_MS);
    assert(sent[2].at - sent[1].at < NSL_WEBOS_PAUSE_GAP_MS + 50);
    assert(sent[3].at - sent[2].at >= NSL_WEBOS_PAUSE_PRESS_MS);

    begin(); /* no controller becomes ready: given up, also for later */
    run(NSL_WEBOS_PAUSE_READY_MS + 100, false);
    run(3000, true);
    assert(!count);

    begin(); /* changes again before Start: one sequence, on the last one */
    run(100, true);
    run(200, false);
    nsl_pause_begin(now);
    run(5000, true);
    expect_all();

    begin(); /* changes again after Start: no second Start */
    run(NSL_WEBOS_PAUSE_SETTLE_MS + NSL_WEBOS_PAUSE_PRESS_MS + 100, true);
    assert(count == 2);
    run(300, false);
    nsl_pause_begin(now);
    run(5000, true);
    expect_all();

    begin(); /* leaves while Start is down: no release to send, Steam follows */
    run(NSL_WEBOS_PAUSE_SETTLE_MS + 50, true);
    assert(count == 1);
    run(300, false);
    run(5000, true);
    assert(count == 3);
    expect(1, NSL_PAUSE_STEAM, true);
    expect(2, NSL_PAUSE_STEAM, false);

    begin(); /* menu closed between the two: no Steam button */
    run(NSL_WEBOS_PAUSE_SETTLE_MS + NSL_WEBOS_PAUSE_PRESS_MS + 100, true);
    nsl_pause_cancel(submit);
    run(5000, true);
    assert(count == 2);

    begin(); /* menu closed while Start is down: released at once */
    run(NSL_WEBOS_PAUSE_SETTLE_MS + 50, true);
    nsl_pause_cancel(submit);
    run(5000, true);
    assert(count == 2);
    expect(1, NSL_PAUSE_START, false);

    begin(); /* stream over while Start is down */
    run(NSL_WEBOS_PAUSE_SETTLE_MS + 50, true);
    nsl_pause_cancel(NULL);
    run(5000, true);
    assert(count == 1);

    begin(); /* a press that is not accepted is tried again, then given up */
    accept = false;
    run(1000, true);
    accept = true;
    run(5000, true);
    expect_all();
    begin();
    accept = false;
    run(NSL_WEBOS_PAUSE_READY_MS + 100, true);
    accept = true;
    run(3000, true);
    assert(!count);

    puts("pause_test: ok");
    return 0;
}
