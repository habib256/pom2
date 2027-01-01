# First-launch ROM offer, and a disk waiting for a ROM

What happens when POM2 starts with no system ROM: the download offer, the machine that starts afterwards, and the disk the user asked for meanwhile.

Files: `src/MainWindow_RomOffer.cpp`, `src/RomOfferText.h`, `src/PersistentModal.h`, `src/MainWindow_FileInput.cpp`

A desktop package carries no firmware ([payload](packaging-payload.md)). Dumps come
from `tools/fetch_test_media.py` in a checkout and from this offer in a package.

## The modal

- It is re-opened on every frame until one of its buttons answers it
  (`PersistentModal.h`). Opened once, on the first frame, it is closed by a window
  POM2 focuses during start-up (ImGui's `FocusWindow` closes the popups above the
  window it focuses) and never reaches the screen, though the log says it was
  offered.
- It waits while another popup is open at the root: `OpenPopup` there replaces the
  popup already open, so re-opening it every frame would close for good a one-shot
  modal opened after it.

Pinned by `persistent_modal`.

## When the ROMs arrive

- `MainWindow::finishRomDownload` is polled every frame, so it works with ROM Status
  shut. A window with no system ROM starts this install's machine through
  `reloadMissingFirmware`: the saved profile, else the default order, //e Enhanced
  PAL first. ROM Status is closed if the offer or the empty screen's button had
  opened it and nothing failed.
- **A machine that runs is never touched.** The rule is `pom2::romDownloadEnd`
  (`RomOfferText.h`), pinned in `rom_fetch`.
- A ROM the user drops or imports starts the machine the same way
  (`startMachineAfterRomImport`), and withdraws the download offer if it is open (a
  drop goes through it, `romOfferFrame_`): the next launch offers what is still
  missing.
- `MainWindow`'s constructor probes //e → ][+ → //c and falls back to the //c PAL
  when only the //c firmware resolves (the browser bundle).

## A disk asked for while no ROM is loaded

Every path through `insertAndBootImage` (command line, Explorer, Finder, a drop, a
URL, File ▸ Insert disk and boot, Recent disks, the Disk Library) waits in
`DiskWaitingForRom` (`RomOfferText.h`). `bootDiskThatWaited`, polled every frame,
boots it as soon as a ROM is loaded, whoever loaded it.

- The last one asked for wins.
- A session loaded meanwhile drops it, and so does **Do not start this disk** on the
  empty screen. Inserting another disk without booting does not.
- Once it boots, the Welcome panel closes: it would cover the screen.
- It lives in memory only: a restart forgets it.
- The command line's other actions wait with it, except with `--ai-control`, where
  they have already run on the machine the ROM replaces (docs/dev/rom-fetch.md § ROM download and import).
