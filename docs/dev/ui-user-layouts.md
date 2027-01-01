# Previous layout and personal layouts

What a kept window arrangement contains, when it may be loaded into ImGui, and how the files are named.

Files: `src/UserLayouts.h`, `src/UserLayouts.cpp`, `src/MainWindow_Layouts.cpp`, `src/main.cpp`

Built-in presets and the DockSpace: [ui-docking.md](ui-docking.md).

## Previous layout

**Every layout the user chooses first keeps what is on screen**: a preset
rebuilds the dock tree and opens and closes panels. The menu and the palette go
through `requestDockLayout` (presets) or `runLayoutCommand`
(`layout.user.<slug>`), which capture a `pom2::layouts::Snapshot` into a one-slot
`UndoSlot` before anything changes.

**View ▸ Layout ▸ Previous layout** (`layout.previous`) applies the kept one and
keeps the current one in its place, so choosing it twice is back where it was.
The layout POM2 seeds by itself on a first run, and the browser's one-time
screen-only seed, keep nothing: the user chose nothing.

## A snapshot is everything a preset changes

Otherwise the undo would be partial:

- ImGui's settings text (`SaveIniSettingsToMemory`: dock tree, window places and
  sizes, selected tabs, table columns);
- which catalogued panels are open, by command id (`panel.debugger`), which
  `PanelCatalog.h` keeps stable; the enum order is not;
- the Monitor II frame (Mini-Apple II sets it); the Page Inspector's split and stacking;
- the main window size (Mini-Apple II sets it; not taken from a maximised window, not in the browser).

Card Monitor and Welcome are left alone, as the presets leave them; Slot
Configuration is not opened on a slotless //c, as the presets do not.

Capturing restores ImGui's `SettingsDirtyTimer` afterwards:
`SaveIniSettingsToMemory` zeroes it, which would cancel a pending imgui.ini
autosave of the tab just dragged.

## Load the ImGui text only between two frames

`main.cpp` calls `MainWindow::beforeNewFrame()` after the previous frame was
rendered and swapped and before `ImGui_ImplOpenGL3_NewFrame` /
`ImGui::NewFrame`; the restore is queued in `layouts_.pending` and applied only
there. ImGui itself rebuilds its docks in that state (`DockContextRebuildNodes`,
from `NewFrame`): no window is being submitted, no dock node is in use.

`LoadIniSettingsFromMemory` clears every node, undocks every window, reads the
text, rebuilds the tree and rebinds the live windows to it
(`DockSettingsHandler_ClearAll` / `_ApplyAll`). It does not schedule a save, so
`MarkIniSettingsDirty()` follows: imgui.ini (IndexedDB in the browser) gets the
restored layout. A preset differs: it uses the DockBuilder API, made to run
mid-frame before the DockSpace is submitted.

## A stale DockId crashes ImGui: the text is filtered first

`DockContextBuildAddWindowsToNodes` rebinds each LIVE window to its saved node
with `IM_ASSERT(node != NULL)` and then dereferences it: a crash in a release
build, where `IM_ASSERT` is compiled out. ImGui's own rebuild never meets it (it
saves and reloads at once), but a kept layout is older than the windows: a panel
closed when it was taken can keep the DockId of a node gone since, and the preset
just applied may have opened it.

`dropDanglingDockIds` removes every `[Window]` `DockId=` line whose node the
`[Docking][Data]` section does not define, in a line ImGui itself reads; a line it
skips defines nothing. `readDockLine` is the one reader, shared with
`dockTreeIsSound` (ImGui's `DockSettingsHandler_ReadLine` @ b334d19b keeps no node
for `Parent=0`, `Window=0`, or a root without `Pos` and `Size`). That window
floats, as ImGui does for a stale id on a window it creates.

## Files

One file per personal layout, `<slug>.pom2layout`, in `userConfigDir()/layouts/`.
Not `state.cfg`, a flat key=value file read whole at every launch, while an ImGui
text is several KB of multi-line data; a file each can also be copied to another
machine.

- **Format**: header lines (`pom2_layout=1`, `name=`, `panels=`,
  `monitor_frame=`, `page_monitor_split=`, `page_monitor_vertical=`,
  `window=WxH`), a `[imgui.ini]` marker line, then ImGui's text verbatim. Unknown
  header keys are ignored; a newer `pom2_layout` is refused.
- Menu entries, loads and writes use the same parser. The arrangement needs
  a complete ImGui section header, no embedded NUL and a sound dock tree.
  A failed capture leaves the previous file intact, including the undo slot.
- The kept previous arrangement is `_previous.pom2layout` beside them, so it
  survives a quit (a slug never starts with `_`, and `list()` skips it).
- Every write is `writeFileAtomic` then `markPersistentStateDirty()`; under
  Emscripten `userConfigDir()` is the IDBFS mount, so the browser keeps them like
  `state.cfg`.
- With no configuration directory, personal layouts are off and Previous layout
  lives in memory.

## Names

| | Rule |
|---|---|
| display name | as typed after `sanitizeName`: control characters become spaces, invalid UTF-8 dropped, `##` (ImGui's label/ID marker) becomes `#`, 64 bytes cut on a code-point boundary |
| file stem | `slugFor(name)`: ASCII `[a-z0-9-]` only, Latin-1 accents and `œ` folded (`Écran portable` → `ecran-portable`), so no path separator can reach the file system; never empty, never a Windows device name, de-duplicated with `-2`, `-3` |
| comparison | case- and accent-blind (`sameName`), also the menu order |
| save under an existing name | replaces that layout (the dialog says so) |
| rename onto another layout's name | refused; otherwise a rename moves the file, new one written first |

Every slug from outside (a palette id, a directory entry) passes `isValidSlug`
before it becomes a path.

## Menu and kiosk

Under the presets: Previous layout, a *Your layouts* heading with one row each,
Save current layout as…, and Manage your layouts ▸ *name* ▸ Update with the
current arrangement / Rename… / Delete…. The palette offers `layout.previous`,
`layout.save` and `layout.user.<slug>`.

- The name dialog opens at the top level of the frame (`renderLayoutDialogs`,
  from `render()`), never inside the menu: an `OpenPopup` issued inside
  `BeginMenu` lives on the menu's ID stack.
- A session launched with `--kiosk` (`settingsReadOnly()`) can apply layouts and
  go back, but not save, update, rename or delete, and does not write the kept
  previous arrangement. In kiosk itself there is no dock space, so nothing is
  captured or loaded.

## Tests

`user_layouts`: names, slugs, order, format, the DockId filter, the undo swap, the
store in a temporary directory. **Not covered**: the ImGui half (capture, the load
between frames, the menu and the dialog).
