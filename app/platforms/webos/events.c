/* webOS platform layer: event pump.
 *
 * Delegates to the desktop SDL pump (renamed to sl_desktop_*) and adapts the
 * TV remote. Upstream forwards only game-controller input to Steam, so the
 * remote is exposed as an SDL *virtual game controller*: the shared code then
 * uses it like any gamepad (UI navigation and Steam input) without knowing
 * about webOS.
 *
 *   Arrows -> D-pad          OK   -> A
 *   Back   -> B
 *   P-     -> left shoulder (previous host)
 *   P+     -> right shoulder (next host)
 *   Colour keys (color_button):  in a stream       outside
 *     Red                        X                 Y (open Steam)
 *     Green                      Y                 Guide
 *     Yellow                     Guide (Steam)     Help, and closes it again
 *     Blue                       nsteamlink menu,  X (settings)
 *                                and closes it again
 *   every other remote/keyboard key is ignored
 *
 * The UI uses A/B/X/Y and the shoulders for navigation; the mapping exposes
 * exactly those so the whole menu is reachable from the remote.
 *
 * Pointer: in the menus the Magic Remote pointer reaches upstream unchanged
 * (left button as touch). While a stream takes input it is the host's mouse
 * instead (pointer.h): movement, mouse buttons and wheel go to pointer.c, and
 * OK is the left button while the pointer is active (moved within the last
 * NSL_WEBOS_POINTER_IDLE_MS), otherwise A. A controller touchpad moves the host
 * mouse (relative, taps click; touchpad_event). NSL_WEBOS_INPUTLOG=1 logs pointer,
 * wheel, key and controller touchpad events with what was made of them.
 *
 * A real gamepad takes precedence: while one is connected the virtual remote
 * controller is detached, because upstream drives the first controller only.
 * Remote keys then arrive as button events of that controller (remote_button),
 * so both stay usable in the menus.
 */
#define sl_events_init sl_desktop_events_init
#define sl_events_shutdown sl_desktop_events_shutdown
#define sl_events_next sl_desktop_events_next
#include "../desktop/events.c"
#undef sl_events_init
#undef sl_events_shutdown
#undef sl_events_next

#include "input_glyphs.h"
#include "pointer.h"
#include "remote.h"
#include "touchpad_evdev.h"
#include "webos_config.h"
#include <stdio.h>
#include <stdlib.h>

/* Which device last produced input; the UI draws its button symbols for it
 * (see input_glyphs.h). Start on the controller only when one is already
 * connected, otherwise the remote, then follow whichever device the next key
 * is pressed on. While a real controller is attached the remote is detached
 * (see below), so only one device ever sends input at a time. */
static sl_glyph_style active_glyphs = SL_GLYPHS_REMOTE;
sl_glyph_style sl_platform_glyph_style(void) {
    return active_glyphs;
}

/* Make of the connected controller, or of the last one (see input_glyphs.h). */
static sl_pad_family pad_family = SL_PAD_UNKNOWN;
static bool pad_seen; /* any controller since the start, also of an unknown make */

static SDL_Joystick *remote;
static SDL_JoystickID remote_id = -1;
static SDL_JoystickID detached_id = -1; /* the remote's own pending REMOVED event */
static SDL_Event deferred;
static bool have_deferred;
static SDL_JoystickID reinjected = -1; /* ADDED event re-queued behind the remote's removal */

/* Real controllers connected right now. Always asked of SDL, never counted from
 * the events: SDL also announces (ADDED) the controllers already connected at
 * start, and one counted twice would keep the remote detached for good once it
 * disconnects. */
static int real_pads(void) {
    int n = 0;
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i) && !SDL_JoystickIsVirtual(i))
            ++n;
    return n;
}

static sl_pad_family family_of(SDL_GameControllerType type) {
    switch (type) {
    case SDL_CONTROLLER_TYPE_XBOX360:
    case SDL_CONTROLLER_TYPE_XBOXONE:
        return SL_PAD_XBOX;
    case SDL_CONTROLLER_TYPE_PS3:
    case SDL_CONTROLLER_TYPE_PS4:
    case SDL_CONTROLLER_TYPE_PS5:
        return SL_PAD_PLAYSTATION;
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return SL_PAD_NINTENDO;
    default:
        return SL_PAD_UNKNOWN;
    }
}

/* The first connected controller of a known make; unknown only if there is no
 * such one among them. Without any, the last one's make stays. */
