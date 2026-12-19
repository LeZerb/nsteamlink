#include "pause.h"
#include "webos_config.h"
#include <stdio.h>
#include <stdlib.h>

static enum { IDLE, WAITING, PRESSED } state;
static nsl_pause_button button;
static uint64_t not_before, deadline; /* WAITING: earliest press, latest press */
static uint64_t release_at;           /* PRESSED */
static bool was_ready;
static uint64_t ready_since;
static unsigned settle_ms;

static void wait_for(nsl_pause_button next, uint64_t from) {
    state = WAITING;
    button = next;
    not_before = from;
    deadline = from + NSL_WEBOS_PAUSE_READY_MS;
}

void nsl_pause_begin(uint64_t now) {
    if (state != IDLE)
        return;
    const char *settle = getenv("NSL_WEBOS_PAUSE_SETTLE_MS");
    settle_ms = settle && atoi(settle) >= 0 ? (unsigned)atoi(settle) : NSL_WEBOS_PAUSE_SETTLE_MS;
    was_ready = false;
    wait_for(NSL_PAUSE_START, now);
}

static void released(uint64_t now) {
    if (button == NSL_PAUSE_START)
        wait_for(NSL_PAUSE_STEAM, now + NSL_WEBOS_PAUSE_GAP_MS);
    else
        state = IDLE;
}

void nsl_pause_tick(uint64_t now, bool ready, nsl_pause_submit submit) {
    if (state == IDLE)
        return;
    if (ready && !was_ready)
        ready_since = now;
    was_ready = ready;
    if (state == PRESSED) {
        /* A controller that left took its pressed button with it. */
        if (!ready || (now >= release_at && submit(button, false)))
            released(now);
        return;
    }
    if (now >= deadline) {
        fprintf(stderr, "[nsteamlink] pause: no controller ready, %s not sent\n",
                button == NSL_PAUSE_START ? "Start" : "Steam");
        state = IDLE;
        return;
    }
    if (ready && now >= not_before && now - ready_since >= settle_ms && submit(button, true)) {
        fprintf(stderr, "[nsteamlink] pause: %s sent\n",
                button == NSL_PAUSE_START ? "Start" : "Steam");
        state = PRESSED;
        release_at = now + NSL_WEBOS_PAUSE_PRESS_MS;
    }
}

void nsl_pause_cancel(nsl_pause_submit submit) {
    if (state == PRESSED && submit)
        submit(button, false);
    state = IDLE;
}
