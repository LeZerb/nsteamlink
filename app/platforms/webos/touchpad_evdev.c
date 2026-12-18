#include "touchpad_evdev.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static float normalized(int value, int min, int max) {
    if (max <= min)
        return 0.f;
    float v = (float)(value - min) / (float)(max - min);
    return v < 0.f ? 0.f : v > 1.f ? 1.f : v;
}

static void report(nsl_touchpad_decoder *d, nsl_touchpad_sink sink) {
    for (int i = 0; i < NSL_TOUCHPAD_FINGERS; ++i) {
        float x = normalized(d->finger[i].x, d->min_x, d->max_x);
        float y = normalized(d->finger[i].y, d->min_y, d->max_y);
        if (d->finger[i].reported && (!d->finger[i].down || d->finger[i].restarted)) {
            d->finger[i].reported = false;
            sink(i, NSL_TOUCH_UP, x, y);
        }
        if (d->finger[i].down && !d->finger[i].reported) {
            d->finger[i].reported = true;
            sink(i, NSL_TOUCH_DOWN, x, y);
        } else if (d->finger[i].down && d->finger[i].moved)
            sink(i, NSL_TOUCH_MOVE, x, y);
        d->finger[i].moved = d->finger[i].restarted = false;
    }
}

void nsl_touchpad_release(nsl_touchpad_decoder *d, nsl_touchpad_sink sink) {
    for (int i = 0; i < NSL_TOUCHPAD_FINGERS; ++i)
        d->finger[i].down = false;
    report(d, sink);
}

void nsl_touchpad_decode(nsl_touchpad_decoder *d, const struct input_event *e,
                         nsl_touchpad_sink sink) {
    if (e->type == EV_SYN) {
        if (e->code == SYN_DROPPED) {
            /* What was missed is unknown: lift the fingers. They count again
             * from their next touch. */
            nsl_touchpad_release(d, sink);
            d->dropped = true;
        } else if (e->code == SYN_REPORT) {
            if (!d->dropped)
                report(d, sink);
            d->dropped = false;
        }
        return;
    }
    if (e->type != EV_ABS)
        return;
    if (e->code == ABS_MT_SLOT) { /* also while dropped: later events refer to it */
        d->slot = e->value;
        return;
    }
    if (d->dropped || d->slot < 0 || d->slot >= NSL_TOUCHPAD_FINGERS)
        return;
    switch (e->code) {
    case ABS_MT_TRACKING_ID:
        d->finger[d->slot].down = e->value >= 0;
        d->finger[d->slot].restarted = e->value >= 0;
        break;
    case ABS_MT_POSITION_X:
        d->finger[d->slot].x = e->value;
        d->finger[d->slot].moved = true;
        break;
    case ABS_MT_POSITION_Y:
        d->finger[d->slot].y = e->value;
        d->finger[d->slot].moved = true;
        break;
    default:
        break;
    }
}

static int fd = -1;
static nsl_touchpad_decoder decoder;

static bool read_line(const char *path, char *out, int size) {
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    bool ok = fgets(out, size, f) != NULL;
    fclose(f);
    if (ok)
        out[strcspn(out, "\n")] = 0;
    return ok;
}

/* Identified through sysfs, without opening unrelated input devices. */
static bool is_touchpad(int index, uint16_t vendor, uint16_t product) {
    static const char suffix[] = " Touchpad";
    char path[80], value[128];
    snprintf(path, sizeof(path), "/sys/class/input/event%d/device/name", index);
    if (!read_line(path, value, sizeof(value)))
        return false;
    size_t length = strlen(value), tail = sizeof(suffix) - 1;
    if (length < tail || strcmp(value + length - tail, suffix))
        return false;
    snprintf(path, sizeof(path), "/sys/class/input/event%d/device/id/vendor", index);
    if (!read_line(path, value, sizeof(value)) || strtoul(value, NULL, 16) != vendor)
        return false;
    snprintf(path, sizeof(path), "/sys/class/input/event%d/device/id/product", index);
    return read_line(path, value, sizeof(value)) && strtoul(value, NULL, 16) == product;
}

bool nsl_touchpad_evdev_is_open(void) {
    return fd >= 0;
}

bool nsl_touchpad_evdev_open(uint16_t vendor, uint16_t product) {
    if (fd >= 0)
        return true;
    for (int i = 0; i < 64; ++i) {
        if (!is_touchpad(i, vendor, product))
            continue;
        char path[32];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            fprintf(stderr, "[nsteamlink] controller: touchpad %s: %s\n", path, strerror(errno));
            continue;
        }
        struct input_absinfo x, y, slot;
        if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &x) < 0 ||
            ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &y) < 0) {
            close(fd);
            fd = -1;
            continue;
        }
        memset(&decoder, 0, sizeof(decoder));
        decoder.min_x = x.minimum;
        decoder.max_x = x.maximum;
        decoder.min_y = y.minimum;
        decoder.max_y = y.maximum;
        /* The kernel only sends the slot when it changes. */
        if (ioctl(fd, EVIOCGABS(ABS_MT_SLOT), &slot) == 0)
            decoder.slot = slot.value;
        fprintf(stderr, "[nsteamlink] controller: touchpad from %s (%dx%d)\n", path,
                x.maximum - x.minimum + 1, y.maximum - y.minimum + 1);
        return true;
    }
    return false;
}

void nsl_touchpad_evdev_close(nsl_touchpad_sink sink) {
    if (fd < 0)
        return;
    nsl_touchpad_release(&decoder, sink);
    close(fd);
    fd = -1;
}

void nsl_touchpad_evdev_poll(nsl_touchpad_sink sink) {
    struct input_event events[32];
    while (fd >= 0) {
        ssize_t n = read(fd, events, sizeof(events));
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && errno == EAGAIN)
            return;
        if (n < (ssize_t)sizeof(events[0])) { /* ENODEV: controller gone */
            nsl_touchpad_evdev_close(sink);
            return;
        }
        for (size_t i = 0; i < (size_t)n / sizeof(events[0]); ++i)
            nsl_touchpad_decode(&decoder, &events[i], sink);
        if ((size_t)n < sizeof(events))
            return;
    }
}