static void pad_family_update(void) {
    bool any = false;
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (!SDL_IsGameController(i) || SDL_JoystickIsVirtual(i))
            continue;
        pad_seen = true;
        sl_pad_family family = family_of(SDL_GameControllerTypeForIndex(i));
        if (family != SL_PAD_UNKNOWN) {
            pad_family = family;
            return;
        }
        any = true;
    }
    if (any)
        pad_family = SL_PAD_UNKNOWN;
}

/* Asked while the hint is drawn (same thread): looks at what is connected right
 * now, whichever device started the stream and whatever events are pending. */
sl_pad_family sl_platform_pad_family(void) {
    pad_family_update();
    return pad_family;
}

static void remote_attach(void) {
    if (remote)
        return;
    SDL_VirtualJoystickDesc desc;
    SDL_zero(desc);
    desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
    desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
    /* No button_mask: SDL then maps raw button i to controller button i
     * (a mask would renumber the raw buttons). Unused buttons stay released. */
    desc.nbuttons = SDL_CONTROLLER_BUTTON_MAX;
    /* What Steam takes the remote for, and so which button symbols games show: a
     * PlayStation controller (DualShock 4) if the last controller was one or none
     * was seen yet, otherwise an Xbox 360 controller. Not a DualSense: ihslib
     * announces that one with features the remote does not have. */
    bool playstation = !pad_seen || pad_family == SL_PAD_PLAYSTATION;
    desc.vendor_id = playstation ? 0x054c : 0x045e;
    desc.product_id = playstation ? 0x09cc : 0x028e;
    desc.name = "webOS Remote";
    int index = SDL_JoystickAttachVirtualEx(&desc);
    if (index < 0)
        return;
    remote = SDL_JoystickOpen(index);
    if (!remote) {
        SDL_JoystickDetachVirtual(index);
        return;
    }
    remote_id = SDL_JoystickInstanceID(remote);
}

static void remote_detach(void) {
    if (!remote)
        return;
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_JoystickGetDeviceInstanceID(i) == remote_id) {
            detached_id = remote_id;
            SDL_JoystickClose(remote);
            SDL_JoystickDetachVirtual(i);
            break;
        }
    remote = NULL;
    remote_id = -1;
}

/* Marks controller-button events this file synthesises for the remote. */
#define REMOTE_EVENT_MARK 0xA5

static void remote_button(SDL_GameControllerButton button, bool pressed) {
    if (remote) {
        SDL_JoystickSetVirtualButton(remote, button, pressed ? SDL_PRESSED : SDL_RELEASED);
        return;
    }
    /* A real controller is attached, so the virtual remote is detached (upstream
     * drives one controller). Keep the remote usable: deliver its key as a
     * button event of that controller, marked so the symbols still follow the
     * remote. Menus run on these events; a stream may poll the controller's own
     * state instead, so in a stream the remote is best-effort here. */
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i) && !SDL_JoystickIsVirtual(i)) {
            SDL_Event e;
            SDL_zero(e);
            e.type = pressed ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
            e.cbutton.which = SDL_JoystickGetDeviceInstanceID(i);
            e.cbutton.button = (Uint8)button;
            e.cbutton.state = pressed ? SDL_PRESSED : SDL_RELEASED;
            e.cbutton.padding1 = REMOTE_EVENT_MARK;
            SDL_PushEvent(&e);
            return;
        }
}

/* Each remote press is held at least MIN_PRESS_MS. A key can arrive as press
 * and release in the same event batch (a quick tap, or webOS delivering the
 * pair together); SDL samples the virtual controller only between batches,
 * so the press would be lost - for the menus, and for Steam, which reads the
 * controller *state* while streaming (media.c). The release is deferred
 * instead (remote_poll). */
#ifndef MIN_PRESS_MS
#define MIN_PRESS_MS 80
#endif
static Uint32 pressed_at[SDL_CONTROLLER_BUTTON_MAX];
static bool release_pending[SDL_CONTROLLER_BUTTON_MAX];

static void remote_key(SDL_GameControllerButton button, bool down) {
    Uint32 now = SDL_GetTicks();
    if (down) {
        pressed_at[button] = now;
        release_pending[button] = false;
        remote_button(button, true);
    } else if (now - pressed_at[button] < MIN_PRESS_MS)
        release_pending[button] = true;
    else
        remote_button(button, false);
}

