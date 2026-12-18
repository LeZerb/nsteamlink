/* webOS platform layer: per-frame stream hook.
 *
 * No native IMU source; SDL controller sensor events (e.g. DualSense) take the
 * generic ihslib path exactly as on desktop. The hook runs on the media/SDL
 * thread every pump while a stream with an input controller takes input (not
 * while the stream menu is open), so the webOS port also uses it to send the
 * Magic Remote pointer as the host's mouse (pointer.h), which upstream has no
 * path for. */
#include "platform/sensors.h"
#include "pointer.h"
#include "remote.h"
#include <SDL.h>
#include <ihslib.h>

bool nsl_webos_stream_input;

void sl_sensors_poll(IHS_Session *session, int joystick_id) {
    (void)joystick_id;
    nsl_webos_stream_input = session != NULL;
    nsl_pointer_flush(session, nsl_webos_video_area(), SDL_GetTicks());
}

/* Stream menu open, stream ended or input disabled: pointer buttons count as
 * released; their Up goes out with the next flush on the same session (a new
 * session starts with all host buttons up). */
void sl_sensors_stop(void) {
    nsl_webos_stream_input = false;
    nsl_pointer_pause();
}
