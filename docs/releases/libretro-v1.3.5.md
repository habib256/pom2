# POM2 Libretro v1.3.5

Built from the same emulator as POM2 v1.3.5.

- **Sound.** On a ][, ][+ and //e, isolated speaker clicks sound one time in
  two, as measured on a real //e. Tones do not change.
- **Timing.** The 6522 of the Mockingboard reloads timer 2 as its reference
  measurements show, and the disk drive motor stops after the delay of the
  real controllers.
- **Closer to the hardware.** The IIc Plus passes its own ROM test, and the speech
  chips follow their documents more closely.
- **Disks.** A sector saved to a WOZ with an unusual bit cell stays readable, and a
  damaged flux capture is never written.
- **Save states.** Keep a copy of older states before saving: a state saved by
  this version may not load in v1.3.4.
- The Disk Commander, the paint editor, the debugger and the other desktop
  windows are not part of the core.

The core is installed from the ZIPs below; it is not in RetroArch's own
downloader yet.
