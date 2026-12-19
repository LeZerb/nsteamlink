#pragma once
/* Pauses the host's game when a controller change opens the stream menu: a
 * short press of Start (the pause menu in most games), a second later one of
 * the Steam button (the overlay, which pauses many of the others).
 *
 * Only timing and order live here; media.c says when a change opened the menu,
 * whether the host takes reports from the current controller, and sends the
 * buttons. That is the controller which is there after the change: the new
 * one, or the remote's virtual one when the last real one has left.
 *
 * All calls under one lock (media.c: state_lock). */
#include <stdbool.h>
#include <stdint.h>

typedef enum { NSL_PAUSE_START, NSL_PAUSE_STEAM } nsl_pause_button;
/* Queues a press or release for the current controller; false: not accepted. */
typedef bool (*nsl_pause_submit)(nsl_pause_button button, bool pressed);

/* A controller change opened the menu. Further changes while the sequence runs
 * do not restart it: a second Start would resume the game. */
void nsl_pause_begin(uint64_t now);
/* Once per frame while the menu stays open on the same stream. `ready`: the
 * host takes reports from the current controller. */
void nsl_pause_tick(uint64_t now, bool ready, nsl_pause_submit submit);
/* Menu closed or stream over: sends nothing more, except the release of a
 * button that is down. `submit` NULL: the stream is gone, nothing to release. */
void nsl_pause_cancel(nsl_pause_submit submit);
