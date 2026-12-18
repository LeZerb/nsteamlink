#pragma once
/* webOS TV remote, shared by events.c and sensors.c (both run on the media/SDL
 * thread, so no locking is needed). */
#include <stdbool.h>

/* True while a stream takes input (the stream menu is closed): sensors.c sets
 * it on every per-frame hook and clears it when the hook stops. events.c then
 * routes the pointer and OK to the host mouse (pointer.h). */
extern bool nsl_webos_stream_input;
