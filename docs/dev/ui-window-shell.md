# The window: layout presets, menus, power-on, help, self-capture

How do the dock presets place panels, when does the machine power on, what goes in each menu, and how can POM2's own window be captured?

Files: `src/MainWindow_Docking.cpp`, `src/MainWindow_Chrome.cpp`, `src/MainWindow_Commands.cpp`, `src/MainWindow_BugReport.cpp`, `src/BugReportUrl.h`, `src/MainWindow_Thanks.cpp`, `src/ThanksCredits.h`, `src/WindowCapture.h/.cpp`, `src/RomFetch.cpp`

## Dock presets

| Preset | Id | Shows | Monitor II frame |
|---|---|---|---|
| Emulation | `layout.emulation` | Drives, Disk Library, Slot Configuration | off |
| Mini-Apple II (`DockLayout::Reset`) | `layout.reset` | the same plus the keyboard, screen above it, storage on the right | **on**: this preset only (owner, 2026-11-29) |
| Basic Dev (`DockLayout::Debug`) | `layout.debug` | the Apple II Screen on the left (Beam Inspector, Page Monitor and Memory Viewers open as tabs behind it), the Debugger on the right, the Watch window at its foot, the Disk Library a tab behind the Debugger | off |

- `DockLayout::Basic` is no menu item: a profile names it as its first layout (`ui_first_dock_layout` = `basic`), Drives over the
  Disk Library.
- **Every preset shows its own panels and closes all the others** (`showOnly`).
- **No preset leaves a window floating**: after its own assignments, `applyDockLayout` docks every other panel window ImGui
  knows into the side group (dialogs, no title bar, auto-sized, popups, NoDocking are left alone).
- `MainWindow::selectDebugTabs` brings the tabs to the front over a few frames: the tab bars of freshly built nodes do not
  exist yet.
- **Mini-Apple II alone sets the window's size** (914 x 780 points x the UI scale, not in kiosk): it is a composition, the
  others adapt. The resize is asked first
  and the layout built on the next frame (`miniSizeAsked_`), because the splits take their sizes from the dock space as it is.
- **Slot Configuration follows the machine**: closed by a switch to a //c or a //c Plus, reopened (behind, not in front) by a
  switch back to a machine with slots.

## Power-on

- The worker starts once, at the end of the constructor, on the settled machine. Started before the saved profile is restored,
  the second cold boot cuts a beep already begun at the NTSC clock.
- It starts only once the window keeps up (`MainWindow::powerOnWhenReady`): the first frames compile shaders and upload
  textures, partly under the state lock, and a worker stalled for longer than the speaker's 100 ms lead
  (`SpeakerDevice::kDefaultLeadSecs`) lets the audio cursor overtake the toggles. Power-on waits for two frames in a row under
  50 ms, thirty frames at most.
- Command-line actions start it at once, and so does the browser build, whose first main-loop turn restores the saved session's
  run mode (a later `start()` would set a session saved paused running; `wasm_persistence_smoke.mjs`).
- [F] Diagnosed from the code and the log (one cold boot instead of two); not confirmed by ear. Settled by: listening to ten
  cold starts.

## A ROM download lands where the machine looks

A wrong dump of the same name in a root searched before the download's destination would keep winning `findResource`. When that
root is writable the dump is replaced THERE, the previous file kept as a backup (`RomFetch.cpp`).

## Keys and menus

- F10 and Ctrl+Alt+F switch between the window and kiosk; Alt+Enter does so with the pointer captured
  ([machine reference](../machine-reference.md)).
- Every menu item has an icon, each checked against the font's own character map (a missing glyph draws a "?").
- **File** ends with Save BASIC listing, Save / Open session, Quit. Copy screen text is in Edit, above the pastes; Rewind
  under Step in Machine. Booting an HDV is the Disk Library's Boot. Reload ROM is a button of the Firmware missing screen and
  the Welcome panel; ROM Status has Rescan.
- **Tools** holds what looks into the machine (Debugger, Screen Inspector, Memory viewer, the memory maps), then the two
  graphics editors, then AI Control. View is only about the window.
- **Devices**: Slot Configuration, Drives, one submenu per kind (Storage, Sound, Input, Printers & serial, Network, Other
  cards), "Z80 / CP/M cards" (the four Z80 slot cards and the //e's aux-slot Premium SoftCard), "Accelerators" (the Zip Chip
  and the FASTChip, in no slot).
- Trap: in the BROWSER the File menu keeps its session rows first and Devices keeps Drives on its second row:
  `tools/wasm_persistence_smoke.mjs` clicks them by position.

## Help and bug report

- *Welcome* is three steps (put a disk in, the keys that are not obvious, where things are). *About* states the project's rule
  (the silicon is the reference, every claim graded) and names the emulators POM2 stands on: MAME, AppleWin, OpenEmulator,
  AccurApple, apple2js, web-a2e, izapple2, Casso, Virtual ][, MicroM8.
- *Thank you* (`ThanksCredits.h`, `MainWindow_Thanks.cpp`) rolls the author's list published with POM2 1.0 on Applefritter plus
  the credits gained since. A name is in it because a file here says why; an author is named only where a source names them.
- *Report a bug* (`BugReportUrl.h`) fills the issue with speed, running or stopped, the cards by slot, the disks (file names
  only, **never a path**), the registers and the bank at the PC, the video switches, the memory map, the beam, the GPU and
  OpenGL version, the window and its scales. The URL carries what fits in 2000 characters, most useful first; the FULL report is
  copied to the clipboard on every platform.

## Seeing and scripting POM2's own window

- `$POM2_WINDOW_SHOT=/path/shot.png` (`WindowCapture.*`): creating `/path/shot.png.request` makes POM2 write the frame it just
  drew, every panel included, to the PNG and remove the request. It reads the frame back from OpenGL, so it needs no
  operating-system capture permission (macOS Screen Recording is not granted to an automated session). Free when unset; not
  built for the browser.
- `$POM2_UI_COMMANDS` runs command-palette ids, `;`-separated, once after start-up (`layout.debug`, `speed.slow.1`).
- Open panels through their `show_*` keys in a scratch `state.cfg` (`HOME=<scratch>`).
