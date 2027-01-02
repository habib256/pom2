# Disk Inspector: head, head trail, the window's time

Who stamps the head trail, on which clock, and why it does not fade on machine time under the disk turbo.

Files: `src/HeadTrail.h`, `src/diskinspector/DiskInspectorView.*`, `src/DiskInspectorDevices.*`, `src/DiskIICard.cpp`,
`src/Sony35Drive.cpp`, `src/Disk35Image.cpp`

## Head

A Disk II reports its quarter-track and angle; a Sony mechanism (the //c+'s drives, a Liron bay with its bus responder
off) its track and side, no angle. A 3.5" drive's two heads move together: the track's ring is drawn on both discs, the
head in use with its outline (dark under light, readable on a pale nominal layout), the other dimmed. A unit that serves
blocks has no head: the window puts one on the track, side and sector of the last block it served, labelled *Derived from
block access*, while that access is younger than the fade, on the window's time (`placeOf35`, the inverse of
`Disk35Image::blockIndexFor`).

## Trail

Ticked by default, beside *Show head*. Each position (quarter-track; `track * 2 + side` on a 3.5") keeps the stamp of the
last read pass and of the last write, drawn as FULL rings (at 300 rpm the head sweeps a whole track in 200 ms; a Disk II
write is a full ring too, not the arc written) in the Memory Heatmap's read and write colours (`heatview::kindColour`),
fading over the **Fade** slider's time: 0.25-60 s, logarithmic, 3 s by default and on a right-click
(`TrailTime::setFadeSeconds`, setting `disk_inspector_fade`; it changes how existing marks are drawn, not when they were
made).

**Recorded by the drive, at events only.** Sampling once a frame would miss a seek out and back inside one frame under
disk turbo.

| Event | Stamps | Where |
|---|---|---|
| head step | every position it crosses | `DiskIICard::carryAngleAcrossStep`, `Sony35Drive` StepOn |
| motor stop, drive deselected, side change | where the head was | `stopSpindle`, `notePreWriteSelect`, Sony MotorOff / side change |
| Q7 rise, Sony write | a write | `notePreWriteTrack`, and `writeFlux` for a window with flux in it (not `writeStart`: the IWM enters write mode with nothing to write too) |
| 3.5" block served | its track and side | `Disk35Image::readBlock` / `writeBlock` |

A turning head is drawn live. While observed, the drive also records
up to 8192 changes of angular bin (1/256 turn) or 3.5-inch block accesses.
The window maps the samples to data fields on the captured surface.
After D5 AA AD, DOS address searches return to the instruction that
polled D5. The inspector filters that pattern without assuming a fixed
RWTS address. This is a heuristic for custom loaders. The mechanism-only
Sony path has no block number and retains the head rings.

## Stamps are on the machine's clock

- A stamp is `(cycles >> 8) + 1` of the OWNER's clock: the Disk II card's stock bus cycles (`cpuCycleTotal`, which an
  accelerator does not speed up); for the rest, the beam's clock (`Memory::videoNow`), installed by the window the first
  frame it sees the device: a 3.5" medium or Sony drive records nothing before.
- `gather` moves the Disk II card's marks onto the beam's clock (one offset, both count the same crystal), so every trail
  the window holds, and every device's last access, share one timebase.
- Paused, the trail stands still; at any host pacing it fades in emulated seconds. A rewind moves the clock back under it:
  `take` drops stamps left in the future.
- **Not state**: no snapshot, session, rewind frame or replay witness carries a trail, and the guest cannot see one.
- A media change clears it (`endWriteForMediaChange`; the 3.5" and block trails key on `mountId()`).

## The window's time (`TrailTime`)

**The disk turbo is the exception.** While a drive is busy, `MainWindow::updateAutoTurbo` runs 1 000 000 cycles a window
frame (about 50 frames of machine time) and keeps it for 8 frames after the last access (the busy hysteresis of
`Block512Backing` / `SmartPortUnit`). Faded on machine time, a mark made in a burst is gone three window frames later,
before the turbo even stops: on a //e with DIX on a `smartport35` unit, or ProDOS on an HDV, nothing would ever be seen.
Evidence: `disk_inspector_devices` with the app's turbo rule: a mark stays 3 window frames with machine-time fading, ≥ 60
with this rule (the assertion, mutation-checked); the probe's `dix_2s.png` / `hdv_3s.png`.

So `diskview::TrailTime` is machine time with each turbo frame counted at the machine's normal rate (`rate` = base budget /
turbo budget, `EmulationController::getBaseCyclesPerFrame` / `getCyclesPerFrame`). It is a piecewise-linear map from the
beam's clock, one knot per change of rate (a turbo starting or ending) over the last 120 s of shown time (twice the longest
fade: a slider pulled up must find them), none for a frame in which the clock did not move (a knot a frame would grow
without bound while paused). Paused it stands; the speed menu's pacing still scales it.
