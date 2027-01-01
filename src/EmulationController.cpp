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
#include "ServedMediaFiles.h"      // pom2::servedMountRefused
#include "ThreadGuard.h"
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
    // Scale the standard's nominal clock by the base budget, which
    // applyProfile has committed before calling here (exactly 1 at x1:
    // 17030/17030, 20280/20280). An emuCycles consumer left on the stock
    // clock misreads every stamp above 1×, and starves below it (`--speed`,
    // AI `/speed`). An accelerator, the //c+'s 4× included, reaches this
    // fan-out through applyAcceleratorClock.
    // The UI/CLI/API MAX bucket is the 1,000,000-cycle work budget. It
    // fast-forwards emulated time; interpreting it as a 60 MHz oscillator
    // makes the Disk II boot ROM miss every nibble on its fixed bus clock.
    // Custom 2x/4x CPU-frequency settings retain their existing clock model.
    muteUnpacedSound(vt.cyclesPerFrame);
    const int requestedBase = baseCyclesPerFrame_.load();
    const int base = pom2::budgetIsUnpaced(requestedBase, vt.cyclesPerFrame) ? vt.cyclesPerFrame : requestedBase;
    const double hz = static_cast<double>(vt.cpuClockHz) *
        (base > 0 ? static_cast<double>(base) / vt.cyclesPerFrame : 1.0);
    cpuClockHz_.store(hz);
    const double machineHz = machineCpuHz(vt, requestedBase, hz, 1.0);
    machineCpuClockHz_.store(machineHz);
    mem.setVideoStandard(s);
    mem.slotBus().setCardClockMultiplier(1.0);   // the fan-out below is at 1x
    // The Zip's $C05D speed and its millisecond delays: against the stock clock.
    zipChip_.setStockClockHz(static_cast<double>(vt.cpuClockHz));
    fastChip_.setStockClockHz(static_cast<double>(vt.cpuClockHz));
    iicPlusZip_.setStockClockHz(static_cast<double>(vt.cpuClockHz));
    // Retune the 1-bit speaker's cycle→sample reconstruction to the standard's
    // actual CPU clock (PAL ≈ 1.0156 MHz vs NTSC ≈ 1.0227 MHz): NTSC under PAL
    // starves the reconstructor and glitches continuous speaker music. (The
    // cards' AY / 6522 clocks follow the standard too: setStandardClock in
    // the slot loop below, SlotBusClock.h.)
    if (spk) spk->setCpuClock(hz);
    // Same starvation applies to the cassette's realtime pulse monitor (its
    // tape-FILE timebase intentionally stays NTSC-nominal — format spec).
    if (tape) tape->setCpuClock(hz);
    if (tape) tape->setStandardClock(static_cast<double>(vt.cpuClockHz));   // CassetteDevice.h
    // The floppy sound banks classify head-step cadence from emuCycles deltas
    // (drainCommands), so they divide by the same clock: no cycle-stamped
    // consumer may stay on the compile-time NTSC constant.
    if (floppy525) floppy525->setCpuClock(
        hz);
    if (floppy35) floppy35->setCpuClock(
        hz);
    // ...and the speed menu's pacing k, the ratio every card derives from
    // the two clocks below (HostPacing.h, applyClockLocked).
    if (floppy525) floppy525->setHostPacing(pom2::hostPacing(hz, machineHz));
    if (floppy35)  floppy35->setHostPacing(pom2::hostPacing(hz, machineHz));
    if (tape)      tape->setHostPacing(pom2::hostPacing(hz, machineHz));
    // …and the printer's noise (applyClockLocked's fast path skips it here).
    if (timeDevice_) timeDevice_->setHostPacing(pom2::hostPacing(hz, machineHz));
    // The Mockingboard's emuCycles replay cursor (audio thread) needs the
    // same retune: it maps a queued AY register write's CPU-cycle stamp to
    // a sample offset inside the buffer, so a cursor left at the NTSC rate
    // outruns a PAL producer and collapses every write to the buffer edge.
    // Reached through the slot bus — the card is owned there, and a profile
    // switch re-plugs it, so this is re-applied on every standard change.
    // Virtual hook rather than a dynamic_cast per card type: casting would
    // make EmulationController link-depend on every card it names, breaking
    // tests that link the controller without them.
    // Slot 0 included: it is the //e aux slot, where the Premium SoftCard
    // //e times its own 6 MHz Z80 against this clock.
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
    tape->setAudioAvailable(true);   // not isAvailable(): an output may open LATER (AudioDeviceWatch); the queue is bounded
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
    // this device on the //c Plus only (IIcClassProfile::ioReadIWM: hasAltBank_
    // && isPlus_), so its MAME-faithful state machine (IWMDevice) keeps step
    // with the slot-6 DiskIICard's shadow; elsewhere it is never consulted.
    iwmDev = std::make_unique<pom2::IWMDevice>();
    // Routes $C0E0-$C0EF *reads* through the IWM on the //c Plus. ON by
    // default (`Memory.h iwmAuthoritative = true`), but only for the device
    // the IWM owns: IIcClassProfile::ioReadIWM returns the IWM's byte only
    // while the SmartPortHub routes to a 3.5" Sony; 5.25" data always comes
    // from DiskIICard's LSS (the IWM walker mis-frames RWTS: a //c+ DOS 3.3
    // SAVE fails its write-verify). `POM2_IWM_AUTHORITATIVE=0` forces full
    // shadow mode.
    if (const char* env = std::getenv("POM2_IWM_AUTHORITATIVE")) {
        mem.setIWMAuthoritative(env[0] != '0');
    }

    // //c+ SmartPort 3.5" hub. Holds the two Sony 3.5" drive objects
    // plus the drive-selection state machine. MIG state changes
    // (Memory $C0CC / $C0CE windows on bank-1 alt firmware) route
    // through it; the IWM's phases/devsel callbacks are wired here so
    // 3.5" drives receive command strobes. Off-path on every profile but
    // the //c Plus — the hub is constructed but Memory never routes
    // traffic into it outside IIcClassProfile's isPlus_ gates.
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
    // Mechanical sound (`35_*.wav` Sony samples): step cadence + motor on/off
    // come from `Sony35Drive::strobeWriteRegister` cases 0x1 / 0x2 / 0x3,
    // stamped with the IWM's last-tick CPU cycle so the audio thread measures
    // cadence in emulated time (FloppySoundSink::step).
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
    {
        std::lock_guard<std::mutex> lk(workerThreadMtx_);   // a revive may be joining it
        if (worker.joinable()) worker.join();
    }
