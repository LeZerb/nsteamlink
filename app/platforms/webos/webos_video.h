#pragma once
/* webOS hardware video (NDL DirectMedia), shared between the video pipeline
 * (app/platforms/webos/video_pipeline.c), the renderer (gfx.c) and system.c. */
#include <stdbool.h>

typedef struct sl_video_frame sl_video_frame;

/* libNDL_directmedia is loadable, APPID is set and NSL_WEBOS_SOFTWARE_VIDEO is
 * not "1". Cached after the first call; safe from any thread. */
bool nsl_webos_ndl_available(void);

/* A stream is being decoded onto the TV's hardware video plane, which lies
 * below the application window: the renderer must keep the window transparent. */
bool nsl_webos_video_plane_active(void);

/* The pixel-less frame the hardware pipeline hands to the renderer. */
bool nsl_webos_video_placeholder(const sl_video_frame *frame);
