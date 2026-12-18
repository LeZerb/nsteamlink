#pragma once
/* Controller touchpad read from the kernel's own input device.
 *
 * SDL reports a DualShock 4 / DualSense touchpad only through its HIDAPI
 * driver, which needs /dev/hidraw*. webOS copies those nodes into the app's
 * sandbox when it creates the sandbox, so they are missing if no controller was
 * connected then. SDL falls back to /dev/input/event*, which has the buttons
 * and sticks but no touchpad. The kernel (hid-sony, hid-playstation) exposes the
 * touchpad as a separate input device "<controller> Touchpad"; this reads it.
 *
 * The decoder is plain C without SDL so a host test can drive it
 * (app/platforms/webos/tests/touchpad_evdev_test.c). */
#include "pointer.h"
#include <linux/input.h>

enum { NSL_TOUCHPAD_FINGERS = 2 };

typedef void (*nsl_touchpad_sink)(int finger, nsl_touch_phase phase, float x, float y);

/* Multitouch protocol B; changes are reported at each SYN_REPORT. */
typedef struct nsl_touchpad_decoder {
    int min_x, max_x, min_y, max_y;
    int slot;
    bool dropped; /* the kernel lost events: skip to the next SYN_REPORT */
    struct {
        bool down, reported, restarted, moved;
        int x, y;
    } finger[NSL_TOUCHPAD_FINGERS];
} nsl_touchpad_decoder;

void nsl_touchpad_decode(nsl_touchpad_decoder *d, const struct input_event *e,
                         nsl_touchpad_sink sink);
/* Reports every finger still down as lifted. */
void nsl_touchpad_release(nsl_touchpad_decoder *d, nsl_touchpad_sink sink);

/* Opens the touchpad of the controller with this USB/Bluetooth id, if the
 * kernel has one. Returns false if there is none (yet) or it cannot be read. */
bool nsl_touchpad_evdev_open(uint16_t vendor, uint16_t product);
bool nsl_touchpad_evdev_is_open(void);
/* Reads what is pending, never blocks. Closes itself when the device is gone. */
void nsl_touchpad_evdev_poll(nsl_touchpad_sink sink);
void nsl_touchpad_evdev_close(nsl_touchpad_sink sink);
