# The MainWindow family

Which file owns which window, menu or UI operation.

Files: `src/MainWindow*.cpp` and the siblings in the table

`MainWindow` is the menu bar, the screen, the emulation panel and the on-demand
panels; it owns the screen GL texture. `MainWindow.cpp` handles startup,
shutdown and frame orchestration only. F9 (screenshot), F11 (soft reset) and F12
(hard reset) are routed unconditionally, even when ImGui has focus.

Related: [panel registry](ui-panel-registry.md), [coordinators](ui-coordinators.md), [what the header may include](ui-mainwindow-ownership.md).

## Rules

- **Media vs storage panels** is the split that matters most: one decides what
  happens to a disk image, the other draws. The panels call in; nothing in
  `MainWindow_Media.cpp` calls back out to ImGui.
- **Hard cap at configure time**: `pom2_enforce_mainwindow_line_limit()`
  (`cmake/Pom2Architecture.cmake`) fails `cmake` for any `src/MainWindow*.cpp`
  over 2000 lines. Family-wide on purpose: the file that grows is whichever one
  is convenient.
- `tools/check_file_sizes.sh` is the separate general ratchet: a recorded ceiling
  per file, which may fall and may not rise.

## Who owns what

The card shortcut menus (`MainWindow_CardShortcuts.cpp`) are in [ui-slot-config.md](ui-slot-config.md).

