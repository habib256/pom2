# Docking and layout presets

How the DockSpace, the chrome around it and the built-in layouts work.

Files: `src/MainWindow_Docking.cpp`, `src/PanelCatalog.h`, `imgui_pin.env`

The user's own layouts and "Previous layout": [ui-user-layouts.md](ui-user-layouts.md).

POM2 hosts a **DockSpace over the viewport work area**, so its catalogued panels
become tabs in a persistent layout. `MainWindow::renderDockSpace()` creates it;
`applyDockLayout()` seeds layouts. Kiosk mode returns before `renderDockSpace`
and bypasses it entirely; the windowed interface restores access to it.

## Dependency

Needs the Dear ImGui **`docking` branch**: `master` has no
`ImGuiConfigFlags_DockingEnable` and no `IMGUI_HAS_DOCK`. The pin is
`imgui_pin.env` (repo + branch + commit), sourced by `setup_imgui.sh`,
`tools/fetch_imgui_pinned.sh` and the CI jobs. It is a *commit* because `docking`
is force-pushed on every upstream rebase.

**Multi-viewport stays off** (`ConfigDpiScaleViewports` / `ViewportsEnable`): it
would move panels into separate OS windows, meaning per-viewport GL contexts and
a different render loop, for no gain here.

## Chrome

- The menu bar, toolbar and status bar are `BeginViewportSideBar` windows, each
  adding to the viewport's work-area inset; `DockSpaceOverViewport` covers
  exactly what is left. No offset is hardcoded: a toolbar placed by hand covers
  the screen window at 150 % UI zoom.
- Toolbar and status bar carry `NoDocking`, otherwise a dragged panel can be
  dropped into the one-line strip.
- **`PassthruCentralNode`**: with nothing docked centrally, the central node would
  otherwise paint a grey slab over the work area.

## Traps

- **Presets dock by literal window title.** `DockBuilderDockWindow` hashes the
  name as `Begin` does (`ImHashStr` restarts its CRC at `###`, so the full
  `"Super Serial###sscPanel"` literal is correct). The slot-numbered panels (Disk
  II, HDV, SmartPort, Printer) build their title at runtime (`"Disk II (slot
  6)"`), so presets cannot name them: a preset docks every other panel window
  ImGui already knows as a tab of the side group, and one never opened floats on
  first open and stays where the user docks it.
- **Docking a hidden panel still matters**: the assignment goes into the window's
  settings, so it later opens as a tab in the assigned group instead of floating
  over the screen.
- **Seeding is gated on a persisted flag** (`ui_dock_seeded` in `state.cfg`), not
  on "is the node empty": `DockSpaceOverViewport` has already created the node by
  then, so emptiness cannot tell a fresh install from a user who undocked
  everything, and would rebuild on every launch.
- `applyDockLayout` calls `DockBuilderRemoveNode` first, so windows the preset
  does not mention float rather than being stranded in a stale node, then
  `DockBuilderSetNodeSize` before the first split: split ratios are computed
  against the node's size.
- **The screen window's manual title-bar drag is disabled while docked**
  (`if (!ImGui::IsWindowDocked())`). `Apple II Screen` carries `NoMove` (a
  click-drag inside the screen reaches the guest's Mouse Card) plus a hand-rolled
  title-bar drag. Docked, the node owns its position: left enabled,
  `SetWindowPos` fights the node every frame, the screen jitters and the tab will
  not drag out.

## Presets

The menu entries are actions with no checkmarks: once a tab is dragged, the
"active" preset no longer describes the screen. A layout file names panels, never
presets, so no preset id is persisted; the palette's old `layout.frenchtouch` is
an unknown command, which does nothing.

| Preset | Content |
|---|---|
| **Mini-Apple II** (`DockLayout::Reset`, `layout.reset`) | window resized to 914×780 × zoom, Monitor II frame on, screen above the machine keyboard on the left; **Drives / Disk Library / Slot Configuration** tabbed on the right |
| **Emulation** | widest screen, one storage column, no debug tools |
| **Basic Dev** (`DockLayout::Debug`) | screen left, Debugger right, Watch under it; Beam Inspector, Page Inspector and Memory Viewers dock as tabs behind the screen, so the Debugger stays in view beside the one in front |

## First launch

**Native**: the Mini-Apple II preset, without its window resize (that is for a
layout the user chooses). A configuration profile may name another one
(`ui_first_dock_layout`): the built-in Basic profiles open `DockLayout::Basic`, the
screen with Drives over the Disk Library.

- `PanelId::Drives`, `DiskLibrary`, `SlotConfig` and `Keyboard` carry
  `defaultOpen = true` in `PanelCatalog.h`; ImageWriter and inspectors open on
  demand as extra right-column tabs.
- The right column takes 37.5% of the work area, the keyboard 37% of the left
  column's height. The keyboard docks by its stable `###appleKeyboard` identity
  despite profile-dependent titles.
- A one-shot focus selects Drives after seeding, independent of panel render order.
- The Monitor II frame is on by default; saved choices and layouts are preserved.
- Reference capture: `pic/POM2-default-desktop.png`.

**Browser**: the Apple II Screen alone (plus Welcome when no ROM loaded). Once per
visitor, keyed `wasm_screen_only_layout`, older saved layouts included: it hides
every panel and seeds the Emulation preset, so a storage panel opened later docks
in the right column. Later visits retain panel and docking choices.
