# Kiosk

The C++17 `kiosk` library owns the session policy, five menu pages, disk and
folder selection, key grid, navigation repeat and gamepad release latch.
The optional `kiosk_imgui` library draws the overlay. The core needs the
standard library and `src/Utf8Path.h`. The renderer also uses Dear ImGui
and `src/IconsFontAwesome6.h`.

## Standalone tests

Run from the repository root. The first build exercises the state machine
with a fake machine and temporary disks.

```sh
cmake -S src/kiosk/portable -B build-kiosk
cmake --build build-kiosk
ctest --test-dir build-kiosk --output-on-failure
```

To exercise the same pages in an in-memory ImGui context, enable the renderer.

```sh
cmake -S src/kiosk/portable -B build-kiosk-ui -DKIOSK_IMGUI_DIR="$PWD/imgui"
cmake --build build-kiosk-ui
ctest --test-dir build-kiosk-ui --output-on-failure
```

Neither test opens a window or requires an emulator, disk image collection or ROM.

## Embedding

Add `src/kiosk/portable` with CMake's `add_subdirectory` and link `kiosk`.
If the parent project provides an `imgui` target, link `kiosk_imgui` to
include the renderer. The host supplies the screen, fonts and window system.

1. Own one `pom2::kiosk::Kiosk` per session. Call `startSession` once at
   startup and `setActive` for runtime changes. Use `settingsReadOnly()`
   when saving desktop settings. A kiosk launch stays read-only for the
   entire session. Extra ROM folders use their own persistence callbacks.
2. Implement `Host` for the target machine. Classify each disk as
   `Swap`, `Boot` or `Unsupported`. Call `rememberBoot` after a successful
   boot. Slot zero delegates restart to the host's default drive.
3. Map platform controls to `Input` and call `update` once per active frame
   with monotonic time in seconds. Use edge events for actions and held
   levels for repeat. Handle the returned `Leave` or `Quit` command after
   the update. Draw the overlay over the machine screen with `draw()`.
4. Route keyboard events away from the guest while `open()` is true. Use
   `suppressPad` when polling game buttons, including after the menu closes.
   Call `close` before another overlay takes control of the machine pause.

POM2's adapter is in `src/MainWindow_Kiosk.cpp`. It maps F1 and Shift+F2,
keeps F10 for full-screen transitions, selects the Disk II card, and handles
the speaker reset on resume. A different host can supply its own mappings.