| file | owns |
|---|---|
| `MainWindow.cpp` | construction, destruction, power-on and `render()` |
| `MainWindow_Shutdown.cpp` | stop requests and the CPU worker, detach debugger observers and release GL resources during desktop shutdown |
| `MainWindow_Printer.cpp` | ImageWriter configuration, final page archival and detachment |
| `MainWindow_Startup.cpp` | firmware detection, sound banks, slot configuration, Sony 3.5″ drives, control server and final machine profile |
| `MainWindow_StartupSettings.cpp` | startup preferences for video, panels, peripherals, editors and browser defaults |
| `MainWindow_Docking.cpp` | viewport DockSpace, preset layouts and debug tab selection |
| `MainWindow_Appearance.cpp` | interface menu, accent, zoom and display scale. Menu and palette edits apply in `beforeNewFrame()` after ImGui has popped the previous frame’s style overrides. |
| `MainWindow_Layouts.cpp` | View ▸ Layout's Previous layout and personal layouts: capture, the between-frames load, the menu rows and the name dialog (policy in `UserLayouts.h`) |
| `MainWindow_SlotChanges.cpp` | validation, persistence and rollback of slot edits and variant changes |
| `MainWindow_SlotConfig.cpp` | `plugSlotsFromSettings` — the peripheral composition root, including the runtime seams a DEVICES card may not build for itself |
| `MainWindow_Slots.cpp` | window hooks for profile switching and slot rebuilds |
| `DriveRackInventory.cpp` | ordered drive snapshots and optional activity measurements for the Drives window |
| `DriveRackMount.cpp` | media checks and mounting for the Drives window and `--mount`, including stale selection checks for swaps |
| `RebuiltDiskWatchPolicy.cpp`, `RebuiltDiskWatch.cpp`, `MainWindow_RebuiltDisk.cpp` | restart when another program rewrites a mounted image: which files count as rebuilt, then the remount and the boot; the last file is its clock, setting and message, and the toolbar's Restart |
| `debugger/SymbolStops.cpp`, `debugger/Debugger_ImGui_Restart.cpp` | the breakpoints of a rebuilt program: each follows the label noted when it was set, the others are removed; the second file reads the symbol files again |
| `SlotRestart.cpp` | cold boot after hardware edits, session media protection and slot rebuild sequencing |
| `MainWindow_SlotPanel.cpp` | Slot Configuration and staged connector edits |
| `SlotCardPicker.cpp` | card selection, missing firmware and placement warnings |
| `SlotCardPolicy.h` | compatibility rules shared by the picker, CLI and saved slot plan, plus connector and placement checks |
| `MainWindow_MediaPanel.cpp` | sends Internal Disks & Media commands to the storage coordinator and handles boot and inspection |
| `mediapanel/MediaPanel.cpp` | captures live slots, bay options and drive state in firmware boot order under one machine lock |
| `mediapanel/MediaPanel_ImGui.cpp` | draws the captured cards and returns commands without retaining card pointers |
| `MainWindow_Geometry.cpp` | GLFW window placement, sizing and geometry persistence |
| `MainWindow_Chrome.cpp` | menu bar and recent library items |
| `HardwareMenu.cpp` | CPU selection, game port wiring, Shift mods, //c 40/80 switch and socket accelerators. CPU changes use the profile resolver and clear rewind only when the CPU mode changes. |
| `MainWindow_Commands.cpp` | command palette, `runCommand` and shared display choices |
| `MainWindow_StatusBar.cpp` | status bar and live device indicators |
| `MainWindow_Help.cpp` | shortcut help, bug reports and detached Linux URL opener |
| `MainWindow_BugReport.cpp` | the machine-state facts a bug report carries (disks by file name only: the report is public) |
| `MainWindow_Thanks.cpp` | Help ▸ Thank you: the rolling credits |
| `MainWindow_ConfigProfiles.cpp` | Machine ▸ Open / Save configuration profile dialogs (the files are `ConfigProfileStore`'s) |
| `MainWindow_Toolbar.cpp` | collects toolbar inputs and applies actions, including character ROM swaps. The clock label in `toolbar/ToolbarClock.h` holds brief speed drops for one second and resets on a profile or accelerator change. |
| `MainWindow_Joystick.cpp` | joystick settings, host device snapshot and application of edits from `joystickpanel/JoystickPanel_ImGui.cpp` |
| `MainWindow_CrtPanel.cpp` | monitor settings, palette and decoder capabilities for `crtsettings/CrtSettings_ImGui.cpp` |
| `MainWindow_Screen.cpp` | framebuffer upload, screen layout, input, screenshots and Le Chat Mauve |
| `ScreenEffects.cpp` | composite decoding, shared CRT pass and voxel rendering from the decoded texture |
| `MainWindow_Input.cpp` | GLFW keyboard adapter, joystick and modifier state, dispatch of host actions and guest bytes |
| `keyboard/KeyRouting.h` | focus and shortcut priority, Apple keyboard matrix and guest byte translation, tested by `key_chord_policy` |
| `MainWindow_MouseInput.cpp` | pointer capture, motion, clicks and Mouse Card coordinates |
| `MainWindow_JoystickInput.cpp` | gamepads, keyboard joystick, paddles and button mappings |
| `MainWindow_FileInput.cpp` | clipboard paste, file paste and dropped files |
| `MainWindow_Kiosk.cpp` | GLFW transitions, screen viewport and POM2 implementation of `kiosk::Host` |
| `kiosk/Kiosk.h`, `kiosk/Kiosk.cpp` | session policy, page transitions, pause ownership, controller isolation and actions |
| `kiosk/KioskDisks.cpp` | game discovery, swap versus boot selection, ROM folders and directory shortcuts |
| `kiosk/Kiosk_ImGui.cpp` | menu and on-screen keyboard rendering |
| `kiosk/KioskNavigation.h` | cursor rules and Apple II key codes |
| `MainWindow_Media.cpp` | media commands, archive resolution, boot dispatch and SlotBus queries |
| `mediaboot/MediaRouting.cpp` | profile-specific drive selection for the library and boot requests, including restored Sony disks and session-only cards |
| `NewDiskette.cpp` | 5.25-inch image creation, naming and format selection |
| `DisketteFile.h` | exclusive creation and flush shared by DiskImage and NewDiskette |
| `MainWindow_StoragePanels.cpp` | SmartPort and HDV panels and HDV picker |
| `MainWindow_DiskII.cpp` | Disk II panel, swap and file picker |
| `MainWindow_Disk35.cpp` | Sony IWM panel, conversion preview and file picker |
| `MainWindow_FloppyEmu.cpp` | Floppy Emu browser and media actions |
| `DriveActivity.cpp` | one slot scan per frame for disk activity lamps and auto-turbo, even with the drive panels closed |
| `MediaDirectoryCache` | per-window directory listings, refreshed every two seconds while visible; an extension matches in any case, and the disk-image lists are the ones of the Browse filters (`pom2::image_files`, `DiskSlotClass.h`) |
| `MainWindow_NetworkPanels.cpp` | Ethernet and AI Control panels |
| `MainWindow_Serial.cpp` | Super Serial tabs and deferred listeners, with per-slot drafts in `SerialPanelState` |
| `MainWindow_FujiNet.cpp` | CLI card installation, deferred link startup, FujiNet panel and boot |
| `MainWindow_PrinterPanel.cpp` | printer spool and screen dumps |
| `MainWindow_ImageWriter.cpp` | ImageWriter tray, LaserWriter rendering and print history |
| `MainWindow_AudioMixer.cpp` | samples live sources, applies mixer edits, selects and validates sound banks |
| `audiomixer/AudioMixer_ImGui.cpp` | channel controls, stereo meters, card edits, sound import dialog and device buffer controls |
| `MainWindow_Mockingboard.cpp`, `MainWindow_Phasor.cpp`, `MainWindow_EchoPlus.cpp` | card inspectors with shared AY and VIA displays in `AyPanelWidgets` |
| `MainWindow_Abstraction.cpp` | live hardware levels and firmware toggles |
| `MainWindow_DebugPanels.cpp` | Memory Viewer, pause and rewind |
| `MainWindow_Cassette.cpp` | cassette deck and tape dialogs |
| `MainWindow_AdtPro.cpp` | ADTPro Server window, machine links and dropped files |
| `MainWindow_BasicListing.cpp` | File ▸ Save BASIC listing |
| `MainWindow_CardMonitor.cpp` | Card Monitor, its video switch and the E-Z Color jumper |
| `MainWindow_DiskCommander.cpp` | Disk Commander host bindings |
| `MainWindow_DiskLibrary.cpp` | Disk Library requests turned into drive operations or a Commander window |
| `MainWindow_DriveRack.cpp` | drive rack window, File-menu drives, insert and swap |
| `MainWindow_Midi.cpp` | MIDI out section and the MIDI take saved at quit |
| `MainWindow_OpenUrl.cpp` | File ▸ Open disk from URL |
| `MainWindow_Recording.cpp` | Audio Mixer ▸ Recording: AY and WAV takes |
| `MainWindow_HgrEditors.cpp` | Paint, Sprite Editor, selection transfers and font drops |
| `EditorMemorySnapshot` | main RAM and video auxiliary RAM, refreshed before each visible editor, including Text Editor and Page Monitor |
| `MainWindow_TextEditor.cpp`, `MainWindow_PageMonitor.cpp`, `MainWindow_AyKeys.cpp` | Text Editor, Page Inspector and AY Keyboard: POM2's side (draw, memory or audio-bus access, settings); the windows themselves are in `textpaint/`, `hgrpaint/` and `aykeys/` |
| `MainWindow_VidHD.cpp` | the VidHD Control Panel (rules in `VidHDPreferences.h`) |
| `MainWindow_Keyboard.cpp` | machine-specific keyboard image, hotspots and Apple key latches |
| `MainWindow_Welcome.cpp` | Welcome panel and About |
| `MainWindow_RomOffer.cpp` | first-launch ROM offer, Firmware missing screen, Reload ROM, the disk that waits for a ROM |
| `PanelTexture.cpp` | shared image loading for keyboard, About, credits and retro artwork |
| `MainWindow_SettingsPanels.cpp` | host bindings for the clock, voxel settings, mouse inspector and mouse button menu |
| `noslotclock/NoSlotClock_ImGui.cpp` | clock settings and serial counters captured together under the CPU lock |
| `voxelsettings/VoxelSettings_ImGui.cpp` | voxel renderer controls and camera reset |
| `mouseinspector/MouseInspector_ImGui.cpp` | host and Apple mouse diagnostics and CSV recording from the same snapshot |
| `MainWindow_MemoryMaps.cpp` | the memory-map views |
| `MainWindow_Panels.cpp` | the panel registry binding |
| `MainWindow_Session.cpp` | session persistence — `persistSession()`, settings + window geometry writes, and the IDBFS sync point on the browser build |
| `MainWindow_SessionFiles.cpp` | session files and their dialog, quick slots, input recordings, restore and checkpoint of the browser session |
