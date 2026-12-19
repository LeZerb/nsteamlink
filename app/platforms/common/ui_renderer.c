#include "platform/ui_renderer.h"
#include "artwork.h"
#include "gfx_backend.h"
#include "input_glyphs.h"
#include "ui_scale.h"
#include "platform/system.h"
#include "services/i18n.h"
#include <SDL.h>
#include <SDL_ttf.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const int sizes[] = {24, 26, 28, 30, 32, 36, 40, 44, 72};
/* Metrics are in 1280x720 layout units; the texture is rasterised at
 * renderer->scale times that size (sharp text above 720p output). */
typedef struct glyph {
    uint32_t code;
    int size;
    float w, h, advance, left, top;
    sl_gfx_texture *texture;
    uint64_t used;
} glyph;
/* Anti-aliased shape (aa_* below): a coverage texture, keyed by what it draws. */
typedef struct aa_shape {
    int kind, a, b, c, d;
    sl_gfx_texture *texture;
} aa_shape;
#define AA_SHAPES 160

struct sl_ui_renderer {
    sl_gfx *renderer;
    float scale; /* glyph raster scale, sl_platform_ui_scale() */
    aa_shape aa_shapes[AA_SHAPES];
    sl_gfx_texture *aa_white;
    struct small_text { /* text below the smallest UI size, see small_text() */
        const char *text;
        int size;
        sl_gfx_texture *texture;
        float w, h;
    } small[6];
    TTF_Font *fonts[3][9];
    glyph cache[512];
    uint64_t tick;
    sl_gfx_texture *backdrop, *outline, *overlay;
    sl_ui_model *base_ui;
    sl_artwork *artwork;
    struct {
        uint64_t id, used, ready_at;
        sl_gfx_texture *texture, *blurred, *grayscale;
        int w, h;
    } covers[8];
    float text_alpha;
    bool painted, focus_valid;
    sl_page page;
    int focus_id;
    uint64_t focus_at, title_at, title_host;
    int title_focus;
    char title_text[512];
    struct {
        uint64_t id, used;
        int language;
        char name[512];
    } titles[16];
    sl_gfx_frect focus_from, focus_to, focus_box;
};
static sl_gfx_color bg = {18, 20, 25, 255}, panel = {32, 35, 42, 255},
                    accent = {114, 199, 242, 255}, fg = {239, 242, 246, 255},
                    muted = {162, 170, 184, 255}, green = {154, 218, 104, 255},
                    amber = {241, 190, 104, 255}, violet = {179, 158, 238, 255},
                    coral = {239, 130, 130, 255}, hover = {58, 65, 79, 128};
/* ---- Anti-aliased shapes above 720p ---------------------------------------
 * Upstream draws rounded rects row by row and icons from 1px lines: right at
 * 720p, stair-stepped once the UI is rasterised larger (scale > 1, see
 * ui_scale.h). Then these shapes come from small coverage textures computed
 * from signed distances at output resolution, placed on whole output pixels.
 * At scale 1 (desktop, Switch) the upstream drawing is used unchanged. */
static sl_ui_renderer *aa; /* the renderer, while it rasterises above 720p */

enum { AA_CIRCLE = 1, AA_CORNER, AA_STROKE, AA_ICON };

typedef struct aa_px {
    int x, y, w, h; /* output pixels */
} aa_px;

/* Logical rect for an output-pixel rect. GPU renderers cover pixels by their
 * centres, so [o+0.1, o+n+0.4] covers exactly n pixels and maps texels 1:1;
 * SDL's software renderer truncates position and size separately, so the
 * margins keep float error from dropping a row (as in webos/gfx.c). */
static sl_gfx_frect aa_frect(aa_px p) {
    float s = aa->scale;
    return (sl_gfx_frect){(p.x + .1f) / s, (p.y + .1f) / s, (p.w + .3f) / s, (p.h + .3f) / s};
}

static float aa_clamp(float v) {
    return v < 0.f ? 0.f : v > 1.f ? 1.f : v;
}

/* White texture whose alpha is the coverage (tinted when drawn). */
static sl_gfx_texture *aa_texture(int w, int h, const float *coverage) {
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surface)
        return NULL;
    for (int y = 0; y < h; ++y) {
        Uint32 *row = (Uint32 *)((Uint8 *)surface->pixels + (size_t)y * surface->pitch);
        for (int x = 0; x < w; ++x)
            row[x] = ((Uint32)lroundf(coverage[(size_t)y * w + x] * 255.f) << 24) | 0xffffffu;
    }
    sl_gfx_texture *texture = sl_gfx_glyph_surface(aa->renderer, surface);
    SDL_FreeSurface(surface);
    if (texture) {
        sl_gfx_texture_blend(texture, SL_GFX_BLEND_ALPHA);
        sl_gfx_texture_linear(texture, 0);
    }
    return texture;
}

static aa_shape *aa_find(int kind, int a, int b, int c, int d) {
    for (int i = 0; i < AA_SHAPES; ++i) {
        aa_shape *e = &aa->aa_shapes[i];
        if (e->texture && e->kind == kind && e->a == a && e->b == b && e->c == c && e->d == d)
            return e;
    }
    return NULL;
}

static aa_shape *aa_store(int kind, int a, int b, int c, int d, sl_gfx_texture *texture) {
    if (!texture)
        return NULL;
    for (int i = 0; i < AA_SHAPES; ++i) {
        aa_shape *e = &aa->aa_shapes[i];
        if (!e->texture) {
            *e = (aa_shape){kind, a, b, c, d, texture};
            return e;
        }
    }
    sl_gfx_destroy_texture(texture); /* full: callers fall back to plain drawing */
    return NULL;
}

static void aa_copy(sl_gfx_texture *t, const sl_gfx_rect *src, aa_px dst, sl_gfx_color c) {
    if (dst.w <= 0 || dst.h <= 0)
        return;
    sl_gfx_texture_color(t, c.r, c.g, c.b);
    sl_gfx_texture_alpha(t, c.a);
    sl_gfx_frect f = aa_frect(dst);
    sl_gfx_copy_f(aa->renderer, t, src, &f);
}

/* Disc of `size` output pixels; also the four corners of a rounded rect. */
static aa_shape *aa_disc(int kind, int size) {
    aa_shape *e = aa_find(kind, size, 0, 0, 0);
    if (e)
        return e;
    float *cov = malloc((size_t)size * size * sizeof *cov);
    if (!cov)
        return NULL;
    float r = size / 2.f;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            float dx = x + .5f - r, dy = y + .5f - r;
            cov[(size_t)y * size + x] = aa_clamp(.5f - (sqrtf(dx * dx + dy * dy) - r));
        }
    e = aa_store(kind, size, 0, 0, 0, aa_texture(size, size, cov));
    free(cov);
    return e;
}

/* Rounded rect: four anti-aliased corners plus pixel-aligned fills. */
static bool rounded_aa(sl_gfx_rect b, int radius, sl_gfx_color c) {
    float s = aa->scale;
    int x0 = (int)lroundf(b.x * s), y0 = (int)lroundf(b.y * s);
    int x1 = (int)lroundf((b.x + b.w) * s), y1 = (int)lroundf((b.y + b.h) * s);
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0)
        return true;
    if (2 * radius >= b.w && b.w == b.h) { /* circle */
        aa_shape *e = aa_disc(AA_CIRCLE, w);
        if (!e)
            return false;
        aa_copy(e->texture, NULL, (aa_px){x0, y0, w, w}, c);
        return true;
    }
    int R = (int)lroundf(radius * s);
    R = R > w / 2 ? w / 2 : R;
    R = R > h / 2 ? h / 2 : R;
    if (R > 0) {
        aa_shape *e = aa_disc(AA_CORNER, 2 * R);
        if (!e)
            return false;
        aa_copy(e->texture, &(sl_gfx_rect){0, 0, R, R}, (aa_px){x0, y0, R, R}, c);
        aa_copy(e->texture, &(sl_gfx_rect){R, 0, R, R}, (aa_px){x1 - R, y0, R, R}, c);
        aa_copy(e->texture, &(sl_gfx_rect){0, R, R, R}, (aa_px){x0, y1 - R, R, R}, c);
        aa_copy(e->texture, &(sl_gfx_rect){R, R, R, R}, (aa_px){x1 - R, y1 - R, R, R}, c);
    }
    aa_copy(aa->aa_white, NULL, (aa_px){x0 + R, y0, w - 2 * R, R}, c);
    aa_copy(aa->aa_white, NULL, (aa_px){x0, y0 + R, w, h - 2 * R}, c);
    aa_copy(aa->aa_white, NULL, (aa_px){x0 + R, y1 - R, w - 2 * R, R}, c);
    return true;
}

/* Stroked path in layout coordinates: segments and an optional (half) ring,
 * all `width` layout pixels wide. */
typedef struct aa_path {
    int segments;
    float seg[8][4];
    bool ring, ring_right_half; /* right half: from 12 to 6 o'clock */
    float ring_x, ring_y, ring_r;
} aa_path;

static float aa_segment_distance(float px, float py, const float *s4) {
    float dx = s4[2] - s4[0], dy = s4[3] - s4[1];
    float len2 = dx * dx + dy * dy;
    float t = len2 > 0 ? ((px - s4[0]) * dx + (py - s4[1]) * dy) / len2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float qx = s4[0] + t * dx - px, qy = s4[1] + t * dy - py;
    return sqrtf(qx * qx + qy * qy);
}

/* Draws `path` (layout coordinates inside `bounds`) in colour `c`. The
 * texture is cached under (id, sub-pixel phase of bounds). Returns false when
 * no texture could be made (caller draws the plain version). */
static bool aa_stroke(int id, const aa_path *path, float width, sl_gfx_rect bounds,
                      sl_gfx_color c) {
    float s = aa->scale;
    float fx = bounds.x * s, fy = bounds.y * s;
    int ox = (int)floorf(fx), oy = (int)floorf(fy);
    int w = (int)ceilf((bounds.x + bounds.w) * s) - ox, h = (int)ceilf((bounds.y + bounds.h) * s) - oy;
    int phase = (int)lroundf((fx - ox) * 8) * 16 + (int)lroundf((fy - oy) * 8);
    aa_shape *e = aa_find(AA_STROKE, id, phase, w, h);
    if (!e) {
        float *cov = malloc((size_t)w * h * sizeof *cov);
        if (!cov)
            return false;
        float half = width / 2;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                /* pixel centre in layout coordinates */
                float px = (ox + x + .5f) / s, py = (oy + y + .5f) / s, d = 1e9f;
                for (int i = 0; i < path->segments; ++i) {
                    float dist = aa_segment_distance(px, py, path->seg[i]);
                    d = dist < d ? dist : d;
                }
                if (path->ring) {
                    float dx = px - path->ring_x, dy = py - path->ring_y, dist;
                    if (!path->ring_right_half || dx >= 0)
                        dist = fabsf(sqrtf(dx * dx + dy * dy) - path->ring_r);
                    else {
                        float a = dx * dx + (dy + path->ring_r) * (dy + path->ring_r);
                        float b2 = dx * dx + (dy - path->ring_r) * (dy - path->ring_r);
                        dist = sqrtf(a < b2 ? a : b2);
                    }
                    d = dist < d ? dist : d;
                }
                cov[(size_t)y * w + x] = aa_clamp(.5f - (d - half) * s);
            }
        e = aa_store(AA_STROKE, id, phase, w, h, aa_texture(w, h, cov));
        free(cov);
        if (!e)
            return false;
    }
    aa_copy(e->texture, NULL, (aa_px){ox, oy, w, h}, c);
    return true;
}

/* Menu pictograms as distance fields, designed on a 28x28 grid: strokes
 * (2.2 wide, round caps), filled shapes and cut-outs, rasterised once per size
 * and subpixel phase at output resolution. */