#endif
    releaseJournalClock();   // the process-wide clock override may point here

    // `debugger_` is destroyed before `mem`'s cards, which may point into its
    // OS-call trace (setOsCallTrace): unhook them now the worker is joined.
    mem.slotBus().setCardTrace(nullptr);
    mem.slotBus().setZ80Observer(nullptr);
    processor.setDebugHook(nullptr);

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
    rescueOnboardDisk35();   // the //c+ 3.5" disks the quit's flush could not save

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
    // only. The deck must never be written unlocked: a session save on the AI
    // thread (`appendSessionState`, under the lock) iterates
    // `loadedDurations`. It stays on the bus throughout, so a running program
    // is not blind to $C060 during the decode.
    CassetteDevice::DecodedTape decoded;
    std::string error;
    const bool ok = CassetteDevice::decodeTapeFile(path, decoded, error);
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    if (!ok) { tape->setLastError(error); return false; }
    endInputJournalLocked(kTapeOperatedByHand);
    return tape->commitDecodedTape(std::move(decoded));
}
bool EmulationController::saveTape(const std::string& path)
{
    // Copy under the lock, write without, deck left ON the bus (a running SAVE keeps toggling).
    CassetteDevice::RecordingCopy rec;
    { std::lock_guard<pom2::StateMutex> lk(stateMtx); rec = tape->copyRecording(); }
    std::string error; const bool ok = CassetteDevice::saveRecording(rec, path, error);
    std::lock_guard<pom2::StateMutex> lk(stateMtx); tape->setLastError(error); return ok;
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
void EmulationController::playTape()         { std::lock_guard<pom2::StateMutex> lk(stateMtx); noteTapeOperatedLocked(); tape->playTape(); }
void EmulationController::stopTape()         { std::lock_guard<pom2::StateMutex> lk(stateMtx); noteTapeOperatedLocked(); tape->stopTape(); }
void EmulationController::pauseTape(bool p)  { std::lock_guard<pom2::StateMutex> lk(stateMtx); noteTapeOperatedLocked(); tape->setPlaybackPaused(p); }
void EmulationController::rewindTape()       { std::lock_guard<pom2::StateMutex> lk(stateMtx); noteTapeOperatedLocked(); tape->rewindTape(); }
void EmulationController::ejectTape()        { std::lock_guard<pom2::StateMutex> lk(stateMtx); noteTapeOperatedLocked(); tape->ejectTape(); }
void EmulationController::clearTapeCapture() { std::lock_guard<pom2::StateMutex> lk(stateMtx); tape->clearRecordedTape(); }
void EmulationController::armRecording()     { std::lock_guard<pom2::StateMutex> lk(stateMtx); tape->armRecording(); }
void EmulationController::seekTapeRelative(double dt)
{
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    noteTapeOperatedLocked();
    tape->seekRelativeSeconds(dt);
}
void EmulationController::setCassetteVolume(float v) { tape->setVolume(v); }
void EmulationController::setCassetteMuted(bool muted) { tape->setMuted(muted); }

// ─── 3.5" Sony SmartPort ──────────────────────────────────────────────────
// [D] MAME `apple2e.cpp:5327-5328 @ mame0289` instantiates `m_floppy[2..3]` as `add_35()`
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
    if (pom2::servedMountRefused("Sony35", path)) return false;   // unlocked: file I/O
    // The OUTGOING disk is saved first, unlocked, as the Disk II mount does
    // (StorageCoordinator::mountDiskII): phase 2 below flushes a dirty
    // medium inline — 800 KB and an fsync under `stateMtx` — and the floppy
    // autosave keeps `dirty_` set while its own commit is in flight. The
    // inline flush stays the fallback.
    { std::string ignored; (void)syncFloppyMedia(ignored); }

    // Two-phase, for the reason in MediaMount.h: reading and GCR-decoding an
    // 800K image under `stateMtx` freezes the machine and the window. Phase 1
    // is that read, with no lock held; phase 2 below is a move.
    //
    // Phase 1 takes the write-back flag and a hint about whether the read is
    // worth doing. Only a hint: the guest can dirty the medium between the two
    // locks, so the decision that MATTERS is re-taken below, under the same
    // lock as the flush, and a wasted read is discarded.
    // (`DiskIICard::installDisk`'s caller holds one lock across both steps.)
    //
    // A firmware eject whose commit is still queued owns this medium's writes
    // (Sony35Drive::ejectPending_): mounting over it loses them if that commit
    // fails, and a mount of the SAME file would read pre-commit bytes, then be
    // ejected by the completion. Let it finish first, unlocked, as eject35.
    const auto ejectPending = [this, idx] {
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
        const pom2::Sony35Drive* d = &sony35(idx);
        return d && d->isEjectPending();
    };
    while (ejectPending()) writeBackQueue_.drain();

    // Re-inserting the disk that is already in the bay — under ANY spelling
    // of its path: the Disk Library uses relative paths, a file dialog
    // absolute ones, and /tmp is /private/tmp on macOS — is decided by
    // `Block512Backing::sameFile`, as in DiskIICard::installDisk and
    // Block512Backing::adoptImage. A string compare would let a dirty image be
    // flushed, then REPLACED by the pre-flush bytes phase 1 read under the
    // other spelling, which the next autosave writes over the file. Phase 1
    // skips the read whenever it is the same file, dirty or not: phase 2
    // re-reads it after the flush, under the lock.
    bool writeBack = false;
    bool skipRead  = false;
    {
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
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
    std::unique_lock<pom2::StateMutex> lk(stateMtx);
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
    std::lock_guard<pom2::StateMutex> lk(owner_.stateMtx);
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
        // Guarded: an exception escaping a std::thread callable calls
        // std::terminate() with no log line (CLAUDE.md § thread barrier). The
        // thread before the push: refused one, this payload is committed here,
        // like the browser's (stateMtx held: slow, but the disk is saved).
        if (!worker_.joinable() &&
            !pom2::startGuardedThread(worker_, "Disk35WriteBack", [this] { run(); })) {
            lk.unlock();
            std::string error;
            bool ok = false;
            try { ok = pom2::Disk35Image::commitWriteBack(std::move(pending), error); }
            catch (const std::exception& e) { error = e.what(); }
            if (!ok) pom2::log().warn("Sony35", "Deferred write-back failed: " + error);
            if (onDone) onDone(ok, error);
            return;
        }
        queue_.push_back(Item{ std::move(pending), std::move(onDone) });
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
        // would leave busy_ set, and drain() and quit would wait for ever.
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
    // Resume execution AND, on the first call, spawn the worker thread.
    // Setting Running here is the load-bearing part: applyProfile() and
    // restartEmulationFromSettings() do stop()…rebuild cards…start() while
    // the worker is ALREADY live, and the machine would otherwise stay
    // Stopped on a garbage (HOME-never-ran) text page.
    // End the scrub, as setMode() does: stop() leaves one standing, and while
    // "scrubbing" there is no floppy autosave.
    scrubCycle_.store(kNoScrubCycle);
    rewindCutCycle_.store(kNoScrubCycle);
    bool owed = false;
    {
        // A MachineHold engaged (holdMachine): the sequence that holds the
        // machine (an AI /program/load) must find it parked, so the run is
        // owed to the hold instead.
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
    // Spawn the worker, or reap a dead one and spawn its replacement
    // (EmulationController_Reset.cpp). A no-op under Emscripten: the browser
    // owns the frame schedule — the host calls tickFrame() once per RAF.
    ensureWorkerThread(/*spawnFirst=*/true);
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
            std::lock_guard<pom2::StateMutex> lk(stateMtx);
            for (int i = 0; i < n; ++i) {
                stepBusMaster();
            }
        }
        mode.store(Mode::Stopped);
        return;
    }
    // Mode::Running — same chunking and locking as workerLoop
    // (chunkCyclesLocked: kClockSampleCycles, ending on that grid). The lock
    // is cheap on single-threaded WASM and keeps one lock discipline.
    // Base cycles; the multiplier is sampled — and the clock fanned out —
    // per chunk under the lock, as in workerLoop.
    int64_t budget = cyclesPerFrame.load();
    // WALL-CLOCK PACING, WASM ONLY. The browser's rAF calls once per DISPLAY
    // refresh: a full budget per call would run a PAL profile 20 % fast on a
    // 60 Hz panel (1.22 MHz, guest VBL at 60 Hz instead of 50.08), and NTSC on
    // 120/144 Hz. Scale it by the wall time elapsed,
    // in units of the machine's own frame interval. workerLoop sleeps to an
    // absolute deadline instead. Every other caller is a HEADLESS TEST, where
    // "one call = one full frame budget" is the contract: scaling there would
    // collapse the budget to ~1 cycle (test loops complete in microseconds).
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
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
        if (mode.load() != Mode::Running) break;
        // As in workerLoop: see chunkMultiplierLocked, applyAcceleratorClock.
        const double mul = chunkMultiplierLocked();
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
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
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
    // Block until the worker has ACTUALLY parked — a hard guarantee.
    // stop()'s callers — applyProfile / restartEmulationFromSettings /
    // ~MainWindow — then tear down slot cards, reload ROMs and re-plug the
    // SlotBus in several separate stateMutex scopes (ProfileSwitch.cpp): a
    // worker still in flight would run on a half-built machine between two of
    // them. waitUntilParked()'s bounded poll is for the rewind scrub path
    // only, where overrunning is recoverable and UI responsiveness wins.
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
    //
    // A worker that DIED counts as parked: it runs nothing and will never
    // set the flag again, so waiting for it would spin for ever, Quit
    // included.
    if (!workerThreadStarted()) return;
    int waitedMs = 0;
    while (!workerParked_.load() && workerAlive_.load()) {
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
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    endInputJournalLocked("the machine was booted from a slot");
    pom2::noteMachineRestart();   // a held editor page lets go (MachineRestartEpoch.h)
    lastBootSlot_.store(0);
    // Explicit GUI/CLI boot — arm the //c-class on-board SmartPort so its
    // $C500 firmware stub becomes visible for the signature check + boot
    // below (every reset/cold-boot disarms it again). No-op off //c-class.
    // See Memory.h (setIicSmartPortArmed) and
    // docs/dev/storage-smartport-iic.md § //c-class on-board SmartPort (3.5" and HDV boot).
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
    // bootFromSlot is coldBoot() inlined: a step added there belongs here too.
    // Same CPU-side cassette wipe coldBoot() does: the output flip-flop
    // (a //e's /POC) and the cycle timebase go at power-on, the
    // tape position and recording buffer are not (a real deck does not
    // rewind because the computer was reset). Without it
    // `lastOutputToggleCycle` stays in the future of a rebased
    // `currentCycle`, and the first $C020 toggle records a huge wrapped pulse.
    if (tape)   tape->resetCpuSide();
    // Any step-over / run-to-cursor transient belongs to the machine that
    // just went away, and so does the latched hit — see hardReset().
    if (debugger_) { debugger_->clearForTimeJump(); syncDebugHook(); markReplayBarrier(); }
    rewind_.clear();   // RAM wiped → the recorded timeline is a different machine
    scrubCycle_.store(kNoScrubCycle);
    rewindCutCycle_.store(kNoScrubCycle);
    // Explicit boot validates the dispatch trio at $Cn01/03/05, allowing
    // the user to select a card independently of the ROM's slot scan.
    // II+/unenhanced IIe autostart also requires $Cn07=$3C; Enhanced IIe
    // checks only the trio. Both scan from slot 7 down to slot 1; display
    // order does not set boot priority. The HDV card signs $3C like
    // AppleWin's, but a SmartPort-class card ($Cn07=$00) and the //c-class
    // block stub ($01) do not: requiring $3C here would reject an explicit
    // boot the user asked for.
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
    // explicit boot of slot 5 is a reset there. The plain //c's
    // $C500 boots when entered directly and keeps this path.
    if (slot == 5 && mem.iicPlusBootsSlot5ByReset()) {
        pom2::log().info("Emul",
            "Slot 5 on a //c+ is served by its own firmware over the "
            "SmartPort bus — booting through the ROM's reset scan");
        mem.setIicSmartPortArmed(false);
        processor.hardReset();
        lastBootSlot_.store(slot);
        runAfterBoot();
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
        runAfterBoot();
        return false;   // the machine is running, but NOT off this card
    }
    // Prime text page 1 with $A0 (space + high bit set), as the Monitor ROM's
    // HOME would: the PC is forced into the slot ROM below, skipping the
    // Monitor cold-boot (it would scan the slots and may pick slot 6), and
    // zeroed RAM renders as a screen of `@` tiles while the card loads.
    if (debugger_) debugger_->setOwnWrites(true);   // priming, not the guest: no pass, no stop
    for (uint16_t a = 0x0400; a <= 0x07FF; ++a) {
        mem.memWrite(a, 0xA0);
    }
    // Replicate the text-window + I/O-hook zero page the F8 Autostart Monitor
    // (SETNORM/INIT/SETTXT/VTAB) sets before a slot ROM runs: a loader that
    // calls Monitor screen routines needs it. E.g. CLREOP ($FCA0) loops on
    // `CPY WNDWDTH($21)`: with $21 = 0 it overruns the line and clobbers the
    // boot loader in $0800 (the Mr. Robot 4am crack hangs).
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
    lastBootSlot_.store(slot);
    runAfterBoot();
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

bool EmulationController::releaseMachineHold(bool wantRun, bool* wasLast,
                                             bool decidedStop, bool* stopDecided)
{
    std::lock_guard<std::mutex> lk(rebuildMtx_);
    if (machineHolds_ > 0 && --machineHolds_ > 0) {
        // Another sequence still holds: the last one gets this run too — or
        // this sequence's explicit "end stopped", which outranks any run.
        runOwedToHolds_ = runOwedToHolds_ || wantRun;
        stopDecidedByHolds_ = stopDecidedByHolds_ || decidedStop;
        if (wasLast) *wasLast = false;
        return false;
    }
    if (wasLast) *wasLast = true;
    if (stopDecided) *stopDecided = stopDecidedByHolds_;
    stopDecidedByHolds_ = false;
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
    // and setMode is reached with `stateMtx` held (rewindEndAndResume, the worker's
    // debugger stop) — `stateMtx` is never taken under `rebuildMtx_`, so the order
    // cannot invert. The log lines come after the gate (a log sink is not a leaf).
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
    // thread: a resume→rescrub burst (rewindEndAndResume → rewindBeginScrub)
    // could otherwise read the previous park's stale `true`, and
    // waitUntilParked() return with a Running frame about to run. Only the
    // worker sets it back to true, on re-entering the Stopped wait.
    if (m != Mode::Stopped) workerParked_.store(false);
    // Leaving Stopped ends any scrub, whoever asked. `rewindEndAndResume` is
    // only ONE of the ways the machine resumes — the toolbar Play button,
    // Machine > Run, the `machine.run` palette command and the kiosk menu all
    // land here instead.
    // Queue the cut: rewindEndAndResume or the worker's debugger stop may hold stateMtx.
    // The next locked history operation applies it, even if the machine stops first.
    if (m != Mode::Stopped) {
        const uint64_t cycle = scrubCycle_.exchange(kNoScrubCycle);
        if (cycle != kNoScrubCycle) rewindCutCycle_.store(cycle);
    }
    // Stop disarms any step-over / run-to-cursor transient: a breakpoint the
    // user never placed must not halt the machine again later.
    // `Debugger::clearTransient()` is the ONE method of that class callable
    // without `stateMutex` (`transientArmed_` is atomic), for this site:
    // setMode is reached by callers that already hold the non-recursive lock
    // (rewindEndAndResume, a playback that leaves its recording) and by the
    // CPU worker through `noteDebuggerStop`.
    //
    // The hook is deliberately NOT re-synced here (that needs the lock):
    // runCpuSlice reconciles it.
    if (m == Mode::Stopped && debugger_) debugger_->clearTransient();
    if (m == Mode::Stopped && mode.load() != Mode::Stopped) hostIoAtStop_.store(pom2::hostIoEpoch().load(std::memory_order_relaxed));
    if (m == Mode::Running && mode.load() == Mode::Stopped) resumedFromStop_.store(true);
    // Stop and Running CANCEL the queued single-steps, or the rest of an
    // interrupted `--step 20000` (or of `--step N --run ADDR`) would run on
    // the user's next single Step. The worker retires its OWN Step by
    // storing `mode` directly, so it cannot cancel a step it is mid-way
    // through.
    if (m != Mode::Step) stepsPending.store(0);
    // Silence the host bus unless the CPU is actually running: the audio
    // device calls its sources ~200×/s regardless of `mode`, and a paused
    // machine's AY generators and floppy motor loop would drone on.
    // Step counts as NOT running on purpose: the worker leaves Step by
    // storing Stopped directly (see workerLoop), so a single-step burst never
    // flips the flag — no click per instruction.
    if (audioDev) audioDev->setSuspended(m != Mode::Running);
    mode.store(m);
    wakeCv.notify_all();
    gate.unlock();
    // Play after the worker DIED (the barrier caught a throw): reap it and
    // spawn a replacement. Every UI resume lands here, not in start(); nobody
    // else would set again the flag cleared above.
    if (m != Mode::Stopped) ensureWorkerThread(/*spawnFirst=*/false);
    return true;
}

// ─── Rewind transport ──────────────────────────────────────────────────────
void EmulationController::waitUntilParked()
{
    // No worker thread (e.g. headless construction without start()) → nothing
    // can run the CPU, so a restore is already safe.
    if (!workerThreadStarted()) return;
    // The worker parks within one frame (≤ ~20 ms PAL / ~17 ms NTSC; sooner
    // under turbo). Bounded spin so a stuck worker can't hang the UI thread;
    // a dead one counts as parked (waitUntilParkedHard).
    for (int i = 0; i < 200 && !workerParked_.load() && workerAlive_.load(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

bool EmulationController::rewindBeginScrub()
{
    if (!rewind_.enabled()) return false;
    const Mode before = mode.load();
    // Phase 1: decide WITHOUT touching the run state. Parking first and then
    // finding the ring empty would leave the worker stopped for ever: on a
    // false return the caller (Rewind_ImGui::beginScrubIfNeeded) has nothing
    // to resume, and the ring fills only while Running. Case: F6 held within one frame of ticking Record on.
    {
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
        // Media writes that landed while the machine was STOPPED (a printed
        // page from the UI thread, a block-device flush) only reach the ring
        // at `capture`'s epoch check, which does not run when nothing is
        // capturing. Consult the epoch here too, so entering a scrub can
        // never span an effect a rewind cannot undo (CLAUDE.md § "a rewind
        // may never cross an irreversible write").
        noteMediaWrite();
        applyPendingRewindCutLocked();
        if (rewind_.empty()) return false;
    }
    // Phase 2: now it is worth stopping the machine.
    setMode(Mode::Stopped);
    waitUntilParked();
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    noteMediaWrite();
    applyPendingRewindCutLocked();
    if (rewind_.empty()) {
        // History was invalidated while the worker was parking. The caller
        // has no scrub to release, so restore the previous mode.
        if (before != Mode::Stopped) setMode(before);
        return false;
    }
    scrubCycle_.store(rewind_.newestCycle());
    return true;
}

size_t EmulationController::rewindSeek(size_t index)
{
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    // A rewind may never CROSS an irreversible write (CLAUDE.md). The ring's
    // capture point cannot see one that lands DURING a scrub, because nothing
    // is capturing while the worker is parked, and `rewindBeginScrub` only
    // looked on the way IN. A UI-thread eject or flush, a printed page, or the
    // deferred 3.5" write-back thread can all bump the epoch between two drags
    // of the timeline slider — and the seek would roll RAM back behind a file
    // that keeps the write.
    noteMediaWrite();
    applyPendingRewindCutLocked();
    if (rewind_.empty()) return pom2::RewindBuffer::kNoFrame;
    const size_t clamped = std::min(index, rewind_.size() - 1);
    if (!restoreFrameLocked(clamped))
        return pom2::RewindBuffer::kNoFrame;
    scrubCycle_.store(rewind_.infoAt(clamped).cycle);
    flushAudioForRewind();
    rewindTapeTo(clamped);
    return clamped;
}

size_t EmulationController::rewindSeekToCycle(uint64_t cycle)
{
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    noteMediaWrite();   // same mid-scrub epoch check as rewindSeek
    applyPendingRewindCutLocked();
    size_t got = rewind_.indexForCycle(cycle);
    if (got != pom2::RewindBuffer::kNoFrame && !restoreFrameLocked(got)) got = pom2::RewindBuffer::kNoFrame;
    if (got != pom2::RewindBuffer::kNoFrame) {
        scrubCycle_.store(rewind_.infoAt(got).cycle);
        flushAudioForRewind();
        rewindTapeTo(got);
    }
    return got;
}

void EmulationController::rewindEndAndResume(size_t index)
{
    {
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
        // Same mid-scrub epoch check as rewindSeek: a write that landed while
        // the user was scrubbing drops the ring here, so "resume here" resumes
        // the LIVE machine instead of rolling it back across the write.
        noteMediaWrite();
        applyPendingRewindCutLocked();
        if (index < rewind_.size()) {
            // Make the live machine exactly the cursor frame, then drop the
            // abandoned future so new captures append from here.
            if (!restoreFrameLocked(index)) {
                setMode(Mode::Running);
                return;
            }
            rewind_.truncateAfter(index);
            scrubCycle_.store(kNoScrubCycle);   // this resume already cut the history
            rebaseReplayBarriers(mem.getCycleCounter());
            flushAudioForRewind();
            rewindTapeTo(index);
        } else {
            scrubCycle_.store(kNoScrubCycle);   // nothing to restore: the scrub ends
        }
    }
    setMode(Mode::Running);
}

void EmulationController::captureRewindLocked()
{
    // A scrub owns the ring: a worker that overran waitUntilParked's 200 ms wait
    // would otherwise drop the frames after the one on screen.
    if (rewindScrubbing()) return;
    noteMediaWrite();   // a rewind may not cross a media write
    applyPendingRewindCutLocked();
    noteCaptureForReplay();   // the replay barriers follow the frame about to be captured
    rewind_.capture(processor, mem, tape ? tape->recordMark() : 0);
    rememberKeyboardForFrame();
}

void EmulationController::noteMediaWrite()
{
    // See the header for the policy. Called from the ring's capture points,
    // with `stateMtx` held, right before the frame is appended: clearing here
    // means the frame we are about to record becomes the new keyframe and the
    // history starts AFTER the write, so no scrub can span it.
    // Acquire, pairing with the release in `pom2::noteMediaWrite`: the bump
    // may come from another thread (deferred 3.5" write-back thread, UI-side
    // media swaps), so the counter has to order the write that caused it
    // against the frame we are about to capture.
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
    //  * File snapshots omit cassette state, a rewind frame keeps its recording mark (sessions restore it
    //    separately). Its unsigned stamp comparisons wrap on a jump (see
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
            // The IWM's drive-disable timer ([D] MAME `iwm.cpp:83-97`
            // `update_timer_tick` @ mame0289) drains only when the IWM is
            // synced. Pulsed on the machine's own 4096-cycle grid — the first
            // instruction boundary at or after each grid point, where a chunk
            // always ends — never at the end of a worker tick: that is the
            // host's pacing, and the moment the drive's motor stops would
            // move with it (the host-pacing law). Cheap when idle.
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
    // A DMA card's processor runs a whole budget per `dmaRun` and never looks
    // at the debugger. With a watch armed, run it in the smallest slices it
    // takes (`dmaRun(1)` runs at least one instruction) and stop at the first
    // boundary after a hit, as the 6502 does; in one call the hit would show
    // up to 4096 6502 cycles late, the byte perhaps rewritten.
    // While an accelerator's speed can change, smallest slices too: a change
    // made by the card (a slot access by its Z80 opening a TransWarp window)
    // must end the slice there, as for the 6502 (Memory::requestSliceEnd), so
    // the card's CPU-cycle conversion and its 60 Hz deadline follow the new
    // clock from that instruction at any pacing (`pacing_invisible`: in
    // larger slices the ALS card under a TransWarp diverges at 10 % speed).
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
    // A step-over or run-to-cursor attaches the hook, and its transient is
    // dropped by `setMode(Mode::Stopped)`, which cannot re-sync (it must not
    // take the lock): without this the next Run keeps a debugged CPU, its
    // interrupt phase perturbed, with nothing armed. Reconciling here costs two relaxed loads per chunk and
    // covers every resume path. The caller holds `stateMutex`, which is what
    // syncDebugHook needs.
    if (debugger_ && processor.getDebugHook() != nullptr && !debugger_->armed())
        syncDebugHook();
    // …and the LATCHED HIT, consumed at the top. `Debugger::onInstruction`
    // returns true on its first call while `hit_` is still valid, so a machine
    // resumed with a stale hit executes ZERO cycles and re-parks for ever.
    // Most resume paths are a bare `setMode(Running)` that does not clear it
    // (toolbar Play, Machine ▸ Run, the palette, the kiosk, `bootFromSlot`,
    // the CLI runner), so it is consumed in this funnel both CPU drivers use.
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
    setMode(Mode::Stopped);
    ++debuggerStops_; // A run-to-cursor can start and stop between UI frames.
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
    std::lock_guard<pom2::StateMutex> lk(stateMtx);
    mem.setHeatSink(sink);
    debugger_->setHeatSink(sink);
    syncDebugHook();
}

void EmulationController::debugResume()
{
    // A PC breakpoint — and a step-over, step-out or run-to-cursor stop,
    // which land the same way — has stopped BEFORE this instruction. A
    // watchpoint stopped AFTER its instruction, and must not suppress a
    // different breakpoint on the next instruction. Without the amnesty a
    // breakpoint on the address a transient stopped at fires at once on the
    // next Run, executing nothing.
    using Reason = pom2::Debugger::Reason;
    const auto hit = debugger_->lastHit();
    const bool stoppedBefore =
        hit.reason == Reason::Breakpoint || hit.reason == Reason::StepOver ||
        hit.reason == Reason::StepOut    || hit.reason == Reason::RunToCursor ||
        hit.reason == Reason::StepBack   || hit.reason == Reason::RunBackStart ||
        hit.reason == Reason::RunToBeam  || hit.reason == Reason::RunBackPaused || hit.reason == Reason::Brk;
    // (Not a stop made while a card held the bus: its pc is the PARKED 6502's, which is not about to run.)
    // (Nor where nothing would stop it: an amnesty armed for nothing is only retired by a hook that is then not attached. A transient counts: Run To Cursor again on the line it stands on must go round the loop. So does Break on BRK on a BRK, whatever stopped there.)
    if (stoppedBefore && !hit.busMaster && hit.pc == processor.getProgramCounter() && (debugger_->hasBreakpoint(hit.pc, hit.pcBank) || debugger_->hasTransient() || (debugger_->breakOnBrk() && mem.peekCpuView(hit.pc) == 0x00)))
        debugger_->armResumeFrom(hit.pc, processor.getStackPointer());
    debugger_->clearHit();
}

void EmulationController::debugStepInstruction()
{
    {
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
        debugResume();
    }
    requestStep(1);
}

void EmulationController::debugStepOver()
{
    bool     over     = false;
    {
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
        const uint16_t pc = processor.getProgramCounter();
        // $20 = JSR, the only 6502 instruction with a subroutine to step over.
        // Everything else — including JMP, which does not come back — is an
        // ordinary single step, because there is nothing to step over.
        //
        // peekCpuView: memRead's paging with no side effect (Memory.h), and
        // the view the Disasm panel lists from (snapshotCpuView). Not memRead:
        // on a $C0xx address it FLIPS SOFT SWITCHES. Not peekMainRam: that is
        // the flat MAIN-BANK mirror, and the CPU often fetches from elsewhere
        // — Language-Card RAM (ProDOS, Pascal, most //e code), aux under
        // RAMRD, a RamWorks bank. A JSR missed there steps INTO the call; one
        // seen only in the mirror turns Step Over into an unbounded Run.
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
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
        debugger_->setStepOut(processor, mem);
        debugResume();
        syncDebugHook();
    }
    setMode(Mode::Running);
}

void EmulationController::debugRunToCursor(uint16_t addr, pom2::DebugBank bank)
{
    {
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
        debugger_->setTransient(addr, pom2::Debugger::Reason::RunToCursor, bank);
        debugResume();
        syncDebugHook();
    }
    setMode(Mode::Running);
}

// Step the bus owner. dmaStepOne retires a Z80 prefix and opcode together.
void EmulationController::stepBusMaster()
{
    const bool alreadyStopped = debugger_->stopRequested();
    bool interrupt = false;
    (void)inputSliceLocked(1);   // a recording's inputs / a playback's entries on this cycle
    reconcileOutsideBeforeExecuting();
    const uint64_t epochBefore = pom2::hostIoEpoch().load(std::memory_order_relaxed);
    struct AfterStep { EmulationController& c; uint64_t e; ~AfterStep() { c.reconcileOutsideAfterStep(e); } } afterStep{*this, epochBefore};
    if (SlotPeripheral* dma = mem.slotBus().dmaClaimant()) {
        debugger_->runAsBusMaster([&] { return dma->dmaStepOne(); });
    } else {
        // With no hook the CPU runs an interrupt's entry and the handler's first instruction in one.
        struct Hooked { M6502& cpu; M6502DebugHook* was; ~Hooked() { cpu.setDebugHook(was); } }
            hooked{processor, processor.getDebugHook()};
        processor.setDebugHook(debugger_.get());
        // Keep step()'s cycle/IRQ timing; only instrument its boundaries.
        const uint16_t pc = processor.getProgramCounter();
        const bool debug = debugger_->armed();
        if (debug) debugger_->beginStep(pc, true);
        // An IRQ/NMI entry runs nothing at `pc`: it is not a completed step.
        interrupt = processor.stepDebugged();
        if (interrupt && debug)
            debugger_->onInterruptEntered(processor, pc, processor.getCurrentInstructionCycles());
        else if (debug)
            debugger_->onStepCompleted(processor, pc, processor.getCurrentInstructionCycles());
    }
    if (interrupt || (!alreadyStopped && debugger_->stopRequested())) ++debuggerStops_;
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
        std::lock_guard<pom2::StateMutex> lk(stateMtx);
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
                             mem.peekCpuView(static_cast<uint16_t>(a + k)));
            std::fprintf(stderr, "\n");
        }
        std::fprintf(stderr,
            "  recent $C0xx reads (addr(label)xcount, most-polled first):\n    %s\n",
            mem.recentIoReadSummary().c_str());
        // Zero-page pointers used by the decompressor + the buffer it reads,
        // so we can compare the in-RAM compressed data against the .hdv to
        // tell data-corruption (disk/paging bug) from a pure logic/CPU bug.
        const uint8_t z04 = mem.peekCpuView(0x04), z05 = mem.peekCpuView(0x05);
        const uint8_t z06 = mem.peekCpuView(0x06), z07 = mem.peekCpuView(0x07);
        const uint8_t zEA = mem.peekCpuView(0xEA), zEB = mem.peekCpuView(0xEB);
        const uint8_t zEC = mem.peekCpuView(0xEC), zED = mem.peekCpuView(0xED);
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
                             mem.peekCpuView(static_cast<uint16_t>(base + k)));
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
            std::unique_lock<pom2::StateMutex> lk(stateMtx);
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
            // The step is CLAIMED before it runs: decremented afterwards, a Stop
            // during the step followed by a new Step would eat that request.
            int queued = stepsPending.load();
            bool claimed = false;
            while (queued > 0 &&
                   !(claimed = stepsPending.compare_exchange_weak(queued, queued - 1))) {}
            if (claimed) {
                stateMtx.letWaiterIn();   // as between two chunks, below
                {
                    std::lock_guard<pom2::StateMutex> lk(stateMtx);
                    stepBusMaster();
                    // No advanceCycles here: M6502::step() already calls
                    // memory->advanceCycles() with the instruction's cycles.
                    // Counting twice drifts cycleCounter ahead of wallclock
                    // and freezes the speaker tone: the audio cursor lags
                    // 200 ms+ and the catch-up drops events in a loop.
                }
            }
            if (stepsPending.load() <= 0) {
                // Retire ONLY the Step we were dispatched on: a plain store
                // would overwrite a Running the UI set since the dispatch
                // (Play pressed right after a single step), and — bypassing
                // setMode() — leave the audio bus un-suspended over a frozen
                // machine. compare_exchange makes the retirement lose the
                // race. Pinned by controller_mode_races.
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
        // frame at each video-frame boundary (65 × 262/312 cycles). A per-tick
        // bracket would let the 60 Hz UI steal a half-recorded tick — fatal
        // for PAL (50 Hz worker) mid-scanline demos.
        //
        // The budget is cut into chunks (kClockSampleCycles = 4096, ending on
        // that grid: chunkCyclesLocked) and `stateMtx` released between them:
        // the UI takes it many times per render pass, and one ~25 ms hold
        // under turbo (1M cycles a frame) drops the GUI to a few fps. Tuned by hand: a chunk is
        // < 0.1 ms on Apple Silicon (~250 per turbo frame, ~50 µs of locking);
        // 16K leaves the UI laggy during long disk reads, smaller ones only
        // add contention.
        //
        // The frame is budgeted in BASE cycles (the 1 MHz clock's; a double
        // accumulator, each chunk divided by the multiplier). cyclesPerFrame
        // is capped at POM2_MAX_CYCLES_PER_FRAME (2 000 000, CpuClock.h) by
        // the CLI --speed and the AI /speed, and processor.run() may overshoot
        // `chunk` by one instruction.
        // An accelerator gives the Apple's own 6502 more cycles per video
        // frame (MAME substitutes a second CPU). Its multiplier is read, and
        // the clock fanned out, at every slice start and only UNDER the lock:
        // that is a virtual call on cards the UI may be replugging
        // (TranswarpCard.h § When the speed is read).
        const int64_t baseBudget = alignedTickBudget();   // ends ON a frame boundary
        bool interrupted = false;
        for (double doneBase = 0.0; doneBase < static_cast<double>(baseBudget); ) {
            // Re-check the mode between chunks so a stop()/park request
            // (profile switch, rewind scrub, shutdown) interrupts the frame
            // within ~one chunk: a turbo budget (up to 2M cycles) could keep
            // the requester waiting for whole seconds.
            if (exitRequested.load() || mode.load() != Mode::Running) {
                interrupted = true;
                break;
            }
            // Dropping the lock is not enough for the UI to get it: under
            // MAX this thread never sleeps and took it back first, every
            // time (StateMutex.h).
            stateMtx.letWaiterIn();
            std::lock_guard<pom2::StateMutex> lk(stateMtx);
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
        // (The IWM's drive-disable timer is pulsed in runCpuSlice, not here.)

        // Rewind: capture a full machine snapshot at this quiescent frame
        // boundary (CPU budget spent — nothing else mutates
        // CPU/Memory until the next frame). enabled() is checked before the
        // lock so a disabled ring costs nothing; held under stateMtx for a
        // consistent view vs. any UI-thread memory write.
        if (rewind_.enabled()) {
            std::lock_guard<pom2::StateMutex> lk(stateMtx);
            captureRewindLocked();
        }

        // Hang detector: sample end-of-frame PC; if every sample over the
        // last ~3 s sits inside a small window, the CPU is stuck in a wait
        // loop — dump it once. Skipped entirely while a DMA claimant
        // (SoftCard Z80) owns the bus: the 6502 PC is then legitimately
        // parked for minutes — a guaranteed false "HANG DETECTED" on a
        // healthy CP/M session. The ring is reset so stale pre-DMA samples
        // don't blend with post-hand-back ones.
        if (uint16_t hangPc = 0; hangTrace && hangSample(hangPc)) {   // sampled under the lock
            pcRingCount = 0;
            hangDumped = false;
            framesConfined = 0;
        } else if (hangTrace) {
            const uint16_t pc = hangPc;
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
