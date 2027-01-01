# Media bays and the card catalogue

How the GUI drives any card with mountable media without knowing the card, and what
the Internal Disks & Media window does.

Files: `src/MountableMediaCard.h`, `src/SlotCardCatalog.h`, `src/mediapanel/MediaPanel_ImGui.cpp`, `src/MainWindow_MediaPanel.cpp`, `src/StorageCoordinator.h`

## `MountableMediaCard`

A capability mix-in, a host-side interface orthogonal to the bus: no
`if (cardKey == "...")` ladder. API: `bayCount()`, `bayInfo(bay) → MediaBayInfo`,
`mountBay` / `ejectBay` / `setBayWriteBack`, plus `bayTypeOptions` / `setBayType`
for bays whose kind the user may pick.

| Card | Bays |
|---|---|
| `ProDOSBlockCard` | one fixed bay; `CffaCard` inherits it as is |
| `ProDOSHardDiskCard` | overrides `bayCount()` with its two drives (`kDrives`) |
| `SmartPortCard` | its `unitCount()` of the fourteen ([SmartPort card](storage-smartport-card.md)), each with a type: `""` empty / `"35"` 3.5" / `"hdv"` HDV |

`SlotCardCatalog.h` is the single list of user-assignable card types (`kCardTypes`,
index 0 = empty) plus the ROM-presence probes that gate conditional entries:
`mouseRomsPresent()` (both mouse ROMs), `cffaRomPresent()`
(`cffa20ee02/eec02.bin`).

## Internal Disks & Media window

Devices ▸ Storage, `renderMediaPanel`, setting `show_media_panel`, palette
`panel.media`. It is **immediate**: Mount / Insert / Eject act on the running
machine, unlike the staged [Slot Configuration](ui-slot-config.md). Two windows on
purpose: in one, Revert reads as undoing a mount.
Each window points at the other in its header text.

It walks the live SlotBus (`bus.peripheral(s)`, no global `*Card` pointers, so it is
correct with several cards of a kind). For each plugged card:

- `dynamic_cast<MountableMediaCard*>` → bays inline: status dot (grey empty / orange
  WP / green loaded / red error), per-bay type select (SmartPort), path InputText +
  Mount/Eject, write-protection notch, Boot slot. Bay counts come from each card's
  live media contract.
- else `dynamic_cast<DiskIICard*>` → 5.25" drives 1-2, each with path +
  Insert/Eject, Boot slot. Drive 1 persists to `disk_path_slotN`, drive 2 to
  `disk_path_slotN_drive2` (`diskIIPathSettingKey`); both restore from the ordinary
  startup settings.

Media actions use `StorageCoordinator`: file reads, decoding and write-back commits
run outside `stateMutex`, adoption and state changes under it. The coordinator
persists the matching bay/drive keys; the panel has no persistence rule of its own.
Restored session media have a distinct detached contract and do not replace startup
paths.

Pinned by `slot_multi_card_smoke`.
