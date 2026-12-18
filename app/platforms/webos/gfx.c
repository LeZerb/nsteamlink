/* webOS renderer: upstream's SDL renderer (platforms/desktop/gfx.c) with two
 * differences.
 *
 * Video plane: while a stream is decoded onto the TV's hardware video plane
 * (see video_pipeline.c), the video lies *below* the application window, so
 * clearing the window must make it transparent instead of opaque black. UI
 * drawn afterwards (menus, hints, fades) is composited over the video.
 *
 * Resolution: upstream lays the UI out in 1280x720 and SDL scales it to the
 * window. Shapes are drawn at the window's resolution anyway, but text and the
 * offscreen dialog layer would be rasterised at 720p and blurred by the
 * upscale. Here they are rasterised at the window's real resolution: the
 * renderer asks sl_platform_ui_scale() for the factor (fonts, ui_renderer.c),
 * and 1280x720 render targets are created at window size and drawn into with
 * the same scale. NSL_WEBOS_UI_SIZE=WxH overrides the window size (testing,
 * or 1080p on a 4K panel). */
#define sl_gfx_clear sl_desktop_gfx_clear
#define sl_gfx_create sl_desktop_gfx_create
#define sl_gfx_video sl_desktop_gfx_video
#define sl_gfx_present sl_desktop_gfx_present
#define sl_gfx_destroy sl_desktop_gfx_destroy
#define sl_gfx_create_texture sl_desktop_gfx_create_texture
#define sl_gfx_destroy_texture sl_desktop_gfx_destroy_texture
#define sl_gfx_target sl_desktop_gfx_target
#define sl_gfx_line sl_desktop_gfx_line
#define sl_gfx_point sl_desktop_gfx_point
#define sl_gfx_fill sl_desktop_gfx_fill
#include "../desktop/gfx.c"
#undef sl_gfx_clear
#undef sl_gfx_create
#undef sl_gfx_video
#undef sl_gfx_present
#undef sl_gfx_destroy
#undef sl_gfx_create_texture
#undef sl_gfx_destroy_texture
#undef sl_gfx_target
#undef sl_gfx_line
#undef sl_gfx_point
#undef sl_gfx_fill

#include "cursor.h"
#include "pointer.h"
#include "ui_scale.h"
#include "webos_video.h"
#include <math.h>
#include <stdio.h>

/* UI rasterisation scale: window height / 720 (1.5 at 1080p, 3 at 4K). */
static float ui_scale = 1.f;
/* Render targets created at window resolution (normally just the dialog layer). */
static sl_gfx_texture *scaled_targets[4];

float sl_platform_ui_scale(void) {
    return ui_scale;
}

/* Stream size of the last drawn video (software frame or hardware
 * placeholder) and whether video was drawn this frame: the host cursor is
 * drawn over it right before present. */
static int video_width, video_height;
static bool video_drawn;

/* webOS wants a fullscreen window at the display's size (as ihsplay and
 * moonlight-tv create it; not FULLSCREEN_DESKTOP, which older releases lack).
 * Upstream's 1280x720 logical size still applies, scaled by SDL. */
sl_gfx *sl_gfx_create(const sl_gfx_config *config) {
    sl_gfx *g = sl_desktop_gfx_create(config);
    if (!g)
        return NULL;
    SDL_DisplayMode mode;
    int w = 1920, h = 1080;
    const char *size = getenv("NSL_WEBOS_UI_SIZE");
    if (size && sscanf(size, "%dx%d", &w, &h) == 2 && w > 0 && h > 0) {
        /* explicit size */
    } else if (SDL_GetDesktopDisplayMode(0, &mode) == 0 && mode.w > 0 && mode.h > 0) {
        w = mode.w;
        h = mode.h;
    }
    SDL_SetWindowSize(g->window, w, h);
    if (SDL_SetWindowFullscreen(g->window, SDL_WINDOW_FULLSCREEN) != 0)
        fprintf(stderr, "[nsteamlink] fullscreen window: %s\n", SDL_GetError());
    SDL_GetRendererOutputSize(g->renderer, &w, &h);
    /* Keep readback (screenshots) consistent with the real output size. */
    g->output_width = (unsigned)w;
    g->output_height = (unsigned)h;
    /* Same fit as SDL's logical-size letterbox; at most 4K (3x). */
    ui_scale = fminf((float)w / 1280.f, (float)h / 720.f);
    ui_scale = ui_scale < 1.f ? 1.f : ui_scale > 3.f ? 3.f : ui_scale;
    fprintf(stderr, "[nsteamlink] window %dx%d fullscreen, UI scale %.2f\n", w, h, ui_scale);
    return g;
}