enum {
    ICON_MONITOR = 1,
    ICON_RESOLUTION,
    ICON_QUALITY,
    ICON_SOUND,
    ICON_GLOBE,
    ICON_WIFI,
    ICON_SLIDERS,
    ICON_GAUGE,
    ICON_PULSE,
    ICON_SHIELD,
    ICON_REFRESH,
    ICON_HOME,
    ICON_GAMEPAD,
    ICON_ADD,
    ICON_TRASH,
    ICON_POWER,
    ICON_PLAY,
    ICON_INFO,
    ICON_AV,
    ICON_LINK
};
typedef struct icon_pen {
    float x, y;        /* point being shaded, icon units */
    float stroke, fill, cut; /* distances: to a stroke's centre line, signed to fills / cut-outs */
} icon_pen;
#define ICON_STROKE 2.2f
static void ic_seg(icon_pen *p, float x1, float y1, float x2, float y2) {
    float d = aa_segment_distance(p->x, p->y, (float[4]){x1, y1, x2, y2});
    p->stroke = d < p->stroke ? d : p->stroke;
}
static void ic_path(icon_pen *p, const float *xy, int points) {
    for (int i = 0; i + 1 < points; ++i)
        ic_seg(p, xy[2 * i], xy[2 * i + 1], xy[2 * i + 2], xy[2 * i + 3]);
}
/* Arc from angle a0 to a1 (degrees, clockwise from 12 o'clock). */
static void ic_arc(icon_pen *p, float cx, float cy, float rad, float a0, float a1) {
    float dx = p->x - cx, dy = p->y - cy;
    float a = atan2f(dx, -dy) * 57.29578f;
    while (a < a0)
        a += 360.f;
    float d;
    if (a <= a1)
        d = fabsf(sqrtf(dx * dx + dy * dy) - rad);
    else {
        float u = a0 / 57.29578f, v = a1 / 57.29578f;
        float ex = cx + rad * sinf(u) - p->x, ey = cy - rad * cosf(u) - p->y;
        float fx = cx + rad * sinf(v) - p->x, fy = cy - rad * cosf(v) - p->y;
        d = fminf(sqrtf(ex * ex + ey * ey), sqrtf(fx * fx + fy * fy));
    }
    p->stroke = d < p->stroke ? d : p->stroke;
}
static void ic_ring(icon_pen *p, float cx, float cy, float rad) { ic_arc(p, cx, cy, rad, 0, 360); }
static void ic_ellipse(icon_pen *p, float cx, float cy, float rx, float ry) {
    float dx = (p->x - cx) / rx, dy = (p->y - cy) / ry, k = sqrtf(dx * dx + dy * dy);
    float gx = dx / rx, gy = dy / ry, g = sqrtf(gx * gx + gy * gy); /* |grad| of k, times k */
    float d = k > 1e-4f && g > 1e-6f ? fabsf(k - 1.f) * k / g : fminf(rx, ry);
    p->stroke = d < p->stroke ? d : p->stroke;
}
/* Rounded rectangle outline. */
static void ic_box(icon_pen *p, float x, float y, float w, float h, float rad) {
    float qx = fabsf(p->x - (x + w / 2)) - (w / 2 - rad), qy = fabsf(p->y - (y + h / 2)) - (h / 2 - rad);
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    float sd = sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0.f) - rad;
    float d = fabsf(sd);
    p->stroke = d < p->stroke ? d : p->stroke;
}
static void ic_disc(icon_pen *p, float cx, float cy, float rad, bool cut) {
    float dx = p->x - cx, dy = p->y - cy, sd = sqrtf(dx * dx + dy * dy) - rad;
    float *t = cut ? &p->cut : &p->fill;
    *t = sd < *t ? sd : *t;
}
/* Convex polygon (clockwise on screen), corners rounded by `round`. */
static void ic_poly(icon_pen *p, const float *xy, int points, float round) {
    float sd = -1e9f;
    for (int i = 0; i < points; ++i) {
        float x1 = xy[2 * i], y1 = xy[2 * i + 1];
        float x2 = xy[2 * ((i + 1) % points)], y2 = xy[2 * ((i + 1) % points) + 1];
        float ex = x2 - x1, ey = y2 - y1, len = sqrtf(ex * ex + ey * ey);
        float side = ((p->x - x1) * ey - (p->y - y1) * ex) / len; /* > 0 outside */
        sd = side > sd ? side : sd;
    }
    sd -= round;
    p->fill = sd < p->fill ? sd : p->fill;
}
/* Rounded bar cut out of the fills. */
static void ic_cut_bar(icon_pen *p, float x1, float y1, float x2, float y2, float half) {
    float sd = aa_segment_distance(p->x, p->y, (float[4]){x1, y1, x2, y2}) - half;
    p->cut = sd < p->cut ? sd : p->cut;
}
static void ic_arrowhead(icon_pen *p, float x, float y, float dx, float dy) {
    for (int k = -1; k <= 1; k += 2) { /* two strokes back from the tip, 40 degrees apart */
        float c = .766f, s = .643f * k;
        ic_seg(p, x, y, x - 5.f * (dx * c - dy * s), y - 5.f * (dx * s + dy * c));
    }
}
static void icon_shape(int icon, icon_pen *p) {
    switch (icon) {
    case ICON_MONITOR:
        ic_box(p, 2.5f, 4, 23, 15.5f, 3);
        ic_seg(p, 14, 19.5f, 14, 23.5f);
        ic_seg(p, 8.5f, 24, 19.5f, 24);
        break;
    case ICON_RESOLUTION: /* screen with the four corners pulled outwards */
        ic_path(p, (float[]){3, 9, 3, 4, 8, 4}, 3);
        ic_path(p, (float[]){20, 4, 25, 4, 25, 9}, 3);
        ic_path(p, (float[]){3, 19, 3, 24, 8, 24}, 3);
        ic_path(p, (float[]){20, 24, 25, 24, 25, 19}, 3);
        ic_box(p, 8.5f, 9.5f, 11, 9, 2);
        break;
    case ICON_QUALITY: /* sparkles */
        ic_poly(p, (float[]){12, 4.5f, 14.2f, 13.8f, 12, 23.5f, 9.8f, 13.8f}, 4, .4f);
        ic_poly(p, (float[]){2.5f, 14, 11.8f, 11.8f, 21.5f, 14, 11.8f, 16.2f}, 4, .4f);
        ic_poly(p, (float[]){21.5f, 2.5f, 22.6f, 6.4f, 21.5f, 10.5f, 20.4f, 6.4f}, 4, .3f);
        ic_poly(p, (float[]){17.5f, 6.5f, 21.4f, 5.4f, 25.5f, 6.5f, 21.4f, 7.6f}, 4, .3f);
        break;
    case ICON_SOUND:
        ic_poly(p, (float[]){3, 10.5f, 8.5f, 10.5f, 8.5f, 17.5f, 3, 17.5f}, 4, 1);
        ic_poly(p, (float[]){7.5f, 10.5f, 14, 5, 14, 23, 7.5f, 17.5f}, 4, 1);
        ic_arc(p, 14.5f, 14, 5, 45, 135);
        ic_arc(p, 14.5f, 14, 10, 40, 140);
        break;
    case ICON_GLOBE:
        ic_ring(p, 14, 14, 11.5f);
        ic_ellipse(p, 14, 14, 5, 11.5f);
        ic_seg(p, 2.5f, 14, 25.5f, 14);
        break;
    case ICON_WIFI:
        ic_arc(p, 14, 23, 6, -45, 45);
        ic_arc(p, 14, 23, 12, -45, 45);
        ic_arc(p, 14, 23, 18, -42, 42);
        ic_disc(p, 14, 23, 2.4f, false);
        break;
    case ICON_SLIDERS:
        for (int i = 0; i < 3; ++i)
            ic_seg(p, 3, 7 + 7.f * i, 25, 7 + 7.f * i);
        ic_disc(p, 9, 7, 3.6f, false);
        ic_disc(p, 18.5f, 14, 3.6f, false);
        ic_disc(p, 11.5f, 21, 3.6f, false);
        break;
    case ICON_GAUGE:
        ic_arc(p, 14, 17, 11, -125, 125);
        ic_seg(p, 14, 17, 20.5f, 10);
        ic_disc(p, 14, 17, 2.8f, false);
        break;
    case ICON_PULSE:
        ic_path(p, (float[]){2.5f, 15, 8, 15, 11.5f, 6, 16.5f, 22, 19.5f, 15, 25.5f, 15}, 6);
        break;
    case ICON_SHIELD:
        ic_path(p, (float[]){14, 3, 23.5f, 6.5f, 23.5f, 13, 14, 25, 4.5f, 13, 4.5f, 6.5f, 14, 3}, 7);
        ic_path(p, (float[]){9.5f, 14, 12.8f, 17.3f, 18.5f, 11}, 3);
        break;
    case ICON_REFRESH:
        ic_arc(p, 14, 14.5f, 10, 40, 330);
        ic_arrowhead(p, 14 + 10 * sinf(-30 / 57.29578f), 14.5f - 10 * cosf(-30 / 57.29578f), .866f,
                     -.5f);
        break;
    case ICON_HOME:
        ic_path(p, (float[]){3, 13, 14, 3.5f, 25, 13}, 3);
        ic_path(p, (float[]){6.5f, 11, 6.5f, 24.5f, 21.5f, 24.5f, 21.5f, 11}, 4);
        ic_path(p, (float[]){11.5f, 24.5f, 11.5f, 18, 16.5f, 18, 16.5f, 24.5f}, 4);
        break;
    case ICON_GAMEPAD:
        ic_box(p, 2, 7, 24, 15, 7);
        ic_seg(p, 6.5f, 14.5f, 11.5f, 14.5f);
        ic_seg(p, 9, 12, 9, 17);
        ic_disc(p, 18.5f, 12.5f, 1.6f, false);
        ic_disc(p, 21.5f, 15.8f, 1.6f, false);
        break;
    case ICON_ADD:
        ic_ring(p, 14, 14, 11.5f);
        ic_seg(p, 14, 8.5f, 14, 19.5f);
        ic_seg(p, 8.5f, 14, 19.5f, 14);
        break;
    case ICON_TRASH:
        ic_seg(p, 4, 7, 24, 7);
        ic_path(p, (float[]){11, 7, 11, 3.8f, 17, 3.8f, 17, 7}, 4);
        ic_path(p, (float[]){6.5f, 10.5f, 8, 24.5f, 20, 24.5f, 21.5f, 10.5f}, 4);
        ic_seg(p, 12, 12.5f, 12.3f, 20.5f);
        ic_seg(p, 16, 12.5f, 15.7f, 20.5f);
        break;
    case ICON_POWER:
        ic_arc(p, 14, 15, 10.5f, 40, 320);
        ic_seg(p, 14, 3, 14, 13);
        break;
    case ICON_AV: /* screen with a play button */
        ic_box(p, 2.5f, 4, 23, 15.5f, 3);
        ic_seg(p, 14, 19.5f, 14, 23.5f);
        ic_seg(p, 8.5f, 24, 19.5f, 24);
        ic_poly(p, (float[]){11.5f, 8.3f, 17.8f, 11.75f, 11.5f, 15.2f}, 3, .6f);
        break;
    case ICON_LINK: { /* two chain links, along the diagonal */
        float x = p->x, y = p->y;
        p->x = 14 + (x - y) * .7071f;
        p->y = 14 + (x + y - 28) * .7071f;
        ic_seg(p, 11, 9, 7, 9);
        ic_arc(p, 7, 14, 5, 180, 360);
        ic_seg(p, 7, 19, 11, 19);
        ic_seg(p, 17, 9, 21, 9);
        ic_arc(p, 21, 14, 5, 0, 180);
        ic_seg(p, 21, 19, 17, 19);
        ic_seg(p, 9.5f, 14, 18.5f, 14);
        p->x = x;
        p->y = y;
        break;
    }
    case ICON_PLAY:
        ic_poly(p, (float[]){9, 6.5f, 22, 14, 9, 21.5f}, 3, 1.4f);
        break;
    default: /* ICON_INFO */
        ic_disc(p, 14, 14, 12, false);
        ic_disc(p, 14, 8.3f, 1.9f, true);
        ic_cut_bar(p, 14, 12.5f, 14, 19.5f, 1.6f);
        break;
    }
}
/* Draws `icon` into the square (x, y, size) (layout units, the 28 grid scaled). */
static bool aa_icon(int icon, float x, float y, float size, sl_gfx_color c) {
    if (!aa)
        return false;
    float s = aa->scale, k = size / 28.f; /* layout units per icon unit */
    float fx = (x - k) * s, fy = (y - k) * s; /* one icon unit of margin */
    int ox = (int)floorf(fx), oy = (int)floorf(fy);
    int w = (int)ceilf((x + size + k) * s) - ox, h = (int)ceilf((y + size + k) * s) - oy;
    int phase = (int)lroundf((fx - ox) * 8) * 16 + (int)lroundf((fy - oy) * 8);
    int key = icon * 1000 + (int)lroundf(size * 4);
    aa_shape *e = aa_find(AA_ICON, key, phase, w, h);
    if (!e) {
        float *cov = malloc((size_t)w * h * sizeof *cov);
        if (!cov)
            return false;
        float px_per_unit = s * k;
        for (int py = 0; py < h; ++py)
            for (int px = 0; px < w; ++px) {
                icon_pen p = {((ox + px + .5f) / s - x) / k, ((oy + py + .5f) / s - y) / k, 1e9f, 1e9f,
                              1e9f};
                icon_shape(icon, &p);
                float stroke = aa_clamp(.5f - (p.stroke - ICON_STROKE / 2) * px_per_unit);
                float fill = aa_clamp(.5f - p.fill * px_per_unit);
                float cut = aa_clamp(.5f - p.cut * px_per_unit);
                cov[(size_t)py * w + px] = fmaxf(stroke, fill) * (1.f - cut);
            }
        e = aa_store(AA_ICON, key, phase, w, h, aa_texture(w, h, cov));
        free(cov);
        if (!e)
            return false;
    }
    aa_copy(e->texture, NULL, (aa_px){ox, oy, w, h}, c);
    return true;
}