static void remote_poll(void) {
    Uint32 now = SDL_GetTicks();
    for (int b = 0; b < SDL_CONTROLLER_BUTTON_MAX; ++b)
        if (release_pending[b] && now - pressed_at[b] >= MIN_PRESS_MS) {
            release_pending[b] = false;
            remote_button((SDL_GameControllerButton)b, false);
        }
}

/* NSL_WEBOS_KEYLOG=1 logs every remote key event (diagnostics). */
static bool keylog;

/* One key opens the nsteamlink menu. Upstream opens it when Minus and Plus
 * (Back and Start) are held together for 800 ms (input_router.c, in a stream);
 * the key presses both and keeps them held long enough, so a short press
 * suffices. On the home screen the two buttons open Help (ui_model.c). */
#define MENU_HOLD_MS 900
static Uint32 menu_until;
static bool menu_active, menu_key_down;

static void menu_press(void) {
    if (menu_active)
        return;
    menu_active = true;
    menu_until = SDL_GetTicks() + MENU_HOLD_MS;
    remote_button(SDL_CONTROLLER_BUTTON_BACK, true);
    remote_button(SDL_CONTROLLER_BUTTON_START, true);
}

/* The menu key toggles the menu: it holds Minus+Plus (menu_press), which opens the
 * stream menu and, while the menu or one of its dialogs is open, closes it
 * again (input_router.c). On the home screen it does the same with Help. */
static void menu_key(bool down) {
    if (down)
        menu_press();
    menu_key_down = down;
}

/* What a colour key is right now. In a stream, also with its menu open, Blue is
 * the menu key, as it opens the settings on the home screen. */
#define MENU_KEY (-1)
static bool streaming;

void sl_platform_streaming(bool on) {
    streaming = on;
}

static int color_button(int scancode) {
    switch (scancode) {
    case NSL_WEBOS_SC_RED:
        return streaming ? SDL_CONTROLLER_BUTTON_X : SDL_CONTROLLER_BUTTON_Y;
    case NSL_WEBOS_SC_GREEN:
        return streaming ? SDL_CONTROLLER_BUTTON_Y : SDL_CONTROLLER_BUTTON_GUIDE;
    case NSL_WEBOS_SC_YELLOW:
        return streaming ? SDL_CONTROLLER_BUTTON_GUIDE : MENU_KEY;
    default: /* Blue */
        return streaming ? MENU_KEY : SDL_CONTROLLER_BUTTON_X;
    }
}

/* The release goes to what the press was, also if a stream began or ended since. */
static void color_key(int scancode, bool down) {
    static int pressed[4] = {SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_GUIDE, MENU_KEY,
                             SDL_CONTROLLER_BUTTON_X};
    int *button = &pressed[scancode - NSL_WEBOS_SC_RED];
    if (down)
        *button = color_button(scancode);
    if (*button == MENU_KEY)
        menu_key(down);
    else
        remote_key((SDL_GameControllerButton)*button, down);
}

/* OK: the host's left mouse button while a stream takes input and the pointer
 * is active (webOS shows it), otherwise A. The release goes wherever the press
 * went, also if the pointer has gone idle or the stream menu opened since. */
static bool ok_mouse;

static void ok_key(bool down) {
    if (down)
        ok_mouse = nsl_webos_stream_input && nsl_pointer_active(SDL_GetTicks());
    if (nsl_webos_inputlog)
        fprintf(stderr, "[nsteamlink] input: OK %s -> %s\n", down ? "down" : "up",
                ok_mouse ? "mouse left" : "A");
    if (ok_mouse)
        nsl_pointer_button(IHS_MOUSE_BUTTON_LEFT, NSL_POINTER_SRC_OK, down);
    else
        remote_key(SDL_CONTROLLER_BUTTON_A, down);
}

static IHS_StreamInputMouseButton mouse_button(Uint8 button) {
    switch (button) {
    case SDL_BUTTON_LEFT:
        return IHS_MOUSE_BUTTON_LEFT;
    case SDL_BUTTON_RIGHT:
        return IHS_MOUSE_BUTTON_RIGHT;
    case SDL_BUTTON_MIDDLE:
        return IHS_MOUSE_BUTTON_MIDDLE;
    case SDL_BUTTON_X1:
        return IHS_MOUSE_BUTTON_X1;
    case SDL_BUTTON_X2:
        return IHS_MOUSE_BUTTON_X2;
    default:
        return 0;
    }
}

/* Pointer events: to the host mouse while a stream takes input (consumed),
 * otherwise on to upstream unchanged. Returns false if consumed. */
static Uint32 motion_logged_at;
static unsigned motion_unlogged;

