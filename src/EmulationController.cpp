// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#include "EmulationController.h"

#include "CpuClock.h"
#include "Block512Backing.h"   // pom2::mediaWriteEpoch
#include "Logger.h"
#include "HostIoEpoch.h"
#include "HostPacing.h"
#include "MachineRestartEpoch.h"   // pom2::noteMachineRestart
#include "MachineTimeDevice.h"
#include "ThreadGuard.h"
#include "ThreadPriority.h"
#include "BlockWriteBackExecutor.h"   // pom2::drainMediaCommits

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>

void EmulationController::setVideoStandard(VideoStandard s)
{
    videoStandard_.store(s);
    const VideoTiming& vt = pom2VideoTiming(s);
    frameIntervalNs.store(pom2FrameIntervalNs(vt));
    // The standard's nominal clock is NOT what the machine runs at when a
    // profile solders an accelerator into its budget: the //c+ carried
    // defaultCyclesPerFrame = 68180 (4 090 908 cycles per emulated second)
    // until 2026-10-21, when its 4× became the ZipChip it really is and
    // reaches this fan-out through applyAcceleratorClock instead. Handing 1 022 727 to the emuCycles consumers made each of them
    // read a //c+ cycle stamp as four times the time it is — a 4 kHz speaker
    // tone rendered at 1 kHz while producing four seconds of audio per
    // second of wall clock. Scale by the profile's own budget, which
    // applyProfile has already committed (step 10 sets it before calling
    // here). On every 1× machine the ratio is exactly 1 (17030/17030,
    // 20280/20280) so not one constant moves. Both ways: a speed below 1×
    // (`--speed`, AI `/speed`) burns fewer cycles a second, and handing the
    // stock clock to the queues then starved them.
    // The UI/CLI/API MAX bucket is the 1,000,000-cycle work budget. It
    // fast-forwards emulated time; interpreting it as a 60 MHz oscillator
    // makes the Disk II boot ROM miss every nibble on its fixed bus clock.
    // Custom 2x/4x CPU-frequency settings retain their existing clock model.
    const int requestedBase = baseCyclesPerFrame_.load();
    const int base = requestedBase == 1'000'000 ? vt.cyclesPerFrame : requestedBase;
    const double hz = static_cast<double>(vt.cpuClockHz) *
        (base > 0 ? static_cast<double>(base) / vt.cyclesPerFrame : 1.0);
    cpuClockHz_.store(hz);
    const double machineHz = machineCpuHz(vt, requestedBase, hz, 1.0);
    machineCpuClockHz_.store(machineHz);
    mem.setVideoStandard(s);
    mem.slotBus().setCardClockMultiplier(1.0);   // the fan-out below is at 1x
    // The Zip's 4 MHz and its millisecond delays are against the stock clock.
    zipChip_.setStockClockHz(static_cast<double>(vt.cpuClockHz));
    fastChip_.setStockClockHz(static_cast<double>(vt.cpuClockHz));
    iicPlusZip_.setStockClockHz(static_cast<double>(vt.cpuClockHz));
    // Retune the 1-bit speaker's cycle→sample reconstruction to the standard's
    // actual CPU clock (PAL ≈ 1.0156 MHz vs NTSC ≈ 1.0227 MHz). Without this
    // the audio path assumed NTSC under PAL and starved the reconstructor,
    // glitching continuous speaker music. (AY/SSI263 device clocks stay at the
    // NTSC nominal by design — their 0.7 % delta is an inaudible pitch approx.)
    if (spk) spk->setCpuClock(hz);
    // Same starvation applies to the cassette's realtime pulse monitor (its
    // tape-FILE timebase intentionally stays NTSC-nominal — format spec).
    if (tape) tape->setCpuClock(hz);
    // The floppy sound banks classify head-step cadence from emuCycles deltas
    // (drainCommands), so they divide by the same clock. 0.7 % is not audible
    // on its own, but leaving one cycle-stamped consumer on the compile-time
    // NTSC constant is how the speaker/cassette bugs started.
    if (floppy525) floppy525->setCpuClock(
        hz);
    if (floppy35) floppy35->setCpuClock(
        hz);
    // ...and the speed menu's pacing k, the ratio every card derives from
    // the two clocks below (HostPacing.h, applyClockLocked).
    if (floppy525) floppy525->setHostPacing(pom2::hostPacing(hz, machineHz));
    if (floppy35)  floppy35->setHostPacing(pom2::hostPacing(hz, machineHz));
    if (tape)      tape->setHostPacing(pom2::hostPacing(hz, machineHz));
    // The Mockingboard's emuCycles replay cursor (audio thread) needs the
    // same retune: it maps a queued AY register write's CPU-cycle stamp to
    // a sample offset inside the buffer, so a cursor left at the NTSC rate
    // outruns a PAL producer and collapses every write to the buffer edge.
    // Reached through the slot bus — the card is owned there, and a profile
    // switch re-plugs it, so this is re-applied on every standard change.
    // Virtual hook rather than a dynamic_cast per card type: casting made
    // EmulationController link-depend on every card it named, breaking
    // tests that link the controller without them.
    // Slot 0 included: it is the //e aux slot, where the Premium SoftCard
    // //e times its own 6 MHz Z80 against this clock (bug hunt 2026-10-31).
    for (int slot = 0; slot < SlotBus::kSlotCount; ++slot) {
        if (SlotPeripheral* card = mem.slotBus().peripheral(slot)) {
            card->setCpuClock(hz);
            card->setMachineCpuClock(machineHz);
            card->setStandardClock(vt.cpuClockHz);
        }
    }
    // The on-board 3.5" mechanisms turn at a real-time RPM against the
    // crystal, not against the accelerated budget (SlotPeripheral.h).
    if (drive35Int) drive35Int->setStandardClock(vt.cpuClockHz);
    if (drive35Ext) drive35Ext->setStandardClock(vt.cpuClockHz);
    if (drive35Ext2) drive35Ext2->setStandardClock(vt.cpuClockHz);
}

EmulationController::EmulationController() : EmulationController(AudioDevice::OutputMode::Host) {}

EmulationController::EmulationController(AudioDevice::OutputMode audioMode)
    : processor(&mem), writeBackQueue_(*this)
{
    cyclesPerFrame.store(POM2_TIMING_NTSC.cyclesPerFrame); processor.setNcr65C02(true);   // Apple's 65C02 is NCR's (M6502.h)
    baseCyclesPerFrame_.store(POM2_TIMING_NTSC.cyclesPerFrame);

    // Audio device first — we want its negotiated sample rate before the
    // cassette starts streaming. miniaudio sometimes negotiates 48 kHz on
    // Apple Silicon even when 44.1 kHz is requested; using a stale rate
    // would drift the cassette pulse playback by the rate ratio.
    audioDev = std::make_unique<AudioDevice>(audioMode);
    tape     = std::make_unique<CassetteDevice>();
    tape->setAudioOutputSampleRate(audioDev->getActualSampleRate());
    tape->setAudioAvailable(audioDev->isAvailable());
    // A host device that failed to open still takes its sources: the output
    // may appear later and be opened then (AudioDeviceWatch.h), and a source
    // left out here would stay silent after that. An offline device never
    // opens and takes none, as before.
    const bool takesSources = audioDev->isAvailable() || audioDev->hostMode();
    if (takesSources) audioDev->addSource(tape.get());

    // 1-bit speaker: cycle-driven AudioSource. Sample rate must match
    // the device's negotiated rate or the audio drifts.
    spk = std::make_unique<SpeakerDevice>();
    spk->setSampleRate(audioDev->getActualSampleRate());
    if (takesSources) audioDev->addSource(spk.get());

    // Floppy mechanical sounds — two independent instances so the 5.25"
    // and 3.5" sample sets coexist (FloppySoundDevice stores a single
    // sample bank per instance). Samples are loaded later by MainWindow
    // once the roms/floppy_samples/ directory has been probed; both
    // sources are silent until then. Loading at audio-construction time
    // would require EmulationController to know about a roms/ filesystem
    // convention that is otherwise MainWindow's concern.
    floppy525 = std::make_unique<FloppySoundDevice>();
    floppy525->setSampleRate(audioDev->getActualSampleRate());
    if (takesSources) audioDev->addSource(floppy525.get());

    floppy35 = std::make_unique<FloppySoundDevice>();
    floppy35->setSampleRate(audioDev->getActualSampleRate());
    if (takesSources) audioDev->addSource(floppy35.get());

    // //c / //c+ on-board IWM. Memory mirrors $C0E0-$C0EF accesses to
    // this device on iicHasAltBank profiles so its state machine
    // (MAME-faithful, see `IWMDevice.{h,cpp}`) evolves in lock-step
    // with the slot-6 DiskIICard's lightweight shadow. On II/II+/IIe/
    // /16K-//c profiles the pointer is set but never consulted (the
    // iicHasAltBank guard in Memory keeps the mirror off).
    iwmDev = std::make_unique<pom2::IWMDevice>();
    // Routes $C0EC/ED/EE/EF *reads* through the IWM on iicHasAltBank
    // profiles. ON by default (`Memory.h iwmAuthoritative = true`), but
    // since 2026-07-29 "authoritative" is scoped to the one device the
    // IWM owns: IIcClassProfile::ioReadIWM returns the IWM's byte only
    // while the SmartPortHub routes to a 3.5" Sony; 5.25" data always
    // comes from DiskIICard's LSS (the IWM walker mis-framed RWTS
    // enough that a //c+ DOS 3.3 SAVE failed its write-verify). Set
    // `POM2_IWM_AUTHORITATIVE=0` to force full shadow mode.
    if (const char* env = std::getenv("POM2_IWM_AUTHORITATIVE")) {
        mem.setIWMAuthoritative(env[0] != '0');
    }

    // //c+ SmartPort 3.5" hub. Holds the two Sony 3.5" drive objects
    // plus the drive-selection state machine. MIG state changes
    // (Memory $C0CC / $C0CE windows on bank-1 alt firmware) route
    // through it; the IWM's phases/devsel callbacks are wired here so
    // 3.5" drives receive command strobes. Off-path on II/II+/IIe/
    // 16K-//c profiles — the hub is constructed but Memory never
    // routes traffic into it unless `iicHasAltBank` is set.
    image35Int = std::make_unique<pom2::Disk35Image>();
    image35Ext = std::make_unique<pom2::Disk35Image>();
    image35Ext2 = std::make_unique<pom2::Disk35Image>();
    drive35Int = std::make_unique<pom2::Sony35Drive>();
    drive35Ext = std::make_unique<pom2::Sony35Drive>();
    drive35Ext2 = std::make_unique<pom2::Sony35Drive>();
    hub        = std::make_unique<pom2::SmartPortHub>();
    drive35Int->setImage(image35Int.get());
    drive35Ext->setImage(image35Ext.get());
    drive35Ext2->setImage(image35Ext2.get());
    // Mechanical-sound source: dedicated 3.5" `FloppySoundDevice`
    // instance, loaded with the `35_*.wav` Sony sample set. Step cadence
    // + motor on/off are driven from `Sony35Drive::strobeWriteRegister`
    // cases 0x1 / 0x2 / 0x3, stamped with the IWM's last-tick CPU cycle
    // so the audio thread can measure cadence in emulated time (matches
    // the comment block on FloppySoundSink::step). Samples are loaded
    // later by MainWindow from roms/floppy_samples/ — until then the
    // 3.5" channel stays silent.
    drive35Int->setFloppySound(floppy35.get());
    drive35Ext->setFloppySound(floppy35.get());
    drive35Ext2->setFloppySound(floppy35.get());
    // Firmware-issued ejects (register 7) fire from the IWM path on the CPU
    // worker, `stateMtx` held. Route their write-back through the queue so
    // the 800 KB rewrite happens off that lock — see WriteBackQueue.
    drive35Int->setWriteBackSink(&writeBackQueue_);
    drive35Ext->setWriteBackSink(&writeBackQueue_);
    drive35Ext2->setWriteBackSink(&writeBackQueue_);
    hub->attach(iwmDev.get());
    hub->setSony35(drive35Int.get(), nullptr, nullptr);

    // Dallas DS1216E "No-Slot Clock". Battery-backed on real hardware,
    // so we hold it at controller scope; survives profile switches and
    // CPU resets. Memory hooks the $F800-$FFFF intercept through this
    // pointer; nullptr disables (MainWindow toggles via setEnabled()).
    noSlotClock_ = std::make_unique<pom2::NoSlotClock>();

    // Run-control debugger. Constructed always, attached to the CPU never —
    // until something is armed. An un-armed debugger holds no memory (its
    // bitmaps are lazy) and leaves `M6502::run` on the loop it has always
    // used, so a session that does not debug pays nothing for it.
    debugger_ = std::make_unique<pom2::Debugger>();
    debugger_->setMemory(&mem);
    // Where Memory reports a watched write. The sink is permanent; what
    // switches watchpoints on and off is Memory's own (lazily allocated)
    // diversion table, rebuilt by syncDebugHook().
    mem.setWatchSink(debugger_.get());

    // Wire $C020 / $C060 (cassette) and $C030 (speaker, with sub-
    // instruction timestamping via the CPU back-pointer).
    mem.setCassetteDevice(tape.get());
    mem.setSpeakerDevice(spk.get());
    mem.setCpu(&processor);
    mem.setIWM(iwmDev.get());
    mem.setSmartPortHub(hub.get());
    // The plain //c's external 3.5": its own firmware over the SmartPort
    // bus, answered by whatever the built-in slot 5 holds. Only the
    // 32 KB //c profile consults it (IIcClassProfile::ioReadIWM).
    extSmartPort_ = std::make_unique<pom2::IIcExternalSmartPort>(&mem.slotBus());
    mem.setExternalSmartPort(extSmartPort_.get());
    mem.setNoSlotClock(noSlotClock_.get());
}

