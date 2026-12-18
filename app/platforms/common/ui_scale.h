#pragma once
/* Resolution the UI's text and layers are rasterised at, relative to the
 * 1280x720 layout. ui_renderer.c has a weak default of 1 (upstream behaviour:
 * everything at 720p, scaled by the backend). A platform that outputs at a
 * higher resolution may override it (webOS: window height / 720) to get sharp
 * text at 1080p and 4K; the layout itself stays in 1280x720 coordinates. */
float sl_platform_ui_scale(void);