static void rect(sl_gfx *r, sl_gfx_rect box, sl_gfx_color c) {
    sl_gfx_draw_color(r, c.r, c.g, c.b, c.a);
    sl_gfx_fill(r, &box);
}
static void rounded(sl_gfx *r, sl_gfx_rect b, int radius, sl_gfx_color c) {
    if (aa && r == aa->renderer && rounded_aa(b, radius, c))
        return;
    rect(r, (sl_gfx_rect){b.x, b.y + radius, b.w, b.h - 2 * radius}, c);
    for (int y = 0; y < radius; ++y) {
        float dy = radius - y - .5f;
        float edge = radius - sqrtf(radius * radius - dy * dy);
        int inset = (int)edge;
        sl_gfx_draw_color(r, c.r, c.g, c.b, c.a);
        sl_gfx_line(r, b.x + inset + 1, b.y + y, b.x + b.w - inset - 2, b.y + y);
        sl_gfx_line(r, b.x + inset + 1, b.y + b.h - y - 1, b.x + b.w - inset - 2,
                    b.y + b.h - y - 1);
        sl_gfx_draw_color(r, c.r, c.g, c.b, (Uint8)(c.a * (1.f - edge + inset)));
        sl_gfx_point(r, b.x + inset, b.y + y);
        sl_gfx_point(r, b.x + b.w - inset - 1, b.y + y);
        sl_gfx_point(r, b.x + inset, b.y + b.h - y - 1);
        sl_gfx_point(r, b.x + b.w - inset - 1, b.y + b.h - y - 1);
    }
}
static float ease(uint64_t elapsed, float duration) {
    float t = elapsed / duration;
    if (t >= 1.f)
        return 1.f;
    float remaining = 1.f - t;
    return 1.f - remaining * remaining * remaining;
}
static sl_gfx_color mix(sl_gfx_color a, sl_gfx_color b, float t) {
    return (sl_gfx_color){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t,
                          a.a + (b.a - a.a) * t};
}
static void line(sl_gfx *r, int x1, int y1, int x2, int y2, sl_gfx_color c) {
    sl_gfx_draw_color(r, c.r, c.g, c.b, c.a);
    sl_gfx_line(r, x1, y1, x2, y2);
    sl_gfx_line(r, x1, y1 + 1, x2, y2 + 1);
}
static bool aa_icon(int icon, float x, float y, float size, sl_gfx_color c);
static void play_icon(sl_gfx *r, int x, int y, int size, sl_gfx_color color) {
    /* triangle from x to x + size, centred on y: ICON_PLAY spans 9..22 of 28 */
    float k = size / 13.f;
    if (aa && r == aa->renderer && aa_icon(ICON_PLAY, x - 9 * k, y - 14 * k, 28 * k, color))
        return;
    sl_gfx_draw_color(r, color.r, color.g, color.b, color.a);
    for (int i = 0; i < size; ++i) {
        int half = (size - i) / 2;
        sl_gfx_line(r, x + i, y - half, x + i, y + half);
    }
}
static void monitor(sl_gfx *r, int x, int y, int size, sl_gfx_color color) {
    rounded(r, (sl_gfx_rect){x, y, size, size * 2 / 3}, 6, color);
    rounded(r, (sl_gfx_rect){x + 2, y + 2, size - 4, size * 2 / 3 - 4}, 4,
            (sl_gfx_color){26, 40, 55, 255});
    line(r, x + size / 2, y + size * 2 / 3, x + size / 2, y + size * 2 / 3 + 7, color);
    line(r, x + size / 2 - 9, y + size * 2 / 3 + 8, x + size / 2 + 9, y + size * 2 / 3 + 8, color);
}
extern const unsigned char nsl_background[];
extern const size_t nsl_background_size;
static sl_gfx_texture *make_backdrop(sl_gfx *r) {
    SDL_Surface *s =
        SDL_LoadBMP_RW(SDL_RWFromConstMem(nsl_background, (int)nsl_background_size), 1);
    if (!s)
        return NULL;
    sl_gfx_texture *texture = sl_gfx_from_surface(r, s);
    SDL_FreeSurface(s);
    return texture;
}
static sl_gfx_texture *make_outline(sl_gfx *r) {
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, 64, 64, 32, SDL_PIXELFORMAT_RGBA32);
    if (!s)
        return NULL;
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            float qx = fabsf(x - 31.5f) - 18.f, qy = fabsf(y - 31.5f) - 18.f;
            float ax = fmaxf(qx, 0), ay = fmaxf(qy, 0);
            float distance = sqrtf(ax * ax + ay * ay) + fminf(fmaxf(qx, qy), 0) - 13.5f;
            float outer = fminf(1, fmaxf(0, .5f - distance));
            float inner = fminf(1, fmaxf(0, .5f - distance - 2));
            Uint8 *p = (Uint8 *)s->pixels + y * s->pitch + x * 4;
            p[0] = p[1] = p[2] = 255;
            p[3] = (Uint8)((outer - inner) * 255);
        }
    sl_gfx_texture *texture = sl_gfx_from_surface(r, s);
    SDL_FreeSurface(s);
    if (texture)
        sl_gfx_texture_blend(texture, SL_GFX_BLEND_ALPHA);
    return texture;
}
static void outline(sl_ui_renderer *r, sl_gfx_rect b) {
    if (!r->outline)
        return;
    sl_gfx_texture_color(r->outline, fg.r, fg.g, fg.b);
    const int source[] = {0, 16, 48, 64};
    int xs[] = {b.x, b.x + 16, b.x + b.w - 16, b.x + b.w};
    int ys[] = {b.y, b.y + 16, b.y + b.h - 16, b.y + b.h};
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 3; ++x) {
            if (x == 1 && y == 1)
                continue;
            sl_gfx_rect src = {source[x], source[y], source[x + 1] - source[x],
                               source[y + 1] - source[y]};
            sl_gfx_rect dst = {xs[x], ys[y], xs[x + 1] - xs[x], ys[y + 1] - ys[y]};
            sl_gfx_copy(r->renderer, r->outline, &src, &dst);
        }
}
static void animate_focus(sl_ui_renderer *r, const sl_ui_model *m) {
    bool page_changed = !r->painted || r->page != m->page;
    if (page_changed)
        r->title_focus = 0;
    if (page_changed) {
        r->page = m->page;
        r->focus_valid = false;
    }
    r->painted = true;
    const sl_control *target = NULL;
    for (int i = 0; i < m->layout.count; ++i)
        if (m->layout.controls[i].id == m->focus && !m->layout.controls[i].disabled)
            target = &m->layout.controls[i];
    if (!target) {
        r->focus_valid = false;
        return;
    }
    sl_gfx_frect dest = {(float)target->x, (float)target->y, (float)target->w, (float)target->h};
    if (m->page == SL_HOME || !r->focus_valid) {
        r->focus_from = r->focus_to = r->focus_box = dest;
        r->focus_id = m->focus;
        r->focus_at = m->now;
        r->focus_valid = true;
    } else if (r->focus_id != m->focus || memcmp(&dest, &r->focus_to, sizeof(dest))) {
        r->focus_from = r->focus_box;
        r->focus_to = dest;
        r->focus_id = m->focus;
        r->focus_at = m->now;
    }
    float t = ease(m->now >= r->focus_at ? m->now - r->focus_at : 0, 140);
    r->focus_box = (sl_gfx_frect){r->focus_from.x + (dest.x - r->focus_from.x) * t,
                                  r->focus_from.y + (dest.y - r->focus_from.y) * t,
                                  r->focus_from.w + (dest.w - r->focus_from.w) * t,
                                  r->focus_from.h + (dest.h - r->focus_from.h) * t};
}
static uint32_t utf8(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    uint32_t c = *p++;
    int n = 0;
    if (c >= 0xf0) {
        c &= 7;
        n = 3;
    } else if (c >= 0xe0) {
        c &= 15;
        n = 2;
    } else if (c >= 0xc0) {
        c &= 31;
        n = 1;
    }
    for (int i = 0; i < n; ++i) {
        if ((*p & 0xc0) != 0x80) {
            *s = (const char *)p;
            return 0xfffd;
        }
        c = (c << 6) | (*p++ & 63);
    }
    *s = (const char *)p;
    return c;
}
static glyph *get_glyph(sl_ui_renderer *r, uint32_t code, int size) {
    int slot = 0;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < 512; ++i) {
        glyph *g = &r->cache[i];
        if (g->texture && g->code == code && g->size == size) {
            g->used = ++r->tick;
            return g;
        }
        if (g->used < oldest) {
            oldest = g->used;
            slot = i;
        }
    }
    int sz = 0;
    while (sz < 8 && sizes[sz] < size)
        sz++;
    TTF_Font *font = NULL;
    for (int f = 0; f < 3; ++f) {
        if (r->fonts[f][sz] && TTF_GlyphIsProvided32(r->fonts[f][sz], code)) {
            font = r->fonts[f][sz];
            break;
        }
    }
    if (!font)
        font = r->fonts[0][sz];
    if (!font)
        return NULL;
    SDL_Surface *surface = TTF_RenderGlyph32_Blended(font, code, (SDL_Color){255, 255, 255, 255});
    if (!surface)
        return NULL;
    glyph *g = &r->cache[slot];
    sl_gfx_destroy_texture(g->texture);
    *g = (glyph){.code = code, .size = size, .used = ++r->tick};
    int advance = 0;
    TTF_GlyphMetrics32(font, code, NULL, NULL, NULL, NULL, &advance);
    g->advance = advance / r->scale;
    /* Crop transparent font padding, retaining a common baseline across fallback
     * fonts. Point size is not the visible glyph height (notably Switch CJK). */
    SDL_Surface *rgba = SDL_ConvertSurfaceFormat(surface, SDL_PIXELFORMAT_RGBA32, 0);
    if (!rgba) {
        SDL_FreeSurface(surface);
        return NULL;
    }
    int left = rgba->w, right = -1, top = rgba->h, bottom = -1;
    for (int y = 0; y < rgba->h; ++y)
        for (int x = 0; x < rgba->w; ++x) {
            Uint8 *pixel = (Uint8 *)rgba->pixels + y * rgba->pitch + x * 4;
            if (pixel[3]) {
                if (x < left)
                    left = x;
                if (x > right)
                    right = x;
                if (y < top)
                    top = y;
                if (y > bottom)
                    bottom = y;
            }
        }
    sl_gfx_rect crop = right >= left ? (sl_gfx_rect){left, top, right - left + 1, bottom - top + 1}
                                     : (sl_gfx_rect){0, 0, 1, 1};
    g->left = crop.x / r->scale;
    g->top = (crop.y - TTF_FontAscent(font)) / r->scale;
    g->w = crop.w / r->scale;
    g->h = crop.h / r->scale;
    SDL_Surface *trimmed =
        SDL_CreateRGBSurfaceWithFormat(0, crop.w, crop.h, 32, SDL_PIXELFORMAT_RGBA32);
    if (!trimmed) {
        SDL_FreeSurface(rgba);
        SDL_FreeSurface(surface);
        return NULL;
    }
    SDL_SetSurfaceBlendMode(rgba, SDL_BLENDMODE_NONE);
    SDL_Rect pixel_crop = {crop.x, crop.y, crop.w, crop.h};
    SDL_BlitSurface(rgba, &pixel_crop, trimmed, NULL);
    g->texture = sl_gfx_glyph_surface(r->renderer, trimmed);
    SDL_FreeSurface(trimmed);
    SDL_FreeSurface(rgba);
    SDL_FreeSurface(surface);
    return g;
}
/* Layout coordinate rounded to a whole output pixel. Glyph textures hold
 * exactly the output pixels; drawn at a fractional position (1.5x scale puts
 * many glyphs half a pixel off), a GPU sampling them unfiltered repeats or
 * drops single columns and rows, which makes the edges look stepped. */
static float to_pixel(const sl_ui_renderer *r, float v) {
    /* +0.01: also lands on that pixel where a renderer truncates. */
    return r->scale > 1.f ? (roundf(v * r->scale) + .01f) / r->scale : v;
}
static void draw_text(sl_ui_renderer *r, const char *s, int x, int y, int width, int height,
                      int size, sl_gfx_color color) {
    color.a = (Uint8)(color.a * r->text_alpha);
    float px = x, py = y;
    int line = size + 10;
    while (*s) {
        uint32_t cp = utf8(&s);
        if (cp == '\n') {
            px = x;
            py += line;
            continue;
        }
        glyph *g = get_glyph(r, cp, size);
        if (!g)
            continue;
        if (px + g->advance > x + width) {
            px = x;
            py += line;
        }
        if (py + size > y + height) {
            glyph *dot = get_glyph(r, 0x2026, size);
            if (dot) {
                sl_gfx_texture_color(dot->texture, color.r, color.g, color.b);
                sl_gfx_texture_alpha(dot->texture, color.a);
                sl_gfx_frect dst = {to_pixel(r, x + width - dot->w),
                                    to_pixel(r, y + height - line + size + dot->top), dot->w,
                                    dot->h};
                sl_gfx_copy_f(r->renderer, dot->texture, NULL, &dst);
            }
            break;
        }
        sl_gfx_texture_color(g->texture, color.r, color.g, color.b);
        sl_gfx_texture_alpha(g->texture, color.a);
        sl_gfx_frect dst = {to_pixel(r, px + g->left), to_pixel(r, py + size + g->top), g->w, g->h};
        sl_gfx_copy_f(r->renderer, g->texture, NULL, &dst);
        px += g->advance;
    }
}
static int text_width(sl_ui_renderer *r, const char *s, int size) {
    float width = 0;
    while (*s) {
        glyph *g = get_glyph(r, utf8(&s), size);
        if (g)
            width += g->advance;
    }
    return (int)ceilf(width - .001f); /* whole layout pixels; exact at scale 1 */
}
static int centered_y(sl_ui_renderer *r, const char *s, int size, int y, int height, int width) {
    float top = 0, bottom = 0, advance = 0;
    int line = 0;
    bool any = false;
    while (*s) {
        uint32_t cp = utf8(&s);
        if (cp == '\n') {
            line += size + 10;
            advance = 0;
            continue;
        }
        glyph *g = get_glyph(r, cp, size);
        if (!g)
            continue;
        if (advance + g->advance > width) {
            if (line + size + 10 >= height)
                break;
            line += size + 10;
            advance = 0;
        }
        if (cp != ' ') {
            if (!any || g->top + line < top)
                top = g->top + line;
            if (!any || g->top + line + g->h > bottom)
                bottom = g->top + line + g->h;
            any = true;
        }
        advance += g->advance;
    }
    /* truncf mirrors the former integer division, so scale 1 is unchanged. */
    return (int)lroundf(y + truncf((height - (bottom - top)) / 2.f) - size - top);
}
static const char *localized_title(sl_ui_renderer *r, uint64_t id, const char *fallback) {
    int language = sl_i18n_resolved(), slot = -1;
    for (int i = 0; i < 16; ++i)
        if (r->titles[i].id == id && r->titles[i].language == language) {
            slot = i;
            break;
        }
    if (slot < 0) {
        slot = 0;
        for (int i = 1; i < 16; ++i)
            if (r->titles[i].used < r->titles[slot].used)
                slot = i;
        r->titles[slot].id = id;
        r->titles[slot].language = language;
        r->titles[slot].name[0] = 0;
    }
    r->titles[slot].used = ++r->tick;
    char name[512];
    if (sl_artwork_title(r->artwork, id, language, name, sizeof(name)))
        strcpy(r->titles[slot].name, name);
    return r->titles[slot].name[0] ? r->titles[slot].name : fallback;
}
/* A card title is always one line. Measure visible glyph bounds independently
 * of clipping so neither truncation nor scrolling changes its baseline. */
