# 3.5" drive mechanical sounds

Which Sony drive events make a sound, and how are they stamped?

Files: `src/Sony35Drive.{h,cpp}`, `src/FloppySoundSink.h`, `src/FloppySoundDevice.{h,cpp}`, `src/SmartPortHub.{h,cpp}`

`Sony35Drive` carries a `FloppySoundSink* sound_`, set by `EmulationController` to
the 3.5" `FloppySoundDevice` (`floppy35`, a second instance next to the Disk II's
`floppy525`, wired to all three built-in Sony drives and, through
`LironCard::setFloppySound`, the Liron's). It has its own 3.5" sample set and its
own `_35` volume/mute/pan keys. The device itself: [floppy mechanical sounds](audio-floppy-sounds.md).

**Cycle stamping.** `seekPhaseW(phases, emuCycles)` takes the CPU-cycle counter at
the strobe edge; `SmartPortHub::onIwmPhases` forwards `IWMDevice::emuCycles()`. The
LSTRB rising edge fires `strobeWriteRegister(regSelect())` (Sony GCR map, see the
`Sony35Drive.cpp` header):

| Register | Name | Effect |
|---|---|---|
| `0x0` | DirNext | `directionIn_ = false` (step toward cyl+1) |
| `0x1` | StepOn | `moved && sound_->step(track_, lastStrobeCycle_)` |
| `0x2` | MotorOn | `if (!motorOn_) sound_->motor(true, hasDisk)` |
| `0x3` | EjectOff | no-op (MAME) |
| `0x4` | DirPrev | `directionIn_ = true` (step toward track 0) |
| `0x6` | MotorOff | `if (motorOn_) sound_->motor(false, hasDisk)` |
| `0x7` | EjectOn | queue the write-back (sink); `completeEject()` → `sound_->latch(false)` only once it lands (or inline with no sink) |
| /ENBL high | `monW(true)` | `if (motorOn_) sound_->motor(false, hasDisk)`; `directionIn_ = false` (ERS 699-0452-A § 3.2.2) |

`moved` gates the step so head bumps at track 0 or 79 do not click. Motor
transitions are edge-only.

`EmulationController::mount35/eject35` call `drive->emitInsertClick(true/false)`
after `notifyMediaChange()`, which forwards to `sound_->latch(inserting)` (lid close
/ open on the Virtual ][ bank, the MAME click otherwise).
