#pragma once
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