static void card_title(sl_ui_renderer *r, const char *label, sl_gfx_rect box, sl_gfx_rect viewport,
                       bool focused, const sl_ui_model *m) {
    char text[512];
    snprintf(text, sizeof(text), "%s", label);
    for (char *p = text; *p; ++p)
        if (*p == '\n' || *p == '\r')
            *p = ' ';
    const int size = 30;
    int measured = text_width(r, text, size);
    float top = 0, bottom = 0;
    bool any = false;
    for (const char *p = text; *p;) {
        uint32_t cp = utf8(&p);
        glyph *g = get_glyph(r, cp, size);
        if (g && cp != ' ') {
            if (!any || g->top < top)
                top = g->top;
            if (!any || g->top + g->h > bottom)
                bottom = g->top + g->h;
            any = true;
        }
    }
    float offset = 0.f;
    if (focused) {
        if (r->title_focus != m->focus || r->title_host != m->games_host ||
            strcmp(r->title_text, text) || m->games_dragging ||
            fabsf(m->games_target - m->games_scroll) > .5f) {
            r->title_focus = m->focus;
            r->title_host = m->games_host;
            snprintf(r->title_text, sizeof(r->title_text), "%s", text);
            r->title_at = m->now;
        }
        if (measured > box.w && m->now >= r->title_at) {
            float travel = (measured - box.w) / 30.f; /* 30 pixels / second. */
            float t = fmodf((m->now - r->title_at) / 1000.f, 2.f * travel + 2.4f);
            if (t > 1.2f && t <= 1.2f + travel)
                offset = (t - 1.2f) * 30.f;
            else if (t > 1.2f + travel && t <= 2.4f + travel)
                offset = measured - box.w;
            else if (t > 2.4f + travel)
                offset = (2.4f + 2.f * travel - t) * 30.f;
        }
    }
    sl_gfx_rect clip;
    if (!sl_gfx_intersect(&box, &viewport, &clip))
        return;
    sl_gfx_clip(r->renderer, &clip);
    float baseline = box.y + truncf((box.h - (bottom - top)) / 2.f) - top;
    bool truncated = !focused && measured > box.w;
    int dots = truncated ? text_width(r, "...", size) : 0;
    float pen = box.x - (int)offset;
    const char *p = text;
    while (*p) {
        glyph *g = get_glyph(r, utf8(&p), size);
        if (!g)
            continue;
        if (truncated && pen + g->advance > box.x + box.w - dots)
            break;
        sl_gfx_texture_color(g->texture, fg.r, fg.g, fg.b);
        sl_gfx_texture_alpha(g->texture, (Uint8)(255 * r->text_alpha));
        sl_gfx_frect dst = {to_pixel(r, pen + g->left), to_pixel(r, baseline + g->top), g->w,
                            g->h};
        sl_gfx_copy_f(r->renderer, g->texture, NULL, &dst);
        pen += g->advance;
    }
    if (truncated) {
        glyph *dot = get_glyph(r, '.', size);
        if (dot) {
            sl_gfx_texture_color(dot->texture, fg.r, fg.g, fg.b);
            sl_gfx_texture_alpha(dot->texture, (Uint8)(255 * r->text_alpha));
            for (int i = 0; i < 3; ++i) {
                sl_gfx_frect dst = {to_pixel(r, pen + dot->left), to_pixel(r, baseline + dot->top),
                                    dot->w, dot->h};
                sl_gfx_copy_f(r->renderer, dot->texture, NULL, &dst);
                pen += dot->advance;
            }
        }
    }
    sl_gfx_clip(r->renderer, NULL);
}
static void badge(sl_ui_renderer *r, const char *key, int x, int y, sl_gfx_color ink) {
    sl_gfx_rect b = {x, y, 34, 34};
    rounded(r->renderer, b, 17, ink);
    sl_gfx_color dark = ink.r < 80 ? fg : bg;
    dark.a = ink.a;
    draw_text(r, key, x + (34 - text_width(r, key, 24)) / 2, centered_y(r, key, 24, y, 34, 34), 34,
              44, 24, dark);
}
/* Default: plain lettered badges, i.e. desktop/Switch behaviour unchanged. The
 * webOS port overrides this (events.c) to follow the TV remote / a controller. */
__attribute__((weak)) sl_glyph_style sl_platform_glyph_style(void) {
    return SL_GLYPHS_LETTERS;
}
__attribute__((weak)) sl_pad_family sl_platform_pad_family(void) {
    return SL_PAD_UNKNOWN;
}
__attribute__((weak)) void sl_platform_streaming(bool streaming) {
    (void)streaming;
}
/* Default: text rasterised at layout size (720p), scaled by the backend. */
__attribute__((weak)) float sl_platform_ui_scale(void) {
    return 1.f;
}
/* Stroked circle outline (PlayStation ○). */
static void ring(sl_gfx *r, int cx, int cy, int rad, sl_gfx_color c) {
    int px = cx + rad, py = cy;
    for (int i = 1; i <= 16; ++i) {
        float a = i * (2 * 3.14159265f / 16);
        int xx = cx + (int)(rad * cosf(a)), yy = cy + (int)(rad * sinf(a));
        line(r, px, py, xx, yy, c);
        px = xx;
        py = yy;
    }
}
/* PlayStation face-button shape centred at (cx, cy), drawn behind the Xbox
 * button, offset and desaturated. */
static bool ps_shape_aa(char kind, int cx, int cy, int rad, sl_gfx_color c) {
    if (!aa)
        return false;
    float x = cx + .5f, y = cy + .5f, r = (float)rad, d = rad - 1.f, t = rad * .8f;
    aa_path p = {0};
    switch (kind) {
    case 'x':
        p = (aa_path){.segments = 2, .seg = {{x - r, y - r, x + r, y + r}, {x + r, y - r, x - r, y + r}}};
        break;
    case 'o':
        p = (aa_path){.ring = true, .ring_x = x, .ring_y = y, .ring_r = r};
        break;
    case 's':
        p = (aa_path){.segments = 4,
                      .seg = {{x - d, y - d, x + d, y - d},
                       {x + d, y - d, x + d, y + d},
                       {x + d, y + d, x - d, y + d},
                       {x - d, y + d, x - d, y - d}}};
        break;
    default: /* triangle */
        p = (aa_path){.segments = 3,
                      .seg = {{x, y - r, x + r, y + t}, {x + r, y + t, x - r, y + t}, {x - r, y + t, x, y - r}}};
        break;
    }
    return aa_stroke(1000 + kind * 16 + rad, &p, 2.f,
                     (sl_gfx_rect){cx - rad - 3, cy - rad - 3, 2 * rad + 7, 2 * rad + 7}, c);
}
static void ps_shape(sl_gfx *r, char kind, int cx, int cy, int rad, sl_gfx_color c) {
    if (ps_shape_aa(kind, cx, cy, rad, c))
        return;
    int d = rad - 1;
    switch (kind) {
    case 'x':
        line(r, cx - rad, cy - rad, cx + rad, cy + rad, c);
        line(r, cx + rad, cy - rad, cx - rad, cy + rad, c);
        break;
    case 'o':
        ring(r, cx, cy, rad, c);
        break;
    case 's':
        line(r, cx - d, cy - d, cx + d, cy - d, c);
        line(r, cx + d, cy - d, cx + d, cy + d, c);
        line(r, cx + d, cy + d, cx - d, cy + d, c);
        line(r, cx - d, cy + d, cx - d, cy - d, c);
        break;
    case 't':
        line(r, cx, cy - rad, cx + rad, cy + (int)(rad * 0.8f), c);
        line(r, cx + rad, cy + (int)(rad * 0.8f), cx - rad, cy + (int)(rad * 0.8f), c);
        line(r, cx - rad, cy + (int)(rad * 0.8f), cx, cy - rad, c);
        break;
    }
}
/* LG remote Back symbol inside a 34px badge centred at (cx, cy): a right
 * semicircle, a long top line ending in a left arrowhead, a short bottom line.
 * Nudged +2,+2 to sit optically centred. */
static void back_remote_glyph(sl_gfx *r, int cx, int cy, sl_gfx_color c) {
    if (aa) {
        float x = cx + 2.5f, y = cy + 2.5f, xc = x + 3, rr = 5;
        aa_path p = {.segments = 4,
                     .seg = {{xc, y - rr, x - 13, y - rr}, /* long top line */
                      {xc, y + rr, x - 3, y + rr},       /* short bottom line */
                      {x - 7, y - rr - 5, x - 14, y - rr}, /* arrowhead */
                      {x - 7, y - rr + 5, x - 14, y - rr}},
                     .ring = true, .ring_right_half = true, .ring_x = xc, .ring_y = y, .ring_r = rr};
        if (aa_stroke(2000, &p, 2.f, (sl_gfx_rect){cx - 17, cy - 17, 34, 34}, c))
            return;
    }
    cx += 2;
    cy += 2;
    int rad = 5, xc = cx + 3;
    int px = xc, py = cy - rad;
    for (int i = 1; i <= 8; ++i) {
        float a = -3.14159265f / 2 + i * (3.14159265f / 8);
        int xx = xc + (int)(rad * cosf(a)), yy = cy + (int)(rad * sinf(a));
        line(r, px, py, xx, yy, c);
        px = xx;
        py = yy;
    }
    line(r, xc, cy - rad, cx - 13, cy - rad, c);       /* long top line */
    line(r, xc, cy + rad, cx - 3, cy + rad, c);        /* short bottom line */
    line(r, cx - 7, cy - rad - 5, cx - 14, cy - rad, c); /* arrowhead */
    line(r, cx - 7, cy - rad + 5, cx - 14, cy - rad, c);
}
/* Xbox View (two overlapping windows) or Menu (three lines) button on a
 * round badge, for the "hold to open menu" hint. */
static void menu_button_badge(sl_ui_renderer *r, bool menu, int x, int y, sl_gfx_color ink) {
    rounded(r->renderer, (sl_gfx_rect){x, y, 34, 34}, 17, ink);
    sl_gfx_color dark = ink.r < 80 ? fg : bg;
    dark.a = ink.a;
    float cx = x + 17.5f, cy = y + 17.5f;
    aa_path icon = menu ? (aa_path){.segments = 3,
                                    .seg = {{cx - 7, cy - 5, cx + 7, cy - 5},
                                            {cx - 7, cy, cx + 7, cy},
                                            {cx - 7, cy + 5, cx + 7, cy + 5}}}
                        : (aa_path){.segments = 8,
                                    .seg = {/* front window, lower right */
                                            {cx - 2, cy - 1, cx + 7, cy - 1},
                                            {cx + 7, cy - 1, cx + 7, cy + 6},
                                            {cx + 7, cy + 6, cx - 2, cy + 6},
                                            {cx - 2, cy + 6, cx - 2, cy - 1},
                                            /* back window, visible edges */
                                            {cx - 7, cy - 6, cx + 2, cy - 6},
                                            {cx - 7, cy - 6, cx - 7, cy + 1},
                                            {cx + 2, cy - 6, cx + 2, cy - 1},
                                            {cx - 7, cy + 1, cx - 2, cy + 1}}};
    if (aa && aa_stroke(3000 + menu, &icon, 2.f, (sl_gfx_rect){x, y, 34, 34}, dark))
        return;
    for (int k = 0; k < icon.segments; ++k) /* plain fallback at 720p */
        line(r->renderer, (int)icon.seg[k][0], (int)icon.seg[k][1], (int)icon.seg[k][2],
             (int)icon.seg[k][3], dark);
}
/* Text below the smallest UI size (24), e.g. "OK" in the remote badge or
 * the PlayStation button labels: rasterised once per (text, size) by briefly
 * resizing the UI font (SDL_ttf >= 2.0.18), cropped to its ink, tinted when
 * drawn. Sizes in layout units; NULL when it cannot be made. */