EmulationController::~EmulationController()
{
    exitRequested.store(true);
    wakeCv.notify_all();
#ifndef __EMSCRIPTEN__
    if (worker.joinable()) worker.join();
#endif

    // Stop the deferred 3.5" write-back thread while `stateMtx` and the drives
    // are still alive: it takes that lock to report each commit, and member
    // destruction order would have destroyed the mutex first (it is declared
    // AFTER the queue, so it goes first). Leftover payloads are committed
    // here, which is the last chance the session's guest writes get.
    writeBackQueue_.shutdown();
    // And let the floppy autosave land what it captured (MediaAutosave.h):
    // its worker is process-wide, and a commit still running at exit would
    // leave nothing worse than temp debris — but it would lose the write.
    pom2::drainMediaCommits();
    // The //c+ 3.5" disks the quit's flush could not save: to a rescue copy.
    for (auto* image : {image35Int.get(), image35Ext.get(), image35Ext2.get()}) if (image) (void)image->rescueUnsaved("Disk35");

    // Tear down audio first so the callback thread is drained before the
    // sources it's pulling from go away.
    if (audioDev && tape)      audioDev->removeSource(tape.get());
    if (audioDev && spk)       audioDev->removeSource(spk.get());
    if (audioDev && floppy525) audioDev->removeSource(floppy525.get());
    if (audioDev && floppy35)  audioDev->removeSource(floppy35.get());
    audioDev.reset();
    mem.setCassetteDevice(nullptr);
    mem.setSpeakerDevice(nullptr);
    mem.setCpu(nullptr);
    mem.setIWM(nullptr);
    mem.setSmartPortHub(nullptr);
    mem.setExternalSmartPort(nullptr);
    mem.setNoSlotClock(nullptr);
    mem.setCpuSocketAccelerator(nullptr);
    tape.reset();
    spk.reset();
    floppy525.reset();
    floppy35.reset();
    iwmDev.reset();
    // Order matters: hub holds raw pointers to the drives, drives hold
    // raw pointers to the images. Tear down in reverse-attach order so
    // no dangling pointers escape into the audio/UI thread.
    hub.reset();
    drive35Int.reset();
    drive35Ext.reset();
    drive35Ext2.reset();
    image35Int.reset();
    image35Ext.reset();
    image35Ext2.reset();
}

// ─── Cassette transport ───────────────────────────────────────────────────

namespace {
const char* const kTapeOperatedByHand = "the cassette deck was operated by hand";
}

bool EmulationController::loadTape(const std::string& path)
{
    // Two-phase, for the reason in MediaMount.h: `stateMtx` is held by the CPU
    // worker every 4096-cycle chunk and by the UI thread on every frame, and a
    // tape load is not a small read — `.mp3/.ogg/.flac` are decoded in FULL
    // (up to 30 emulated minutes) and pulse-extracted frame by frame.
    //
    // Phase 1 decodes into a detached `DecodedTape` with no lock held: the
    // decoder is static and cannot reach the deck. Phase 2 is the commit
    // under the lock — the durations swap and the transport reset, memory
    // only. The deck used to be unhooked from the bus instead while the
    // loader wrote straight into it unlocked, and a session save on the AI
    // thread (`appendSessionState`, under the lock) iterated `loadedDurations`
    // while the loader move-assigned it: a use-after-free, or a record mixing
    // the old tape's position with the new tape's pulses. The deck now stays
    // on the bus throughout, so a running program is not blind to $C060
    // during the decode either.
    CassetteDevice::DecodedTape decoded;
    std::string error;
    const bool ok = CassetteDevice::decodeTapeFile(path, decoded, error);
    std::lock_guard<std::mutex> lk(stateMtx);
    if (!ok) { tape->setLastError(error); return false; }
    endInputJournalLocked(kTapeOperatedByHand);
    return tape->commitDecodedTape(std::move(decoded));
}
bool EmulationController::saveTape(const std::string& path)
{
    // Copy under the lock, write without, deck left ON the bus (a running SAVE keeps toggling).
    CassetteDevice::RecordingCopy rec;
    { std::lock_guard<std::mutex> lk(stateMtx); rec = tape->copyRecording(); }
    std::string error; const bool ok = CassetteDevice::saveRecording(rec, path, error);
    std::lock_guard<std::mutex> lk(stateMtx); tape->setLastError(error); return ok;
}
// The transport verbs below change what the guest reads at $C060. A host
// input recording holds no cassette event, and its playback starts from a
// session whose deck never sees the press, so the guest's tape reads — and
// the next fingerprint — would differ: the recording (or the playback) ends
// here, at the press, the way a disk change ends it. An empty deck reads the
// same whatever is pressed, so it leaves a recording alone. Capturing what
// the guest WRITES ($C020: REC, clearing the capture) changes nothing it
// reads, and does not end one either.
void EmulationController::noteTapeOperatedLocked()
{
    if (tape->hasLoadedTape()) endInputJournalLocked(kTapeOperatedByHand);
}
void EmulationController::playTape()         { std::lock_guard<std::mutex> lk(stateMtx); noteTapeOperatedLocked(); tape->playTape(); }
void EmulationController::stopTape()         { std::lock_guard<std::mutex> lk(stateMtx); noteTapeOperatedLocked(); tape->stopTape(); }
void EmulationController::pauseTape(bool p)  { std::lock_guard<std::mutex> lk(stateMtx); noteTapeOperatedLocked(); tape->setPlaybackPaused(p); }
void EmulationController::rewindTape()       { std::lock_guard<std::mutex> lk(stateMtx); noteTapeOperatedLocked(); tape->rewindTape(); }
void EmulationController::ejectTape()        { std::lock_guard<std::mutex> lk(stateMtx); noteTapeOperatedLocked(); tape->ejectTape(); }
void EmulationController::clearTapeCapture() { std::lock_guard<std::mutex> lk(stateMtx); tape->clearRecordedTape(); }
void EmulationController::armRecording()     { std::lock_guard<std::mutex> lk(stateMtx); tape->armRecording(); }
void EmulationController::seekTapeRelative(double dt)
{
    std::lock_guard<std::mutex> lk(stateMtx);
    noteTapeOperatedLocked();
    tape->seekRelativeSeconds(dt);
}
void EmulationController::setCassetteVolume(float v) { tape->setVolume(v); }

// ─── 3.5" Sony SmartPort ──────────────────────────────────────────────────
// MAME `apple2e.cpp:4521-4524` instantiates `m_floppy[2..3]` as `add_35()`
// drives. POM2 collapses the "drive" + "image" into a single mount call
// per slot index.

bool EmulationController::externalSony35Connected(int idx) const
{
    return idx == 1 ? hub->external35() != nullptr
         : idx == 2 ? hub->external35Second() != nullptr : false;
}

void EmulationController::connectExternalSony35(int idx, bool connected)
{
    auto* first = hub->external35();
    auto* second = hub->external35Second();
    if (idx == 1) { first = connected ? drive35Ext.get() : nullptr; if (!connected) second = nullptr; }
    if (idx == 2) { second = connected ? drive35Ext2.get() : nullptr; if (connected) first = drive35Ext.get(); }
    hub->setSony35(drive35Int.get(), first, second);
}

bool EmulationController::mount35(int idx, const std::string& path, bool click)
{
    if (idx < 0 || idx >= kSony35Drives) return false;
    // The OUTGOING disk is saved first, unlocked, as the Disk II mount does
    // (StorageCoordinator::mountDiskII): phase 2 below flushes a dirty
    // medium inline — 800 KB and an fsync under `stateMtx` — and the floppy
    // autosave keeps `dirty_` set while its own commit is in flight, so that
    // ran after any write in the last second (bug hunt 2026-10-23). The
    // inline flush stays the fallback.
    { std::string ignored; (void)syncFloppyMedia(ignored); }

    // Two-phase, for the reason in MediaMount.h: `stateMtx` is held by the CPU
    // worker every 4096-cycle chunk and by the UI thread on every frame, so
    // reading and GCR-decoding an 800K image inside it froze the machine and
    // the window together. Phase 1 is that read, with no lock held; phase 2
    // below is a move.
    //
    // Phase 1 needs one thing from the object — the write-back flag — plus a
    // hint about whether the read is worth doing at all: re-inserting the file
    // the guest has unsaved writes to would capture pre-flush bytes, and
    // installing those rolls the writes back.
    //
    // The hint is only a hint. It is read under one lock and acted on under
    // another, so the guest can dirty the medium in between; the decision that
    // MATTERS is re-taken below, under the same lock as the flush, and a
    // wasted phase-1 read is simply discarded. `DiskIICard::installDisk` does
    // not need this dance because its caller holds one lock across both steps.
    // A firmware eject whose commit is still queued owns this medium's
    // writes (Sony35Drive::ejectPending_). Mounting over it lost them when
    // that commit then failed, and a mount of the SAME file read the
    // pre-commit bytes and was then ejected by the completion (bug hunt
    // 2026-09-17). Let it finish first, unlocked — eject35 does the same.
    const auto ejectPending = [this, idx] {
        std::lock_guard<std::mutex> lk(stateMtx);
        const pom2::Sony35Drive* d = &sony35(idx);
        return d && d->isEjectPending();
    };
    while (ejectPending()) writeBackQueue_.drain();

    // Re-inserting the disk that is already in the bay — under ANY spelling
    // of its path: the Disk Library uses relative paths, a file dialog
    // absolute ones, and /tmp is /private/tmp on macOS — is decided by
    // `Block512Backing::sameFile`, the way DiskIICard::installDisk and
    // Block512Backing::adoptImage already do. A string compare let a dirty
    // image be flushed and then REPLACED by the pre-flush bytes phase 1 had
    // read under the other spelling, and the next autosave wrote that stale
    // copy back over the file (bug hunt 2026-10-06). Phase 1 skips the read
    // whenever it is the same file, dirty or not: phase 2 re-reads it after
    // the flush, under the lock, where nothing can land in between.
    bool writeBack = false;
    bool skipRead  = false;
    {
        std::lock_guard<std::mutex> lk(stateMtx);
        pom2::Disk35Image* image = &disk35(idx);
        if (!image) return false;
        writeBack = image->isWriteBackEnabled();
        skipRead  = image->isLoaded() &&
                    pom2::Block512Backing::sameFile(image->path(), path);
    }

    pom2::Disk35Image staged;   // takes the file's claim here, unlocked
    staged.setWriteBackEnabled(writeBack);
    if (!skipRead && !staged.loadFile(path)) return false;

    // Phase 2. The outgoing disk's claim is released after the lock.
    pom2::DeferMediaFileReleases deferredReleases;
    std::unique_lock<std::mutex> lk(stateMtx);
    pom2::Disk35Image*  image = &disk35(idx);
    pom2::Sony35Drive*  drive = &sony35(idx);
    if (!image || !drive) return false;
    if (drive->isEjectPending()) {
        // The guest ejected while phase 1 read: start over behind it.
        lk.unlock();
        return mount35(idx, path, click);   // the caller's click, not the default
    }

    // Decided HERE, under the lock that also does the flush, so no window
    // exists between the two. Same file ⇒ re-read whatever the dirty flag
    // says: an autosave may have landed between the phases, and the staged
    // copy (if any) predates it.
    const bool staleAfterFlush =
        image->isLoaded() &&
        pom2::Block512Backing::sameFile(image->path(), path);

    if (image->isLoaded() && image->hasUnsavedChanges() &&
        !image->saveDirty()) {
        return false;  // keep the only in-memory copy mounted for retry
    }
    if (staleAfterFlush || !staged.isLoaded()) {
        // Rare: the file the guest just wrote to. The flush above has landed,
        // so read it back here, under the lock, and pay the inline cost.
        // Into `staged` as it is: a replacement keeps its write-back flag
        // and, when phase 1 read this path, phase 1's claim on the file.
        staged.setWriteBackEnabled(writeBack);
        if (!staged.loadFile(path)) return false;
    }
    *image = std::move(staged);
    if (idx > 0) connectExternalSony35(idx, true);
    drive->notifyMediaChange();
    // User-initiated mount → one-shot insert click. Same pattern as
    // `DiskIICard::insertDisk` (5.25"). Silent when no FloppySoundDevice
    // sink is wired (headless / tests).
    if (click) drive->emitInsertClick();
    return true;
}

