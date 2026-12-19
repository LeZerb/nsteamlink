# NSteamLink on LG webOS

This port runs NSteamLink as a native app on LG webOS TVs. It is built so that updates from
upstream ([kxn/nsteamlink](https://github.com/kxn/nsteamlink)) can be merged with as few
conflicts as possible.

## Principle: upstream stays platform-neutral, webOS is a platform of its own

NSteamLink already has a platform abstraction:

| Layer | Interface | Switch | Desktop | **webOS** |
|---|---|---|---|---|
| System (paths, fonts, locale, hints) | `src/platform/system.h` | `platforms/switch/system.c` | `platforms/desktop/system.c` | `platforms/webos/system.c` → delegates to desktop |
| Events / input lifecycle | `src/platform/events.h`, `events_backend.h` | `platforms/switch/events.c` | `platforms/desktop/events.c` | `platforms/webos/events.c` → delegates to desktop + remote mapping |
| Sensors | `src/platform/sensors.h` | libnx IMU | SDL events | `platforms/webos/sensors.c`: SDL events as on desktop |
| HOME shortcut | `src/platform/shortcut.h` | NSP installer | stub | = desktop |
| Graphics | `src/platform/gfx.h` | deko3d | SDL2 renderer | `platforms/webos/gfx.c` → delegates to desktop, transparent over the video plane |
| Video decoder | `platforms/common/video_pipeline.h` | FFmpeg (nvtegra) | FFmpeg | `platforms/webos/video_pipeline.c`: NDL hardware, FFmpeg fallback |

The build already picks files via `platforms/${NSL_PLATFORM}/…`. Every `#ifdef __SWITCH__` in the
shared code has a Linux branch, which webOS gets automatically. Most of the port therefore needs
no change to shared code. The changes it does make are listed in
[WEBOS-CHANGES.md](WEBOS-CHANGES.md).

### Delegation instead of copies

`platforms/webos/system.c` and `events.c` compile the desktop file in with renamed symbols:

```c
#define sl_system_data_dir sl_desktop_system_data_dir
#include "../desktop/system.c"
#undef  sl_system_data_dir
const char *sl_system_data_dir(void) { /* webOS variant */ }
```

Only what really differs on the TV is implemented anew. When upstream adds a function to the
desktop platform, webOS gets it automatically. The webOS build only breaks when upstream changes
the *interface* of an overridden function, and then the compiler points at the spot.

`cmake/platform-webos.cmake` swaps upstream sources the same way: `platforms/webos/gfx.c` replaces
the desktop renderer in `nsl_gfx`, and `platforms/webos/video_pipeline.c` replaces the FFmpeg
pipeline in `nsl_video_pipeline` (both include and wrap the upstream file). If upstream renames
one of those files, CMake stops with an error naming it.

## Changes to upstream code

webOS-specific changes to the upstream code are tracked separately in
[WEBOS-CHANGES.md](WEBOS-CHANGES.md): the 4-line CMake platform hook, the per-platform background,
the switches that hide Switch-only settings, and the shared UI changes (some of which also apply
to Switch and desktop), e.g. the home page selecting the PC of the last stream at start, also while
it is offline.

## Port files

```
app/platforms/webos/system.c          data path ($HOME/data), fonts from the IPK, SDL webOS hints, auto resolution
app/platforms/webos/events.c          remote → virtual gamepad (A/B/X/Y + shoulders), glyph style
app/platforms/webos/touchpad_evdev.c, .h  controller touchpad when SDL has no hidraw access
app/platforms/webos/remote.h          stream-input flag shared by events.c and sensors.c
app/platforms/webos/pointer.c, .h     Magic Remote pointer as the host mouse while streaming
app/platforms/webos/pause.c, .h       Start + Steam button when a controller change opens the stream menu
app/platforms/webos/tests/pause_test.c    host test of the pause sequence (native builds, ctest)
app/platforms/webos/tests/pointer_test.c  host test of the pointer logic (native builds, ctest)
app/platforms/webos/tests/events_test.c   host test of the remote/controller hand-over (native builds, ctest)
app/platforms/webos/gfx.c             SDL renderer wrapper: transparent over the video plane, UI scaling, cursor
app/platforms/webos/cursor.c, .h      host mouse cursor (ihslib callbacks via linker wrap)
app/platforms/webos/video_pipeline.c  NDL DirectMedia hardware decoding, FFmpeg fallback
app/platforms/webos/webos_video.h     NDL state shared by video_pipeline.c, gfx.c and system.c
app/platforms/webos/h264_sps.c, .h    SPS low-delay fix (VUI bitstream_restriction)
app/platforms/webos/h264_repeat.c, .h repeat picture (all-skip P picture) for still images
app/platforms/webos/h264_bits.h       bit reader/writer for the H.264 helpers
app/platforms/webos/sensors.c         desktop sensor path + per-frame stream hook that sends the pointer
app/platforms/webos/shortcut.c        = desktop (included unchanged)
app/platforms/webos/webos_config.h    defaults, webOS scancodes
app/platforms/webos/compat/sys/random.h  header the NDK's older glibc lacks
app/platforms/common/input_glyphs.h   glyph style interface (see WEBOS-CHANGES.md)
app/platforms/common/ui_scale.h       UI scale interface (see WEBOS-CHANGES.md)
cmake/platform-webos.cmake            build integration (via the hook)
patches/webos/0001-cmake-platform-hook.patch
assets/branding/webos/background.svg  background as vector graphic (redrawn after upstream's image)
assets/branding/webos/background.bmp  rendered from it, 1920×1080, dithered (embedded)
scripts/webos/background/             render.sh, svg_float.c, dither.py: SVG → BMP
cmake/webos-version.cmake             version override for release builds
.github/workflows/webos-release.yml  IPK release for tags x.y.z
scripts/webos/manifest.py             Homebrew Channel manifest of an IPK
packaging/webos/app-id                the app id (only place)
packaging/webos/apps-repo/            package file and pull request draft for webosbrew/apps-repo
LICENSE                               GPLv3 text (upstream states the license in its README)
scripts/webos/env.sh                  NDK paths
scripts/webos/build-deps.sh           SDL2 backport, mbedTLS, protobuf-c, FFmpeg, SDL2_ttf, curl
scripts/webos/build.sh                configure, build, package
scripts/webos/apply-hook.sh           apply the hook (idempotent)
scripts/webos/package.sh              assemble the IPK (ares-package)
scripts/webos/deploy.sh               install and start on a rooted TV over SSH
scripts/webos/run.sh                  run on the TV over SSH with environment variables, show the log
packaging/webos/                      appinfo.json, icons
docs/WEBOS.md                         this document
docs/WEBOS-CHANGES.md                 changes to upstream files
```

## Repository

The port lives on the `webos` branch of the fork
[LeZerb/nsteamlink](https://github.com/LeZerb/nsteamlink):

```bash
git clone -b webos https://github.com/LeZerb/nsteamlink.git
cd nsteamlink
git submodule update --init --recursive
git remote add upstream https://github.com/kxn/nsteamlink.git
```

The app's project links point to `LeZerb/nsteamlink`. The update check still queries
`kxn/nsteamlink` (`app/platforms/common/updater.h`), but it is hidden on webOS.

## Merging upstream updates

```bash
git fetch upstream
git merge upstream/main          # conflicts only in the files listed in WEBOS-CHANGES.md
git submodule update --init --recursive
scripts/webos/build.sh
```

## Building

Requirements (Linux or WSL2): cmake ≥ 3.22, ninja, python3, patchelf; `protoc` is not needed.

1. Download the webOS NDK: <https://github.com/openlgtv/buildroot-nc4/releases>
   (`arm-webos-linux-gnueabi_sdk-buildroot-x86_64.tar.gz`), extract it and run `./relocate-sdk.sh` once.
2. `export WEBOS_NDK=/path/to/arm-webos-linux-gnueabi_sdk-buildroot`
3. `scripts/webos/build-deps.sh` (once; installs into `<sysroot>/opt/nsteamlink`)
4. `scripts/webos/build.sh` → `build/webos/dist/<app-id>_<version>_arm.ipk`
   (app id: `packaging/webos/app-id`
5. Install and start on a rooted TV (Homebrew Channel, SSH server enabled, key for root installed),
   without ares and without Developer Mode:
   `scripts/webos/deploy.sh --tv <tv-ip>` (key: `~/.ssh/webos_tv` or `--key`; `WEBOS_TV` /
   `WEBOS_TV_KEY` as defaults). The script copies the newest IPK with `scp`, stops a running
   instance, installs via `luna-send-pub …/appInstallService/dev/install` and launches the app
   (`--no-launch` skips that).

Build options: `scripts/webos/build.sh -DNSL_WEBOS_AUTO_1080=ON -DNSL_WEBOS_APP_ID=…`

Runtime environment variables (for tests over SSH: `scripts/webos/run.sh NAME=value`):
`NSL_DATA_DIR`, `NSL_FONT`, `NSL_FONT_CJK`, `NSL_LOCALE`, `NSL_WEBOS_AUTO_1080=0|1`,
`NSL_WEBOS_UI_SIZE=WxH`, `NSL_WEBOS_SOFTWARE_VIDEO=1`, `NSL_WEBOS_VIDEO_STATS=1`,
`NSL_WEBOS_REPEAT_MS=<ms>`, `NSL_WEBOS_CURSOR_RGBA=1`, `NSL_WEBOS_KEYLOG=1`, `NSL_WEBOS_INPUTLOG=1`,
`NSL_WEBOS_TOUCHPAD_SPEED=<pixels>`.
A manual start over SSH needs `APPID=<app-id>` (`run.sh` sets it).

The version comes from `project()` in `CMakeLists.txt`; `NSL_WEBOS_VERSION=x.y.z scripts/webos/build.sh`
overrides it for one build (app info, IPK name and the version shown in the app).

### Releases (GitHub Actions)

`.github/workflows/webos-release.yml` builds the IPK when a tag `x.y.z` (digits only, no `v`) is
pushed and attaches it, with the Homebrew Channel manifest and `SHA256SUMS`, to a GitHub release
of that name. The tag sets the version:

```bash
git tag 0.7.4
git push <remote> 0.7.4
```

The tagged commit must contain the workflow; no secrets are needed. On a fork, workflows must be
enabled once in the repository's Actions tab. "Run workflow" in the Actions tab builds the IPK as a
workflow artifact only, without a release; GitHub offers it once the workflow is on the default
branch. The NDK release is pinned by tag and checksum in the workflow. It is the only workflow that
publishes: `build.yml` just checks that the desktop and Switch versions build, and ignores tags.

### Homebrew Channel (webosbrew/apps-repo)

The manifest `<app-id>.manifest.json` is written by `scripts/webos/manifest.py` from the IPK. To list
the app, after the first release with that manifest:

1. Install the released IPK and start it from the TV's launcher (not with `run.sh`, which runs it as
   root outside the app sandbox).
2. Fork [webosbrew/apps-repo](https://github.com/webosbrew/apps-repo) and copy
   `packaging/webos/apps-repo/<app-id>.yml` to `packages/`. Its icon URL needs the `webos` branch on
   GitHub.
3. Open a pull request; `packaging/webos/apps-repo/PR.md` is a draft of its text.

Later releases need no pull request: the package file points at the latest release's manifest.

The app id is in one place, `packaging/webos/app-id`. Only the name of the package file and its
`manifestUrl` have to be changed with it. The TV treats another id as another app with its own data
directory, so pairings do not carry over. Up to 2026-12 the id was `com.github.nsteamlink`.

## Remote control

The remote registers with SDL as a virtual gamepad ("webOS Remote"). Upstream treats it like any
gamepad, in the UI and in the stream. Steam sees a PlayStation controller (DualShock 4 id) if no
controller was connected since the app started or the last one was a PlayStation controller,
otherwise an Xbox 360 controller (also after a Nintendo one).

| Key | Action |
|---|---|
| Arrows | D-pad |
| OK | A (confirm) |
| Back | B (back / cancel) |
| P− (CH−) | left shoulder (previous host) |
| P+ (CH+) | right shoulder (next host) |
| Red, Green, Yellow, Blue | see the next table |
| all other keys | no function |
| Magic Remote pointer | in menus: touch (upstream behaviour); in a stream: the PC's mouse, see below |

The colour keys mean something else while a stream runs, also with its menu open:

| Key | In a stream | Outside |
|---|---|---|
| Red | X | Y (open Steam) |
| Green | Y | Guide (no function in the menus) |
| Yellow | Guide (Steam overlay / Big Picture menu) | opens and closes Help on the home screen |
| Blue | opens and closes the nsteamlink menu; not sent to the PC | X (settings) |

The menu key presses Minus+Plus and holds them ~0.9 s, the way upstream opens the menu; while the
menu or one of its dialogs is open, Minus+Plus closes it again.

Every remote press is held for at least 80 ms. If press and release arrive in the same event batch
(a short tap, or webOS delivers both together), SDL would only pick up the virtual remote's state
afterwards and the press would be lost, both for the menu and for Steam, which reads the
controller state in the stream. `NSL_WEBOS_KEYLOG=1` logs every key event (scancode, time).

A connected real gamepad takes precedence. While it is connected, the virtual remote gamepad is
detached, because upstream only forwards the first gamepad to Steam. Once the last one
disconnects, the remote registers again. Which controllers are connected is always asked of SDL, not
counted from its events: SDL also announces the ones already connected at start.

The whole menu can be operated with the remote (A/B/X/Y plus the shoulder buttons). Menus and
dialogs show no key symbols: the directions (or the pointer) choose a button, OK presses it, and Back
only closes the menu. Dialogs start on Cancel; Settings > Application > "Default button" changes
that to the confirming button (saved in `dialogs.conf`).

Help on the home screen (yellow key, or a controller's two menu buttons) lists what the keys, the
pointer, the touchpad and a controller do in a stream (`draw_help` in `ui_renderer.c`).

The pointer selects the item it is over, with the same look as the directions give it. On the home
screen, tabs and the buttons at the edges cannot be chosen with the directions; they get a lighter
background while the pointer is on them. The text beside the OK symbol on the home screen names
what the item under the pointer, or else the selected one, does.

The UI shows button symbols for the active device: at start remote symbols if no controller is
connected, otherwise controller symbols; afterwards it switches with each key press depending on
its source. Remote → OK, Back (LG arrow), Blue/Red; controller → Xbox button with an offset,
desaturated PlayStation shape behind it. `events.c` reports the active device through
`sl_platform_glyph_style()` (`app/platforms/common/input_glyphs.h`); `ui_renderer.c` draws it
(`button_badge`). The hint at stream start shows the menu buttons of the connected controller, or of
the last one in this session (`sl_platform_pad_family()`, from SDL's controller type), plus the
remote's blue key; all three makes if no known controller was seen.

### Pausing the game on a controller change

When a controller connects or disconnects during a stream, the stream menu opens (upstream behaviour).
The port then also pauses the game on the PC (`app/platforms/webos/pause.c`): a short Start, and one
second later the Steam button. Both go through the controller that is there after the change (the new
one, or the remote's virtual one), once the PC has accepted it plus 500 ms
(`NSL_WEBOS_PAUSE_SETTLE_MS=<ms>` overrides this). Further changes meanwhile send no second Start, and
closing the menu or ending the stream stops the sequence. Opening the menu by hand sends nothing. A
game that was already in its pause menu may resume on Start; online games do not pause.

### Pointer as mouse during streaming

While a stream takes input (the stream menu is closed), the Magic Remote pointer is the PC's mouse
(`app/platforms/webos/pointer.c`). In all menus, including the stream menu, it keeps upstream's
behaviour (a click is a touch on the UI).

- **Movement** sends the absolute mouse position on the picture (letterbox and pillarbox aware,
  same placement as the video; positions on the black bars are clamped to the picture's edge). At
  most one position per frame is sent.
- **OK** is the left mouse button while the pointer is active, i.e. moved within the last 5 s
  (`NSL_WEBOS_POINTER_IDLE_MS`, the same delay after which webOS hides the pointer). Otherwise OK
  is A, as before. The release always goes where the press went. If webOS reports one click both
  as a mouse button and as the OK key, the PC gets a single click.
- **Mouse buttons** of the pointer (and of a USB mouse) go to the PC as they are.
- **Wheel:** one detent is one mouse-wheel step on the PC.
- **Controller touchpad (experimental):** on a DualShock 4 / DualSense, sliding one finger on the
  touchpad moves the PC's mouse (relative movement; putting a finger down does not jump, and
  nothing moves while two fingers are down). A short tap with one finger is a left click, with two
  fingers a right click (one finger: down and up within 200 ms, two fingers: within 250 ms of the
  first touch, both sliding less than 3 % of the pad; `NSL_WEBOS_TOUCHPAD_TAP_MS`, `_TAP2_MS`,
  `_TAP_SLOP` in `webos_config.h`). There is no wheel and no tap-and-drag; pressing the touchpad
  stays the controller button. A swipe across the whole pad moves the mouse 1280 PC pixels
  (`NSL_WEBOS_TOUCHPAD_SPEED`, runtime override with the environment variable of the same name).
  Outside a stream the touchpad does nothing.
- **No stuck buttons:** a button held when the stream menu opens is released on the PC as soon as
  input resumes; a new stream starts with all buttons up.
- **Touchpad without hidraw:** SDL reports the touchpad only through `/dev/hidraw*`. webOS copies
  those nodes into the app's sandbox when it creates the sandbox, so they can be missing if no
  controller was connected then (seen on the TV after the first start without a controller). Buttons
  and sticks still work through `/dev/input/event*`; the touchpad is then read from the kernel's
  separate "… Touchpad" input device (`touchpad_evdev.c`). Neither way needs root.
- The PC's own cursor is drawn over the video (see "Mouse cursor"), but not while the Magic Remote
  is the mouse: webOS shows its own pointer there. It appears when something else moves it: the
  controller touchpad, a mouse on the PC or a controller in mouse mode. Cursor movement up to 0.5 s
  after the last Magic Remote movement counts as caused by the remote
  (`NSL_WEBOS_POINTER_ECHO_MS`). It is hidden again after 5 s without activity, and stays hidden
  when the PC hides its cursor.

Tested on the TV (webOS 7.5, `NSL_WEBOS_INPUTLOG=1`): while the pointer shows, a click arrives as
a single SDL mouse button event (no OK key event), and the wheel as events of ±1 step; with
the pointer hidden, OK arrives as the OK key and works as A.

`NSL_WEBOS_INPUTLOG=1` logs, with the prefix `[nsteamlink] input:`, pointer movement (at most four
lines a second), mouse buttons, wheel, every key, OK's route (mouse left or A) and what was sent to
the PC (`sent mouse pos/down/up/wheel`), and when the drawn PC cursor is shown or hidden
(`host cursor shown/hidden`). It also logs controller touchpad events (DualShock 4 /
DualSense), recognised taps (`touchpad tap left/right`) and the resulting `sent mouse move`. Every connected controller is logged once, also
without the input log: `[nsteamlink] controller: "<name>" type <SDL type> vid pid driver
hidapi|other touchpads <n>`; with `touchpads 0` a line `controller: touchpad from /dev/input/…`
follows if the touchpad is read from the kernel instead.

The Switch-only settings "Steam Guide button", "Check for updates" and "Add to HOME Menu" are
hidden on webOS (see [WEBOS-CHANGES.md](WEBOS-CHANGES.md)). The Steam button comes from the
controller's Xbox/PS button or the remote's Yellow key in a stream.

## UI resolution

Upstream lays out the UI at 1280×720 and lets SDL scale it to the window. On the TV the UI is
rasterised at the real window size (factor = height / 720: 1.5 at 1080p, 3 at 4K); the layout stays
in 1280×720 coordinates, so pages do not change.

- **Text:** `ui_renderer.c` opens fonts at `size × sl_platform_ui_scale()` and keeps glyph metrics in
  layout units (floating point). The weak default is 1, so desktop and Switch draw pixel-identical
  to upstream. Declared in `app/platforms/common/ui_scale.h`.
- **Dialog layer:** `webos/gfx.c` creates 1280×720 render targets at window size and sets the render
  scale while drawing into them.
- **Lines and points:** SDL always draws them one output pixel thin; rounded shapes (built line by
  line) would get gaps and icons hairlines. Above 720p `webos/gfx.c` therefore draws them one layout
  pixel thick (via `SDL_RenderGeometry`, same on GPU and software renderers).
- **Anti-aliasing:** above 720p `ui_renderer.c` draws rounded shapes (circles, pills, buttons,
  panels) from anti-aliased corner textures plus pixel-exact fills, and stroked symbols (PS shapes,
  back arrow, menu icons) from anti-aliased stroke textures, both computed as distance fields at
  output resolution and cached (`aa_*`). At factor 1 upstream's drawing path is unchanged. "OK" in
  the remote badge is smaller (22) than the smallest UI font (24) and is rasterised separately.
- **Background:** `app/CMakeLists.txt` embeds `assets/branding/<platform>/background.bmp` if present,
  otherwise upstream's 1280×720 image. For webOS a 1920×1080 version is there, drawn 1:1 at 1080p.
  It is made from `background.svg`: `scripts/webos/background/render.sh` rasterises the SVG with
  floating-point precision (cairo RGBA128F via librsvg) and dithers to 24 bit (±1 step triangular
  noise, fixed seed), so the dark gradients stay free of banding. After changing the SVG run
  `render.sh` and commit the BMP; the build itself needs neither librsvg nor Python.
- **Window size:** taken from the display mode; `NSL_WEBOS_UI_SIZE=1920x1080` forces a size (tests,
  or 1080p on a 4K panel if 4K needs too much graphics memory). The log shows
  `window WxH fullscreen, UI scale F`.

## Mouse cursor

Steam sends the PC's mouse cursor separately from the video: cursor images per id, position, and
show/hide. Upstream registers no callbacks for it, so the cursor is missing on Switch as well.
`app/platforms/webos/cursor.c` adds it:

- **Hooking in:** a linker wrap (`--wrap=IHS_SessionSetInputCallbacks`, in
  `cmake/platform-webos.cmake`) adds `setCursor`, `cursorImage`, `showCursor`, `hideCursor` and
  `deleteCursor` to upstream's callbacks. Upstream's own callbacks and context stay unchanged.
- **Drawing:** `gfx.c` draws the cursor over the video before every `present`, placed like
  upstream's video: aspect-correct, centred in 1280×720, scaled with the video area.
- **Idle hiding:** hidden after 5 s without movement, see "Pointer as mouse during streaming".
- **Image format:** 32 bits per pixel, read like ihsplay as ARGB8888 (bytes B,G,R,A). If red and blue
  appear swapped, `NSL_WEBOS_CURSOR_RGBA=1` reads the bytes as R,G,B,A.

## Hardware video (NDL DirectMedia)

`app/platforms/webos/video_pipeline.c` implements `video_pipeline.h`. It includes upstream's FFmpeg
pipeline with renamed functions (`sw_video_*`); `cmake/platform-webos.cmake` swaps the source file
in `nsl_video_pipeline` (and `gfx.c` in `nsl_gfx`).

- **Start of a video:** if `libNDL_directmedia.so.1` can be loaded (`dlopen`, webOS 5+) and Steam
  allows hardware decoding, the app loads NDL with H.264 at the stream resolution, without audio.
  Otherwise the FFmpeg path runs as before.
- **Every frame:** goes to `NDL_DirectVideoPlay`. NDL shows every accepted frame, so its ticket is
  completed as "Displayed" right away. Steam's statistics thus see what the hardware shows, not how
  often the UI redraws. Reporting "DroppedLate" for frames overtaken before the next redraw would
  make Steam lower frame rate and bitrate. If NDL rejects a frame, it counts as
  "DroppedDecodeCorrupt" and the app requests a keyframe.
- **Streaming state:** `sl_video_select` hands upstream's renderer the newest ticket with a
  pixel-less placeholder frame. That way `media.c` recognises the first picture and the streaming
  state; completing the ticket again there has no effect.
- **Presentation:** the picture lies on the hardware video plane below the app window. `gfx.c` does
  not "draw" the placeholder and clears the window transparent; menus and hints lie on top. The
  window is created fullscreen at screen size, as in ihsplay.
- **Timestamps:** as in ss4s, milliseconds since loading. With a stable network NDL keeps 1–2
  pictures buffered.
- **Diagnostics:** `NSL_WEBOS_VIDEO_STATS=1` logs once per second fps, bitrate, NDL buffer length,
  the largest gap between incoming frames and the duration of `NDL_DirectVideoPlay`. State changes
  are always logged as `[nsteamlink] video:`. This showed that per-second dropouts on the TV's
  Wi-Fi caused lost pictures and stutter; over cable the stream runs at a stable 60 fps.
- **Still pictures (SPS fix):** if the SPS lacks the VUI field `bitstream_restriction`, a decoder must
  expect reordered pictures and holds decoded pictures back until new ones arrive. Steam sends
  nothing while the screen does not change, so e.g. a splash screen would stay stuck in the decoder.
  Like Moonlight, `h264_sps.c` adds `max_num_reorder_frames = 0` and
  `max_dec_frame_buffering = max_num_ref_frames` in keyframes before NDL. Steam uses no B-frames.
  If the stream already has the field with `reorder 0` but a larger `max_dec_frame_buffering`, only
  that value is lowered to the number of reference frames (some hardware decoders base their
  delay on it). Streams with real reordering stay unchanged. All other fields are copied bit for
  bit. Tested with libx264 streams (Baseline, High, 4:4:4, scaling matrices, HRD, interlaced,
  cropping, 5 reference frames) via `trace_headers` and frame-by-frame comparison, plus 300,000
  randomly corrupted inputs under AddressSanitizer/UBSan. The log reports `SPS low-delay: …` once
  per stream.
- **Still pictures (repeat picture):** NDL shows a picture only when the next one arrives. Steam sends
  nothing for a still screen, so the last picture before a pause (splash screen, menu after a
  click) would stay in the decoder even though the SPS already says `reorder 0, dpb 1`. If no new
  picture arrives for `NSL_WEBOS_REPEAT_MS` (default 40, `0` = off), `video_pipeline.c` sends one
  repeat picture: a P picture whose macroblocks are all skipped (`h264_repeat.c`). It is an exact
  copy of the last picture and pushes the held one onto the screen. Because it is not a reference
  picture (`nal_ref_idc 0`, `frame_num`/POC right after the last picture), the following real
  stream decodes unchanged. CAVLC and CABAC, POC types 0/1/2, weighted prediction and multiple
  slices are supported; interlaced, slice groups and separate colour planes are not (the log then
  states the reason once). Tested with FFmpeg: streams with inserted repeat pictures decode without
  errors, every repeat picture equals its predecessor exactly and all other pictures stay
  identical; plus random inputs under AddressSanitizer/UBSan. The log reports the first repeat
  picture; the stats line counts the rest (`repeats`).
- **Audio:** stays Opus in software via SDL.
- **Auto resolution:** 1080p as soon as NDL is available.
- **Disabling for comparison:** environment variable `NSL_WEBOS_SOFTWARE_VIDEO=1`.

Tested with a mock NDL library and real ihslib tickets: loading, reloading on resolution change and
unloading; ticket results and keyframe requests; shutdown and the fallbacks to software; the
transparent clear.

## Status and limits

Tested on an LG TV with webOS 7.5: start, pairing and streaming with NDL hardware decoding (stable
60 fps over cable; the TV's Wi-Fi showed per-second dropouts). Also tested in a native Linux build with `NSL_PLATFORM_OVERRIDE=webos`: the hook
applies, the webOS platform files compile and link against upstream, the app stores its data under
`$HOME/data`, and the remote mapping (virtual gamepad, key mapping, ignored keys, switching to a
real gamepad and back) was checked with SDL 2.30 in a test program.

Known limits:
- CA certificates for HTTPS (artwork, cloud): curl is set to `/etc/ssl/certs`, untested on the TV.
  Local streaming needs no HTTPS.
- SNS (Steam relay for cloud-only hosts) is off in the webOS build (`-DNSL_BUILD_SNS=OFF`), because
  it would require cross-building protobuf/GameNetworkingSockets.