static struct small_text *small_text(sl_ui_renderer *r, const char *text, int size) {
    struct small_text *free_slot = NULL;
    for (int i = 0; i < 6; ++i) {
        struct small_text *e = &r->small[i];
        if (e->texture && e->size == size && !strcmp(e->text, text))
            return e;
        if (!e->texture && !free_slot)
            free_slot = e;
    }
    TTF_Font *font = r->fonts[0][0];
    if (!free_slot || !font)
        return NULL;
    TTF_SetFontSize(font, (int)lroundf(size * r->scale));
    SDL_Surface *rendered = TTF_RenderUTF8_Blended(font, text, (SDL_Color){255, 255, 255, 255});
    TTF_SetFontSize(font, (int)lroundf(sizes[0] * r->scale));
    if (!rendered)
        return NULL;
    SDL_Surface *rgba = SDL_ConvertSurfaceFormat(rendered, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(rendered);
    if (!rgba)
        return NULL;
    int x0 = rgba->w, y0 = rgba->h, x1 = -1, y1 = -1;
    for (int y = 0; y < rgba->h; ++y)
        for (int x = 0; x < rgba->w; ++x)
            if (((Uint32 *)((Uint8 *)rgba->pixels + (size_t)y * rgba->pitch))[x] >> 24) {
                x0 = x < x0 ? x : x0;
                x1 = x > x1 ? x : x1;
                y0 = y < y0 ? y : y0;
                y1 = y > y1 ? y : y1;
            }
    if (x1 >= x0) {
        SDL_Surface *ink = SDL_CreateRGBSurfaceWithFormat(0, x1 - x0 + 1, y1 - y0 + 1, 32,
                                                          SDL_PIXELFORMAT_ARGB8888);
        if (ink) {
            SDL_SetSurfaceBlendMode(rgba, SDL_BLENDMODE_NONE);
            SDL_BlitSurface(rgba, &(SDL_Rect){x0, y0, ink->w, ink->h}, ink, NULL);
            free_slot->texture = sl_gfx_glyph_surface(r->renderer, ink);
            free_slot->text = text;
            free_slot->size = size;
            free_slot->w = ink->w / r->scale;
            free_slot->h = ink->h / r->scale;
            SDL_FreeSurface(ink);
        }
    }
    SDL_FreeSurface(rgba);
    return free_slot->texture ? free_slot : NULL;
}
static void draw_small_text(sl_ui_renderer *r, const struct small_text *t, float x, float y,
                            sl_gfx_color c) {
    sl_gfx_texture_color(t->texture, c.r, c.g, c.b);
    sl_gfx_texture_alpha(t->texture, (Uint8)(c.a * r->text_alpha));
    sl_gfx_frect dst = {to_pixel(r, x), to_pixel(r, y), t->w, t->h};
    sl_gfx_copy_f(r->renderer, t->texture, NULL, &dst);
}
/* PlayStation Share/Options button for the "hold to open menu" hint: a small
 * upright pill with its label above it, as printed on the DualShock 4;
 * `width` wide, 34 high, at (x, y). */
static int ps_pill_width(sl_ui_renderer *r, const char *label) {
    struct small_text *t = small_text(r, label, 13);
    int w = t ? (int)ceilf(t->w) : 30;
    return w > 12 ? w : 12;
}
static void ps_pill_button(sl_ui_renderer *r, const char *label, int x, int y, sl_gfx_color ink) {
    int width = ps_pill_width(r, label);
    rounded(r->renderer, (sl_gfx_rect){x + (width - 12) / 2, y + 13, 12, 21}, 6, ink);
    struct small_text *t = small_text(r, label, 13);
    if (t) {
        sl_gfx_color c = muted;
        c.a = ink.a;
        draw_small_text(r, t, x + (width - t->w) / 2, y + (10 - t->h) / 2, c);
    }
}
/* The two buttons of one make that open the stream menu when held together,
 * "[View] + [Menu]", at x/y with the text's top at text_y. Returns the width;
 * only measures when `draw` is false. */
static int menu_combo(sl_ui_renderer *r, sl_pad_family pad, int x, int y, int text_y,
                      sl_gfx_color ink, bool draw) {
    const bool ps = pad == SL_PAD_PLAYSTATION;
    int first = ps ? ps_pill_width(r, "SHARE") : 34, second = ps ? ps_pill_width(r, "OPTIONS") : 34;
    int plus = text_width(r, "+", 26), x2 = x + first + 8 + plus + 8;
    if (draw) {
        if (ps) {
            ps_pill_button(r, "SHARE", x, y, ink);
            ps_pill_button(r, "OPTIONS", x2, y, ink);
        } else if (pad == SL_PAD_NINTENDO) {
            badge(r, "−", x, y, ink);
            badge(r, "+", x2, y, ink);
        } else {
            menu_button_badge(r, false, x, y, ink);
            menu_button_badge(r, true, x2, y, ink);
        }
        draw_text(r, "+", x + first + 8, text_y, plus + 2, 70, 26, ink);
    }
    return x2 + second - x;
}
/* Middle of the capital letters of a text drawn by draw_text at `text_y`:
 * symbols smaller than the badge are centred on it rather than on the text's
 * ink, which descenders (g, p) pull down. */
static float cap_middle(sl_ui_renderer *r, int size, int text_y) {
    glyph *g = get_glyph(r, 'H', size);
    return g ? text_y + size + g->top + g->h / 2.f : text_y + size * .6f;
}
/* A key of the TV remote in a 34px badge at (x, y): 'A' OK, 'B' Back, and the
 * colour keys 'X' Blue, 'Y' Red, 'G' Green, 'M' Yellow (named after what they do
 * on the home screen; in a stream they are the menu key, X, Y and Steam). OK and
 * Back take the lettered badge's colours (dark on a highlighted button). */
static void remote_badge(sl_ui_renderer *r, char k, int x, int y, sl_gfx_color ink,
                         float text_mid) {
    sl_gfx_color dark = ink.r < 80 ? fg : bg;
    dark.a = ink.a;
    if (k == 'A') {
        /* "OK" is ~35px wide at the smallest font size (24): keep the round
         * badge and cut the text at its edges rather than widen it. */
        sl_gfx_rect box = {x, y, 34, 34};
        rounded(r->renderer, box, 17, ink);
        struct small_text *label = small_text(r, "OK", 22);
        sl_gfx_clip(r->renderer, &box);
        if (label) /* size 22 (below the smallest UI size), centred on its ink */
            draw_small_text(r, label, x + (34 - label->w) / 2, y + (34 - label->h) / 2, dark);
        else {
            int tw = text_width(r, "OK", 24);
            draw_text(r, "OK", x + (34 - tw) / 2, centered_y(r, "OK", 24, y, 34, tw + 2), tw + 2, 44,
                      24, dark);
        }
        sl_gfx_clip(r->renderer, NULL);
    } else if (k == 'B') {
        rounded(r->renderer, (sl_gfx_rect){x, y, 34, 34}, 17, ink);
        back_remote_glyph(r->renderer, x + 17, y + 17, dark);
    } else {
        int top = text_mid > 0 ? (int)lroundf(text_mid - 12) : y + 5;
        rounded(r->renderer, (sl_gfx_rect){x + 5, top, 24, 24}, 7,
                k == 'X'   ? accent
                : k == 'G' ? green
                : k == 'M' ? amber
                           : coral);
    }
}
/* A controller's A, B, X or Y in a 34px badge at (x, y): the Xbox button with the
 * PlayStation shape at its lower right. */
static void pad_badge(sl_ui_renderer *r, char k, int x, int y) {
    const char name[2] = {k, 0};
    char ps = k == 'A' ? 'x' : k == 'B' ? 'o' : k == 'X' ? 's' : 't';
    /* PlayStation colours, slightly desaturated */
    sl_gfx_color ghost = ps == 'x' ? (sl_gfx_color){125, 160, 220, 230}
              : ps == 'o' ? (sl_gfx_color){225, 105, 110, 230}
              : ps == 's' ? (sl_gfx_color){215, 135, 195, 230}
                          : (sl_gfx_color){100, 195, 165, 230};
    sl_gfx_color brand = k == 'A' ? green : k == 'B' ? coral : k == 'X' ? accent : amber;
    rounded(r->renderer, (sl_gfx_rect){x, y, 34, 34}, 17, brand);
    draw_text(r, name, x + (34 - text_width(r, name, 24)) / 2, centered_y(r, name, 24, y, 34, 34),
              34, 44, 24, bg);
    ps_shape(r->renderer, ps, x + 29, y + 28, 9, ghost); /* in front, lower-right */
}
/* On-screen button prompt. `key` is the lettered symbol ("A"/"B"/"X"/"Y", or
 * "−"/"+"); per the active device it draws the remote or controller glyph in a
 * 34px badge at (x, y). Falls back to the plain letter for anything else.
 * `text_mid`: cap_middle() of the text next to the badge, or 0; the remote's
 * colour keys (smaller than the badge) are centred on it. */
static void button_badge(sl_ui_renderer *r, const char *key, int x, int y, sl_gfx_color ink,
                         float text_mid) {
    sl_glyph_style style = sl_platform_glyph_style();
    char k = key[0];
    bool face = k == 'A' || k == 'B' || k == 'X' || k == 'Y';
    if (k == 'M') { /* only the remote has this key, and it is always there */
        remote_badge(r, k, x, y, ink, text_mid);
        return;
    }
    if (style == SL_GLYPHS_LETTERS || !face) {
        badge(r, key, x, y, ink);
        return;
    }
    if (style == SL_GLYPHS_CONTROLLER) {
        pad_badge(r, k, x, y);
        return;
    }
    remote_badge(r, k, x, y, ink, text_mid);
}
/* Text of the Help page at size 24, "\n" starting a new line; "{A}", "{B}", "{X}"
 * and "{Y}" are drawn as the controller's buttons. Returns the number of lines. */
static int help_text(sl_ui_renderer *r, const char *text, int left, int y, int width) {
    int lines = 1, x = left;
    while (*text) {
        if (*text == '\n') {
            ++lines;
            ++text;
            x = left;
            y += 34;
        } else if (*text == '{' && text[1] && text[2] == '}') {
            pad_badge(r, text[1], x, y + 2);
            x += 40;
            text += 3;
        } else {
            char part[160];
            int n = (int)strcspn(text, "\n{");
            snprintf(part, sizeof(part), "%.*s", n ? n : 1, text);
            draw_text(r, part, x, centered_y(r, "Hg", 24, y, 38, width), left + width - x, 44, 24,
                      fg);
            x += text_width(r, part, 24);
            text += n ? n : 1;
        }
    }
    return lines;
}
/* The Help page: what the remote, its pointer, the touchpad and a controller do
 * in a stream, in two columns. `keys`: remote_badge() letters, '-'/'+' the
 * P-/P+ keys, '*' the menu buttons of every make, NULL a heading, "" none.
 * `indent`, set on a heading: where the texts below it start. */
static void draw_help(sl_ui_renderer *r, const sl_layout *l) {
    static const struct {
        const char *keys;
        sl_text_id text;
        int indent;
    } columns[2][10] = {{{NULL, SL_T_HELP_REMOTE, 116},
                         {"AB", SL_T_HELP_AB, 0},
                         {"YG", SL_T_HELP_XY, 0},
                         {"-+", SL_T_HELP_SHOULDERS, 0},
                         {"M", SL_T_HELP_STEAM, 0},
                         {"X", SL_T_HELP_MENU, 0},
                         {NULL, SL_T_HELP_POINTER, 48},
                         {"", SL_T_HELP_MOVE, 0},
                         {"A", SL_T_HELP_CLICK, 0},
                         {"", SL_T_HELP_WHEEL, 0}},
                        {{NULL, SL_T_HELP_TOUCHPAD, 28},
                         {"", SL_T_HELP_SLIDE, 0},
                         {"", SL_T_HELP_TAP, 0},
                         {"", SL_T_HELP_TAP_TWO, 0},
                         {NULL, SL_T_HELP_CONTROLLER, 28},
                         {"*", SL_T_HELP_HOLD, 0},
                         {"", SL_T_HELP_PAUSE, 0}}};
    for (int col = 0; col < 2; ++col) {
        const int left = l->panel_x + 40 + col * 552, width = 520;
        int y = l->panel_y + 104, indent = 0;
        for (int i = 0; i < 10 && (!i || columns[col][i].text); ++i) {
            const char *keys = columns[col][i].keys, *label = sl_tr(columns[col][i].text);
            if (!keys) {
                if (i)
                    y += 14;
                draw_text(r, label, left, centered_y(r, "Hg", 26, y, 36, width), width, 44, 26,
                          accent);
                rect(r->renderer, (sl_gfx_rect){left, y + 37, width - 24, 1},
                     (sl_gfx_color){59, 63, 73, 255});
                y += 42;
                indent = columns[col][i].indent;
                continue;
            }
            int x = left;
            if (*keys == '*') {
                int text_y = centered_y(r, "Hg", 26, y + 2, 34, 40);
                for (int p = SL_PAD_XBOX; p <= SL_PAD_NINTENDO; ++p) { /* as in the hint */
                    if (p > SL_PAD_XBOX) {
                        int bar_w = text_width(r, "|", 26);
                        draw_text(r, "|", x + 14, text_y, bar_w + 2, 70, 26, muted);
                        x += bar_w + 28;
                    }
                    x += menu_combo(r, (sl_pad_family)p, x, y + 2, text_y, muted, true);
                }
                y += 40;
                x = left;
            }
            for (const char *k = keys; *k && *k != '*'; ++k) {
                if (*k == '-' || *k == '+') {
                    const char *name = *k == '-' ? "P\xe2\x88\x92" : "P+";
                    int w = text_width(r, name, 24);
                    rounded(r->renderer, (sl_gfx_rect){x, y + 3, 46, 32}, 9, muted);
                    draw_text(r, name, x + (46 - w) / 2, centered_y(r, name, 24, y + 3, 32, w + 2),
                              w + 2, 44, 24, bg);
                    x += 52;
                } else {
                    remote_badge(r, *k, x, y + 2, muted, 0);
                    x += 40;
                }
            }
            if (!*keys || *keys == '*')
                rounded(r->renderer,
                        (sl_gfx_rect){left + (indent > 28 ? 14 : 6), y + 16, 6, 6}, 3, muted);
            y += help_text(r, label, left + indent, y, width - indent) > 1 ? 70 : 38;
        }
    }
}
static void chevron(sl_gfx *r, int x, int y, sl_gfx_color c) {
    sl_gfx_draw_color(r, c.r, c.g, c.b, c.a);
    for (int k = 0; k < 2; ++k) {
        sl_gfx_line(r, x + k, y - 6, x + 6 + k, y);
        sl_gfx_line(r, x + 6 + k, y, x + k, y + 6);
    }
}
static sl_gfx_color action_color(sl_action a) {
    switch (a) {
    case SL_START:
    case SL_RECENT:
    case SL_BACK:
        return green;
    case SL_OPEN_SETTINGS:
    case SL_OPEN_AV_SETTINGS:
    case SL_OPEN_APP_SETTINGS:
    case SL_OPEN_BANDWIDTH:
    case SL_SET_BANDWIDTH:
    case SL_OPEN_QUALITY:
    case SL_SET_QUALITY:
    case SL_OPEN_RESOLUTION:
    case SL_SET_RESOLUTION:
    case SL_OPEN_GUIDE_KEY:
    case SL_SET_GUIDE_KEY:
    case SL_OPEN_DIALOG_FOCUS:
        return violet;
    case SL_OPEN_MANUAL:
        return amber;
    case SL_OPEN_FORGET:
    case SL_CONFIRM_FORGET:
    case SL_OPEN_END_GAME:
    case SL_CONFIRM_END_GAME:
    case SL_CONFIRM_STOP:
        return coral;
    default:
        return accent;
    }
}
/* Pictogram for a menu entry; ICON_INFO for anything without its own. */
static int action_icon_id(sl_action a) {
    switch (a) {
    case SL_BACK:
    case SL_START:
    case SL_RECENT:
        return ICON_PLAY;
    case SL_OPEN_AV_SETTINGS:
        return ICON_AV;
    case SL_OPEN_HOST_SETTINGS:
        return ICON_MONITOR;
    case SL_OPEN_QUALITY:
    case SL_SET_QUALITY:
        return ICON_QUALITY;
    case SL_OPEN_RESOLUTION:
        return ICON_RESOLUTION;
    case SL_SOUND:
        return ICON_SOUND;
    case SL_OPEN_NETWORK_SETTINGS:
        return ICON_WIFI;
    case SL_OPEN_LANGUAGE:
        return ICON_GLOBE;
    case SL_OPEN_SETTINGS:
    case SL_OPEN_APP_SETTINGS:
    case SL_OPEN_DIALOG_FOCUS:
        return ICON_SLIDERS;
    case SL_OPEN_BANDWIDTH:
        return ICON_GAUGE;
    case SL_RUN_NETWORK_TEST:
        return ICON_PULSE;
    case SL_FEC:
        return ICON_SHIELD;
    case SL_UPDATE_CHECK:
    case SL_RECONNECT:
        return ICON_REFRESH;
    case SL_OPEN_SHORTCUT:
        return ICON_HOME;
    case SL_OPEN_ABOUT:
        return ICON_LINK;
    case SL_OPEN_GUIDE_KEY:
        return ICON_GAMEPAD;
    case SL_OPEN_MANUAL:
    case SL_OPEN_ADD:
        return ICON_ADD;
    case SL_OPEN_FORGET:
    case SL_CONFIRM_FORGET:
        return ICON_TRASH;
    case SL_OPEN_END_GAME:
    case SL_CONFIRM_END_GAME:
    case SL_OPEN_DISCONNECT:
    case SL_CONFIRM_STOP:
    case SL_CONFIRM_EXIT:
        return ICON_POWER;
    default:
        return ICON_INFO;
    }
}
/* Pictograms sharing the same 28px optical box: anti-aliased (aa_icon) above
 * 720p, native two-pixel lines otherwise. */
static void action_icon(sl_gfx *r, sl_action a, int x, int y, sl_gfx_color c) {
    if (aa && r == aa->renderer && aa_icon(action_icon_id(a), x, y, 28, c))
        return;
    if (a == SL_BACK || a == SL_START || a == SL_RECENT) {
        play_icon(r, x + 7, y + 14, 19, c);
    } else if (a == SL_OPEN_SETTINGS || a == SL_OPEN_APP_SETTINGS || a == SL_OPEN_BANDWIDTH ||
               a == SL_SET_QUALITY) {
        for (int i = 0; i < 3; ++i) {
            int yy = y + 6 + i * 8, xx = x + (i == 1 ? 17 : 9);
            line(r, x + 3, yy, x + 27, yy, c);
            rounded(r, (sl_gfx_rect){xx - 2, yy - 3, 5, 8}, 2, c);
        }
    } else if (a == SL_OPEN_FORGET || a == SL_CONFIRM_FORGET) {
        line(r, x + 4, y + 6, x + 26, y + 6, c);
        line(r, x + 11, y + 2, x + 19, y + 2, c);
        line(r, x + 7, y + 10, x + 9, y + 26, c);
        line(r, x + 23, y + 10, x + 21, y + 26, c);
        line(r, x + 9, y + 26, x + 21, y + 26, c);
    } else if (a == SL_OPEN_END_GAME || a == SL_CONFIRM_END_GAME || a == SL_OPEN_DISCONNECT ||
               a == SL_CONFIRM_STOP || a == SL_CONFIRM_EXIT) {
        line(r, x + 14, y + 2, x + 14, y + 15, c);
        for (int i = 0; i < 25; ++i) {
            float u = (50 + i * 260.f / 25) * 3.14159265f / 180;
            float v = (50 + (i + 1) * 260.f / 25) * 3.14159265f / 180;
            line(r, x + 14 + 11 * sinf(u), y + 15 - 11 * cosf(u), x + 14 + 11 * sinf(v),
                 y + 15 - 11 * cosf(v), c);
        }
    } else if (a == SL_OPEN_ABOUT) {
        for (int k = -1; k <= 1; k += 2) {
            line(r, x + 14 + k * 3, y + 9, x + 14 + k * 8, y + 9, c);
            line(r, x + 14 + k * 8, y + 9, x + 14 + k * 11, y + 12, c);
            line(r, x + 14 + k * 11, y + 12, x + 14 + k * 11, y + 16, c);
            line(r, x + 14 + k * 11, y + 16, x + 14 + k * 8, y + 19, c);
            line(r, x + 14 + k * 8, y + 19, x + 14 + k * 3, y + 19, c);
        }
        line(r, x + 9, y + 14, x + 19, y + 14, c);
    } else if (a == SL_SOUND) {
        line(r, x + 3, y + 10, x + 9, y + 10, c);
        line(r, x + 3, y + 18, x + 9, y + 18, c);
        line(r, x + 3, y + 10, x + 3, y + 18, c);
        line(r, x + 9, y + 10, x + 16, y + 4, c);
        line(r, x + 9, y + 18, x + 16, y + 24, c);
        line(r, x + 16, y + 4, x + 16, y + 24, c);
        line(r, x + 23, y + 8, x + 27, y + 14, c);
        line(r, x + 27, y + 14, x + 23, y + 20, c);
    } else if (a == SL_OPEN_LANGUAGE || a == SL_OPEN_NETWORK_SETTINGS) {
        for (int i = 0; i < 32; ++i) {
            float u = i * 6.2831853f / 32, v = (i + 1) * 6.2831853f / 32;
            line(r, x + 14 + 12 * cosf(u), y + 14 + 12 * sinf(u), x + 14 + 12 * cosf(v),
                 y + 14 + 12 * sinf(v), c);
            line(r, x + 14 + 6 * cosf(u), y + 14 + 12 * sinf(u), x + 14 + 6 * cosf(v),
                 y + 14 + 12 * sinf(v), c);
        }
        line(r, x + 2, y + 14, x + 26, y + 14, c);
    } else if (a == SL_OPEN_QUALITY || a == SL_OPEN_RESOLUTION || a == SL_OPEN_MANUAL ||
               a == SL_OPEN_AV_SETTINGS || a == SL_OPEN_HOST_SETTINGS) {
        monitor(r, x + 1, y + 3, 28, c);
    } else {
        rounded(r, (sl_gfx_rect){x + 2, y + 2, 26, 26}, 13, c);
        line(r, x + 14, y + 7, x + 14, y + 9, bg);
        line(r, x + 14, y + 13, x + 14, y + 22, bg);
    }
}
sl_ui_renderer *sl_ui_renderer_create(sl_gfx *native) {
    if (TTF_Init())
        return NULL;
    sl_ui_renderer *r = calloc(1, sizeof(*r));
    if (!r) {
        TTF_Quit();
        return NULL;
    }
    r->renderer = native;
    r->scale = sl_platform_ui_scale();
    if (!(r->scale >= 1.f && r->scale <= 4.f))
        r->scale = 1.f;
    if (r->scale > 1.f) { /* anti-aliased shapes (aa_*) */
        aa = r;
        float one = 1.f;
        r->aa_white = aa_texture(1, 1, &one);
        if (!r->aa_white)
            aa = NULL;
    }
    r->backdrop = make_backdrop(r->renderer);
    r->outline = make_outline(r->renderer);
    r->text_alpha = 1.f;
    r->base_ui = calloc(1, sizeof(*r->base_ui));
    r->overlay = sl_gfx_create_texture(r->renderer, SL_GFX_RGBA8, SL_GFX_TARGET, 1280, 720);
    if (r->overlay)
        sl_gfx_texture_blend(r->overlay, SL_GFX_BLEND_ALPHA);
    for (int f = 0; f < 3; ++f) {
        size_t bytes;
        const char *path;
        const void *data = sl_system_font(f, &bytes, &path);
        for (int s = 0; s < 9; ++s) {
            int raster = (int)lroundf(sizes[s] * r->scale);
            if (data && bytes)
                r->fonts[f][s] = TTF_OpenFontRW(SDL_RWFromConstMem(data, (int)bytes), 1, raster);
            else if (path)
                r->fonts[f][s] = TTF_OpenFont(path, raster);
        }
    }
    if (!r->base_ui || !r->fonts[0][0] || !r->fonts[1][0]) {
        sl_ui_renderer_destroy(r);
        return NULL;
    }
    sl_gfx_draw_blend(r->renderer, SL_GFX_BLEND_ALPHA);
    return r;
}
/* Precompute a small separable blur once per downloaded image. No readback,
 * allocation or filtering is needed during the launch animation. */
static sl_gfx_texture *blurred_cover(sl_ui_renderer *r, const sl_artwork_image *image) {
    int w = 192, h = (int)(192.f * image->height / image->width);
    if (h < 1)
        h = 1;
    if (h > 192)
        h = 192;
    unsigned char *pixels = malloc((size_t)w * h * 8);
    if (!pixels)
        return NULL;
    unsigned char *temp = pixels + w * h * 4;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            memcpy(pixels + (y * w + x) * 4,
                   image->pixels +
                       ((y * image->height / h) * image->width + x * image->width / w) * 4,
                   4);
    for (int pass = 0; pass < 2; ++pass) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                for (int c = 0; c < 4; ++c) {
                    unsigned sum = 0;
                    for (int k = -1; k <= 1; ++k) {
                        int sx = x, sy = y;
                        if (pass % 2)
                            sy = y + k;
                        else
                            sx = x + k;
                        if (sx < 0)
                            sx = 0;
                        if (sx >= w)
                            sx = w - 1;
                        if (sy < 0)
                            sy = 0;
                        if (sy >= h)
                            sy = h - 1;
                        sum += pixels[(sy * w + sx) * 4 + c];
                    }
                    temp[(y * w + x) * 4 + c] = sum / 3;
                }
        memcpy(pixels, temp, (size_t)w * h * 4);
    }
    sl_gfx_texture *texture = sl_gfx_create_texture(r->renderer, SL_GFX_RGBA8, SL_GFX_STATIC, w, h);
    if (texture) {
        sl_gfx_upload(texture, NULL, pixels, w * 4);
        sl_gfx_texture_blend(texture, SL_GFX_BLEND_ALPHA);
        sl_gfx_texture_linear(texture, 1);
    }
    free(pixels);
    return texture;
}
static bool launch_background(sl_ui_renderer *r, const sl_ui_model *m) {
    bool handoff = m->page == SL_STREAM && m->now >= m->stream_started_at &&
                   m->now - m->stream_started_at < 180;
    if ((!handoff && m->page != SL_CONNECTING) || !m->intent.game_id)
        return false;
    int index = -1;
    for (int i = 0; i < 8; ++i)
        if (r->covers[i].id == m->intent.game_id && r->covers[i].texture)
            index = i;
    if (index < 0)
        return false;
    r->covers[index].used = ++r->tick;
    float t = fminf(1.f, (m->now >= m->launch_at ? m->now - m->launch_at : 0) / 420.f);
    /* Strong initial acceleration and a short settle, without spring overshoot. */
    float p = handoff ? 1.f : 1.f - powf(1.f - t, 4.f);
    float alpha = handoff ? 1.f - (m->now - m->stream_started_at) / 180.f : 1.f;
    int iw = r->covers[index].w, ih = r->covers[index].h;
    const sl_control *c = &m->launch_card;
    float start_scale = c->w ? fminf((c->w - 16.f) / iw, 198.f / ih) : 0.f;
    float end_scale = fmaxf(1280.f / iw, 720.f / ih);
    float scale = start_scale + (end_scale - start_scale) * p;
    float cx = c->w ? c->x + c->w / 2.f : 640.f;
    float cy = c->w ? c->y + 8.f + 99.f : 360.f;
    cx += (640.f - cx) * p;
    cy += (360.f - cy) * p;
    sl_gfx_frect dest = {cx - iw * scale / 2, cy - ih * scale / 2, iw * scale, ih * scale};
    {
        sl_gfx_texture_alpha(r->covers[index].texture, (Uint8)(255 * alpha));
        sl_gfx_copy_f(r->renderer, r->covers[index].texture, NULL, &dest);
    }
    if (r->covers[index].blurred) {
        sl_gfx_texture_alpha(r->covers[index].blurred, (Uint8)(90 * p * alpha));
        sl_gfx_copy_f(r->renderer, r->covers[index].blurred, NULL, &dest);
    }
    rect(r->renderer, (sl_gfx_rect){0, 0, 1280, 720},
         (sl_gfx_color){9, 12, 20, (Uint8)(120 * p * alpha)});
    return true;
}
static void draw_cover(sl_ui_renderer *r, uint64_t id, sl_gfx_rect box, uint64_t now,
                       bool unavailable) {
    if (!r->artwork || !sl_artwork_appid(id))
        return;
    int index = -1;
    for (int i = 0; i < 8; ++i)
        if (r->covers[i].id == id) {
            index = i;
            break;
        }
    if (index < 0) {
        sl_artwork_request(r->artwork, id);
        sl_artwork_image image;
        if (!sl_artwork_take(r->artwork, id, &image))
            return;
        index = 0;
        for (int i = 1; i < 8; ++i)
            if (r->covers[i].used < r->covers[index].used)
                index = i;
        sl_gfx_destroy_texture(r->covers[index].texture);
        sl_gfx_destroy_texture(r->covers[index].blurred);
        sl_gfx_destroy_texture(r->covers[index].grayscale);
        r->covers[index].blurred = blurred_cover(r, &image);
        r->covers[index].texture = sl_gfx_create_texture(r->renderer, SL_GFX_RGBA8, SL_GFX_STATIC,
                                                         image.width, image.height);
        if (r->covers[index].texture) {
            sl_gfx_upload(r->covers[index].texture, NULL, image.pixels, image.width * 4);
            sl_gfx_texture_blend(r->covers[index].texture, SL_GFX_BLEND_ALPHA);
        }
        /* Reuse the decoded pixels once; no filtering or allocation on status changes. */
        for (size_t i = 0; i < (size_t)image.width * image.height; ++i) {
            unsigned char *pixel = image.pixels + i * 4;
            unsigned char gray = (77U * pixel[0] + 150U * pixel[1] + 29U * pixel[2]) >> 8;
            pixel[0] = pixel[1] = pixel[2] = gray;
        }
        r->covers[index].grayscale = sl_gfx_create_texture(r->renderer, SL_GFX_RGBA8, SL_GFX_STATIC,
                                                           image.width, image.height);
        if (r->covers[index].grayscale) {
            if (sl_gfx_upload(r->covers[index].grayscale, NULL, image.pixels, image.width * 4)) {
                sl_gfx_destroy_texture(r->covers[index].grayscale);
                r->covers[index].grayscale = NULL;
            } else
                sl_gfx_texture_blend(r->covers[index].grayscale, SL_GFX_BLEND_ALPHA);
        }
        r->covers[index].w = image.width;
        r->covers[index].h = image.height;
        free(image.pixels);
        r->covers[index].id = id;
        r->covers[index].ready_at = now;
    }
    r->covers[index].used = ++r->tick;
    sl_gfx_texture *texture = unavailable ? r->covers[index].grayscale : r->covers[index].texture;
    if (!texture)
        return;
    /* Contain the complete header artwork; never crop the game's logo. */
    float scale = fminf((float)box.w / r->covers[index].w, (float)box.h / r->covers[index].h);
    int w = (int)(r->covers[index].w * scale), h = (int)(r->covers[index].h * scale);
    sl_gfx_rect target = {box.x + (box.w - w) / 2, box.y + (box.h - h) / 2, w, h};
    Uint8 alpha = (Uint8)(255.f * fminf(1.f, (float)(now - r->covers[index].ready_at) / 180.f));
    sl_gfx_texture_alpha(texture, alpha);
    sl_gfx_copy(r->renderer, texture, NULL, &target);
}
static void draw_scene(sl_ui_renderer *r, const sl_ui_model *m, const sl_debug_snapshot *d,
                       bool focused_scene) {
    const sl_layout *l = &m->layout;
    r->text_alpha = 1.f;
    sl_gfx_texture *previous_target = sl_gfx_get_target(r->renderer);
    sl_gfx_rect previous_viewport;
    sl_gfx_get_viewport(r->renderer, &previous_viewport);
    bool layer = false;
    if (!l->fullscreen && !l->dialog) {
        if (r->backdrop)
            sl_gfx_copy(r->renderer, r->backdrop, NULL, NULL);
        else
            rect(r->renderer, (sl_gfx_rect){0, 0, 1280, 720}, bg);
        launch_background(r, m);
    } else if (m->page == SL_STREAM) {
        launch_background(r, m);
    }
    if (l->dialog) {
        rect(r->renderer, (sl_gfx_rect){0, 0, 1280, 720},
             (sl_gfx_color){0, 0, 0, (Uint8)(130 * l->opacity)});
        layer = r->overlay && sl_gfx_target(r->renderer, r->overlay) == 0;
        if (layer) {
            sl_gfx_draw_color(r->renderer, 0, 0, 0, 0);
            sl_gfx_clear(r->renderer);
        } else {
            sl_gfx_rect viewport = {l->offset_x, l->offset_y, 1280, 720};
            sl_gfx_viewport(r->renderer, &viewport);
            r->text_alpha = l->opacity;
        }
        sl_gfx_rect box = {l->panel_x, l->panel_y, l->panel_w, l->panel_h};
        if (l->drawer) {
            rect(r->renderer, box, panel);
            rect(r->renderer, (sl_gfx_rect){box.x, 0, 1, 720}, (sl_gfx_color){77, 82, 94, 150});
            rect(r->renderer, (sl_gfx_rect){784, 139, 456, 1}, (sl_gfx_color){59, 63, 73, 255});
            draw_text(r, sl_tr(SL_T_BRAND), 784, 29, 440, 42, 24, muted);
        } else {
            for (int i = 20; i > 0; i -= 2)
                rounded(r->renderer,
                        (sl_gfx_rect){box.x - i, box.y - i + 8, box.w + i * 2, box.h + i * 2},
                        16 + i, (sl_gfx_color){0, 0, 0, 6});
            rounded(r->renderer, (sl_gfx_rect){box.x - 1, box.y - 1, box.w + 2, box.h + 2}, 17,
                    (sl_gfx_color){73, 77, 86, 255});
            rounded(r->renderer, box, 16, panel);
        }
    }
    if (l->title[0]) {
        if (!l->dialog) {
            draw_text(r, sl_tr(SL_T_BRAND), 52, centered_y(r, sl_tr(SL_T_BRAND), 28, 18, 44, 220),
                      220, 64, 28, fg);
            rect(r->renderer, (sl_gfx_rect){52, 76, 1176, 1}, (sl_gfx_color){78, 103, 124, 60});
        } else {
            int x = l->panel_x + 40, y = l->panel_y + (l->drawer ? 78 : 36);
            if (m->page == SL_STOPPING || m->page == SL_INSTALLING || m->page == SL_UPDATING) {
                int width = text_width(r, l->title, 36);
                draw_text(r, l->title, l->panel_x + (l->panel_w - width) / 2,
                          centered_y(r, l->title, 36, l->panel_y + 40, 64, l->panel_w - 80),
                          l->panel_w - 80, 68, 36, fg);
            } else
                draw_text(r, l->title, x, y, l->panel_w - 80, 68, l->drawer ? 36 : 40, fg);
        }
    }
    if (m->page == SL_HOME && !m->layout.dialog) {
        const sl_host_registry *hosts = &m->store.registry;
        const sl_host *host = hosts->selected >= 0 && hosts->selected < hosts->count
                                  ? &hosts->hosts[hosts->selected]
                                  : NULL;
        if (!sl_ui_adding_host(m) && host && !sl_ui_game_count(m)) {
            sl_gfx_color state = !sl_host_online(host, m->now) ? muted
                                 : host->paired                ? green
                                                               : amber;
            rounded(r->renderer, (sl_gfx_rect){588, 270, 104, 78}, 22, mix(bg, state, .13f));
            monitor(r->renderer, 615, 288, 50, state);
        }
        rect(r->renderer, (sl_gfx_rect){52, 612, 1176, 1}, (sl_gfx_color){78, 103, 124, 45});
    }
    if (m->page == SL_STOPPING || m->page == SL_INSTALLING || m->page == SL_UPDATING ||
        m->page == SL_CONNECTING || m->page == SL_NETWORK_TEST || m->page == SL_SAVING ||
        (m->page == SL_PAIRING && !sl_ui_pair_prompt_visible(m))) {
        int bar_y = (m->page == SL_STOPPING || m->page == SL_INSTALLING || m->page == SL_UPDATING)
                        ? l->panel_y + 140
                        : 426;
        rounded(r->renderer, (sl_gfx_rect){532, bar_y, 216, 3}, 1, (sl_gfx_color){45, 64, 81, 255});
        float phase = ((m->now - m->entered_at) % 1500) / 1500.f;
        float travel = phase < .5f ? phase * 2 : 2 - phase * 2;
        rounded(r->renderer, (sl_gfx_rect){532 + (int)(156 * travel), bar_y, 60, 3}, 1, accent);
    }
    if (m->page == SL_HELP)
        draw_help(r, l);
    if (m->page == SL_TEST_HOST && !l->compact && m->store.registry.count > SL_HOST_ROWS) {
        int h = (SL_HOST_ROWS - 1) * SL_HOST_STEP + 68, count = m->store.registry.count;
        rounded(r->renderer, (sl_gfx_rect){962, SL_HOST_ROW_Y, 6, h}, 3,
                (sl_gfx_color){43, 47, 57, 255});
        rounded(r->renderer,
                (sl_gfx_rect){962, SL_HOST_ROW_Y + h * m->hosts_top / count, 6,
                              h * SL_HOST_ROWS / count},
                3, muted);
    }
    for (int i = 0; i < l->label_count; ++i) {
        const sl_label *t = &l->labels[i];
        int x = t->x, width = l->dialog ? l->panel_x + l->panel_w - 40 - x : 1216 - x;
        if (t->after_previous && i > 0) {
            const sl_label *previous = &l->labels[i - 1];
            x = previous->x + text_width(r, previous->text, previous->size) + 16;
            width = 1216 - x;
        }
        if (t->center) {
            int measured = text_width(r, t->text, t->size);
            if (measured < 1152) {
                x = (t->center_x ? t->center_x : 640) - measured / 2;
                if (x < 52)
                    x = 52;
                if (x + measured > 1228)
                    x = 1228 - measured;
                width = measured + 2;
            }
        }
        if (m->page == SL_PAIRING && t->size == 72 && m->pairing_code[0]) {
            for (int digit = 0; digit < 4; ++digit) {
                int dx = 430 + digit * 108;
                rounded(r->renderer, (sl_gfx_rect){dx, 322, 96, 104}, 12, mix(panel, amber, .13f));
                char value[] = {m->pairing_code[digit], 0};
                draw_text(r, value, dx + (96 - text_width(r, value, 72)) / 2,
                          centered_y(r, value, 72, 322, 104, 96), 96, 114, 72, amber);
            }
        } else if (!strcmp(t->text, sl_tr(SL_T_CONFIRM_KEY))) {
            int text_y = centered_y(r, sl_tr(SL_T_CONFIRM), 26, 632, 64, width - 48);
            button_badge(r, "A", x, 647, muted, cap_middle(r, 26, text_y));
            draw_text(r, sl_tr(SL_T_CONFIRM), x + 48, text_y, width - 48, 70, 26, fg);
        } else if (sl_platform_glyph_style() != SL_GLYPHS_LETTERS && strchr("ABXY", t->text[0]) &&
                   t->text[0] && t->text[1] == ' ' && t->text[2] == ' ') {
            /* "A  Play game" etc.: device symbol instead of the letter, laid
             * out like the Confirm hint above. */
            char key[2] = {t->text[0], 0};
            int text_y = centered_y(r, t->text + 3, 26, 632, 64, width - 48);
            button_badge(r, key, x, 647, muted, cap_middle(r, 26, text_y));
            draw_text(r, t->text + 3, x + 48, text_y, width - 48, 70, 26, fg);
        } else
            draw_text(r, t->text, x, t->y, width,
                      t->after_previous ? t->size + 10 : t->size * 2 + 22, t->size,
                      t->muted     ? muted
                      : t->pairing ? amber
                                   : fg);
    }
    for (int i = 0; i < l->count; ++i) {
        const sl_control *c = &l->controls[i];
        sl_gfx_rect box = {c->x, c->y, c->w, c->h};
        bool card = c->action == SL_RECENT;
        sl_gfx_rect viewport = {40, SL_CARD_Y - 8, 1200, SL_CARD_HEIGHT + 16}, clip;
        if (card) {
            if (!sl_gfx_intersect(&box, &viewport, &clip))
                continue;
            sl_gfx_clip(r->renderer, &clip);
        }
        bool tab = c->action == SL_SELECT_HOST;
        bool footer = c->label[0] && c->label[1] == ' ' && c->label[2] == ' ';
        bool shoulder = c->action == SL_PREV_HOST || c->action == SL_NEXT_HOST;
        bool focused = focused_scene && c->id == m->focus && !c->disabled;
        /* Under the pointer, but not a choice of the directions (sl_ui_hover). */
        bool hovered = focused_scene && c->id == m->hover && !focused && !c->disabled;
        bool back_button = c->id == 9; /* a dialog's Back/Cancel/Close */
        bool menu_row = l->drawer && !footer && !back_button;
        if (c->action == SL_OPEN_ABOUT) { /* a link, not a settings entry */
            int w = text_width(r, c->label, 24), x = box.x + (box.w - w - 38) / 2;
            if (focused)
                rounded(r->renderer, box, 8, fg);
            action_icon(r->renderer, c->action, x, box.y + (box.h - 28) / 2, focused ? bg : muted);
            draw_text(r, c->label, x + 38, centered_y(r, c->label, 24, box.y, box.h, w + 2), w + 2,
                      box.h, 24, focused ? bg : muted);
            continue;
        }
        if (c->kind == SL_CONTROL_CHECKBOX) {
            int cx = box.x, cy = box.y + (box.h - 26) / 2;
            if (hovered)
                rounded(r->renderer, (sl_gfx_rect){box.x - 12, box.y, box.w + 24, box.h}, 9, hover);
            rounded(r->renderer, (sl_gfx_rect){cx, cy, 26, 26}, 4,
                    m->skip_update ? accent : muted);
            if (m->skip_update) {
                line(r->renderer, cx + 6, cy + 13, cx + 11, cy + 18, bg);
                line(r->renderer, cx + 11, cy + 18, cx + 20, cy + 8, bg);
            } else
                rounded(r->renderer, (sl_gfx_rect){cx + 2, cy + 2, 22, 22}, 2, panel);
            draw_text(r, c->label, cx + 42,
                      centered_y(r, c->label, 24, box.y, box.h, box.w - 42),
                      box.w - 42, box.h, 24, fg);
            continue;
        }
        bool disabled_submenu = c->disabled && c->kind == SL_CONTROL_SUBMENU;
        sl_gfx_color disabled_ink = {102, 109, 122, 255};
        sl_gfx_color role = action_color(c->action);
        if (tab) {
            const sl_host *host = c->arg >= 0 && c->arg < m->store.registry.count
                                      ? &m->store.registry.hosts[c->arg]
                                      : NULL;
            bool online = sl_host_online(host, m->now);
            sl_gfx_color status = !host ? accent : !online ? muted : host->paired ? green : amber;
            sl_gfx_color ink = !host                      ? (c->primary ? accent : fg)
                               : !online || !host->paired ? status
                               : c->primary               ? accent
                                                          : fg;
            char name[192];
            snprintf(name, sizeof(name), "%s%s", host ? "" : "+  ", c->label);
            int name_width = text_width(r, name, 30);
            if (name_width > box.w - 60)
                name_width = box.w - 60;
            int name_x = box.x + (box.w - name_width) / 2;
            if (hovered)
                rounded(r->renderer, box, 9, hover);
            if (host)
                rounded(r->renderer, (sl_gfx_rect){name_x - 24, box.y + (box.h - 12) / 2, 12, 12},
                        6, status);
            if (c->primary || hovered)
                rounded(r->renderer, (sl_gfx_rect){box.x + 28, box.y + box.h - 4, box.w - 56, 4}, 2,
                        c->primary ? ink : muted);
            sl_gfx_clip(r->renderer, &box);
            draw_text(r, name, name_x, centered_y(r, name, 30, box.y, box.h, name_width),
                      name_width + 2, box.h, 30, ink);
            sl_gfx_clip(r->renderer, NULL);
            continue;
        }
        if (c->action == SL_START &&
            !m->store.registry
                 .hosts[m->store.registry.selected >= 0 ? m->store.registry.selected : 0]
                 .paired)
            role = amber;
        bool plain =
            tab || (footer && !c->primary) || shoulder || (c->action == SL_START && !c->primary);
        sl_gfx_color ink = focused || (c->primary && !tab) ? bg : fg;
        /* Dialogs have no moving outline: ring a chosen coloured button. */
        if (c->primary && (hovered || (focused && l->dialog && !sl_ui_fixed_keys(m->page))) &&
            !l->compact)
            rounded(r->renderer, (sl_gfx_rect){box.x - 4, box.y - 4, box.w + 8, box.h + 8}, 12, fg);
        if (l->compact) {
            ink = focused ? bg : fg;
            rounded(r->renderer, box, 9, focused ? fg : (sl_gfx_color){43, 47, 57, 255});
        } else if (card) {
            ink = fg;
            rounded(r->renderer, box, 14, focused ? (sl_gfx_color){52, 62, 78, 255} : panel);
        } else if (menu_row) {
            if (focused)
                rounded(r->renderer, box, 8, fg);
            if (c->kind == SL_CONTROL_RADIO) {
                int x = box.x + 23, y = box.y + (box.h - 26) / 2;
                sl_gfx_color surface = focused ? fg : panel;
                sl_gfx_color ring = focused ? bg : muted;
                rounded(r->renderer, (sl_gfx_rect){x, y, 26, 26}, 13, ring);
                rounded(r->renderer, (sl_gfx_rect){x + 2, y + 2, 22, 22}, 11, surface);
                if (c->arg == (c->action == SL_SET_RESOLUTION  ? (int)m->resolution
                               : c->action == SL_SET_LANGUAGE  ? (int)sl_i18n_language()
                               : c->action == SL_SET_GUIDE_KEY ? (int)m->guide_key
                               : c->action == SL_SET_DIALOG_FOCUS ? (int)m->confirm_first
                               : c->action == SL_SET_BANDWIDTH ? (int)m->store.bitrate_kbps
                                                               : (int)m->store.quality))
                    rounded(r->renderer, (sl_gfx_rect){x + 6, y + 6, 14, 14}, 7,
                            focused ? bg : green);
            } else {
                sl_gfx_color tile = mix(panel, role, .16f);
                int tile_y = box.y + (box.h - 44) / 2;
                rounded(r->renderer, (sl_gfx_rect){box.x + 14, tile_y, 44, 44}, 10, tile);
                action_icon(r->renderer, c->action, box.x + 21, tile_y + 7, role);
            }
        } else if (!plain || focused || hovered) {
            sl_gfx_color fill = focused              ? fg
                                : hovered            ? hover
                                : c->primary && !tab ? role
                                                     : (sl_gfx_color){43, 47, 57, 255};
            if (c->primary && !tab)
                fill = focused || hovered ? mix(role, fg, .18f) : role;
            if (disabled_submenu)
                fill = (sl_gfx_color){26, 28, 34, 255};
            if (hovered && !plain && !c->primary) /* half transparent: keep the button under it */
                rounded(r->renderer, box, 9, (sl_gfx_color){43, 47, 57, 255});
            rounded(r->renderer, box, c->action == SL_RECENT ? 14 : 9, fill);
        }
        if (c->action == SL_SELECT_TEST_HOST) {
            const sl_host *host = &m->store.registry.hosts[c->arg];
            int value_w = text_width(r, c->value, 24), value_x = box.x + box.w - 24 - value_w;
            sl_gfx_color text_ink = c->disabled ? disabled_ink : focused ? bg : fg;
            sl_gfx_color value_ink = c->disabled ? disabled_ink : focused ? bg : muted;
            rounded(r->renderer, (sl_gfx_rect){box.x + 24, box.y + (box.h - 12) / 2, 12, 12}, 6,
                    c->disabled ? disabled_ink : host->paired ? green : amber);
            char name[160];
            snprintf(name, sizeof(name), "%s", c->label);
            size_t n = strlen(name);
            int room = value_x - 20 - (box.x + 52);
            while (n && text_width(r, name, 30) > room) { /* shorten by whole characters */
                while (n && ((unsigned char)name[--n] & 0xC0) == 0x80) {
                }
                snprintf(name + n, sizeof(name) - n, "\xe2\x80\xa6");
            }
            draw_text(r, name, box.x + 52, centered_y(r, "Hg", 30, box.y, box.h, room), room + 2,
                      box.h, 30, text_ink);
            draw_text(r, c->value, value_x, centered_y(r, "Hg", 24, box.y, box.h, value_w + 2),
                      value_w + 2, box.h, 24, value_ink);
            continue;
        }
        int size = footer || (back_button && !l->compact) ? 26 : 30;
        const char *label = footer ? c->label + 3 : c->label;
        if (shoulder && sl_platform_glyph_style() == SL_GLYPHS_REMOTE) {
            label = c->action == SL_PREV_HOST ? "P\xe2\x88\x92" : "P+"; /* P-/P+ keys */
            size = 24; /* wider than "LB"; fits the 48px pill at the smallest size */
        }
        if (c->disabled)
            ink = disabled_submenu ? disabled_ink : muted;
        int x = c->x + (menu_row ? 78 : 24), width = c->w - (menu_row ? 110 : 48);
        bool centered = l->compact || back_button || tab || c->action == SL_START || c->action == SL_DIGIT ||
                        c->action == SL_SUBMIT || c->action == SL_ERASE || shoulder || footer;
        int value_width = c->value[0] ? text_width(r, c->value, 24) : 0;
        int label_width = width - (c->kind == SL_CONTROL_TOGGLE ? 64 : 28);
        if (value_width)
            label_width -= value_width + 16;
        if (menu_row)
            width = label_width;
        int measured = text_width(r, label, size);
        if (footer) {
            int group = measured + 48;
            x = c->x + (c->w - group) / 2;
            char key[2] = {c->label[0], 0};
            int text_y = centered_y(r, label, size, c->y, c->h, measured + 2); /* as below */
            button_badge(r, key, x, c->y + (c->h - 34) / 2, c->primary || focused ? bg : muted,
                         cap_middle(r, size, text_y));
            x += 48;
            width = measured + 2;
        } else if (shoulder) {
            width = c->w - 8;
            rounded(r->renderer, (sl_gfx_rect){box.x + 8, box.y + (box.h - 32) / 2, box.w - 16, 32},
                    9, hovered ? fg : muted);
            ink = bg;
            x = c->x + (c->w - measured) / 2;
        } else if (centered && !tab && measured < width) {
            x = c->x + (c->w - measured) / 2;
            width = measured + 2;
        }
        int y = centered_y(r, label, size, c->y, c->h, width);
        /* Left-aligned rows render their value below, beside the chevron. */
        if (value_width && centered)
            draw_text(r, c->value, box.x + box.w - 52 - value_width,
                      centered_y(r, c->value, 24, box.y, box.h, value_width + 2), value_width + 2,
                      box.h, 24, focused ? bg : muted);
        if (c->action == SL_RECENT) {
            sl_gfx_color game_color = c->disabled ? muted : c->arg % 2 ? amber : violet;
            sl_gfx_rect art = {box.x + 8, box.y + 8, box.w - 16, box.h - 72};
            rounded(r->renderer, art, 10, mix(panel, game_color, .16f));
            if (!c->disabled)
                play_icon(r->renderer, box.x + box.w / 2 - 10, box.y + art.h / 2, 28, game_color);
            int selected = m->store.registry.selected;
            if (selected >= 0 && selected < m->store.registry.count && c->arg < SL_RECENT_LIMIT)
                draw_cover(r, m->store.registry.hosts[selected].games[c->arg].id, art, m->now,
                           c->disabled);
            if (c->disabled)
                rounded(r->renderer, art, 10, (sl_gfx_color){24, 24, 24, 112});
            if (selected >= 0 && selected < m->store.registry.count && c->arg < SL_RECENT_LIMIT)
                label =
                    localized_title(r, m->store.registry.hosts[selected].games[c->arg].id, label);
            float alpha = r->text_alpha;
            if (c->disabled)
                r->text_alpha *= .7f;
            card_title(r, label, (sl_gfx_rect){box.x + 24, box.y + box.h - 62, box.w - 48, 54},
                       viewport, focused, m);
            r->text_alpha = alpha;
            continue;
        } else if (!centered && !footer) {
            if (!menu_row)
                width -= 28;
            if (c->kind == SL_CONTROL_TOGGLE) {
                bool enabled = c->action == SL_FEC            ? m->store.unreliable_fec
                               : c->action == SL_UPDATE_CHECK ? m->update_check
                                                              : m->store.sound;
                sl_gfx_color track = enabled ? green : muted;
                int tx = box.x + box.w - 74, ty = box.y + (box.h - 28) / 2;
                rounded(r->renderer, (sl_gfx_rect){tx, ty, 50, 28}, 14, track);
                rounded(r->renderer, (sl_gfx_rect){tx + (enabled ? 25 : 3), ty + 3, 22, 22}, 11,
                        bg);
            } else if (c->kind == SL_CONTROL_SUBMENU && !c->disabled)
                chevron(r->renderer, box.x + box.w - 35, box.y + box.h / 2, focused ? bg : muted);
            if (value_width) {
                int value_x = box.x + box.w - 56 - value_width;
                draw_text(r, c->value, value_x,
                          centered_y(r, c->value, 24, c->y, c->h, value_width + 2), value_width + 2,
                          c->h, 24, disabled_submenu ? disabled_ink : focused ? bg : muted);
            }
        }
        sl_gfx_clip(r->renderer, card ? &clip : &box);
        draw_text(r, label, x, y, width, c->y + c->h - 8 - y, size, ink);
        sl_gfx_clip(r->renderer, NULL);
    }
    if (focused_scene && r->focus_valid && m->page != SL_STREAM && !l->dialog) {
        sl_gfx_frect f = r->focus_box;
        sl_gfx_draw_color(r->renderer, accent.r, accent.g, accent.b, 210);
        /* Only the focus indicator moves; control layout and hit testing stay fixed. */
        sl_gfx_rect b = {(int)f.x - 3, (int)f.y - 3, (int)f.w + 6, (int)f.h + 6};
        sl_gfx_rect viewport = {40, SL_CARD_Y - 8, 1200, SL_CARD_HEIGHT + 16};
        if (m->page == SL_HOME && !sl_ui_adding_host(m))
            sl_gfx_clip(r->renderer, &viewport);
        outline(r, b);
        sl_gfx_clip(r->renderer, NULL);
    }

    if (l->dialog) {
        if (layer) {
            sl_gfx_target(r->renderer, previous_target);
            sl_gfx_viewport(r->renderer, &previous_viewport);
            sl_gfx_texture_alpha(r->overlay, l->drawer ? 255 : (Uint8)(255 * l->opacity));
            sl_gfx_rect destination = {l->offset_x, l->offset_y, 1280, 720};
            sl_gfx_copy(r->renderer, r->overlay, NULL, &destination);
        } else
            sl_gfx_viewport(r->renderer, &previous_viewport);
        r->text_alpha = 1.f;
    }

    if (m->page == SL_STREAM && m->now >= m->stream_started_at) {
        uint64_t elapsed = m->now - m->stream_started_at;
        if (elapsed < 4200) {
            Uint8 alpha = elapsed < 2800 ? 255 : (Uint8)((4200 - elapsed) * 255 / 1400);
            /* Lettered: "Hold [-] [+] to open menu". Otherwise the controller's
             * buttons and the remote's key, which is always there: "Hold [View]
             * + [Menu] | Press [blue] to open menu"; all makes when the
             * controller's is not known. */
            bool letters = sl_platform_glyph_style() == SL_GLYPHS_LETTERS;
            sl_pad_family pad = sl_platform_pad_family();
            int first_pad = pad == SL_PAD_UNKNOWN ? SL_PAD_XBOX : pad;
            int last_pad = pad == SL_PAD_UNKNOWN ? SL_PAD_NINTENDO : pad;
            const char *before = sl_tr(SL_T_HOLD_TOGETHER), *after = sl_tr(SL_T_OPEN_MENU);
            const char *press = sl_tr(SL_T_PRESS), *bar = "|";
            int before_w = text_width(r, before, 26), after_w = text_width(r, after, 26);
            int press_w = text_width(r, press, 26), bar_w = text_width(r, bar, 26);
            sl_gfx_color blue = accent;
            blue.a = alpha;
            int symbols = letters ? 96 : press_w + 8 + 34;
            for (int p = first_pad; !letters && p <= last_pad; ++p)
                symbols += menu_combo(r, (sl_pad_family)p, 0, 0, 0, blue, false) + 14 + bar_w + 14;
            /* One baseline for both words (centring each on its own ink put
             * "Hold" lower than "to open menu", which has a descender). */
            char both[256];
            snprintf(both, sizeof both, "%s %s", before, after);
            int text_y = centered_y(r, both, 26, 592, 64, 4000);
            int total = before_w + after_w + symbols + 32 + 48;
            int left = (1280 - total) / 2;
            rounded(r->renderer, (sl_gfx_rect){left, 592, total, 64}, 18,
                    (sl_gfx_color){17, 24, 35, (Uint8)(alpha * 220 / 255)});
            sl_gfx_color ink = fg;
            ink.a = alpha;
            int x = left + 24;
            draw_text(r, before, x, text_y, before_w + 2, 70, 26, ink);
            x += before_w + 16;
            if (letters) {
                badge(r, "−", x, 607, ink);
                badge(r, "+", x + 46, 607, ink);
            } else {
                int cx = x;
                sl_gfx_color dim = muted;
                dim.a = alpha;
                for (int p = first_pad; p <= last_pad; ++p) {
                    cx += menu_combo(r, (sl_pad_family)p, cx, 607, text_y, ink, true) + 14;
                    draw_text(r, bar, cx, text_y, bar_w + 2, 70, 26, dim);
                    cx += bar_w + 14;
                }
                draw_text(r, press, cx, text_y, press_w + 2, 70, 26, ink);
                cx += press_w + 8;
                rounded(r->renderer,
                        (sl_gfx_rect){cx + 5, (int)lroundf(cap_middle(r, 26, text_y) - 12), 24, 24},
                        7, blue); /* the remote's Blue key, centred on the text */
            }
            x += symbols + 16;
            draw_text(r, after, x, text_y, after_w + 2, 70, 26, ink);
        }
    }

#if NSL_DIAGNOSTICS
    if (m->debug && m->streaming && m->page == SL_STREAM) {
        rect(r->renderer, (sl_gfx_rect){24, 24, 640, 320}, panel);
        draw_text(r, d->title[0] ? d->title : sl_tr(SL_T_DIAGNOSTICS), 44, 42, 600, 38, 24, muted);
        const char *names[] = {sl_tr(SL_T_PRESENTATION),  sl_tr(SL_T_LOCAL_VIDEO),
                               sl_tr(SL_T_DECODE_UPLOAD), sl_tr(SL_T_AUDIO_BUFFER),
                               sl_tr(SL_T_HID_QUEUE),     sl_tr(SL_T_MAX_ACK)};
        for (int i = 0; i < 6; ++i) {
            draw_text(r, names[i], 44, 90 + i * 36, 310, 34, 24, fg);
            draw_text(r, d->values[i][0] ? d->values[i] : "—", 370, 90 + i * 36, 274, 34, 24, fg);
        }
        if (m->now > d->sampled_at + 3000)
            draw_text(r, sl_tr(SL_T_STALE), 44, 304, 400, 32, 24, muted);
    }
#else
    (void)d;
#endif
}
void sl_ui_renderer_set_artwork(sl_ui_renderer *r, sl_artwork *artwork) {
    r->artwork = artwork;
}
void sl_ui_renderer_draw(sl_ui_renderer *r, const sl_ui_model *m, const sl_debug_snapshot *d) {
    animate_focus(r, m);
    if (m->layout.dialog) {
        *r->base_ui = *m;
        r->base_ui->leaving = false;
        r->base_ui->entered_at = 0;
        if (!m->streaming) {
            r->base_ui->page = SL_HOME;
            sl_ui_layout(r->base_ui);
            draw_scene(r, r->base_ui, d, false);
        }
        /* A confirmation keeps the menu it belongs to underneath it. */
        if (m->depth) {
            r->base_ui->page = m->stack[m->depth - 1];
            sl_ui_layout(r->base_ui);
            if (r->base_ui->layout.drawer) {
                r->base_ui->layout.opacity = 1.f;
                r->base_ui->layout.offset_x = 0;
                draw_scene(r, r->base_ui, d, false);
            }
        }
    }
    draw_scene(r, m, d, true);
}
void sl_ui_renderer_destroy(sl_ui_renderer *r) {
    if (!r)
        return;
    for (int i = 0; i < 8; ++i) {
        sl_gfx_destroy_texture(r->covers[i].texture);
        sl_gfx_destroy_texture(r->covers[i].blurred);
        sl_gfx_destroy_texture(r->covers[i].grayscale);
    }
    sl_gfx_destroy_texture(r->overlay);
    for (int i = 0; i < AA_SHAPES; ++i)
        sl_gfx_destroy_texture(r->aa_shapes[i].texture);
    sl_gfx_destroy_texture(r->aa_white);
    for (int i = 0; i < 6; ++i)
        sl_gfx_destroy_texture(r->small[i].texture);
    if (aa == r)
        aa = NULL;
    free(r->base_ui);
    sl_gfx_destroy_texture(r->backdrop);
    sl_gfx_destroy_texture(r->outline);
    for (int i = 0; i < 512; ++i)
        sl_gfx_destroy_texture(r->cache[i].texture);
    for (int f = 0; f < 3; ++f)
        for (int s = 0; s < 9; ++s)
            if (r->fonts[f][s])
                TTF_CloseFont(r->fonts[f][s]);
    free(r);
    TTF_Quit();
}
