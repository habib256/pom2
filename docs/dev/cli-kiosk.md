# Positional disk, kiosk mode and the in-game menu

How does `POM2 <disk> [--kiosk]` pick a slot and boot, and what stays alive when the chrome is gone?

Files: `src/main.cpp`, `src/CliDispatcher.cpp`, `src/MainWindow.cpp` (`render`, `renderKiosk`), `src/kiosk/`, `src/SlotProvisioningCoordinator.cpp`, `src/JoystickInput.h`

User contract (URLs, archives, settings, runtime toggle): [machine reference](../machine-reference.md#cli).

## Positional disk

- The first non-flag argument → `CliPlan::bootDiskPath`; `--kiosk` → `CliPlan::kiosk`.
- `classifyDiskForSlot(path)` picks the slot by content, then `MainWindow::insertAndBootImage(path, err)`, shared with the Disk
  Library (`routeMount35` / `routeMountHdv`: SmartPort unit auto-create, //c+ on-board hub, HDV card or SmartPort unit 0).
  5.25" → `DiskIICard::insertDisk` + `bootFromSlot`.
- **HDV auto-provision**: `ensureHdvCardForBoot()` → `SlotProvisioningCoordinator::ensureHdvBootTarget` reuses a plugged
  hard-disk card (CFFA, HDV, SmartPort, then a card whose bays take one, such as Liron), and only then plugs a
  `ProDOSHardDiskCard` in a free slot, searched from 7. The plug is **not persisted**. On a //c-class profile it never plugs
  one (forced INTCXROM masks slot cards) and refuses without the built-in slot-5 SmartPort.
- The boot is deferred to a small frame countdown in the main loop: UI thread between frames, worker up, slots plugged, so no
  race with the CPU thread.

## Kiosk window

- Exclusive full screen from the primary monitor's video mode (`glfwGetVideoMode` + `glfwCreateWindow(.., monitor, ..)`, bit
  depths and refresh copied into the hints: no mode switch). No monitor or video mode → a warning and a windowed canvas.
- `render()` short-circuits to `renderKiosk()`: one borderless full-viewport window, `drawScreenImage()` letterboxed on black.
- **No persistence**: the shutdown `settings->save()` (`MainWindow_Session.cpp`) is gated on `!settingsReadOnly()`, true in
  kiosk *and* for the whole life of a session launched with `--kiosk`; `io.IniFilename = nullptr`. A bare `POM2 <disk>` does
  persist.
- **Quit = Alt-F4**, handled in `glfw_key_callback` (`main.cpp`) so it works in exclusive full screen where the window manager
  does not intercept it. It feeds the normal clean shutdown (pending saves, tape dumps). No Escape-to-quit.
- `POM2_AUTO_QUIT=<N>` (environment) closes the window after N seconds, for headless runs and automation.

## What still runs

`render()` calls `pollJoystickAndPushToMemory()` and `updateAutoTurbo()` before the `kioskMode()` short-circuit, which itself
keeps `driveRewindHold(F6)`: joystick, disk auto-turbo and hold-to-rewind behave as in the GUI **while the menu is closed**.

| Key | With an overlay (menu or keyboard band) open |
|---|---|
| F6 | inert on purpose: a `releaseHold` ends in `rewindEndAndResume` → `Mode::Running` behind the paused overlay. `updateKioskMenu` also re-parks the worker every frame a pause is wanted |
| F4 speed, F9 capture, F10 leave kiosk | work |
| F3 play / pause | works under the keyboard band, as during play; not in the menu |
| F11 / F12 reset | no: during play only |
| Guest keys | `onKey` / `onChar` return early on `kiosk_.open()`: the menu polls `ImGui::IsKeyPressed` and the overlay never captures the keyboard, so navigation keys would also land in the `$C000` latch (Enter typed twice, a stray `$1B` on resume) |

## In-game menu (`src/kiosk/`)

The state machine takes one `Input` snapshot and a monotonic time per frame; the host supplies machine control, media
operations and folder persistence; the caller handles `Command::Leave` and `Command::Quit` after the update. It links
without ImGui, GLFW or the emulator core.

- **Open**: the pad's **Start** (standard GLFW mapping, `JoystickInput::UiNav`), or **F1** when the pad has no SDL mapping. Not
  F10 or Ctrl+Alt+F: those are the full-screen toggle, and would open the menu in the frame the user entered kiosk.
- **GAMES**: every image `classifyDiskForSlot` recognises (5.25", 3.5", HDV) in the booted disk's folder and the extra ROM
  folders (`kiosk_romdirs.txt`, outside the read-only `state.cfg`), sorted by name proximity so the title's other sides come
  first. ● marks the mounted disk, matched canonically so relative launch paths hit.
- A 5.25" is hot-swapped **in place, no reboot** (`mountDiskII`) and the menu stays open so a Restart can follow; a 3.5" or HDV
  goes through `insertAndBootImage` and boots at once.
- **ACTIONS**: Restart (`bootFromSlot`, `coldBoot` with no Disk II), Keyboard, ROM folders, Exit kiosk (back to the GUI), Quit.
- **Select** (or **Shift+F2**) toggles the live keyboard band; the machine keeps running and cells go through
  `Memory::queueKey`. **B / Esc / Start** dismiss.
- Every Start-menu page parks the worker (`Kiosk::syncPause` → `Mode::Stopped`, speaker flushed on resume); the band does not.
- **Menu → game input isolation is two-sided.** Open: paddles and buttons are fed centred / released. On close,
  `Kiosk::suppressPad` holds the shared face buttons and D-pad (Circle / Cross are both menu B/A **and** Apple PB0/PB1) until
  the pad is fully released, because the poll samples `kiosk_.open()` one frame behind `updateKioskMenu`.
- The overlay omits `NoBringToFrontOnFocus` and calls `SetNextWindowFocus()` to sit above the opaque kiosk window.
  `SetWindowFontScale` must be re-applied inside the list child, a separate ImGui window with its own scale.

## Tests

- `cli_kiosk`: parser only (links `CliDispatcher.cpp` and the `DiskImage*.cpp` files, no window): the positional disk, `--kiosk`, `classifyDiskForSlot`, and
  the flag table ([cli-dispatcher.md](cli-dispatcher.md#tests)).
- `kiosk_navigation`: all five pages with a fake host.