// ─── Deferred 3.5" write-back queue ───────────────────────────────────────
// See EmulationController.h. `submit` runs with `stateMtx` held (the IWM
// strobed the drive's eject register on the CPU worker), so it does nothing
// but move a payload under its own uncontended mutex; `run` — a separate,
// guarded thread — does the file work with no machine lock in sight.

EmulationController::WriteBackQueue::~WriteBackQueue()
{
    shutdown();
}

void EmulationController::WriteBackQueue::shutdown()
{
    {
        std::lock_guard<std::mutex> lk(mtx_);
        stopping_ = true;
    }
    cv_.notify_all();
    // Join, do not detach: the queue may still hold the only copy of a
    // session's guest writes, and the process is about to exit.
    if (worker_.joinable()) worker_.join();
    // Anything still queued when the thread never started (or exited early)
    // is committed here rather than dropped. No completion is delivered: the
    // machine is being torn down, so the drive that would take the answer is
    // either gone or about to be.
    for (auto& item : queue_) {
        std::string error;
        if (!pom2::Disk35Image::commitWriteBack(std::move(item.pending), error))
            (void)pom2::Disk35Image::rescuePending(item.pending, "Sony35", error);   // MediaRescue.h
    }
    queue_.clear();
}

void EmulationController::WriteBackQueue::report(
    const Item& item, bool ok, const std::string& error)
{
    if (!item.done) return;
    // `mtx_` MUST be released here: `submit` runs with stateMtx held and takes
    // mtx_, so taking them in the other order would be the classic inversion.
    // The completion ejects: the claim it drops is released after the lock.
    pom2::DeferMediaFileReleases deferredReleases;
    std::lock_guard<std::mutex> lk(owner_.stateMtx);
    item.done(ok, error);
}

void EmulationController::WriteBackQueue::submit(
    pom2::Disk35Image::PendingWriteBack&& pending, Completion onDone)
{
    if (!pending.valid) return;
#ifdef __EMSCRIPTEN__
    // The browser build is compiled WITHOUT pthreads by design, so spawning a
    // thread here aborts the tab and takes the payload with it. There is no
    // lock to get out from under either — one thread runs the machine and the
    // frame loop — so the commit happens inline, exactly as the sinkless
    // branch in Sony35Drive does, and the completion runs on this thread with
    // the caller's lock already held (hence no `report()`, which would take
    // it a second time on a non-recursive mutex).
    Item item{ std::move(pending), std::move(onDone) };
    std::string error;
    const bool ok =
        pom2::Disk35Image::commitWriteBack(std::move(item.pending), error);
    if (!ok) pom2::log().warn("Sony35", "Deferred write-back failed: " + error);
    if (item.done) item.done(ok, error);
#else
    {
        std::unique_lock<std::mutex> lk(mtx_);
        if (stopping_) {   // a completion re-queuing late blocks inside shutdown()'s
            lk.unlock();   // join: dropped, they were lost. Teardown: inline, no completion.
            std::string error;
            if (!pom2::Disk35Image::commitWriteBack(std::move(pending), error))
                (void)pom2::Disk35Image::rescuePending(pending, "Sony35", error);   // MediaRescue.h
            return;
        }
        queue_.push_back(Item{ std::move(pending), std::move(onDone) });
        if (!worker_.joinable()) {
            // Guarded: an exception escaping a std::thread callable calls
            // std::terminate() with no log line (CLAUDE.md § thread barrier).
            worker_ = pom2::guardedThread("Disk35WriteBack", [this] { run(); });
        }
    }
    cv_.notify_one();
#endif
}

void EmulationController::WriteBackQueue::run()
{
    std::unique_lock<std::mutex> lk(mtx_);
    for (;;) {
        cv_.wait(lk, [this] { return stopping_ || !queue_.empty(); });
        if (queue_.empty()) {
            if (stopping_) return;
            continue;
        }
        Item item = std::move(queue_.front());
        queue_.erase(queue_.begin());
        busy_ = true;
        lk.unlock();                       // ← the file I/O happens here
        std::string error;
        bool ok = false;
        // Caught here, as runMediaCommit does: escaping to the thread guard it
        // left busy_ set, so drain() and quit waited for ever (2026-11-07).
        try {
            ok = pom2::Disk35Image::commitWriteBack(std::move(item.pending), error);
        } catch (const std::exception& e) {
            ok = false; error = std::string("deferred write-back threw: ") + e.what();
        } catch (...) {
            ok = false; error = "deferred write-back threw";
        }
        if (!ok)
            pom2::log().warn("Sony35", "Deferred write-back failed: " + error);
        // Outside `mtx_`, inside `stateMtx` — see report().
        try {
            report(item, ok, error);
        } catch (...) {
            pom2::log().warn("Sony35", "Deferred write-back: the completion threw");
        }
        lk.lock();
        busy_ = false;
        idleCv_.notify_all();
    }
}

void EmulationController::WriteBackQueue::drain()
{
    std::unique_lock<std::mutex> lk(mtx_);
    idleCv_.wait(lk, [this] { return queue_.empty() && !busy_; });
}

// eject35: EmulationController_Storage.cpp.

void EmulationController::start()
{
    // "Start" means "make the machine run": resume execution AND, on the
    // first call, spawn the worker thread. Re-arming the mode here is the
    // load-bearing part — applyProfile() and restartEmulationFromSettings()
    // both do stop()…rebuild cards…start() while the worker is ALREADY
    // live, so start() can't re-spawn the thread (worker.joinable() short-
    // circuits below). Without setting Running here the machine would stay
    // Stopped after a profile/slot switch and sit frozen on a garbage
    // (HOME-never-ran) text page — the "doesn't boot on launch" bug, since
    // a saved non-default profile auto-applies on startup. Keeps stop()/
    // start() symmetric: stop() parks the mode, start() un-parks it.
    // End the scrub setMode() would have: stop() leaves one standing, and
    // a profile switch then ran on "scrubbing" — no floppy autosave for the
    // session (bug hunt round five).
    scrubIndex_.store(pom2::RewindBuffer::kNoFrame);
    resumeTruncate_.store(pom2::RewindBuffer::kNoFrame);
    bool owed = false;
    {
        // A MachineHold engaged (holdMachine): the sequence that holds the
        // machine must find it parked — a profile switch's start() used to
        // run the worker under an AI /program/load's hold, whose store then
        // landed on a running machine. The run is owed to the hold instead.
        // Leaf lock, as in setMode: only atomics and the audio flag below.
        std::lock_guard<std::mutex> gate(rebuildMtx_);
        if (machineHolds_ > 0) {
            owed = runOwedToHolds_ = true;
        } else {
            // Same invariant as setMode(): clear workerParked_ on the setter
            // thread BEFORE mode leaves Stopped, or a later stop()/rewind
            // scrub can read the stale `true` of the previous park and
            // proceed mid-frame. Not when the hold keeps it parked.
            workerParked_.store(false);
            // Same reason as setMode(): the bus is silent while the machine
            // is not Running, and this path stores the mode directly.
            if (audioDev) audioDev->setSuspended(false);
            mode.store(Mode::Running);
        }
    }
    if (owed) pom2::log().info("Emul", "start deferred: a scripted sequence holds the machine");
    wakeCv.notify_all();
#ifndef __EMSCRIPTEN__
    // A worker that DIED — the exception barrier below caught a throw out of
    // workerLoop (a rewind capture's bad_alloc is the documented live case) —
    // is still `joinable()`, so the bare short-circuit treated it as running.
    // start() had by then already cleared `workerParked_` for a thread that
    // can never set it again, and the next stop() — quit, profile switch,
    // Slot-Config Apply — spun on that flag FOR EVER on the UI thread: the
    // window wedged with no way out but killing the process, which loses
    // every unflushed disk write. Reap the corpse and spawn a replacement
    // instead. The barrier unwinds out of the chunk loop with `stateMtx`
    // released and the CPU at an instruction boundary, so the machine state
    // is coherent and the user's Play means Play.
    if (worker.joinable()) {
        if (workerAlive_.load()) return;
        worker.join();
        pom2::log().warn("Emul",
            "CPU worker had died (see the barrier's error above) — restarting it");
    }
    workerAlive_.store(true);
    // Guarded: an exception escaping workerLoop() would call std::terminate()
    // and take the process with it, silently. workerLoop() captures rewind
    // frames — multi-MB vector growth against a 256 MiB budget — so bad_alloc
    // is a live possibility, not a theoretical one. On the way out (clean or
    // not) publish a coherent state: Stopped and parked, so waitUntilParked()
    // returns at once instead of burning its 200-step poll on a dead thread.
    worker = std::thread([this] {
        // The audio is made on this thread: ask the OS to run it ahead of
        // ordinary work, as far as the user may (ThreadPriority.h).
        pom2::runGuarded("Emulation", [this] {
            pom2::log().debug("Emulation", "thread " + pom2::raiseCurrentThreadPriority());
            workerLoop();
        });
        mode.store(Mode::Stopped);
        workerParked_.store(true);
        // Published LAST: start() reads it to tell a live worker from a dead
        // but still-joinable one, and must not reap a thread whose exit
        // bookkeeping has not landed yet.
        workerAlive_.store(false);
        wakeCv.notify_all();
    });
#endif
    // Under Emscripten the browser owns the frame schedule — the host
    // calls tickFrame() once per RAF. No worker thread is spawned.
}

void EmulationController::tickFrame()
{
    pom2::DeferMediaFileReleases deferredReleases;   // as the worker loop's
    pollMediaWriteBacks();
    const Mode m = mode.load();
    if (m == Mode::Stopped) {
        return;
    }
    if (m == Mode::Step) {
        const int n = stepsPending.exchange(0);
        if (n > 0) {
            std::lock_guard<std::mutex> lk(stateMtx);
            for (int i = 0; i < n; ++i) {
                stepBusMaster();
            }
        }
        mode.store(Mode::Stopped);
        return;
    }
    // Mode::Running — same chunking as workerLoop (4 KiB cycles per
    // lock-hold) so any host code that grabs stateMtx between frames
    // still gets fair access mid-budget. On WASM there's only one
    // thread, but the lock is cheap and keeps the lock-discipline
    // contract identical to the threaded path. The chunk size is
    // chunkCyclesLocked's (kClockSampleCycles, ending on that grid).
    // WALL-CLOCK PACING. This path is driven by the browser's rAF
    // (`emscripten_set_main_loop_arg(..., fps = 0, ...)`), i.e. once per
    // DISPLAY refresh — which has nothing to do with the emulated
    // machine's refresh. Burning a full `cyclesPerFrame` budget per call
    // ran a PAL profile at 20313 × 60 = 1.22 MHz on a standard 60 Hz
    // panel: 20 % over-clocked, guest VBL at 60.1 Hz instead of 50.08.
    // (NTSC had the same hazard on 120/144 Hz panels.) Scale the budget
    // by how much wall time actually elapsed, in units of the machine's
    // own frame interval, so the emulated clock tracks real time on any
    // display. The threaded path doesn't need this — workerLoop sleeps to
    // an absolute deadline.
    // Base cycles; the multiplier is sampled — and the clock fanned out —
    // per chunk under the lock, as in workerLoop.
    int64_t budget = cyclesPerFrame.load();
    // WASM ONLY. The browser is the only caller that drives this off a
    // display refresh; every other caller is a HEADLESS TEST, where "one
    // call = one full frame budget" is the contract. Scaling there would
    // collapse the budget to ~1 cycle (test loops complete in
    // microseconds), so a test expecting CPU progress would silently get
    // none — a trap for any future test, and two existing ones survive
    // only by accident (one calls tickFrame exactly once, the other
    // measures per-call rewind captures rather than cycles).
#ifdef __EMSCRIPTEN__
    {
        const auto now = std::chrono::steady_clock::now();
        if (lastTickWall_.time_since_epoch().count() != 0) {
            const auto elapsedNs = std::chrono::duration_cast<
                std::chrono::nanoseconds>(now - lastTickWall_).count();
            const int64_t intervalNs = frameIntervalNs.load();
            if (intervalNs > 0 && elapsedNs > 0) {
                // Cap at 4 frames' worth so a backgrounded tab (or a
                // breakpoint) doesn't dump seconds of emulated time into
                // one call and freeze the page (double: no 64-bit overflow).
                const int64_t scaled = static_cast<int64_t>(
                    static_cast<double>(budget) *
                    static_cast<double>(std::min<int64_t>(elapsedNs, intervalNs * 4)) /
                    static_cast<double>(intervalNs));
                budget = std::max<int64_t>(scaled, 1);
            }
        }
        lastTickWall_ = now;
    }
#endif
    for (double doneBase = 0.0; doneBase < static_cast<double>(budget); ) {
        std::lock_guard<std::mutex> lk(stateMtx);
        if (mode.load() != Mode::Running) break;
        // Read at the slice's start; every change of speed ends a slice
        // where it happens, so this is exact at any pacing
        // (chunkMultiplierLocked, the host-pacing law).
        const double mul = chunkMultiplierLocked();
        // Keep the clock the emuCycles consumers are told on the SAME
        // granularity as the speed the chunk is actually run at — see
        // applyAcceleratorClock. One double compare when nothing moved.
        applyAcceleratorClock(mul);
        const double remainCpu =
            std::ceil((static_cast<double>(budget) - doneBase) * mul);
        const int chunk = chunkCyclesLocked(remainCpu);
        const int actually = runCpuSlice(chunk);
        doneBase += static_cast<double>(actually > 0 ? actually : chunk) / mul;
    }
    // (The IWM's pulse is on the machine's grid now: runCpuSlice.)
    // Rewind capture for the single-threaded (WASM) path — same quiescent
    // frame-boundary hook as the worker loop. Gated on enabled() so a
    // disabled ring costs nothing.
    if (rewind_.enabled()) {
        std::lock_guard<std::mutex> lk(stateMtx);
        captureRewindLocked();
    }
}

