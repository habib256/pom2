# Slot Configuration window and card shortcut menus

How the Slot Configuration window stages edits, and how the Devices menus plug a card in one click without becoming a second configuration.

Files: `src/MainWindow_SlotPanel.cpp`, `src/MainWindow_SlotChanges.cpp`, `src/MainWindow_MediaPanel.cpp`, `src/MediaPanelPaths.h`, `src/MainWindow_CardShortcuts.cpp`, `src/cardshortcuts/CardShortcutMenu.h`, `src/cardshortcuts/CardShortcuts_ImGui.cpp`, `src/commandpalette/CardShortcutCommands.h`

The slot-6 Disk II comes from the default slot map (`kDefaultCards[]`), with or
without `roms/disk2.rom`: without it the card boots with POM2's own PROM.

## Two interaction models

Each window runs ONE model, which is what makes Apply / Revert unambiguous.

| Window | Model |
|---|---|
| Slot Configuration | **staged**: edit combos, then Apply / Revert; Apply restarts the emulator |
| Devices ▸ Storage ▸ Internal Disks & Media | **immediate**: Mount / Insert / Eject act at once |

- Each changed slot row gets an accent dot whose tooltip names the card
  currently plugged; a badge reads "N staged change(s) — not applied yet".
- **Apply is disabled when nothing is staged** (a button that restarts the
  machine should never be a reflex no-op); its label counts the changes.
- Revert is disabled when clean; its tooltip says it does not touch mounted media.
- `pending` counts only user-editable slots: the rows force-feed the draft with
  the profile's built-in cards, so those can never register as pending.

## Layout of the rows

- The window is built from the machine's own connector inventory, not a list of
  seven slots: a //c shows named ports and no slot rows. See
  docs/dev/slot-connectors.md § The connector inventory`.
- **The slot name leads its control** (the number is what the eye scans down):
  label, `SameLine(gutter)`, then a full-width `##`-id combo. ImGui's
  `LabelText` / `BeginCombo` would put it on the right.
- The gutter is measured off **the widest label this machine actually shows**,
  so "Serial port 1 (printer, DIN-5)" does not collide on a //c while "Slot 1"
  stays tight on a //e, and it survives the UI zoom.
- **There are no columns**: the assignment child is a plain
  `ImGuiChildFlags_Borders` child sized `ImVec2(0, 0)`, filling the width it is
  given, docked or not.

## Media panel path drafts

`MainWindow_MediaPanel.cpp` keeps a separate path draft per bay and drive.
`MediaPanelPaths.h` follows external mounts until the user edits a field. A slot
rebuild or session restore discards the drafts **and changes the ImGui input
IDs**, so an active edit cannot carry over to another card. The fields use
resizable strings, including for pasted UTF-8 paths.

## Card shortcut menus

Devices offers graphics cards (**Devices ▸ Graphics cards**,
`renderGraphicsCardMenu`, Le Chat Mauve's panel at its head), MEGA Audio and
Z80 / CP/M cards. Menus and palette pass a `CardShortcutAction` to one
dispatcher in `MainWindow_CardShortcuts.cpp`.

- The confirmation waits for other popups, checks the current machine before
  accepting a slot, and closes before the host changes the machine.
- The palette builds its `gfx.…`, `mega.…` and `z80.…` rows from
  `CardShortcutCommands.h`. Dispatch rebuilds the list for the current machine
  and accepts only an exact, enabled command. Each row carries the choice,
  removal, monitor position or auxiliary-slot toggle it represents.

**One policy, GLFW- and ImGui-free**: `CardShortcutMenu.h`. It decides what each
profile is offered and why a choice is greyed, with the picker's and
`resolve()`'s own rules. It also picks the slot:

- home slot first, then 7 down to 1; never a built-in slot, nor slot 3 on a //e
  (the panel flags that slot red);
- a card with allowed slots gets only those: ALS 4/7, SoftCard II 4, Videoterm 3,
  RVB Graph 7;
- when those are full the click is `AskSlot`: a modal lists each candidate slot
  with the card that holds it;
- staged Slot Config edits make any plug ask first, because the rebuild discards
  them.

**One transaction**: a plug calls `MainWindow::applySlotChanges`, the same body
as the Apply button (persist the user-editable keys, rebuild, put every key back
exactly on a refusal). Two changes do not go through it:

- a different model on an already-plugged Chat Mauve is switched live, through
  the Le Chat Mauve panel's `applyChatMauve` path;
- the Premium SoftCard //e (in the Z80 menu) uses `applyFirmwareToggle`.

Monitor side effects:

- picking an RGB card switches to the RGB monitor and remembers the pipeline it
  replaced; unplugging from the menu restores that pipeline;
- the Card Monitor switch has one setter, `setCardMonitorSwitch`, shared by the
  panel's radios and the menu.

## Tests

| Test | Pins |
|---|---|
| `card_shortcut_menu` | the policy, against `resolve()` itself: every plug the menu offers must survive a rebuild |
| `card_shortcut_ui` | the confirmation dialog, without booting an emulator |