sl_gfx_texture *sl_gfx_create_texture(sl_gfx *g, sl_gfx_format format, sl_gfx_access access, int w,
                                      int h) {
    if (access == SL_GFX_TARGET && w == 1280 && h == 720 && ui_scale > 1.f)
        for (int i = 0; i < 4; ++i)
            if (!scaled_targets[i]) {
                sl_gfx_texture *t = sl_desktop_gfx_create_texture(
                    g, format, access, (int)lroundf(1280.f * ui_scale), (int)lroundf(720.f * ui_scale));
                scaled_targets[i] = t;
                return t;
            }
    return sl_desktop_gfx_create_texture(g, format, access, w, h);
}

void sl_gfx_destroy_texture(sl_gfx_texture *t) {
    for (int i = 0; i < 4; ++i)
        if (t && scaled_targets[i] == t)
            scaled_targets[i] = NULL;
    sl_desktop_gfx_destroy_texture(t);
}

/* SDL draws lines and points one *output* pixel thin whatever the render
 * scale, so above 720p the shapes upstream builds from them (rounded corners
 * row by row, the play triangle column by column, icon strokes) show gaps and
 * hairlines. Draw them one layout pixel thick instead, as at 720p:
 *  - axis-aligned lines and points as rects whose edges are snapped to whole
 *    output pixels, so neighbouring rows/columns tile without gaps or overlap
 *    on every renderer (at 1.5x they alternate 1 and 2 pixels);
 *  - diagonal lines as a quad via SDL_RenderGeometry, with the same endpoints
 *    and coverage as a 1px SDL line at scale 1. */
static int fill_snapped(sl_gfx *g, float x0, float y0, float x1, float y1) {
    /* The window (logical size) and the scaled layers both map layout pixels
     * by ui_scale; SDL_RenderGetScale does not report the logical-size factor. */
    float sx = ui_scale, sy = ui_scale;
    float ox = roundf(x0 * sx), oy = roundf(y0 * sy); /* whole output pixels */
    float ow = roundf(x1 * sx) - ox, oh = roundf(y1 * sy) - oy;
    /* Small margins: GPU renderers cover pixels by their centres, so the
     * rect [o+0.1, o+n+0.4] covers exactly n pixels; SDL's software renderer
     * truncates position and size separately, (int)(o+0.1) and (int)(n+0.3),
     * so float error can no longer drop a row or column. */
    SDL_FRect r = {(ox + .1f) / sx, (oy + .1f) / sy, (ow + .3f) / sx, (oh + .3f) / sy};
    return SDL_RenderFillRectF(g->renderer, &r);
}

int sl_gfx_line(sl_gfx *g, int x1, int y1, int x2, int y2) {
    if (ui_scale <= 1.f)
        return sl_desktop_gfx_line(g, x1, y1, x2, y2);
    if (y1 == y2 || x1 == x2)
        return fill_snapped(g, (float)(x1 < x2 ? x1 : x2), (float)(y1 < y2 ? y1 : y2),
                            (float)(x1 < x2 ? x2 : x1) + 1.f, (float)(y1 < y2 ? y2 : y1) + 1.f);
    float ax = x1 + .5f, ay = y1 + .5f, bx = x2 + .5f, by = y2 + .5f;
    float dx = bx - ax, dy = by - ay, len = sqrtf(dx * dx + dy * dy);
    float ux = dx / len * .5f, uy = dy / len * .5f; /* half a pixel along the line */
    float px = -uy, py = ux;                        /* half a pixel across it */
    SDL_Color c;
    SDL_GetRenderDrawColor(g->renderer, &c.r, &c.g, &c.b, &c.a);
    SDL_Vertex v[4] = {
        {{ax - ux + px, ay - uy + py}, c, {0, 0}},
        {{bx + ux + px, by + uy + py}, c, {0, 0}},
        {{bx + ux - px, by + uy - py}, c, {0, 0}},
        {{ax - ux - px, ay - uy - py}, c, {0, 0}},
    };
    const int index[6] = {0, 1, 2, 0, 2, 3};
    return SDL_RenderGeometry(g->renderer, NULL, v, 4, index, 6);
}

