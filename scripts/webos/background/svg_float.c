/* Renders an SVG into a float (RGBA128F) cairo surface and writes the raw
 * premultiplied RGBA floats: input for dither.py (scripts/webos/background).
 * usage: svg_float <in.svg> <width> <height> <out.f32> */
#include <stdio.h>
#include <stdlib.h>
#include <cairo/cairo.h>
#include <librsvg/rsvg.h>
int main(int argc, char **argv) {
    if (argc != 5) { fprintf(stderr, "usage: %s in.svg width height out.f32\n", argv[0]); return 2; }
    int w = atoi(argv[2]), h = atoi(argv[3]);
    GError *err = NULL;
    RsvgHandle *hd = rsvg_handle_new_from_file(argv[1], &err);
    if (!hd) { fprintf(stderr, "load failed\n"); return 1; }
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGBA128F, w, h);
    cairo_t *cr = cairo_create(s);
    RsvgRectangle vp = {0, 0, w, h};
    if (!rsvg_handle_render_document(hd, cr, &vp, &err)) { fprintf(stderr, "render failed\n"); return 1; }
    cairo_surface_flush(s);
    FILE *f = fopen(argv[4], "wb");
    unsigned char *d = cairo_image_surface_get_data(s); int st = cairo_image_surface_get_stride(s);
    for (int y = 0; y < h; ++y) fwrite(d + (size_t)y * st, 16, w, f);
    fclose(f); 
    return 0;
}
