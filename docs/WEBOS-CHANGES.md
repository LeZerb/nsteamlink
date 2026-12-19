# webOS port: changes to upstream files

This document lists every change the webOS port makes to shared/upstream files, so the changes can
be re-applied or checked when merging upstream updates. See [WEBOS.md](WEBOS.md) for build and
usage.

Everything else in the port lives in new paths (`app/platforms/webos/`, `cmake/platform-webos.cmake`,
`scripts/webos/`, `packaging/webos/`, `patches/webos/`, `assets/branding/webos/`) and cannot
conflict with upstream.

## Platform hook (`CMakeLists.txt`, 4 lines)

`patches/webos/0001-cmake-platform-hook.patch` changes the top-level `CMakeLists.txt`;
`scripts/webos/apply-hook.sh` applies it idempotently (`build.sh` calls it):

1. `-DNSL_PLATFORM_OVERRIDE=webos` sets `NSL_PLATFORM` (without it nothing changes).
2. After `add_subdirectory(app)`, `cmake/platform-${NSL_PLATFORM}.cmake` is included if it exists.

Everything webOS-specific in the build is in `cmake/platform-webos.cmake`: compile definitions,
include paths, link options, RPATH, the source swaps (`gfx.c`, `video_pipeline.c`), the linker
wrap for the cursor, the `webos-package` target and the setting switches below. The hook is
generic and could be submitted upstream.

## Removed submodule: GameNetworkingSockets (`.gitmodules`, `CMakeLists.txt`)

Upstream uses `third_party/GameNetworkingSockets` for streaming over the internet (SNS backend,
`NSL_BUILD_SNS`) on Switch and desktop. The webOS build never used it (`NSL_BUILD_SNS=OFF`), so this
fork does not carry the submodule. `third_party/ihslib` is needed and stays.

- `NSL_BUILD_SNS` now defaults to ON only if the submodule is there. Without it, Switch and desktop
  builds from this fork stream in the local network only; `-DNSL_BUILD_SNS=ON` stops with an error.
- The sources and patches that belong to it (`sns_*`, `gns_*`, `sdr_*`,
  `third_party/patches/GameNetworkingSockets`) are unchanged and not compiled for webOS. Removing
  them would only cause merge conflicts.

When an upstream merge reports a conflict on the submodule, keep it deleted:
`git rm third_party/GameNetworkingSockets`. To get it back, at the commit upstream had pinned:

```bash
git submodule add https://github.com/ValveSoftware/GameNetworkingSockets.git third_party/GameNetworkingSockets
git -C third_party/GameNetworkingSockets checkout d534c19aa760df3fb75fd20db13ba1932b8a5463
git add third_party/GameNetworkingSockets
```

## Per-platform background (`app/CMakeLists.txt`)

The background embedding uses `assets/branding/<platform>/background.bmp` if it exists, otherwise
upstream's `assets/branding/background.bmp`. No effect outside webOS (only webOS has its own).

## Switches for Switch-only settings (`app/src/services/special_settings.h`)

Three compile-time switches, each defaulting to `1` (upstream behaviour). `cmake/platform-webos.cmake`
sets them to `0`:

| Switch | Hides | Why not on webOS |
|---|---|---|
| `NSL_GUIDE_KEY_OPTION` | "Steam Guide button" setting; the guide key is always Off | no Capture button; the Steam button comes from the controller's Xbox/PS button or the remote's Yellow key in a stream |
| `NSL_UPDATE_OPTION` | "Check for updates" | the updater only replaces the Switch `.nro` |
| `NSL_SHORTCUT_OPTION` | "Add to HOME Menu" | Switch HOME Menu shortcut; on webOS the IPK appears in the launcher |

They are read in `ui_layout.c` (rows hidden), `ui_model.c` (default guide key) and
`platforms/common/application.c` (guide key not loaded from disk when the option is off).

## Changes by file

"Outside webOS" says whether the change affects Switch and desktop builds.

