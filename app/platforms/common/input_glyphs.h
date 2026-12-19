#pragma once
#include <stdbool.h>
/* Which set of button symbols the UI draws for its on-screen prompts.
 *
 * The renderer (ui_renderer.c) asks sl_platform_glyph_style() which set to use.
 * A weak default returns SL_GLYPHS_LETTERS, so desktop and Switch keep the
 * plain lettered badges unchanged. A platform may override the function (the
 * webOS port does, in events.c) to switch the prompts to its input device. */
typedef enum {
    SL_GLYPHS_LETTERS = 0, /* A / B / X / Y lettered badges */
    SL_GLYPHS_REMOTE,      /* TV remote: OK, Back, colour keys */
    SL_GLYPHS_CONTROLLER   /* Xbox face buttons with PlayStation shapes behind */
} sl_glyph_style;

sl_glyph_style sl_platform_glyph_style(void);

/* Whose Minus/Plus buttons the "hold to open menu" hint shows (not used with
 * SL_GLYPHS_LETTERS): the connected controller's, or the last one's. */
typedef enum {
    SL_PAD_UNKNOWN = 0, /* none seen yet, or another make: show all of them */
    SL_PAD_XBOX,        /* View, Menu */
    SL_PAD_PLAYSTATION, /* SHARE, OPTIONS */
    SL_PAD_NINTENDO     /* -, + */
} sl_pad_family;

sl_pad_family sl_platform_pad_family(void); /* weak default: SL_PAD_UNKNOWN */

/* Told before every frame whether a stream runs, also while its menu is open: a
 * remote's keys can mean something else then. The weak default ignores it. */
void sl_platform_streaming(bool streaming);