static bool pointer_event(const SDL_Event *e) {
    Uint32 now = SDL_GetTicks();
    bool stream = nsl_webos_stream_input;
    switch (e->type) {
    case SDL_MOUSEMOTION:
        if (e->motion.which == SDL_TOUCH_MOUSEID)
            return true;
        nsl_pointer_motion((float)e->motion.x, (float)e->motion.y, now);
        ++motion_unlogged;
        if (nsl_webos_inputlog && now - motion_logged_at >= 250) {
            fprintf(stderr, "[nsteamlink] input: pointer %d,%d (%u moves) -> %s\n", e->motion.x,
                    e->motion.y, motion_unlogged, stream ? "mouse pos" : "upstream");
            motion_logged_at = now;
            motion_unlogged = 0;
        }
        return !stream;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP: {
        if (e->button.which == SDL_TOUCH_MOUSEID)
            return true;
        bool down = e->type == SDL_MOUSEBUTTONDOWN;
        IHS_StreamInputMouseButton b = mouse_button(e->button.button);
        if (down) /* a click means the pointer is shown */
            nsl_pointer_motion((float)e->button.x, (float)e->button.y, now);
        if (nsl_webos_inputlog)
            fprintf(stderr, "[nsteamlink] input: mouse button %d %s at %d,%d -> %s\n",
                    e->button.button, down ? "down" : "up", e->button.x, e->button.y,
                    !stream ? "upstream" : b ? "mouse button" : "swallowed");
        if (!stream)
            return true;
        if (b)
            nsl_pointer_button(b, NSL_POINTER_SRC_MOUSE, down);
        return false;
    }
    case SDL_MOUSEWHEEL: {
        if (e->wheel.which == SDL_TOUCH_MOUSEID)
            return true;
        int sign = e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1;
        if (nsl_webos_inputlog)
            fprintf(stderr, "[nsteamlink] input: wheel %d,%d -> %s\n", e->wheel.x, e->wheel.y,
                    stream ? "mouse wheel" : "upstream");
        if (!stream)
            return true;
        nsl_pointer_wheel(sign * e->wheel.x, sign * e->wheel.y);
        return false;
    }
    default:
        return true;
    }
}

/* Controller touchpad (DualShock 4 / DualSense): while a stream takes input,
 * one finger moves the host mouse (relative, pointer.c), a one-finger tap is a
 * left click and a two-finger tap a right click; no wheel. Pressing the pad
 * stays a controller button. Elsewhere ignored. */
static Uint32 touchpad_logged_at;
static float touchpad_speed = NSL_WEBOS_TOUCHPAD_SPEED;

static void touchpad_touch(int finger, nsl_touch_phase phase, float x, float y) {
    Uint32 now = SDL_GetTicks();
    bool stream = nsl_webos_stream_input;
    if (stream)
        nsl_pointer_touchpad(finger, phase, x, y, touchpad_speed, now);
    if (!nsl_webos_inputlog || (phase == NSL_TOUCH_MOVE && now - touchpad_logged_at < 250))
        return;
    touchpad_logged_at = now;
    fprintf(stderr, "[nsteamlink] input: touchpad %s finger %d at %.3f,%.3f -> %s\n",
            phase == NSL_TOUCH_DOWN ? "down" : phase == NSL_TOUCH_UP ? "up" : "motion",
            finger, x, y, !stream ? "ignored (no stream)" : "mouse");
}

static void touchpad_event(const SDL_Event *e) {
    if (e->ctouchpad.touchpad == 0)
        touchpad_touch(e->ctouchpad.finger,
                       e->type == SDL_CONTROLLERTOUCHPADDOWN ? NSL_TOUCH_DOWN
                       : e->type == SDL_CONTROLLERTOUCHPADUP ? NSL_TOUCH_UP
                                                             : NSL_TOUCH_MOVE,
                       e->ctouchpad.x, e->ctouchpad.y);
}

/* Without hidraw SDL has the controller but not its touchpad; read that from the
 * kernel's touchpad device instead (touchpad_evdev.h). The device can appear a
 * moment after the controller, so opening it is retried for a few seconds. */
#define TOUCHPAD_RETRY_MS 500
#define TOUCHPAD_TRIES 10
static Uint16 touchpad_vendor, touchpad_product;
static SDL_JoystickID touchpad_pad = -1;
static int touchpad_tries;
static Uint32 touchpad_next_try;

