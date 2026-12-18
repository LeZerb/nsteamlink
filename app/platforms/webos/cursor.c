/* webOS: host mouse cursor (see cursor.h).
 *
 * ihslib calls the cursor callbacks on its control thread; the renderer reads
 * the state on the render thread. A mutex guards the shared state; textures
 * are created and destroyed on the render thread only.
 *
 * Image format: CSetCursorImageMsg carries width*height 32-bit pixels. Like
 * ihsplay they are read as ARGB8888 (bytes B,G,R,A); NSL_WEBOS_CURSOR_RGBA=1
 * reads them as bytes R,G,B,A instead, should colours come out swapped.
 *
 * Idle hiding: like the webOS pointer, the cursor is hidden once it has been
 * still for NSL_WEBOS_POINTER_IDLE_MS. Moving it (touchpad, a mouse on the PC,
 * a controller's mouse mode) shows it again. While the Magic Remote is the
 * mouse it is not drawn at all: webOS shows its own pointer there (pointer.h). */
#include "cursor.h"
#include "pointer.h"
#include <ihslib.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CURSOR_CACHE 32
#define CURSOR_MAX_SIDE 256

typedef struct cursor_entry {
    uint64_t id;
    int width, height, hot_x, hot_y;
    uint8_t *pixels; /* width*height*4, owned */
    SDL_Texture *texture;
    bool dirty; /* pixels changed: (re)create texture */
    bool used;
} cursor_entry;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static cursor_entry cache[CURSOR_CACHE];
static uint64_t current_id;
static bool have_current, visible;
static float pos_x, pos_y;
static Uint32 active_at; /* last time the host showed, moved or reshaped the cursor */
static Uint32 moved_at;  /* last time its position changed */
static bool drawn_state;  /* for the input log: shown/hidden changes */
static SDL_Texture *stale[CURSOR_CACHE]; /* textures to destroy on the render thread */
static unsigned stale_count;

static cursor_entry *find(uint64_t id) {
    for (int i = 0; i < CURSOR_CACHE; ++i)
        if (cache[i].used && cache[i].id == id)
            return &cache[i];
    return NULL;
}

static void drop(cursor_entry *e) {
    if (e->texture && stale_count < CURSOR_CACHE)
        stale[stale_count++] = e->texture;
    free(e->pixels);
    memset(e, 0, sizeof(*e));
}

/* ---- ihslib callbacks (control thread) ---- */

static bool on_set_cursor(IHS_Session *session, uint64_t id, void *context) {
    (void)session;
    (void)context;
    pthread_mutex_lock(&lock);
    if (!have_current || id != current_id)
        active_at = SDL_GetTicks(); /* new shape counts as activity */
    current_id = id;
    have_current = true;
    bool known = find(id) != NULL;
    pthread_mutex_unlock(&lock);
    return known; /* false: ihslib asks the host for the image */
}

static bool on_delete_cursor(IHS_Session *session, uint64_t id, void *context) {
    (void)session;
    (void)context;
    pthread_mutex_lock(&lock);
    cursor_entry *e = find(id);
    if (e)
        drop(e);
    pthread_mutex_unlock(&lock);
    return true;
}

static void on_cursor_image(IHS_Session *session, const IHS_StreamInputCursorImage *image,
                            void *context) {
    (void)session;
    (void)context;
    if (!image || image->width <= 0 || image->height <= 0 || image->width > CURSOR_MAX_SIDE ||
        image->height > CURSOR_MAX_SIDE)
        return;
    size_t size = (size_t)image->width * (size_t)image->height * 4;
    if (!image->image || image->imageLen != size) {
        static bool reported;
        if (!reported) {
            reported = true;
            fprintf(stderr, "[nsteamlink] cursor: unsupported image %dx%d, %zu bytes\n",
                    image->width, image->height, image->imageLen);
        }
        return;
    }
    uint8_t *pixels = malloc(size);
    if (!pixels)
        return;
    memcpy(pixels, image->image, size);
    pthread_mutex_lock(&lock);
    cursor_entry *e = find(image->cursorId);
    if (!e) {
        for (int i = 0; i < CURSOR_CACHE && !e; ++i)
            if (!cache[i].used)
                e = &cache[i];
        if (!e) { /* full: replace the first entry that is not current */
            for (int i = 0; i < CURSOR_CACHE && !e; ++i)
                if (cache[i].id != current_id)
                    e = &cache[i];
            if (!e)
                e = &cache[0];
            drop(e);
        }
    } else {
        free(e->pixels);
    }
    e->used = true;
    e->id = image->cursorId;
    e->width = image->width;
    e->height = image->height;
    e->hot_x = image->hotX;
    e->hot_y = image->hotY;
    e->pixels = pixels;
    e->dirty = true;
    pthread_mutex_unlock(&lock);
}