void EmulationController::stop()
{
    setMode(Mode::Stopped);
    waitUntilParkedHard();
}

void EmulationController::stopForRebuild()
{
    // The owner's stop is not a request about how the rebuild ends — the
    // owner restarts the machine itself from what it read before — so it
    // must not cancel a run another thread asked for once the gate was up.
    (void)setModeGated(Mode::Stopped, false, /*keepDeferredRun=*/true);
    waitUntilParkedHard();
}

void EmulationController::waitUntilParkedHard()
{
    // Block until the worker has ACTUALLY parked — this is a hard
    // guarantee, not best-effort. stop()'s callers — applyProfile /
    // restartEmulationFromSettings / ~MainWindow — proceed to tear down
    // slot cards, reload ROMs and re-plug the SlotBus largely OUTSIDE
    // stateMutex; if this returned with the worker still in flight (as
    // the earlier bounded 200 ms poll could on a loaded host or behind a
    // long-held stateMutex), the rebuild would race processor.run() —
    // use-after-free on the SlotBus. waitUntilParked()'s bounded poll is
    // kept for the rewind scrub path, where overrunning is recoverable
    // and UI responsiveness wins.
    //
    // Termination: the worker re-checks `mode` between 4096-cycle chunks
    // (see workerLoop) and the per-frame budget is capped (CLI --speed
    // and AI /speed both clamp to 2 M cycles), so parking is bounded in
    // practice; the warn below fires only if something is genuinely
    // wedged — better a diagnosed hang than silent memory corruption.
    //
    // Deadlock-safety: the caller must NOT hold stateMutex() here (no
    // current caller does) — the worker needs that lock to finish its
    // current chunk.
    if (!worker.joinable()) return;
    int waitedMs = 0;
    while (!workerParked_.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (++waitedMs % 1000 == 0) {
            pom2::log().warn("Emul",
                "stop(): worker not parked after " +
                std::to_string(waitedMs) + " ms — still waiting");
        }
    }
}

void EmulationController::noteFloppyLatch(bool inserting)
{
    if (!floppy525) return;
    // Only explicit media changes call this. The device chooses its bank's
    // door recording (including optional MAME extras); resets never latch it.
    floppy525->latch(inserting);
}

void EmulationController::noteFloppy35Latch(bool inserting)
{
    if (floppy35) floppy35->latch(inserting);
}

bool EmulationController::bootFromSlot(int slot)
{
    if (slot < 1 || slot > 7) return false;
    std::lock_guard<std::mutex> lk(stateMtx);
    endInputJournalLocked("the machine was booted from a slot");
    pom2::noteMachineRestart();   // a held editor page lets go (MachineRestartEpoch.h)
    // Explicit GUI/CLI boot — arm the //c-class on-board SmartPort so its
    // $C500 firmware stub becomes visible for the signature check + boot
    // below (every reset/cold-boot disarms it again). See Memory::
    // setIicSmartPortArmed + project_iic_smartport_boot. No-op off //c-class.
    // ONLY when booting slot 5 itself: arming during e.g. a slot-6 5.25"
    // Library boot on a //c with SmartPort media mounted re-creates the
    // dual-device confusion the gate exists to prevent (booted ProDOS may
    // call real-firmware $C5xx entries the stub lacks — "garbled banner").
    mem.setIicSmartPortArmed(slot == 5);
    mem.clearRam();
    mem.resetSoftSwitches();
    mem.slotBus().reset(/*powerCycle=*/true);
    if (spk)    spk->reset();
    if (iwmDev) iwmDev->reset();
    if (hub)    hub->reset();
    // Same CPU-side cassette wipe hardReset() and coldBoot() do: the output
    // flip-flop and the cycle timebase are clobbered by the reset line, the
    // tape position and recording buffer are not (a real deck does not
    // rewind because the computer was reset). bootFromSlot is documented as
    // "coldBoot-equivalent, inlined" (CLAUDE.md § Reset architecture) and
    // this was the one line the inlining dropped — a boot from the Library
    // left `lastOutputToggleCycle` in the future of a rebased `currentCycle`,
    // so the first $C020 toggle after it recorded a wrapped, huge pulse.
    if (tape)   tape->resetCpuSide();
    // Any step-over / run-to-cursor transient belongs to the machine that
    // just went away, and so does the latched hit — see hardReset().
    if (debugger_) { debugger_->clearForTimeJump(); syncDebugHook(); markReplayBarrier(); }
    rewind_.clear();   // RAM wiped → the recorded timeline is a different machine
    scrubIndex_.store(pom2::RewindBuffer::kNoFrame);
    // Explicit boot validates the dispatch trio at $Cn01/03/05, allowing
    // the user to select a card independently of the ROM's slot scan.
    // II+/unenhanced IIe autostart also requires $Cn07=$3C; Enhanced IIe
    // checks only the trio. Both scan from slot 7 down to slot 1; display
    // order does not set boot priority. The HDV card now signs $3C like
    // AppleWin's, but a SmartPort-class card ($Cn07=$00) and the //c-class
    // block stub ($01) do not, so requiring $3C here would still reject an
    // explicit boot the user asked for.
    const uint16_t cnxx = static_cast<uint16_t>(0xC000 + slot * 0x100);
    const uint8_t b1 = mem.memRead(static_cast<uint16_t>(cnxx + 1));
    const uint8_t b3 = mem.memRead(static_cast<uint16_t>(cnxx + 3));
    const uint8_t b5 = mem.memRead(static_cast<uint16_t>(cnxx + 5));
    const bool hasBootDispatch =
        (b1 == 0x20) && (b3 == 0x00) && (b5 == 0x03);
    // //c+ with a device answering on its rear connector: the real $C500
    // carries a valid signature but, entered here rather than from reset,
    // never scans the port — it reports UNABLE TO FIND A BOOTABLE DISK.
    // Its reset-time scan ($F223) does find the device and boots it, so an
    // explicit boot of slot 5 is a reset there (bug hunt 3). The plain //c's
    // $C500 boots when entered directly and keeps this path.
    if (slot == 5 && mem.iicPlusBootsSlot5ByReset()) {
        pom2::log().info("Emul",
            "Slot 5 on a //c+ is served by its own firmware over the "
            "SmartPort bus — booting through the ROM's reset scan");
        mem.setIicSmartPortArmed(false);
        processor.hardReset();
        workerParked_.store(false);
        // Same invariant setMode() and start() carry, and the same line the
        // not-bootable branch below already had: the bus is silenced whenever
        // the machine is not Running, and this path resumes it by storing the
        // mode directly. Booting from a PAUSED machine (toolbar Pause, a
        // debugger breakpoint or paused rewind scrub) therefore ran the whole
        // session mute — every Boot button in the Library reaches here.
        if (audioDev) audioDev->setSuspended(false);
        stepsPending.store(0);   // Running cancels queued steps, as setMode()
        resumeTruncate_.store(pom2::RewindBuffer::kNoFrame);
        mode.store(Mode::Running);
        wakeCv.notify_all();
        return true;
    }
    if (!hasBootDispatch) {
        pom2::log().warn("Emul",
            "Slot " + std::to_string(slot) +
            " has no Apple-II JSR-dispatch signature at $Cn01/03/05 — "
            "the card isn't bootable. Falling back to cold boot so the "
            "F8 ROM can scan for a different bootable slot.");
        // Honour the "every reset disarms" invariant on this path too —
        // the //c F8 autostart must see its real $C500 firmware.
        mem.setIicSmartPortArmed(false);
        processor.hardReset();
        workerParked_.store(false);  // same setter-thread invariant as setMode()
        if (audioDev) audioDev->setSuspended(false);  // ditto for the bus
        stepsPending.store(0);   // Running cancels queued steps, as setMode()
        resumeTruncate_.store(pom2::RewindBuffer::kNoFrame);
        mode.store(Mode::Running);
        wakeCv.notify_all();
        return false;   // the machine is running, but NOT off this card
    }
    // Prime text page 1 with $A0 (space + high bit set) — what the Monitor
    // ROM's HOME routine would write. We force PC into the slot ROM here
    // instead of going through the Monitor cold-boot (which would scan
    // slots and pick slot 6 if a floppy is mounted there), so the user
    // would otherwise see freshly-zeroed RAM render as a screen full of
    // `@`-tile garbage for several seconds while the booting card loads.
    if (debugger_) debugger_->setOwnWrites(true);   // priming, not the guest: no pass, no stop
    for (uint16_t a = 0x0400; a <= 0x07FF; ++a) {
        mem.memWrite(a, 0xA0);
    }
    // Replicate the F8 Autostart Monitor's text + I/O zero-page setup. The
    // normal boot reaches the slot ROM via the Monitor cold-start (SETNORM/
    // INIT/SETTXT/VTAB), which initialises the text-window and I/O-hook
    // zero page; bootFromSlot jumps straight to $Cn00 and skips it. Without
    // this, a boot's RWTS that calls Monitor screen routines hits garbage:
    // e.g. CLREOP ($FCA0) loops on `CPY WNDWDTH($21)` — with $21 left at 0
    // it overruns the line and clobbers the boot loader in $0800, hanging
    // the Mr. Robot 4am crack (and any timing/screen-sensitive loader).
    // Values verified against a clean autostart-to-BASIC dump.
    mem.memWrite(0x0020, 0x00);   // WNDLFT  = 0
    mem.memWrite(0x0021, 0x28);   // WNDWDTH = 40
    mem.memWrite(0x0022, 0x00);   // WNDTOP  = 0
    mem.memWrite(0x0023, 0x18);   // WNDBTM  = 24
    mem.memWrite(0x0024, 0x00);   // CH (cursor column)
    mem.memWrite(0x0025, 0x00);   // CV (cursor row)
    mem.memWrite(0x0028, 0x00);   // BASL ┐ text base = $0400 (page 1, row 0)
    mem.memWrite(0x0029, 0x04);   // BASH ┘
    mem.memWrite(0x0032, 0xFF);   // INVFLG = normal video
    mem.memWrite(0x0036, 0xF0);   // CSWL ┐ output hook → COUT1 ($FDF0)
    mem.memWrite(0x0037, 0xFD);   // CSWH ┘
    mem.memWrite(0x0038, 0x1B);   // KSWL ┐ input hook  → KEYIN ($FD1B)
    mem.memWrite(0x0039, 0xFD);   // KSWH ┘
    if (debugger_) { debugger_->setOwnWrites(false); debugger_->clearForTimeJump(); syncDebugHook(); markReplayBarrier(); }
    processor.hardReset();
    processor.setProgramCounter(cnxx);
    workerParked_.store(false);  // same setter-thread invariant as setMode()
    if (audioDev) audioDev->setSuspended(false);   // ditto for the bus
    stepsPending.store(0);   // Running cancels queued steps, as setMode()
    resumeTruncate_.store(pom2::RewindBuffer::kNoFrame);
    mode.store(Mode::Running);
    wakeCv.notify_all();
    pom2::log().info("Emul",
        "Boot via slot " + std::to_string(slot) + " ROM ($C" +
        std::to_string(slot) + "00)");
    return true;
}