static void touchpad_want(int index, int sdl_touchpads) {
    if (sdl_touchpads != 0 || touchpad_pad >= 0)
        return;
    SDL_GameControllerType type = SDL_GameControllerTypeForIndex(index);
    if (type != SDL_CONTROLLER_TYPE_PS4 && type != SDL_CONTROLLER_TYPE_PS5)
        return;
    touchpad_vendor = SDL_JoystickGetDeviceVendor(index);
    touchpad_product = SDL_JoystickGetDeviceProduct(index);
    touchpad_pad = SDL_JoystickGetDeviceInstanceID(index);
    touchpad_tries = TOUCHPAD_TRIES;
    touchpad_next_try = SDL_GetTicks();
}

static void touchpad_drop(void) {
    nsl_touchpad_evdev_close(touchpad_touch);
    touchpad_pad = -1;
    touchpad_tries = 0;
}

static void touchpad_poll(void) {
    if (touchpad_tries > 0 && SDL_TICKS_PASSED(SDL_GetTicks(), touchpad_next_try)) {
        touchpad_next_try = SDL_GetTicks() + TOUCHPAD_RETRY_MS;
        --touchpad_tries;
        if (nsl_touchpad_evdev_open(touchpad_vendor, touchpad_product))
            touchpad_tries = 0;
    }
    nsl_touchpad_evdev_poll(touchpad_touch);
}

/* Takes note of a connected controller: one log line, so a log shows whether SDL sees a
 * touchpad on the TV: SDL type, driver (HIDAPI GUIDs carry 'h' in byte 14)
 * and touchpad count. */
static void controller_added(int index) {
    SDL_JoystickGUID guid = SDL_JoystickGetDeviceGUID(index);
    int touchpads = -1;
    SDL_GameController *c = SDL_GameControllerOpen(index); /* refcounted */
    if (c) {
        touchpads = SDL_GameControllerGetNumTouchpads(c);
        SDL_GameControllerClose(c);
    }
    const char *name = SDL_GameControllerNameForIndex(index);
    fprintf(stderr,
            "[nsteamlink] controller: \"%s\" type %d vid %04x pid %04x driver %s touchpads %d\n",
            name ? name : "?", (int)SDL_GameControllerTypeForIndex(index),
            SDL_JoystickGetDeviceVendor(index), SDL_JoystickGetDeviceProduct(index),
            guid.data[14] == 'h' ? "hidapi" : "other", touchpads);
    touchpad_want(index, touchpads);
}

static void menu_poll(void) {
    if (menu_active && !menu_key_down && SDL_TICKS_PASSED(SDL_GetTicks(), menu_until)) {
        remote_button(SDL_CONTROLLER_BUTTON_BACK, false);
        remote_button(SDL_CONTROLLER_BUTTON_START, false);
        menu_active = false;
    }
}

void sl_events_init(void) {
    sl_desktop_events_init();
    have_deferred = false;
    menu_active = menu_key_down = false;
    SDL_zeroa(release_pending);
    const char *log = getenv("NSL_WEBOS_KEYLOG");
    keylog = log && *log == '1';
    reinjected = detached_id = -1;
    log = getenv("NSL_WEBOS_INPUTLOG");
    nsl_webos_inputlog = log && *log == '1';
    keylog = keylog || nsl_webos_inputlog; /* the input log includes every key */
    const char *speed = getenv("NSL_WEBOS_TOUCHPAD_SPEED");
    touchpad_speed = speed && atof(speed) > 0 ? (float)atof(speed) : NSL_WEBOS_TOUCHPAD_SPEED;
    ok_mouse = streaming = false;
    bool pads = real_pads() > 0;
    pad_family = SL_PAD_UNKNOWN;
    pad_seen = false;
    pad_family_update();
    active_glyphs = pads ? SL_GLYPHS_CONTROLLER : SL_GLYPHS_REMOTE;
    if (!pads)
        remote_attach();
}

void sl_events_shutdown(void) {
    touchpad_drop();
    remote_detach();
    sl_desktop_events_shutdown();
}