/* Rects too, so a shape built from a rect plus line rows (rounded()) has no
 * seam where the unsnapped rect edge meets a snapped row. */
int sl_gfx_fill(sl_gfx *g, const sl_gfx_rect *r) {
    if (ui_scale <= 1.f || r->w <= 0 || r->h <= 0)
        return sl_desktop_gfx_fill(g, r);
    return fill_snapped(g, (float)r->x, (float)r->y, (float)(r->x + r->w), (float)(r->y + r->h));
}

int sl_gfx_point(sl_gfx *g, int x, int y) {
    if (ui_scale <= 1.f)
        return sl_desktop_gfx_point(g, x, y);
    return fill_snapped(g, (float)x, (float)y, x + 1.f, y + 1.f);
}

/* SDL resets the render scale to 1 when a texture becomes the target; a
 * window-sized layer gets the UI scale so 1280x720 coordinates fill it. */
int sl_gfx_target(sl_gfx *g, sl_gfx_texture *t) {
    int result = sl_desktop_gfx_target(g, t);
    if (result == 0 && t)
        for (int i = 0; i < 4; ++i)
            if (scaled_targets[i] == t)
                SDL_RenderSetScale(g->renderer, ui_scale, ui_scale);
    return result;
}

int sl_gfx_clear(sl_gfx *g) {
    static bool transparent;
    bool plane = nsl_webos_video_plane_active();
    if (plane != transparent) {
        transparent = plane;
        fprintf(stderr, "[nsteamlink] window background %s\n",
                plane ? "transparent (video plane)" : "opaque");
    }
    /* Offscreen targets (UI layers) keep upstream behaviour. */
    if (!plane || SDL_GetRenderTarget(g->renderer))
        return sl_desktop_gfx_clear(g);
    Uint8 r, gr, b, a;
    SDL_BlendMode mode;
    SDL_GetRenderDrawColor(g->renderer, &r, &gr, &b, &a);
    SDL_GetRenderDrawBlendMode(g->renderer, &mode);
    SDL_SetRenderDrawBlendMode(g->renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(g->renderer, 0, 0, 0, 0);
    int result = SDL_RenderClear(g->renderer);
    SDL_SetRenderDrawColor(g->renderer, r, gr, b, a);
    SDL_SetRenderDrawBlendMode(g->renderer, mode);
    return result;
}

/* The hardware pipeline's placeholder: the picture is on the video plane
 * below the (transparent) window, so there is nothing to draw. */
bool sl_gfx_video(sl_gfx *g, sl_video_frame *lease) {
    if (lease && lease->pixels && lease->pixels->width > 0 && lease->pixels->height > 0) {
        video_width = lease->pixels->width;
        video_height = lease->pixels->height;
    }
    bool drawn = nsl_webos_video_placeholder(lease) ? true : sl_desktop_gfx_video(g, lease);
    video_drawn = video_drawn || drawn;
    return drawn;
}

/* The picture's place in the 1280x720 layout, for the pointer (sensors.c);
 * same thread as the renderer. */
nsl_rect nsl_webos_video_area(void) {
    return nsl_pointer_video_fit(video_width, video_height);
}

sl_gfx_present_result sl_gfx_present(sl_gfx *g) {
    if (video_drawn && video_width > 0 && video_height > 0 && !SDL_GetRenderTarget(g->renderer)) {
        /* Same placement as upstream's video: aspect fit, centred in 1280x720. */
        nsl_rect fit = nsl_pointer_video_fit(video_width, video_height);
        SDL_FRect rect = {fit.x, fit.y, fit.w, fit.h};
        nsl_webos_cursor_draw(g->renderer, rect, video_width);
    }
    video_drawn = false;
    return sl_desktop_gfx_present(g);
}

void sl_gfx_destroy(sl_gfx *g) {
    if (g)
        nsl_webos_cursor_release();
    sl_desktop_gfx_destroy(g);
}