bool EmulationController::requestStep(int n)
{
    if (n <= 0) return true;
    // Counter, not a boolean: callers (e.g. CLI `--step N`) may queue many
    // steps in a burst; a boolean would coalesce them into a single step.
    stepsPending.fetch_add(n);
    const bool queued = setModeGated(Mode::Step, false);
    wakeCv.notify_all();
    return queued;
}

void EmulationController::beginMachineRebuild()
{
    std::lock_guard<std::mutex> lk(rebuildMtx_);
    machineRebuilding_.store(true);
    runDeferredByRebuild_ = false;
}

bool EmulationController::endMachineRebuild()
{
    std::lock_guard<std::mutex> lk(rebuildMtx_);
    machineRebuilding_.store(false);
    const bool deferred = runDeferredByRebuild_;
    runDeferredByRebuild_ = false;
    return deferred;
}

void EmulationController::holdMachine()
{
    std::lock_guard<std::mutex> lk(rebuildMtx_);
    ++machineHolds_;
}

bool EmulationController::releaseMachineHold()
{
    std::lock_guard<std::mutex> lk(rebuildMtx_);
    if (machineHolds_ > 0 && --machineHolds_ > 0) return false;   // the last one gets it
    const bool owed = runOwedToHolds_;
    runOwedToHolds_ = false;
    return owed;
}

void EmulationController::setMode(Mode m) { (void)setModeGated(m, false); }

bool EmulationController::trySetRunning() { return setModeGated(Mode::Running, true); }

bool EmulationController::setModeGated(Mode m, bool refuseRun, bool keepDeferredRun)
{
    // The rebuild gate (beginMachineRebuild): the check and the store below
    // happen under one leaf lock, so a resume cannot read "no rebuild" and
    // then land Running after the rebuild parked the worker. Nothing under
    // this lock takes another one (the rest of this function is atomics),
    // and setMode is reached with `stateMtx` held (the Disk II Library's
    // boot buttons, the worker's debugger stop) — `stateMtx` is never taken
    // under `rebuildMtx_`, so the order cannot invert. The log lines are
    // written after the gate is released (a log sink is not a leaf).
    std::unique_lock<std::mutex> gate(rebuildMtx_);
    if (machineRebuilding_.load()) {
        if (m == Mode::Running) {
            if (!refuseRun) runDeferredByRebuild_ = true;
            gate.unlock();
            pom2::log().info("Emul", refuseRun ? "run request refused: the machine is being rebuilt"
                                               : "run request deferred: the machine is being rebuilt");
            return false;
        }
        if (m == Mode::Step) {
            stepsPending.store(0);
            gate.unlock();
            pom2::log().info("Emul", "step request refused: the machine is being rebuilt");
            return false;
        }
        // Stopped: the later request wins — unless it is the rebuild owner's
        // own stop (stopForRebuild), which decides nothing about the end.
        if (!keepDeferredRun) runDeferredByRebuild_ = false;
    }
#ifdef __EMSCRIPTEN__
    // A tab can spend minutes hidden. On resume, pace the first RAF from a
    // fresh clock instead of treating the hidden interval as guest time.
    if (m == Mode::Running && mode.load() == Mode::Stopped)
        lastTickWall_ = {};
#endif
    // Clear the parked flag the instant we leave Stopped, on the *setter*
    // thread — not later on the worker. Otherwise a resume→rescrub burst
    // (rewindEndAndResume → rewindBeginScrub) could read a stale `true` left
    // over from the previous park, before the worker has observed the new
    // Running mode and cleared it itself, and waitUntilParked() would return
    // while a Running frame is still about to run. Only the worker ever sets
    // it back to true, and only once it genuinely re-enters the Stopped wait.
    if (m != Mode::Stopped) workerParked_.store(false);
    // Leaving Stopped ends any scrub, whoever asked. `rewindEndAndResume` is
    // only ONE of the ways the machine resumes — the toolbar Play button,
    // Machine > Run, the `machine.run` palette command and the kiosk menu all
    // land here instead, and they used to leave the scrub flagged as live.
    // Clearing it here (rather than at each of those sites) is what keeps the
    // UI honest for resume paths that do not exist yet. The abandoned future
    // itself is dropped by the next `RewindBuffer::capture`, which is on the
    // worker and therefore cannot deadlock against callers that reach setMode
    // while already holding stateMtx (the Disk II Library's boot buttons do).
    if (m != Mode::Stopped) {
        const size_t at = scrubIndex_.exchange(pom2::RewindBuffer::kNoFrame);
        if (at != pom2::RewindBuffer::kNoFrame) resumeTruncate_.store(at);
    }
    // Stop disarms any step-over / run-to-cursor transient. The user asked the
    // machine to halt, so a breakpoint they never placed must not survive to
    // halt it again minutes later, at an address that belonged to a step they
    // abandoned. `Debugger::clearTransient()` is the ONE method of that class
    // callable without `stateMutex`, for exactly this site: setMode is reached
    // by callers that already hold the lock (the Disk II Library boot buttons)
    // and by the CPU worker itself through `noteDebuggerStop`, and the lock is
    // not recursive — so `transientArmed_` is an atomic instead.
    //
    // The hook is deliberately NOT re-synced here (that needs the lock): if
    // this was the only thing armed, the CPU keeps its debugged loop until the
    // next syncDebugHook, which costs a predictable branch per instruction on
    // a machine that is stopped anyway.
    if (m == Mode::Stopped && debugger_) debugger_->clearTransient();
    if (m == Mode::Stopped && mode.load() != Mode::Stopped) hostIoAtStop_.store(pom2::hostIoEpoch().load(std::memory_order_relaxed));
    if (m == Mode::Running && mode.load() == Mode::Stopped) resumedFromStop_.store(true);
    // A Stop also CANCELS the queued single-steps. `stepsPending` is a plain
    // counter that no reset verb ever cleared, so a `--step 20000` (or a burst
    // of Step clicks) interrupted by Stop — the toolbar, a profile switch, a
    // slot rebuild, a snapshot load, `coldBoot`, all of which call `stop()` —
    // left its remainder queued for the rest of the session. The user's next
    // single Step press then ran the whole stale backlog in one go. Cancelling
    // at the one funnel every Stop path goes through costs one relaxed store;
    // the worker retires its OWN Step by storing `mode` directly, so it does
    // not come through here and cannot cancel a step it is mid-way through.
    // Running abandons them too: the machine is free-running, and a backlog
    // left behind (`--step N --run ADDR`) ran on the next debugger Step.
    if (m != Mode::Step) stepsPending.store(0);
    // Silence the host bus unless the CPU is actually running. The audio
    // device keeps calling its sources ~200×/s regardless of `mode`, so a
    // paused machine used to keep the AY generators and the floppy motor
    // loop droning on their last register set for as long as the pause
    // lasted (a breakpoint at 3 a.m. is a tone until you notice).
    // Step counts as NOT running on purpose: the worker leaves Step by
    // storing Stopped directly (see workerLoop), so tying the flag to
    // "Running only" means a single-step burst never flips it — no click
    // per instruction — and one instruction of speaker toggle is not a
    // signal anybody wants smeared over a 5 ms buffer anyway.
    if (audioDev) audioDev->setSuspended(m != Mode::Running);
    mode.store(m);
    wakeCv.notify_all();
    return true;
}

