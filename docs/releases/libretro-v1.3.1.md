# POM2 Libretro v1.3.1

Built from the same emulator as POM2 v1.3.1.

- **Save states and run-ahead while a program writes a disk.** A state taken
  while a Disk II writes past track 34 (a 40-track DOS, a copier) used to be
  refused, on every frame under run-ahead. A write cut in the middle by a
  state restores the sector as it was instead of half new, half old.
- **DiskCopy 4.2 disks.** A DiskCopy image saved by an earlier version under
  `NAME.po` remains the disk that is mounted, played in place or from the
  save folder, long names included. New saves keep who formatted the disk.
- **3.5-inch disks** are laid out as their system formatted them (4:1 for an
  Apple II 800K disk, 2:1 for a Macintosh one).
- **The PAL //e's own colours.** The composite picture of the PAL //e models
  takes its hues from a model of the motherboard's PAL encoder.
- **A disk save that fails at unload is kept.** The guest's disk goes to a
  copy beside the image, or in `saves/pom2/unsaved-media`, and the log says
  where.
- **Windows.** A `.m3u` saved in the ANSI code page loads instead of closing
  RetroArch.
- States written by this core load in v1.3.0's, and the other way round.

Nothing is sent to the libretro buildbot yet: the core is installed from the
ZIPs below.