static void on_show_cursor(IHS_Session *session, float x, float y, void *context) {
    (void)session;
    (void)context;
    pthread_mutex_lock(&lock);
    if (x != pos_x || y != pos_y)
        active_at = moved_at = SDL_GetTicks();
    else if (!visible)
        active_at = SDL_GetTicks();
    visible = true;
    pos_x = x;
    pos_y = y;
    pthread_mutex_unlock(&lock);
}

static void on_hide_cursor(IHS_Session *session, void *context) {
    (void)session;
    (void)context;
    pthread_mutex_lock(&lock);
    visible = false;
    pthread_mutex_unlock(&lock);
}

/* ---- link-time hook ---- */

void __real_IHS_SessionSetInputCallbacks(IHS_Session *session,
                                         const IHS_StreamInputCallbacks *callbacks, void *context);

/* Upstream's callbacks are kept as they are (its context too); empty cursor
 * slots are filled with the ones above, which use only their own state. */
void __wrap_IHS_SessionSetInputCallbacks(IHS_Session *session,
                                         const IHS_StreamInputCallbacks *callbacks, void *context) {
    static IHS_StreamInputCallbacks merged;
    if (callbacks)
        merged = *callbacks;
    else
        memset(&merged, 0, sizeof(merged));
    if (!merged.setCursor)
        merged.setCursor = on_set_cursor;
    if (!merged.deleteCursor)
        merged.deleteCursor = on_delete_cursor;
    if (!merged.cursorImage)
        merged.cursorImage = on_cursor_image;
    if (!merged.showCursor)
        merged.showCursor = on_show_cursor;
    if (!merged.hideCursor)
        merged.hideCursor = on_hide_cursor;
    pthread_mutex_lock(&lock);
    visible = false; /* new session: nothing shown until the host says so */
    have_current = false;
    pthread_mutex_unlock(&lock);
    __real_IHS_SessionSetInputCallbacks(session, &merged, context);
}

/* ---- render thread ---- */

static void destroy_stale(void) {
    for (unsigned i = 0; i < stale_count; ++i)
        SDL_DestroyTexture(stale[i]);
    stale_count = 0;
}

void nsl_webos_cursor_draw(SDL_Renderer *renderer, SDL_FRect video, int stream_width) {
    pthread_mutex_lock(&lock);
    destroy_stale();
    Uint32 now = SDL_GetTicks();
    bool shown = nsl_pointer_cursor_shown(visible, active_at, moved_at, now);
    if (shown != drawn_state && nsl_webos_inputlog)
        fprintf(stderr, "[nsteamlink] input: host cursor %s\n",
                shown                                     ? "shown"
                : !visible                                ? "hidden (by host)"
                : nsl_pointer_remote_is_mouse(moved_at)   ? "hidden (Magic Remote)"
                                                          : "hidden (idle)");
    drawn_state = shown;
    cursor_entry *e = have_current && shown ? find(current_id) : NULL;
    if (!e || video.w <= 0 || video.h <= 0 || stream_width <= 0) {
        pthread_mutex_unlock(&lock);
        return;
    }
    if (e->dirty || !e->texture) {
        if (e->texture)
            SDL_DestroyTexture(e->texture);
        const char *rgba = getenv("NSL_WEBOS_CURSOR_RGBA");
        Uint32 format = rgba && *rgba == '1' ? SDL_PIXELFORMAT_ABGR8888 /* bytes R,G,B,A */
                                             : SDL_PIXELFORMAT_ARGB8888; /* bytes B,G,R,A */
        e->texture = SDL_CreateTexture(renderer, format, SDL_TEXTUREACCESS_STATIC, e->width,
                                       e->height);
        if (e->texture) {
            SDL_UpdateTexture(e->texture, NULL, e->pixels, e->width * 4);
            SDL_SetTextureBlendMode(e->texture, SDL_BLENDMODE_BLEND);
        }
        e->dirty = false;
    }
    SDL_Texture *texture = e->texture;
    int w = e->width, h = e->height, hx = e->hot_x, hy = e->hot_y;
    float x = pos_x, y = pos_y;
    pthread_mutex_unlock(&lock);
    if (!texture)
        return;
    /* Host cursor pixels -> logical units at the video's scale (taken 1:1 with
     * the stream's pixels; the host desktop size is not known here). */
    float scale = video.w / (float)stream_width;
    SDL_FRect dst = {video.x + x * video.w - hx * scale, video.y + y * video.h - hy * scale,
                     w * scale, h * scale};
    SDL_RenderCopyF(renderer, texture, NULL, &dst);
}

void nsl_webos_cursor_release(void) {
    pthread_mutex_lock(&lock);
    destroy_stale();
    for (int i = 0; i < CURSOR_CACHE; ++i)
        if (cache[i].texture) {
            SDL_DestroyTexture(cache[i].texture);
            cache[i].texture = NULL;
            cache[i].dirty = true;
        }
    pthread_mutex_unlock(&lock);
}