// ─── Rewind transport ──────────────────────────────────────────────────────
void EmulationController::waitUntilParked()
{
    // No worker thread (e.g. headless construction without start()) → nothing
    // can run the CPU, so a restore is already safe.
    if (!worker.joinable()) return;
    // The worker parks within one frame (≤ ~16 ms at 60 Hz; sooner under
    // turbo). Bounded spin so a stuck worker can't hang the UI thread.
    for (int i = 0; i < 200 && !workerParked_.load(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

bool EmulationController::rewindBeginScrub()
{
    if (!rewind_.enabled()) return false;
    const Mode before = mode.load();
    // Phase 1: decide WITHOUT touching the run state. Parking first and only
    // then discovering the ring is empty left the worker stopped for ever:
    // the caller (Rewind_ImGui::beginScrubIfNeeded) never sets `scrubbing_`
    // on a false return, so `releaseHold` has nothing to resume, and the ring
    // only fills while Running — so the machine could not refill it either.
    // Reproducible by holding F6 within one frame of ticking Record on.
    {
        std::lock_guard<std::mutex> lk(stateMtx);
        // Media writes that landed while the machine was STOPPED (a printed
        // page from the UI thread, a block-device flush) only reach the ring
        // at `capture`'s epoch check, which does not run when nothing is
        // capturing. Consult the epoch here too, so entering a scrub can
        // never span an effect a rewind cannot undo (CLAUDE.md § "a rewind
        // may never cross an irreversible write").
        noteMediaWrite();
        if (rewind_.empty()) return false;
    }
    // Phase 2: now it is worth stopping the machine.
    setMode(Mode::Stopped);
    waitUntilParked();
    std::lock_guard<std::mutex> lk(stateMtx);
    if (rewind_.empty()) {
        // Raced: the worker's own capture point cleared the ring (a media
        // write) between the two scopes. Put the machine back the way we
        // found it rather than leaving it parked with no scrub to release.
        if (before != Mode::Stopped) setMode(before);
        return false;
    }
    scrubIndex_.store(rewind_.size() - 1);
    return true;
}

size_t EmulationController::rewindSeek(size_t index)
{
    std::lock_guard<std::mutex> lk(stateMtx);
    // A rewind may never CROSS an irreversible write (CLAUDE.md). The ring's
    // capture point cannot see one that lands DURING a scrub, because nothing
    // is capturing while the worker is parked, and `rewindBeginScrub` only
    // looked on the way IN. A UI-thread eject or flush, a printed page, or the
    // deferred 3.5" write-back thread can all bump the epoch between two drags
    // of the timeline slider — and the seek then rolled RAM back behind a file
    // that keeps the write (bug hunt #8).
    noteMediaWrite();
    if (rewind_.empty()) return pom2::RewindBuffer::kNoFrame;
    const size_t clamped = std::min(index, rewind_.size() - 1);
    if (!rewind_.restore(clamped, processor, mem))
        return pom2::RewindBuffer::kNoFrame;
    scrubIndex_.store(clamped);
    flushAudioForRewind();
    rewindTapeTo(clamped);
    return clamped;
}

size_t EmulationController::rewindSeekToCycle(uint64_t cycle)
{
    std::lock_guard<std::mutex> lk(stateMtx);
    noteMediaWrite();   // same mid-scrub epoch check as rewindSeek
    const size_t got = rewind_.restoreToCycle(cycle, processor, mem);
    if (got != pom2::RewindBuffer::kNoFrame) {
        scrubIndex_.store(got);
        flushAudioForRewind();
        rewindTapeTo(got);
    }
    return got;
}

void EmulationController::rewindEndAndResume(size_t index)
{
    {
        std::lock_guard<std::mutex> lk(stateMtx);
        // Same mid-scrub epoch check as rewindSeek: a write that landed while
        // the user was scrubbing drops the ring here, so "resume here" resumes
        // the LIVE machine instead of rolling it back across the write.
        noteMediaWrite();
        if (index < rewind_.size()) {
            // Make the live machine exactly the cursor frame, then drop the
            // abandoned future so new captures append from here.
            if (!rewind_.restore(index, processor, mem)) {
                setMode(Mode::Running);
                return;
            }
            rewind_.truncateAfter(index);
            rebaseReplayBarriers(mem.getCycleCounter());
            flushAudioForRewind();
            rewindTapeTo(index);
        }
    }
    setMode(Mode::Running);
}

void EmulationController::captureRewindLocked()
{
    // A scrub owns the ring: a worker that overran stop()'s 200 ms park wait
    // would otherwise drop the frames after the one on screen.
    if (scrubIndex_.load() != pom2::RewindBuffer::kNoFrame) return;
    noteMediaWrite();   // a rewind may not cross a media write
    noteCaptureForReplay();   // the replay barriers follow the frame about to be captured
    const size_t at = resumeTruncate_.exchange(pom2::RewindBuffer::kNoFrame);
    if (at != pom2::RewindBuffer::kNoFrame) rewind_.truncateAfter(at);
    rewind_.capture(processor, mem, tape ? tape->recordMark() : 0);
    rememberKeyboardForFrame();
}

void EmulationController::rewindTapeTo(size_t index)
{
    // After flushAudioForRewind: its resetForTimeJump re-bases the deck's
    // clock, which rewindRecordingTo then places relative to the frame.
    if (tape) tape->rewindRecordingTo(rewind_.infoAt(index).sideMark);
}

void EmulationController::noteMediaWrite()
{
    // See the header for the policy. Called from the ring's capture points,
    // with `stateMtx` held, right before the frame is appended: clearing here
    // means the frame we are about to record becomes the new keyframe and the
    // history starts AFTER the write, so no scrub can span it.
    // Acquire, pairing with the release in `pom2::noteMediaWrite` — the bump
    // no longer always comes from this thread (deferred 3.5" write-back
    // thread, UI-side media swaps), so the counter has to order the write
    // that caused it against the frame we are about to capture.
    const uint64_t now = pom2::mediaWriteEpoch().load(std::memory_order_acquire);
    if (now == rewindMediaEpoch_) return;
    rewindMediaEpoch_ = now;
    if (!rewind_.empty()) {
        rewind_.clear();
        pom2::log().info("Rewind",
            "history cleared: an effect a rewind cannot undo (block-device / "
            "3.5\" / WOZ media write, or printed output)");
    }
}

void EmulationController::flushAudioForRewind()
{
    noteTimeJump();
}

void EmulationController::noteTimeJump(bool keepDebuggerMeasurements)
{
    pom2::noteMachineRestart();   // a held editor page lets go (MachineRestartEpoch.h)
    // After the restore, at every caller: the machine already stands
    // elsewhere in time, so the recording closes where it last stood.
    endInputJournalLocked("the machine jumped in time (a rewind, a snapshot, a session)",
                          /*machineAlreadyChanged=*/true);
    // Caller holds stateMtx. Jumping the CPU/RAM back in time leaves the
    // free-running audio devices holding samples — and cycle stamps — from a
    // future that no longer happens.
    //
    //  * The speaker's 1-bit reconstruction cursor only snaps FORWARD and
    //    purges older-stamped toggles as stale, so without a reset audio
    //    stays dead until the counter re-passes its pre-jump value.
    //  * File snapshots/rewind omit cassette state (v7 sessions restore it
    //    separately). Its unsigned stamp comparisons wrapped on a jump (see
    //    CassetteDevice::resetForTimeJump). It keeps its tape and cursor.
    //
    // Mockingboard / Phasor serialize their VIA + AY + SSI263 state through
    // the SLOTn sections; a card with stamped output and no snapshot (the
    // S.A.M. DAC) drops its queue in onTimeJump(). From slot 0, the //e aux
    // slot, as the rewind capture loop is (SES-3).
    for (int s = 0; s < SlotBus::kSlotCount; ++s)
        if (SlotPeripheral* p = mem.slotBus().peripheral(s)) p->onTimeJump();
    if (spk)  { spk->reset(); spk->rebaseStamps(mem.getCycleCounter()); }
    if (tape) tape->resetForTimeJump();
    // The debugger's transients name addresses in the timeline we just left:
    // a resume amnesty would silently skip the first breakpoint at that pc,
    // and a latched hit_ still reads stopRequested() so the worker would park
    // again the instant it resumed, blaming a breakpoint nothing hit.
    // Breakpoints / watchpoints themselves survive — they are user state.
    if (debugger_) {
        debugger_->clearForTimeJump(keepDebuggerMeasurements);
        syncDebugHook();
    }
}

int EmulationController::runCpuSlice(int chunk)
{
    chunk = inputSliceLocked(chunk);   // host input recording / playback, EmulationController_Input.cpp
    (void)mem.takeSliceEndRequest();   // a request that ended the last slice is spent
    // A key the host pressed since the last slice starts its auto-repeat
    // delay here, on the beam's clock (Keyboard.h § Auto-repeat): after the
    // recorded input above, so a playback stamps it on the recorded cycle.
    mem.stampKeyRepeat();
    // A host-side peripheral in the machine's time (MachineTimeDevice.h, the
    // printer's mechanism): the slice ends where it next changes something
    // the guest can see, so the change lands on the first instruction
    // boundary at or after that beam cycle — the machine's timeline, never
    // where the host's pacing happened to cut the tick.
    if (timeDevice_) {
        const uint64_t beam = mem.videoNow();
        uint64_t ahead = timeDevice_->beamUntilNextEvent(beam);
        if (ahead == 0) {                    // due now: apply it before running
            timeDevice_->advanceTo(mem, true);
            ahead = timeDevice_->beamUntilNextEvent(beam);
        }
        if (ahead != pom2::MachineTimeDevice::kNoEvent && ahead > 0) {
            const uint64_t start = mem.getCycleCounter();
            // Use the anchored beam clock so a fractional video cycle in
            // the current CPU cycle counts towards the deadline, too.
            if (mem.videoCycleAt(start + static_cast<uint64_t>(chunk)) - beam >= ahead) {
                int first = 1;
                int last = chunk;
                while (first < last) {
                    const int mid = first + (last - first) / 2;
                    if (mem.videoCycleAt(start + static_cast<uint64_t>(mid)) - beam >= ahead)
                        last = mid;
                    else
                        first = mid + 1;
                }
                chunk = first;
            }
        }
    }
    struct AdvanceDevice {
        EmulationController& self;
        uint64_t startCell;
        ~AdvanceDevice()
        {
            // The IWM's drive-disable timer (MAME `iwm.cpp:70-84`) drains
            // only when the IWM is synced. It is pulsed on the machine's own
            // 4096-cycle grid — the first instruction boundary at or after
            // each grid point, where a chunk always ends — and no longer at
            // the end of every worker tick: where a tick ends is the host's
            // pacing, and the moment the drive's motor stopped would have
            // moved with it (the host-pacing law). Cheap when idle.
            const uint64_t k = static_cast<uint64_t>(kClockSampleCycles);
            if (self.iwmDev && self.mem.getCycleCounter() / k != startCell)
                self.iwmDev->tick(self.mem.getCycleCounter());
            if (self.timeDevice_) {
                const bool due = self.timeDevice_->beamUntilNextEvent(self.mem.videoNow()) == 0;
                self.timeDevice_->advanceTo(self.mem, due);
            }
        }
    } advanceDevice{*this, mem.getCycleCounter() / static_cast<uint64_t>(kClockSampleCycles)};
    // The LATCHED HIT is reconciled first (why: further down), so that a
    // hit the DMA card's processor makes below is a stop, never "stale".
    if (debugger_ && debugger_->stopRequested() && mode.load() == Mode::Running)
        debugResume();
    if (resumedFromStop_.exchange(false)) reconcileOutsideBeforeExecuting();
    // The speaker measures its replay lead against the CPU's NOW, published
    // as every slice ends, whatever the return path (SpeakerDevice::
    // noteProducerNow: the last TOGGLE says nothing during a rest).
    struct PublishNow {
        EmulationController& self;
        ~PublishNow() { if (self.spk) self.spk->noteProducerNow(self.mem.getCycleCounter()); }
    } publishNow{*this};
    int dmaSpent = 0;
    // A DMA card's processor runs a whole budget per `dmaRun`, and nothing in
    // it looks at the debugger: a watch its Z80 hit was only seen when the
    // call returned, up to 4096 6502 cycles — thousands of Z80 instructions —
    // later, the watched byte rewritten meanwhile and the bus perhaps handed
    // back (bug hunt 2026-11-17). With a watch armed, run it in the smallest
    // slices it takes (`dmaRun(1)` runs at least one instruction) and stop at
    // the first boundary after a hit, as the 6502 does. No watch: unchanged.
    // An accelerator's change of speed made while the card holds the bus (a
    // slot access by its Z80 opening a TransWarp window) must end the slice
    // there, as it does for the 6502 (Memory::requestSliceEnd): the card's
    // CPU-cycle conversion and its 60 Hz deadline follow the new clock from
    // that instruction, not from wherever the host's pacing cut the tick
    // (`pacing_invisible`: the ALS card under a TransWarp diverged at 10 %).
    // So while a speed can change, the card runs in its smallest slices too,
    // the same cadence at any pacing.
    const bool speedMayChange = mem.speedMayChange();
    bool speedChanged = false;
    auto runDma = [&](SlotPeripheral* dma, int budget) -> int {
        return debugger_->runAsBusMaster([&] {
            const bool watching = debugger_->watchArmed() || debugger_->beamStopArmed();
            if (!watching && !speedMayChange) return dma->dmaRun(budget);
            int used = 0;
            while (used < budget && dma->dmaActive()) {
                const int s = dma->dmaRun(1);
                if (s <= 0) break;
                used += s;
                if (mem.takeSliceEndRequest()) { speedChanged = true; break; }
                if (watching && (debugger_->stopRequested() ||
                                 debugger_->beamStopDue(processor.getProgramCounter()))) break;
            }
            return used;
        });
    };
    // DMA daisy chain (SoftCard Z80): while a card claims the bus the
    // 6502 stays parked and the card's processor burns the budget. The
    // claimant scan is 8 virtual calls per 4096-cycle chunk — noise.
    if (SlotPeripheral* dma = mem.slotBus().dmaClaimant()) {
        dmaSpent = runDma(dma, chunk);
        // Its accesses go through Memory: a watch it hit stops here.
        if (debugger_->stopRequested()) { noteDebuggerStop(); return dmaSpent; }
        // A card that flips off mid-slice returns what it consumed; the
        // remainder of the chunk goes back to the 6502.
        if (dmaSpent >= chunk || dma->dmaActive() || speedChanged) return dmaSpent;
        chunk -= dmaSpent;
    }
    // The hook must not outlive what armed it. `M6502::step` gates its
    // interrupt-entry split on `debugHook_ != nullptr` and NOT on "is
    // anything armed", because the split changes how the entry's 7 cycles
    // reach `memory->advanceCycles` — two small advances instead of one sum —
    // and that moves the sub-instruction phase every lazily-synced peripheral
    // derives from (Mockingboard/Phasor T1, the Disk II LSS, the video beam;
    // pinned by mockingboard_t1_irq_phase / via_t1_rearm_chain).
    //
    // A step-over or run-to-cursor attaches the hook, and the transient that
    // armed it is dropped by `setMode(Mode::Stopped)` — which deliberately
    // does not re-sync (it must not take the lock). So after ONE step-over
    // plus Run the machine kept a debugged CPU for the rest of the session,
    // with nothing armed and the interrupt phase perturbed. Reconciling here
    // rather than in setMode costs two relaxed loads per 4096-cycle chunk,
    // runs exactly once per transition (afterwards the hook IS null), and
    // covers every resume path — toolbar Play, Machine ▸ Run, the palette,
    // the kiosk menu — instead of only the debugger panel's.
    // The caller holds `stateMutex`, which is what syncDebugHook needs.
    if (debugger_ && processor.getDebugHook() != nullptr && !debugger_->armed())
        syncDebugHook();
    // …and the LATCHED HIT, consumed at the top. `Debugger::onInstruction`
    // returns true on its first call while `hit_` is still valid, so a machine
    // resumed with a stale hit executes ZERO cycles and re-parks for ever.
    // Only `debugResume()` (the Debugger panel's Run) and `clearForTimeJump()`
    // cleared it — every OTHER resume path calls a bare `setMode(Running)`:
    // the toolbar Play button, Machine ▸ Run, the command palette, the kiosk
    // toggle, the Rewind panel's Play/"resume here", `bootFromSlot`, and the
    // CLI runner. No reset cleared it either, so the machine was wedged until
    // the user found the Debugger panel. Consuming it in this funnel both CPU
    // drivers go through covers every one of them, present and future.
    // Gated on Running: `noteDebuggerStop()` parks by storing Stopped, and a
    // later chunk of the same tick must not eat the stop it just produced.
    const int spent = processor.run(chunk);
    // A debugger stop ends the slice early. Handled HERE, in the one funnel
    // both drivers (worker thread and the WASM RAF tick) go through, rather
    // than duplicated into each: the worker's inner loop re-reads `mode` at
    // the top of every iteration, so parking here stops it within one chunk.
    if (debugger_ && debugger_->stopRequested()) {
        noteDebuggerStop();
        return dmaSpent + spent;
    }
    // Symmetric hand-over: the 6502 yields mid-chunk when its $CnXX
    // write grants the bus (the card calls M6502::stop()); give the
    // remainder to the new claimant instead of burning a dead chunk.
    // A change of speed stopped the 6502 (Memory::requestSliceEnd): the slice
    // ends here, and the next one runs at the new clock — a bus master too.
    if (spent < chunk && mem.takeSliceEndRequest()) return dmaSpent + spent;
    if (spent < chunk) {
        if (SlotPeripheral* dma = mem.slotBus().dmaClaimant()) {
            const int z = runDma(dma, chunk - spent);
            if (debugger_->stopRequested()) noteDebuggerStop();
            return dmaSpent + spent + z;
        }
    }
    return dmaSpent + spent;
}

void EmulationController::noteDebuggerStop()
{
    // The CPU halted with the PC still on the breakpoint instruction, which
    // is the whole point: the register dump the user reads is the state going
    // IN to it, and resuming re-tries it rather than skipping it.
    setMode(Mode::Stopped);
}

void EmulationController::syncDebugHook()
{
    processor.setDebugHook(debugger_->armed() ? debugger_.get() : nullptr);
    // Watchpoints are not a hook Memory calls on every access — a write
    // watch is an address DIVERTED off memWrite's fast path, a read watch
    // flips the one flag that diverts every read (Memory.h § Write / § Read
    // watchpoints) — so Memory keeps tables that have to follow the
    // debugger's. Rebuilt wholesale rather than incrementally: this runs on a
    // UI edit and never on the CPU's path, and one authority for the tables
    // beats several that can drift.
    mem.clearWriteWatches();
    mem.clearReadWatches();
    // An aux cell is also reached from the CPU address a Premium SoftCard //e
    // inverts A15 on (pom2::a15Alias): diverted as well, or a flipped access
    // to the cell would never be reported. Only aux-qualified watchpoints
    // add one, so nothing else is diverted.
    for (const auto& w : debugger_->watchpoints()) {
        uint16_t alias = 0;
        const bool aliased = pom2::a15Alias({w.addr, w.bank}, alias);
        if (w.access & pom2::Debugger::Write) { mem.setWriteWatch(w.addr, true); if (aliased) mem.setWriteWatch(alias, true); }
        if (w.access & pom2::Debugger::Read)  { mem.setReadWatch(w.addr, true);  if (aliased) mem.setReadWatch(alias, true); }
    }
}

void EmulationController::setHeatSink(pom2::MemoryHeatSink* sink)
{
    std::lock_guard<std::mutex> lk(stateMtx);
    mem.setHeatSink(sink);
    debugger_->setHeatSink(sink);
    syncDebugHook();
}

void EmulationController::debugResume()
{
    // A PC breakpoint — and a step-over, step-out or run-to-cursor stop,
    // which land the same way — has stopped BEFORE this instruction. A
    // watchpoint stopped AFTER its instruction, and must not suppress a
    // different breakpoint on the next instruction. The transients used to
    // get no amnesty, so a breakpoint on the address they stopped at fired
    // at once on the next Run, executing nothing (bug hunt 2026-10-23).
    using Reason = pom2::Debugger::Reason;
    const auto hit = debugger_->lastHit();
    const bool stoppedBefore =
        hit.reason == Reason::Breakpoint || hit.reason == Reason::StepOver ||
        hit.reason == Reason::StepOut    || hit.reason == Reason::RunToCursor ||
        hit.reason == Reason::StepBack   || hit.reason == Reason::RunBackStart ||
        hit.reason == Reason::RunToBeam  || hit.reason == Reason::RunBackPaused;
    // (Not a stop made while a card held the bus: its pc is the PARKED 6502's, which is not about to run.)
    // (Nor where nothing would stop it: an amnesty armed for nothing is only retired by a hook that is then not attached. A transient counts: Run To Cursor again on the line it stands on must go round the loop.)
    if (stoppedBefore && !hit.busMaster && hit.pc == processor.getProgramCounter() && (debugger_->hasBreakpoint(hit.pc, hit.pcBank) || debugger_->hasTransient()))
        debugger_->armResumeFrom(hit.pc, processor.getStackPointer());
    debugger_->clearHit();
}

void EmulationController::debugStepInstruction()
{
    {
        std::lock_guard<std::mutex> lk(stateMtx);
        debugResume();
    }
    requestStep(1);
}

void EmulationController::debugStepOver()
{
    bool     over     = false;
    {
        std::lock_guard<std::mutex> lk(stateMtx);
        const uint16_t pc = processor.getProgramCounter();
        // $20 = JSR, the only 6502 instruction with a subroutine to step over.
        // Everything else — including JMP, which does not come back — is an
        // ordinary single step, because there is nothing to step over.
        //
        // peekCpuView, not memRead and not peekMainRam. Not memRead because a
        // debugger must never perturb the machine it inspects and memRead on a
        // $C0xx address FLIPS SOFT SWITCHES; not peekMainRam because that is
        // the flat MAIN-BANK mirror, and the CPU is very often fetching from
        // somewhere else — Language-Card RAM (ProDOS, Pascal, most //e code),
        // aux under RAMRD, a RamWorks bank. Deciding "is this a JSR" from the
        // mirror failed BOTH ways: a real JSR in LC RAM stepped INTO the call,
        // and a $20 that only exists in the ROM mirror armed a transient at an
        // address the machine never reaches, so Step Over became an unbounded
        // Run (bug hunt #9). peekCpuView resolves the same paging memRead
        // resolves with no side effect (Memory.h), and it is the view the
        // Disasm panel already lists from (snapshotCpuView) — the two agree.
        //
        // Track the actual outer RTS: ProDOS/SmartPort callees adjust the
        // stacked return address to skip inline parameters. PC+3 is not a
        // return target, and recursion can reach it in a different frame.
        if (mem.peekCpuView(pc) == 0x20) {
            over     = true;
            debugger_->setStepOver(processor, mem);
            debugResume();
            syncDebugHook();
        } else {
            debugResume();
        }
    }
    if (over) setMode(Mode::Running);
    else      requestStep(1);
}

void EmulationController::debugStepOut()
{
    {
        std::lock_guard<std::mutex> lk(stateMtx);
        debugger_->setStepOut(processor, mem);
        debugResume();
        syncDebugHook();
    }
    setMode(Mode::Running);
}

void EmulationController::debugRunToCursor(uint16_t addr, pom2::DebugBank bank)
{
    {
        std::lock_guard<std::mutex> lk(stateMtx);
        debugger_->setTransient(addr, pom2::Debugger::Reason::RunToCursor, bank);
        debugResume();
        syncDebugHook();
    }
    setMode(Mode::Running);
}

// One single-instruction step of whichever CPU owns the bus. The
// debugger/CLI/AI Step verbs go through here: on a DMA-halted bus a real
// 6502 executes nothing, so stepping while the SoftCard Z80 owns the bus
// must advance the Z80 — stepping the parked 6502 instead ran its
// post-hand-back continuation early and desynced the 6502↔Z80 handshake
// (2026-07-12 bug hunt). dmaRun(1) retires exactly one Z80 instruction:
// the per-instruction loop exits as soon as spent >= 1.
void EmulationController::stepBusMaster()
{
    (void)inputSliceLocked(1);   // a recording's inputs / a playback's entries on this cycle
    reconcileOutsideBeforeExecuting();
    const uint64_t epochBefore = pom2::hostIoEpoch().load(std::memory_order_relaxed);
    struct AfterStep { EmulationController& c; uint64_t e; ~AfterStep() { c.reconcileOutsideAfterStep(e); } } afterStep{*this, epochBefore};
    if (SlotPeripheral* dma = mem.slotBus().dmaClaimant()) {
        debugger_->runAsBusMaster([&] { return dma->dmaRun(1); });
    } else {
        // Keep step()'s cycle/IRQ timing; only instrument its boundaries.
        const uint16_t pc = processor.getProgramCounter();
        const bool debug = debugger_->armed();
        if (debug) debugger_->beginStep(pc, true);
        (void)processor.takeInterruptEntered();
        processor.step();
        // An IRQ/NMI entry runs nothing at `pc`: it is not a completed step.
        if (debug && processor.takeInterruptEntered())
            debugger_->onInterruptEntered(processor, pc, processor.getCurrentInstructionCycles());
        else if (debug)
            debugger_->onStepCompleted(processor, pc, processor.getCurrentInstructionCycles());
    }
}

#ifndef __EMSCRIPTEN__
void EmulationController::workerLoop()
{
    using clock = std::chrono::steady_clock;
    auto nextTick = clock::now();

    // ── Hang detector (POM2_TRACE_HANG=1) ──────────────────────────────────
    // Diagnostic for deterministic freezes (e.g. Nox Archaist hanging when
    // entering a city): if the CPU stays confined to a small PC window for a
    // few seconds it is spinning in a wait loop. We disassemble that loop so
    // the operand reveals exactly which hardware register the game is polling
    // forever ($C019 VBL / $C0EC disk data / $C0D3 HDV status / $C000 kbd …),
    // which pinpoints the missing/incorrect emulation. Near-zero cost when off.
    const bool hangTrace = std::getenv("POM2_TRACE_HANG") != nullptr;
    if (hangTrace) mem.setIoReadTrace(true);
    constexpr int kHangSamples = 180;        // ~3 s at 60 Hz
    uint16_t pcRing[kHangSamples] = {0};
    int  pcRingCount = 0;
    int  pcRingHead  = 0;
    bool hangDumped     = false;
    int  framesConfined = 0;
    auto dumpHang = [&](uint16_t lo, uint16_t hi, bool repeat) {
        std::lock_guard<std::mutex> lk(stateMtx);
        std::fprintf(stderr,
            "\n*** POM2 %s — CPU confined to $%04X..$%04X ***\n",
            repeat ? "STILL FROZEN (permanent loop — this is the real freeze)"
                   : "HANG DETECTED (could be a slow chunk; watch for STILL FROZEN)",
            lo, hi);
        std::fprintf(stderr,
            "  A=%02X X=%02X Y=%02X SP=%02X P=%02X PC=%04X  cycles=%llu\n",
            processor.getAccumulator(), processor.getXRegister(),
            processor.getYRegister(), processor.getStackPointer(),
            processor.getStatusRegister(), processor.getProgramCounter(),
            static_cast<unsigned long long>(mem.getCycleCounter()));
        const uint16_t mm = mem.iieModeFlags();
        std::fprintf(stderr,
            "  //e paging: 80STORE=%d RAMRD=%d RAMWRT=%d INTCXROM=%d ALTZP=%d "
            "80COL=%d (flags=$%04X)\n",
            (mm & Memory::MF_80STORE) ? 1 : 0, (mm & Memory::MF_RAMRD) ? 1 : 0,
            (mm & Memory::MF_RAMWRT) ? 1 : 0, (mm & Memory::MF_INTCXROM) ? 1 : 0,
            (mm & Memory::MF_ALTZP) ? 1 : 0, (mm & Memory::MF_80COL) ? 1 : 0,
            static_cast<unsigned>(mm));
        const uint16_t start = (lo >= 3) ? static_cast<uint16_t>(lo - 3) : 0;
        const uint16_t end   = static_cast<uint16_t>(hi + 8);
        std::fprintf(stderr, "  loop bytes (as currently paged; may be aux RAM):\n");
        for (uint32_t a = start; a <= end; a += 16) {
            std::fprintf(stderr, "    $%04X:", static_cast<unsigned>(a));
            for (uint32_t k = 0; k < 16 && (a + k) <= end; ++k)
                std::fprintf(stderr, " %02X",
                             mem.memRead(static_cast<uint16_t>(a + k)));
            std::fprintf(stderr, "\n");
        }
        std::fprintf(stderr,
            "  recent $C0xx reads (addr(label)xcount, most-polled first):\n    %s\n",
            mem.recentIoReadSummary().c_str());
        // Zero-page pointers used by the decompressor + the buffer it reads,
        // so we can compare the in-RAM compressed data against the .hdv to
        // tell data-corruption (disk/paging bug) from a pure logic/CPU bug.
        const uint8_t z04 = mem.memRead(0x04), z05 = mem.memRead(0x05);
        const uint8_t z06 = mem.memRead(0x06), z07 = mem.memRead(0x07);
        const uint8_t zEA = mem.memRead(0xEA), zEB = mem.memRead(0xEB);
        const uint8_t zEC = mem.memRead(0xEC), zED = mem.memRead(0xED);
        std::fprintf(stderr,
            "  ZP: $04=%02X $05=%02X $06=%02X $07=%02X  out($EA/EB)=%02X%02X"
            "  in($EC/ED)=%02X%02X\n",
            z04, z05, z06, z07, zEB, zEA, zED, zEC);
        const uint16_t inPtr = static_cast<uint16_t>(zEC | (zED << 8));
        std::fprintf(stderr, "  bytes around input ptr $%04X (current paging):\n",
                     inPtr);
        for (int row = -16; row < 32; row += 16) {
            const uint16_t base = static_cast<uint16_t>(inPtr + row);
            std::fprintf(stderr, "    $%04X:", base);
            for (int k = 0; k < 16; ++k)
                std::fprintf(stderr, " %02X",
                             mem.memRead(static_cast<uint16_t>(base + k)));
            std::fprintf(stderr, "\n");
        }
        // Decisive: the SAME input addresses in BOTH physical banks. Tells us
        // whether the real (compressed, non-$00FF) data is in main or aux —
        // i.e. whether the decompressor is reading the WRONG bank, or the data
        // was never written to the bank it expects.
        const uint8_t* mn = mem.data();
        const uint8_t* ax = mem.auxData();
        std::fprintf(stderr, "  input region MAIN vs AUX (which bank holds real data?):\n");
        for (int row = -16; row < 32; row += 16) {
            const uint16_t base = static_cast<uint16_t>(inPtr + row);
            std::fprintf(stderr, "    $%04X main:", base);
            for (int k = 0; k < 16; ++k) std::fprintf(stderr, " %02X", mn[(base + k) & 0xFFFF]);
            std::fprintf(stderr, "\n            aux :");
            for (int k = 0; k < 16; ++k) std::fprintf(stderr, " %02X", ax[(base + k) & 0xFFFF]);
            std::fprintf(stderr, "\n");
        }
        std::fflush(stderr);
    };

    while (!exitRequested.load()) {
        // A guest eject drops its image's claim under `stateMtx` (Sony35Drive
        // EjectOn): released after the iteration's locks (MediaFileLock.h).
        pom2::DeferMediaFileReleases deferredReleases;
        pollMediaWriteBacks();
        const Mode m = mode.load();
        if (m != Mode::Stopped) workerParked_.store(false);

        if (m == Mode::Stopped) {
            // Idle wait. Wake on any state change so toggling Run is snappy.
            // Mark parked so the rewind transport knows no Running frame is
            // in flight and a restore won't be overrun.
            workerParked_.store(true);
            std::unique_lock<std::mutex> lk(stateMtx);
            wakeCv.wait_for(lk, std::chrono::milliseconds(50),
                [this]{ return exitRequested.load() ||
                               mode.load() != Mode::Stopped; });
            nextTick = clock::now();
            continue;
        }

        if (m == Mode::Step) {
            // Drain ONE queued step per worker iteration, releasing stateMtx
            // between steps (so the UI thread isn't starved during a long
            // `--step N`), and stay in Step mode until the queue empties.
            if (stepsPending.load() > 0) {
                {
                    std::lock_guard<std::mutex> lk(stateMtx);
                    stepBusMaster();
                    // M6502::step() already calls memory->advanceCycles(cycles)
                    // with the *current instruction's* cycle count — per-step
                    // accounting is canonical so cassette + speaker + slot
                    // peripherals stay cycle-aligned. Calling it again here
                    // would double-count (which is exactly the bug that made
                    // the speaker tone freeze: cycleCounter drifted ahead of
                    // wallclock, the audio cursor lagged 200 ms+, the catch-up
                    // logic dropped events in a loop, and the synth got stuck
                    // on whatever level survived the drop).
                }
                // Never below zero: a Stop that cleared the queue while the
                // step ran left -1, and the next Step press brought it to 0
                // and executed nothing (bug hunt 2026-11-18).
                if (stepsPending.fetch_sub(1) <= 0) stepsPending.store(0);
            }
            if (stepsPending.load() <= 0) {
                // Retire ONLY the Step we were dispatched on. A plain store
                // also overwrote a Running that the UI set between the
                // dispatch above and here (toolbar Play / Machine > Run
                // pressed right after a single step): the machine went back
                // to Stopped with nobody to un-stop it, and — because the
                // store bypasses setMode() — with the audio bus left
                // UN-suspended, so the AY/floppy drone kept playing over a
                // frozen machine. compare_exchange makes the retirement lose
                // the race instead of winning it.
                Mode expect = Mode::Step;
                if (mode.compare_exchange_strong(expect, Mode::Stopped)) {
                    // A requestStep() on the UI/CLI thread can race the CAS
                    // above: it may have queued a step between our load and
                    // it, which we'd then have left stranded in a Stopped
                    // machine. Recover by checking the queue once more and
                    // re-arming Step — again only if nothing else has since
                    // claimed the mode.
                    if (stepsPending.load() > 0) {
                        Mode idle = Mode::Stopped;
                        mode.compare_exchange_strong(idle, Mode::Step);
                    }
                }
            }
            continue;
        }

        // Running: execute one video frame of cycles, then sleep until the
        // next tick (frameIntervalNs: one frame at the standard's clock,
        // 60.054 / 50.080 Hz). Using steady_clock keeps wallclock pace without
        // drifting on busy machines.
        //
        // The beam-racing video-event log is NOT bracketed here: recording
        // is continuous and Memory::advanceCycles publishes the completed
        // frame at each video-frame boundary (65 × 262/312 cycles). The old
        // per-tick bracket let the 60 Hz UI steal a half-recorded tick and
        // drop the rest — fatal for PAL (50 Hz worker) mid-scanline demos.
        //
        // We chunk the budget into small pieces and release `stateMtx`
        // between each — the UI thread takes that mutex many times per
        // render pass (display snapshot, every panel's state read,
        // every menu click handler), and even one ~25 ms hold under
        // turbo (cyclesPerFrame = 1M with the heavier IIe firmware
        // dispatch) was enough to drop the GUI to a few fps. A 4096-
        // cycle chunk is < 0.1 ms wall on Apple Silicon, so the UI
        // gets the lock between chunks within a frame's UI budget —
        // ~250 chunks per emulated turbo frame, ~50 µs of pure
        // lock/unlock overhead per frame, which is invisible.
        //
        // Smaller chunks would mostly amortise into wasted contention;
        // larger chunks (we tried 16K first) leave the UI noticeably
        // laggy during long disk reads. (kClockSampleCycles, and the chunks
        // end on that grid: chunkCyclesLocked.)
        // int64 accumulator: cyclesPerFrame is capped only at INT_MAX by the
        // CLI, and processor.run() may overshoot `chunk`, so an `int done`
        // could overflow (signed UB) near the ceiling. int64 makes the loop
        // bound safe without restricting the accepted --speed range.
        // An accelerator card (TransWarp) multiplies the frame's cycle
        // budget: on this machine "running the 6502 faster" IS giving it
        // more cycles per video frame, which is why POM2 keeps the Apple's
        // own CPU where MAME has to substitute a second one. The clock
        // fan-out happens per chunk, UNDER the lock, below. A frame-level
        // refreshAcceleratorClock() used to run here too, before the lock:
        // it walked every slot card's cpuSpeedMultiplier() and could call
        // setCpuClock() on all of them while the UI replugged the bus — a
        // virtual call on a card being destroyed when a CLI FujiNet whose
        // transport failed was unplugged after start() (bug hunt
        // 2026-09-29). The first chunk's locked sample made it redundant.
        // The frame is budgeted in BASE cycles (the 1 MHz clock's) and the
        // accelerator's multiplier is sampled per 4096-cycle chunk, not per
        // frame (2026-09-09): a TransWarp's slow window that opens mid-frame
        // — a program that starts hammering a slot — used to leave the whole
        // frame at 3.5× because the multiplier had been read at the frame's
        // start; the chunks after it run at 1× now. Four to fifteen samples a
        // frame, off the bus hot path (TranswarpCard.h § Sampling).
        const int64_t baseBudget = alignedTickBudget();   // ends ON a frame boundary
        bool interrupted = false;
        for (double doneBase = 0.0; doneBase < static_cast<double>(baseBudget); ) {
            // Re-check the mode between chunks so a stop()/park request
            // (profile switch, rewind scrub, shutdown) interrupts the frame
            // within ~one chunk instead of after the full budget — under a
            // turbo budget (up to 2M cycles via --speed / the AI /speed
            // endpoint) finishing the frame first kept the requester
            // waiting for whole seconds, and the old stop() contract let
            // teardown proceed while this loop was still mutating
            // CPU/Memory.
            if (exitRequested.load() || mode.load() != Mode::Running) {
                interrupted = true;
                break;
            }
            std::lock_guard<std::mutex> lk(stateMtx);
            // Under the lock: the multiplier is card state the CPU thread
            // writes, and the UI may replug the bus between chunks.
            // Read at the slice's start; every change of speed ends a slice
            // where it happens (chunkMultiplierLocked), so where this tick
            // began never decides when it takes effect.
            const double mul = chunkMultiplierLocked();
            // Keep the clock the emuCycles consumers are told on the SAME
            // granularity as the speed the chunk is actually run at — see
            // applyAcceleratorClock. One double compare when nothing moved.
            applyAcceleratorClock(mul);
            const double remainCpu =
                std::ceil((static_cast<double>(baseBudget) - doneBase) * mul);
            const int chunk = chunkCyclesLocked(remainCpu);
            const int actually = runCpuSlice(chunk);
            doneBase += static_cast<double>(actually > 0 ? actually : chunk) / mul;
            // No mem.advanceCycles here — see Step branch above.
        }
        if (interrupted) {
            // Skip the frame-boundary housekeeping (IWM pulse, rewind
            // capture, hang sampling) and especially the pacing sleep:
            // re-dispatch on the new mode immediately — stop() is blocked
            // in waitUntilParked() until we reach the Stopped branch.
            continue;
        }
        // The IWM's drive-disable timer is pulsed on the machine's own
        // 4096-cycle grid inside runCpuSlice, not here: where a tick ends
        // is the host's pacing (2026-11-30).

        // Rewind: capture a full machine snapshot at this quiescent frame
        // boundary (CPU budget spent, IWM ticked — nothing else mutates
        // CPU/Memory until the next frame). enabled() is checked before the
        // lock so a disabled ring costs nothing; held under stateMtx for a
        // consistent view vs. any UI-thread memory write.
        if (rewind_.enabled()) {
            std::lock_guard<std::mutex> lk(stateMtx);
            captureRewindLocked();
        }

        // Hang detector: sample end-of-frame PC; if every sample over the
        // last ~3 s sits inside a small window, the CPU is stuck in a wait
        // loop — dump it once. Skipped entirely while a DMA claimant
        // (SoftCard Z80) owns the bus: the 6502 PC is then legitimately
        // parked for minutes and every sample would be identical — a
        // guaranteed false "HANG DETECTED" on a healthy CP/M session
        // (2026-07-12 bug hunt). The ring is reset so stale pre-DMA
        // samples don't blend with post-hand-back ones.
        if (hangTrace && mem.slotBus().dmaClaimant() != nullptr) {
            pcRingCount = 0;
            hangDumped = false;
            framesConfined = 0;
        } else if (hangTrace) {
            const uint16_t pc = processor.getProgramCounter();
            pcRing[pcRingHead] = pc;
            pcRingHead = (pcRingHead + 1) % kHangSamples;
            if (pcRingCount < kHangSamples) ++pcRingCount;
            if (pcRingCount == kHangSamples) {
                uint16_t lo = 0xFFFF, hi = 0;
                for (int i = 0; i < kHangSamples; ++i) {
                    lo = std::min(lo, pcRing[i]);
                    hi = std::max(hi, pcRing[i]);
                }
                if (hi - lo <= 0x2000) {   // wide window: catch big freeze loops too
                    // Confined. Dump once immediately, then keep re-dumping
                    // every ~3 s while STILL confined — a transient slow chunk
                    // dumps once then escapes; a permanent freeze keeps
                    // printing "STILL FROZEN".
                    if (!hangDumped) {
                        hangDumped = true; framesConfined = 0;
                        dumpHang(lo, hi, /*repeat=*/false);
                    } else if (++framesConfined >= kHangSamples) {
                        framesConfined = 0;
                        dumpHang(lo, hi, /*repeat=*/true);
                    }
                } else {
                    hangDumped = false;   // PC escaped — re-arm for next freeze
                    framesConfined = 0;
                }
            }
        }

        nextTick += std::chrono::nanoseconds(frameIntervalNs.load());
        const auto now = clock::now();
        if (now < nextTick) {
            std::this_thread::sleep_for(nextTick - now);
        } else if (now - nextTick > std::chrono::milliseconds(100)) {
            // We fell behind — resync rather than try to catch up forever.
            nextTick = now;
        }
    }
}
#endif // !__EMSCRIPTEN__
