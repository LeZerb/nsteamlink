/* Host test of the remote/controller hand-over (events.c) against a small fake
 * SDL: a joystick list and an event queue that, like SDL, also announces the
 * controllers that are already connected at start.
 * Built with -DNSL_PLATFORM_OVERRIDE=webos on the PC (cmake/platform-webos.cmake). */
#undef NDEBUG
#include "../events.c"
#include <assert.h>
#include <string.h>

/* --- fake SDL --- */
static struct {
    SDL_JoystickID id;
    bool is_virtual;
} pads[8];
static int pad_count;
static SDL_JoystickID next_id;
static SDL_Event queue[64];
static int queue_count;
static Uint32 ticks;
static Uint8 virtual_state[SDL_CONTROLLER_BUTTON_MAX];

int SDL_PushEvent(SDL_Event *e) {
    assert(queue_count < 64);
    queue[queue_count++] = *e;
    return 1;
}
int SDL_PollEvent(SDL_Event *e) {
    if (!queue_count)
        return 0;
    *e = queue[0];
    memmove(queue, queue + 1, (size_t)--queue_count * sizeof(queue[0]));
    return 1;
}
static void announce(Uint32 type, int which) {
    SDL_Event e;
    memset(&e, 0, sizeof(e));
    e.type = type;
    e.cdevice.which = which;
    SDL_PushEvent(&e);
}
static int plug(bool is_virtual) {
    pads[pad_count].id = next_id++;
    pads[pad_count].is_virtual = is_virtual;
    announce(SDL_CONTROLLERDEVICEADDED, pad_count);
    return pad_count++;
}
static void unplug(int index) {
    announce(SDL_CONTROLLERDEVICEREMOVED, pads[index].id);
    memmove(pads + index, pads + index + 1, (size_t)(--pad_count - index) * sizeof(pads[0]));
}
static bool valid(int i) {
    return i >= 0 && i < pad_count;
}
int SDL_NumJoysticks(void) { return pad_count; }
SDL_bool SDL_IsGameController(int i) { return valid(i) ? SDL_TRUE : SDL_FALSE; }
SDL_bool SDL_JoystickIsVirtual(int i) {
    return valid(i) && pads[i].is_virtual ? SDL_TRUE : SDL_FALSE;
}
SDL_JoystickID SDL_JoystickGetDeviceInstanceID(int i) { return valid(i) ? pads[i].id : -1; }
int SDL_JoystickAttachVirtualEx(const SDL_VirtualJoystickDesc *d) {
    (void)d;
    memset(virtual_state, 0, sizeof(virtual_state));
    return plug(true);
}
int SDL_JoystickDetachVirtual(int i) {
    unplug(i);
    return 0;
}
static SDL_JoystickID opened;
SDL_Joystick *SDL_JoystickOpen(int i) {
    opened = pads[i].id;
    return (SDL_Joystick *)&opened;
}
void SDL_JoystickClose(SDL_Joystick *j) { (void)j; }
SDL_JoystickID SDL_JoystickInstanceID(SDL_Joystick *j) { return *(SDL_JoystickID *)j; }
int SDL_JoystickSetVirtualButton(SDL_Joystick *j, int b, Uint8 v) {
    (void)j;
    virtual_state[b] = v;
    return 0;
}
Uint32 SDL_GetTicks(void) { return ticks; }
void *SDL_memset(void *p, int c, size_t n) { return memset(p, c, n); }
SDL_Window *SDL_GetKeyboardFocus(void) { return NULL; }
Uint32 SDL_GetWindowFlags(SDL_Window *w) { (void)w; return 0; }
bool sl_player_input_focus(uint64_t flags) { (void)flags; return false; }
SDL_JoystickGUID SDL_JoystickGetDeviceGUID(int i) {
    SDL_JoystickGUID g;
    (void)i;
    memset(&g, 0, sizeof(g));
    return g;
}
SDL_GameController *SDL_GameControllerOpen(int i) { (void)i; return NULL; }
void SDL_GameControllerClose(SDL_GameController *c) { (void)c; }
int SDL_GameControllerGetNumTouchpads(SDL_GameController *c) { (void)c; return 0; }
const char *SDL_GameControllerNameForIndex(int i) { (void)i; return "test"; }
SDL_GameControllerType SDL_GameControllerTypeForIndex(int i) {
    (void)i;
    return SDL_CONTROLLER_TYPE_XBOX360;
}
Uint16 SDL_JoystickGetDeviceVendor(int i) { (void)i; return 0; }
Uint16 SDL_JoystickGetDeviceProduct(int i) { (void)i; return 0; }

