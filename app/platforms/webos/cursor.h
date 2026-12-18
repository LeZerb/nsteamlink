#pragma once
/* webOS: host mouse cursor. Steam sends the cursor out of band (image per
 * cursor id, normalized position, show/hide); upstream registers no cursor
 * callbacks, so cursor.c adds them by wrapping IHS_SessionSetInputCallbacks
 * at link time (see cmake/platform-webos.cmake) and gfx.c draws the cursor
 * over the video before each present. */
#include <SDL.h>
#include <stdbool.h>

/* Render thread: draws the cursor (if visible) over the video, which occupies
 * `video` (renderer logical coordinates) and is `stream_width` pixels wide. */
void nsl_webos_cursor_draw(SDL_Renderer *renderer, SDL_FRect video, int stream_width);

/* Render thread: drops all textures (renderer going away). */
void nsl_webos_cursor_release(void);
