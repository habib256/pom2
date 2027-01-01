# Slot Configuration: Apply and the settings it writes

Which keys Apply writes, how a refusal undoes them, and what Apply does in a loaded
session. The window itself: [Slot Configuration](ui-slot-config.md).

Files: `src/SlotConfigurationCoordinator.cpp`, `src/SlotConfigurationCoordinator_Build.cpp`, `src/SlotConfigurationCoordinator.h`, `src/SlotProvisioningCoordinator.cpp`, `src/MainWindow_SlotPanel.cpp`, `src/MainWindow_SlotChanges.cpp`, `src/SlotRestart.cpp`

Like the Floppy Emu window, Slot Configuration is a host-side facility above the
slot bus, not a bus device: a data-in / actions-out ImGui panel drawn from a
snapshot `MainWindow` builds under `stateMutex`, which then applies the returned
actions itself (mount / eject / persist / restart). Devices → first row,
`renderSlotConfigPanel`, setting `show_slot_config` (persisted, like
`show_media_panel`; both cleared in kiosk), palette `panel.slotconfig`.

- Rows come from the [connector inventory](slot-connectors.md). Each is a
  `kCardTypes` dropdown, except profile built-ins (`builtInSlots[s]`): locked, greyed
  `LabelText` with a "card — built-in …" badge.
- Duplicates are validated by `SlotConfigurationCoordinator::isMultiInstance`,
  shared with provisioning; Disk II is not the only key that permits several.
- **Apply** persists each row's `pom2::slotCardSettingKey(cfg, slot)` and calls
  `restartEmulationFromSettings()`. The writes and their exact undo (absent stays
  absent) are `SlotConfigurationCoordinator::writeDraftKeys`.

## Apply in a loaded session

A session brings its own layout (`sessionMachineActive_`); the user's keys still
describe the user's machine, and the quit-time writer leaves them alone.

- Apply, and the card shortcut menu which goes through it, gives `writeDraftKeys`
  the session's plan as a baseline; it writes **only the slots whose draft differs
  from it**. Saving the whole plan would replace slots the user never touched.
- The rebuild reads the staged plan through `setPlanOverride`, scoped to that one
  rebuild; the profile's built-ins, the //c rules and the single-instance policy
  still apply in `resolve()`.
- The machine stays a session machine afterwards, so quitting still writes no slot
  key. A refused rebuild undoes the written keys exactly.
- The rebuild's media resync (`persistRebuildSettings`) writes mounted paths into the
  drive keys; on a session machine `UserMediaKeys` (`SlotRestart.cpp`) puts the
  user's keys back exactly afterwards, so the session's media never become startup
  disks.

Pinned in `slot_configuration_coordinator`.

## Slot 3 is not a boot slot on a //e

With SLOTC3ROM off, `$C300` is the internal 80-column firmware and
`bootFromSlot(3)` fails its Appendix-C signature check. `findFreeSlot` skips slot 3
on //e-class profiles (a II+ keeps it) and `SlotProvisioningCoordinator`'s auto-plug
reports "no free slot" instead. Pinned in `slot_provisioning_coordinator`.