/* --- the rest of the port, unused here --- */
bool nsl_webos_stream_input, nsl_webos_inputlog;
bool nsl_pointer_active(uint32_t now) { (void)now; return false; }
void nsl_pointer_motion(float x, float y, uint32_t now) { (void)x; (void)y; (void)now; }
void nsl_pointer_button(IHS_StreamInputMouseButton b, int s, bool down) {
    (void)b; (void)s; (void)down;
}
void nsl_pointer_wheel(int x, int y) { (void)x; (void)y; }
void nsl_pointer_touchpad(int f, nsl_touch_phase p, float x, float y, float s, uint32_t now) {
    (void)f; (void)p; (void)x; (void)y; (void)s; (void)now;
}
bool nsl_touchpad_evdev_open(uint16_t v, uint16_t p) { (void)v; (void)p; return false; }
void nsl_touchpad_evdev_poll(nsl_touchpad_sink sink) { (void)sink; }
void nsl_touchpad_evdev_close(nsl_touchpad_sink sink) { (void)sink; }

/* Takes all events as media.c does: it opens the first controller when one is
 * added and has none, and closes it when that one is removed. */
static SDL_JoystickID upstream;
static void pump(void) {
    SDL_Event e;
    while (sl_events_next(&e)) {
        if (e.type == SDL_CONTROLLERDEVICEADDED && upstream < 0 && pad_count)
            upstream = pads[0].id;
        if (e.type == SDL_CONTROLLERDEVICEREMOVED && e.cdevice.which == upstream)
            upstream = -1;
    }
}
static void start(int connected) {
    pad_count = queue_count = 0;
    next_id = 0;
    upstream = -1;
    for (int i = 0; i < connected; ++i)
        plug(false);
    sl_events_init();
    pump();
}
static void stop(void) {
    sl_events_shutdown();
    detached_id = -1;
}
static void key_press(int scancode, bool down) {
    SDL_Event e;
    memset(&e, 0, sizeof(e));
    e.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    e.key.keysym.scancode = (SDL_Scancode)scancode;
    SDL_PushEvent(&e);
    ticks += 100;
    pump();
}
/* Without a controller the remote is the one gamepad, and its keys reach it. */
static void expect_remote(void) {
    assert(pad_count == 1 && pads[0].is_virtual && remote && upstream == pads[0].id);
    key_press(NSL_WEBOS_SC_RED, true);
    assert(virtual_state[SDL_CONTROLLER_BUTTON_Y]);
    key_press(NSL_WEBOS_SC_RED, false);
    assert(!virtual_state[SDL_CONTROLLER_BUTTON_Y]);
}
static void expect_controller(void) {
    assert(pad_count >= 1 && !remote && upstream >= 0);
    for (int i = 0; i < pad_count; ++i)
        assert(!pads[i].is_virtual);
}

int main(void) {
    start(0); /* no controller, then one comes and goes a few times */
    expect_remote();
    for (int i = 0; i < 4; ++i) {
        plug(false);
        pump();
        expect_controller();
        unplug(0);
        pump();
        expect_remote();
    }
    stop();

    start(1); /* connected before the start: announced although already known */
    expect_controller();
    unplug(0);
    pump();
    expect_remote();
    plug(false);
    pump();
    expect_controller();
    unplug(0);
    pump();
    expect_remote();
    stop();

    start(1); /* drops and returns before the events are read */
    unplug(0);
    plug(false);
    pump();
    expect_controller();
    unplug(0);
    pump();
    expect_remote();
    plug(false); /* only there for a moment */
    for (int i = 0; i < pad_count; ++i)
        if (!pads[i].is_virtual)
            unplug(i);
    pump();
    expect_remote();
    stop();

    start(2); /* the remote returns only after the last one */
    unplug(0);
    pump();
    assert(pad_count == 1 && !remote); /* upstream opens the other one only when re-added */
    unplug(0);
    pump();
    expect_remote();
    stop();
    puts("events_test: ok");
    return 0;
}
