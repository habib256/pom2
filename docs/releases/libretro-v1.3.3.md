# POM2 Libretro v1.3.3

Built from the same emulator as POM2 v1.3.3.

- **Save states.** States made with the v1.3.2 core load, on a //c and
  without Apple's Disk II ROM too.
- **Disks.** ProDOS's formatter no longer answers DISK II DRIVE TOO SLOW,
  DOS 3.2's INIT completes, and an empty WOZ mounts as a blank disk.
- **Display.** On a //e, a switch between lo-res and hi-res or text in the
  middle of a line shows the last column of the old mode as the real machine
  does.
- **Sound.** The AY chip's envelope follows the real chips.
- The debugger, the paint editor and the other desktop windows are not part
  of the core.

Nothing is sent to the libretro buildbot yet: the core is installed from the
ZIPs below.
