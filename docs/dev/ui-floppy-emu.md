# Floppy Emu (BMOW)

What POM2 models of the BMOW Floppy Emu, which real drive each of its modes mounts
into, and its SD-card rules.

Files: `src/FloppyEmuDevice.cpp`, `src/FloppyEmuDevice.h`, `src/FloppyEmu_ImGui.cpp`, `src/FloppyEmu_ImGui.h`, `src/MainWindow_FloppyEmu.cpp`

An SD-card + OLED + 3-button gadget (bigmessowires.com) that plugs into the disk port
and *becomes* a drive. POM2 already emulates every drive type it presents, so the
class models its *defining* behaviour, not another FDC, and is not a bus device.
Ref: BMOW Floppy Emu Model C manual §3 + §5.

| `FloppyEmuMode` (persistent, NVRAM) | Presents | Mounted into | Files (`acceptsFile`) |
|---|---|---|---|
| `Disk525` | 140 K, Disk II | drive 0 of the primary Disk II | dsk/do/po/nib/nb2/woz/2mg |
| `Disk35` | 800 K dumb 3.5" | the external Sony on a //c+ | dsk/do/po/moof/woz/2mg |
| `Unidisk35` | 800 K smart, ejectable | an intelligent SmartPort/Liron controller, through the storage coordinator | dsk/do/po/moof/woz/2mg |
| `SmartportHD` | ≤32 MB ProDOS block | same | po/hdv/2mg |

Out of scope: Dual-5.25 and Smartport-Unit-2 (IIgs daisy-chain) modes.

- **Mounting is routed by MainWindow** into the existing controller devices.
  Selecting an image mounts and boots/resets it. The mode chooses the route,
  independently of the extension.
- The device model only picks the image + mode and knows no ImGui / MainWindow /
  SlotBus, so format filtering, SD navigation and favdisks parsing unit-test alone.
- **File explorer**: bounded to the SD root, `..` + dirs-first, case-insensitive,
  filtered per mode.
- **Favorites**: `favdisks.txt` in the SD root. Optional `automount N` first
  meaningful line (0 never / 1 first / 2 most-recent), then one image path per line;
  blank/comment lines are skipped. Relative and absolute paths must stay inside the
  SD root after lexical and canonical checks; escapes through `..` or symlinks are
  dropped. The directive is parsed but the UI does not consume it for startup
  mounting.
- **Face** (`FloppyEmu_ImGui`): stylised 128×64 blue-on-black OLED + 3 buttons (PREV /
  NEXT / SELECT), two views (SD File Explorer; Settings → Disk Emulation Mode).
- The virtual "SD card" is `floppyemu/`, separate from the Disk Library folders.
  Settings: `floppyemu_mode`, `floppyemu_sd_root`, `show_floppy_emu`.

Pinned by `floppy_emu_smoke`, including extension filters and lexical/symlink
containment for favorites.
