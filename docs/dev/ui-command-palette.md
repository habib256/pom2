# Command palette

How the Ctrl+Shift+P launcher gets its commands, ranks them and runs them.

Files: `src/commandpalette/CommandPalette_ImGui.cpp`, `src/MainWindow_Commands.cpp`, `src/keyboard/KeyRouting.h`, `src/commandpalette/QuickSlotCommands.h`

A fuzzy launcher over every menu item, panel toggle, profile, display mode,
layout preset and machine action.

- **Shift is load-bearing in the binding.** Plain Ctrl-P must keep reaching the
  guest: CP/M under the SoftCard uses it for printer echo. The chord is also in
  the global keys of `KeyRouting.h` (`route`), so the palette opens even when an
  ImGui text field has the keyboard: like F11/F12, the user always needs a way out.
- **Contract**: the palette takes a list of commands and a colour palette and
  returns the selected ID. Each frame the host refreshes the list from the live
  machine; `MainWindow_Commands.cpp` builds it and dispatches through
  `MainWindow::runCommand`. Panel commands come from the
  [panel registry](ui-panel-registry.md); display modes share a table with the
  Display menu, including the Le Chat Mauve card required by RGB mode.
- **A changed query puts the selection back on its best match**, so Enter never
  runs a row picked in the previous list.
- **Unavailable commands stay, greyed**: "Phasor (no card plugged)" teaches where
  the thing lives; omitting it does not.
- **Window height follows the match count**, capped at 10 rows. Safe *because the
  window is anchored near the top*: it grows downwards and the query field never
  moves. A centre-anchored palette would need a fixed height.

## Scoring (`fuzzyScore`)

Case-insensitive subsequence, matched against `"Category Label"`, so "devices
mock" works and a bare category name lists its commands.

| Event | Score |
|---|---|
| matched character | +10 |
| at a word boundary | +15 |
| consecutive run | +8 × streak |
| skipped character | −1 |

The boundary and streak bonuses rank "Mockingboard (VIA + AY state)" first for
"mock", above a label that merely contains m-o-c-k.

## Tests

| Test | Pins |
|---|---|
| `portable_tools_smoke` | the selection reset on a changed query |
| `quick_slot_commands` | the File menu and palette shortcut descriptions against the keyboard policy, digits 0 through 9 |
