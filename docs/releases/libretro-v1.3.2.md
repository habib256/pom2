# POM2 Libretro v1.3.2

Built from the same emulator as POM2 v1.3.2.

- **ImageWriter II.** The printer behind a printer card follows Apple's
  Technical Reference much more closely: MouseText, half-height and script
  characters, bold and wide graphics, print speed by font, and `ESC c` that
  moves no paper.
- **Display.** The PAL //e's coloured lines show their dot pattern, and on
  NTSC the text of a mixed graphics/text screen is coloured as on a
  composite monitor.
- **Disks.** A disk image another program changed on the same date is
  detected before the core writes to it.
- **Cassette.** Awkward recordings decode.
- The ADTPro Server, the AY Keyboard and the other desktop windows are not
  part of the core.

Nothing is sent to the libretro buildbot yet: the core is installed from the
ZIPs below.
