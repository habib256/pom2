# Disk Inspector: window, devices, Drive in use

What the Disk Inspector shows, where its code lives, and how a pane chooses its drive.

Files: `src/diskinspector/` (`DiskInspector_ImGui.*`, `DiskInspectorView.*`, `DiskInspectorPaint.*`),
`src/DiskInspectorDevices.*`, `src/HeadTrail.h`, `src/DiskSurfaceMap.h`

Tools → *Disk Inspector*. One pane per disk. Details by medium: [5.25" surface, formats, timing](inspector-disk-525.md),
[3.5" surface](inspector-disk-35.md), [block devices](inspector-disk-blocks.md),
[head, trail and the window's time](inspector-disk-trail.md).

| Kind | Devices |
|---|---|
| 5.25" | a Disk II drive |
| 3.5" | a SmartPort or SuperDrive unit, a Liron bay, the //c+'s on-board drives |
| block device | HDV, CFFA, SmartPort / Liron hard disk, DAN ][ |

- **A class of its own**, `pom2::DiskInspectorWindow` (MainWindow holds one and draws it every frame), so
  `disk_inspector_ui_probe` draws the REAL window off screen over real machines and writes PNGs, and
  `disk_inspector_devices` (ctest) runs its per-frame read (`inspector::gather`) over real boots with the app's disk turbo.
- **Inventory** (`DiskInspectorDevices`): built under the lock; ids are kept between frames, never pointers. A Disk II
  drive is `slot * 2 + drive`, which the Internal Disks & Media window's *Inspect* button sets.
- **Drawing rules** are `DiskInspectorView` (GL-free, pinned by `disk_head_trail`); the ImGui / GL painting is
  `DiskInspectorPaint`.
- The five ticks (Show head, Head trail, Color, Formats, Contents) and the drive choice live in ImGui's state storage: per
  run, not saved.

## Drive in use

The first entry of each pane's selector and the default (owner, 2026-12-02); an explicit drive pins the pane. The pane
follows the device accessed last among the whole inventory (a spinning Disk II or Sony drive counts as now; otherwise the
last read or write), judged on [the window's time](inspector-disk-trail.md#the-windows-time-trailtime): on machine time, a
hard disk read under the turbo is stale before the next frame and the pane never leaves the boot floppy.

No flapping (`diskview::follow`, pinned by `disk_head_trail`): the shown device is kept until another has been the one
accessed last for ~0.25 s without a break (a short read on another volume, then silence, moves the pane; two devices used
in turn do not), or the shown one has been quiet ~1 s while another is busy. With nothing accessed it stays; a device gone
is let go; nothing shown yet takes the first device read (the boot device).