/* Returns false if the event is consumed. */
static bool translate(SDL_Event *event) {
    switch (event->type) {
    case SDL_CONTROLLERDEVICEADDED:
        if (SDL_JoystickIsVirtual(event->cdevice.which))
            return true;
        if (SDL_JoystickGetDeviceInstanceID(event->cdevice.which) == reinjected) {
            reinjected = -1;
            return true;
        }
        controller_added(event->cdevice.which);
        pad_family_update();
        if (remote && real_pads() > 0) {
            /* Upstream keeps its current controller: remove the remote first
             * (queues its REMOVED event), then deliver this ADDED after it. */
            SDL_JoystickID added = SDL_JoystickGetDeviceInstanceID(event->cdevice.which);
            remote_detach();
            for (int i = 0; i < SDL_NumJoysticks(); ++i)
                if (SDL_JoystickGetDeviceInstanceID(i) == added)
                    event->cdevice.which = i;
            reinjected = added;
            SDL_PushEvent(event);
            return false;
        }
        return true;
    case SDL_CONTROLLERDEVICEREMOVED:
        if (event->cdevice.which == remote_id)
            return true;
        if (event->cdevice.which == detached_id) {
            detached_id = -1;
            return true;
        }
        pad_family_update();
        if (event->cdevice.which == touchpad_pad)
            touchpad_drop();
        if (!remote && real_pads() == 0) {
            /* Pass the removal now, bring the remote back right after it. */
            deferred = *event;
            have_deferred = true;
            return false;
        }
        return true;
    case SDL_CONTROLLERBUTTONDOWN:
        /* A real controller was used (not the virtual remote, nor a remote key
         * delivered through the controller by remote_button). */
        if (event->cbutton.which != remote_id && event->cbutton.padding1 != REMOTE_EVENT_MARK)
            active_glyphs = SL_GLYPHS_CONTROLLER;
        return true;
    case SDL_KEYDOWN:
    case SDL_KEYUP: {
        bool down = event->type == SDL_KEYDOWN;
        if (keylog)
            fprintf(stderr, "[nsteamlink] key %s scancode %d sym 0x%x repeat %d t=%u\n",
                    down ? "down" : "up", (int)event->key.keysym.scancode,
                    (unsigned)event->key.keysym.sym, event->key.repeat, SDL_GetTicks());
        if (down)
            active_glyphs = SL_GLYPHS_REMOTE; /* any remote key */
        if (event->key.repeat)
            return false;
        switch ((int)event->key.keysym.scancode) {
        case SDL_SCANCODE_UP:
            remote_key(SDL_CONTROLLER_BUTTON_DPAD_UP, down);
            break;
        case SDL_SCANCODE_DOWN:
            remote_key(SDL_CONTROLLER_BUTTON_DPAD_DOWN, down);
            break;
        case SDL_SCANCODE_LEFT:
            remote_key(SDL_CONTROLLER_BUTTON_DPAD_LEFT, down);
            break;
        case SDL_SCANCODE_RIGHT:
            remote_key(SDL_CONTROLLER_BUTTON_DPAD_RIGHT, down);
            break;
        case SDL_SCANCODE_RETURN:
        case SDL_SCANCODE_KP_ENTER:
            ok_key(down);
            break;
        case NSL_WEBOS_SC_BACK:
            remote_key(SDL_CONTROLLER_BUTTON_B, down);
            break;
        case NSL_WEBOS_SC_RED:
        case NSL_WEBOS_SC_GREEN:
        case NSL_WEBOS_SC_YELLOW:
        case NSL_WEBOS_SC_BLUE:
            color_key((int)event->key.keysym.scancode, down);
            break;
        case NSL_WEBOS_SC_CH_DOWN:
            remote_key(SDL_CONTROLLER_BUTTON_LEFTSHOULDER, down);
            break;
        case NSL_WEBOS_SC_CH_UP:
            remote_key(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, down);
            break;
        default:
            break;
        }
        return false; /* keys never reach the shared code directly */
    }
    case SDL_TEXTINPUT:
    case SDL_TEXTEDITING:
        return false;
    case SDL_MOUSEMOTION:
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
    case SDL_MOUSEWHEEL:
        return pointer_event(event);
    case SDL_CONTROLLERTOUCHPADDOWN:
    case SDL_CONTROLLERTOUCHPADMOTION:
    case SDL_CONTROLLERTOUCHPADUP:
        touchpad_event(event);
        return true;
    default:
        return true;
    }
}

bool sl_events_next(SDL_Event *event) {
    remote_poll();
    menu_poll();
    touchpad_poll();
    if (have_deferred) {
        *event = deferred;
        have_deferred = false;
        remote_attach(); /* queues the remote's ADDED after this removal */
        return true;
    }
    for (;;) {
        if (!sl_desktop_events_next(event))
            return false;
        if (translate(event))
            return true;
        if (have_deferred)
            return sl_events_next(event);
    }
}