| File | Change | Outside webOS |
|---|---|---|
| `CMakeLists.txt` | (1) platform hook, see above. (2) `NSL_BUILD_SNS` default depends on the submodule, see above | (1) none, (2) no internet streaming without the submodule |
| `.gitattributes` | LF line endings for the webOS scripts, patch and app id, also in a Windows checkout | none |
| `.gitmodules`, `third_party/GameNetworkingSockets` | submodule removed, see above | no internet streaming |
| `LICENSE` (new) | GPLv3 text; upstream names the license only in its README | none |
| `app/CMakeLists.txt` | per-platform `background.bmp`, see above | none |
| `app/src/services/special_settings.h` | defines `NSL_GUIDE_KEY_OPTION`, `NSL_UPDATE_OPTION`, `NSL_SHORTCUT_OPTION` (default 1) | none |
| `app/src/services/auth_store.h`, `auth_store.c` | bandwidth limit of a new profile from `NSL_DEFAULT_BITRATE_KBPS` (default 6000; webOS 10000), error correction from `NSL_DEFAULT_FEC` (default off; webOS on) | none |
| `app/platforms/common/application.c` | (1) guide key setting is only loaded if `NSL_GUIDE_KEY_OPTION`, otherwise Off. (2) Last streamed host: on `SL_EVENT_CONNECTED` (not for a network test) the host's clientId is saved with `sl_last_host_save`; at start it is loaded and selected with `sl_ui_select_last_host` | (1) none, (2) yes |
| `app/src/services/last_host.c`, `.h` (new) | `last_host.conf` in the data directory (`version=1`, `client_id=<16 hex digits>`), written atomically like `special.conf`; missing or invalid file: no hint. Only a selection hint, never creates a host or authorizes | yes |
| `app/src/ui/ui_layout.c` | app settings rows "Check for updates", "Add to HOME Menu", "Steam Guide button" only if their switch is 1; stream menu gets a "Reconnect" row (Resume, **Reconnect**, End game, Disconnect) | Reconnect row: yes |
| `app/platforms/common/ui_renderer.c` | (1) device-specific button symbols (`button_badge`): lettered badges, LG remote (OK, Back arrow, colour keys) or Xbox buttons with PlayStation shapes behind, chosen by `sl_platform_glyph_style()`; colour keys centred on the capital letters of the text next to them (`cap_middle`). (2) UI rasterised at output resolution: fonts opened at `size × sl_platform_ui_scale()`, glyph metrics in floating-point layout units, glyphs placed on whole output pixels (`to_pixel`). (3) Above 720p: anti-aliased rounded shapes and strokes from cached distance-field textures (`aa_*`). (4) Above 720p: menu pictograms as anti-aliased distance-field icons (`aa_icon`), with own icons for error correction, network test, updates, HOME menu, Steam button, add host and others; at 720p the native two-pixel pictograms stay. (5) Stream hint: "Hold" and "to open menu" on a common baseline (before, "Hold" sat lower); on webOS it shows the two buttons of the connected (or last) controller, by `sl_platform_pad_family()` (Xbox View+Menu, PlayStation SHARE+OPTIONS, Nintendo −/+, or all three when unknown), and always the remote's blue key. (6) Weak defaults for `sl_platform_glyph_style()` (letters) and `sl_platform_ui_scale()` (1) | defaults keep lettered badges and scale 1, so 720p drawing stays as upstream, except the hint baseline fix (5), which applies to all platforms |
| `app/platforms/common/input_glyphs.h` (new) | `sl_glyph_style` and `sl_pad_family` enums, `sl_platform_glyph_style()` and `sl_platform_pad_family()` declarations | none (weak default) |
| `app/platforms/common/ui_scale.h` (new) | `sl_platform_ui_scale()` declaration | none (weak default) |
| `app/src/platform/runtime.h` | new event `SL_EVENT_CONNECTED` (stream session up, first picture may still be on its way) | yes |
| `app/platforms/common/runtime.c` | posts `SL_EVENT_CONNECTED` in the session's `connected` callback | yes |
| `app/src/ui/ui_events.c` | `SL_EVENT_CONNECTED` enters stream mode right away and sets `awaiting_frame`; `SL_EVENT_FIRST_FRAME` clears it; during "Reconnect" the old session's `SL_EVENT_STOPPED` is ignored | yes |
| `app/src/ui/ui_model.h` | new action `SL_RECONNECT`; fields `reconnecting`, `awaiting_frame`; `sl_ui_select_last_host()` | yes |
| `app/src/ui/ui_model.c` | (1) If no picture arrives within 4 s of stream mode, back to the connecting page until the first frame. (2) `SL_RECONNECT`: new stream request without a game id; the application stops the running session like Disconnect (game and Steam keep running) and starts the new one (existing replacement path in `application.c`). (3) Arrow navigation in the "+ Add" view skips controls that cannot take focus (before, focus jumped to tabs/footer for one frame and back). (4) X (opens Settings) closes Settings and all its sub-pages back to Home. (5) The menu keys (Minus+Plus) close the stream menu and its End game / Disconnect dialogs. (6) Default guide key depends on `NSL_GUIDE_KEY_OPTION`. (7) `sl_ui_select_last_host()`: selects the saved host with that clientId, also when it is offline (Home shows it with its last address, as upstream shows saved offline hosts); unknown id keeps the first host. Discovery does not change the selection. (8) Menus and dialogs without key symbols: the directions choose a button, A presses it, B only closes (before: fixed A/B keys in the dialogs). dialogs start on Cancel, or on the confirming button if set so (`confirm_first`, Settings > Application, saved in `dialogs.conf` by `update_config.c`); waiting screens have one selectable Cancel, which A presses only after 0.7 s, so a repeated press does not cancel; a message with one button says Close; the network result has no second "keep" button without a recommendation. Only the Switch-only HOME shortcut and update questions keep fixed keys (`sl_ui_fixed_keys()`), and Home keeps its key symbols. (9) Up from the games reaches Open Steam, down returns to the same game. Also in `ui_layout.c` (labels, focus) and `ui_renderer.c` (highlight) | yes (bug fix (3) is a candidate for an upstream PR) |
| `app/platforms/common/media.c` | with `NSL_PAUSE_ON_PAD_CHANGE` (default 0): when a controller change opens the stream menu, the host gets a short Start and one second later the Steam button, to pause the game (`app/platforms/webos/pause.c`). Sent through the controller that is there after the change, once the host takes its reports; ends when the menu closes or the stream stops. The submit function of the Steam button (`capture_submit_locked`) takes the button as a parameter (`button_submit_locked`) | none (off by default) |
| `app/src/ui/ui_model.c`, `ui_layout.c`, `app/src/input/input_router.c`, `app/platforms/common/ui_renderer.c` | pointer movement without a pressed button selects the control under it, or only highlights it where the directions cannot choose it (`sl_ui_hover`); the footer on Home names the function of that control. Touch screens are unaffected, their movement always has a finger down | yes |
| `app/src/ui/ui_model.c`, `ui_layout.c`, `app/platforms/common/ui_renderer.c` | Help page with the controls in a stream, opened from Home with its button or the menu keys; only where the platform sets `NSL_HELP_OPTION` (default 0) | none (off by default) |
| `app/platforms/common/application.c`, `input_glyphs.h` | `sl_platform_streaming()` tells the platform before each frame whether a stream runs; webOS changes the colour keys with it | none (weak no-op) |
| `app/src/ui/ui_model.c`, `ui_layout.c`, `app/src/input/input_router.c`, `app/platforms/common/sdl_input.c`, `ui_renderer.c` | Network test always asks for the PC first (`SL_TEST_HOST`, a list that scrolls with the directions, the wheel or dragging; offline PCs are shown but cannot be chosen); before, it used the PC selected on Home and was disabled without one | yes |
| `cmake/BuildIdentity.cmake`, `app/src/ui/ui_model.c`, `ui_layout.c`, `app/platforms/common/ui_renderer.c` | Home no longer shows the project link and version; the link is above Back in Settings > Application and opens an About dialog with the build: tag and short hash, or "dev" and the hash without a tag (`-dirty` with uncommitted changes) | yes |
| `.github/workflows/build.yml`, `docs/RELEASING.md` | Only checks the desktop and Switch builds; the NRO release job and the `v*` tags are gone, releases come from `webos-release.yml` | yes |
| `app/src/input/input_router.c` | Minus+Plus while both are held sends `SL_OPEN_MENU` again, so it also closes the open stream menu | yes |
| `app/resources/i18n/en.json`, `zh-CN.json` | new strings `RECONNECT`, `PRESS`, `TEST_CONNECTION_FINE` (network test without a recommendation, unless the connection was poor); `STOP_WAITING_KEY` is "Close" (was "B  Disconnect"), no key letter in `TEST_KEEP`; English "System default" → "System"; `PROJECT_URL` → `https://github.com/LeZerb/nsteamlink` (was `http://github.com/kxn/nsteamlink`) | yes |
| `app/tests/test_ui.c` | stream menu test expects 5 controls including `SL_RECONNECT`; new tests for the dialogs without key symbols and for reaching Open Steam | yes (tests) |
| `app/CMakeLists.txt` (`nsl_ui`, tests) | `last_host.c` in `nsl_ui`; new test `nsl-last-host` (`app/tests/test_last_host.c`: file format, invalid files, offline selection, discovery keeps it, unknown host) | yes |

The update check itself is unchanged and still queries `kxn/nsteamlink`
(`app/platforms/common/updater.h`); on webOS it is hidden.

## Merging upstream

Conflicts can only occur in the files in the table above. After a merge:

1. `scripts/webos/apply-hook.sh` (does nothing if the hook is still there).
2. Check that `platforms/common/video_pipeline.c` and `platforms/desktop/gfx.c` still exist;
   otherwise `cmake/platform-webos.cmake` stops with an error naming the file.
3. If upstream changed an interface that `platforms/webos/system.c` or `events.c` override, the
   compiler reports the spot.
4. Update this document when a change is added, removed or taken upstream.
