// POM2 — GPL-3.0-or-later
#include "SessionMachine.h"
#include "EmulationController.h"
#include "CpuClock.h"
#include "HostPacing.h"
#include "SessionSnapshot.h"
#include "SessionCards.h"
#include "SessionCardsCpu.h"
#include "SnapshotIO.h"
#include "MachineSnapshot.h"
#include "DiskIICard.h"
#include "ClockCard.h"
#include "CffaCard.h"
#include "IIcMouse.h"
#include "LeChatMauveCard.h"
#include "Mockingboard.h"
#include "Sc01a.h"
#include "ResourcePaths.h"
#include "ProDOSHardDiskCard.h"
#include "SlinkyCard.h"
#include "SnesMaxCard.h"
#include "SmartPortCard.h"
#include "Cffa3000Card.h"
#include "SmartPort35Unit.h"
#include "SmartPortHdvUnit.h"
#include "SuperSerialCard.h"
#include "FujiNetCard.h"
#include "NetworkBackend.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "CassetteDevice.h"
#include "adtpro/AdtCassetteLine.h"
#include "adtpro/AdtGuestUdpBackend.h"
#include "Logger.h"
#include "MediaAutosave.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

void EmulationController::setFastChipInstalled(const pom2::StateAccess&, bool on)
{
    fastInstalled_.store(on); fastChip_.onReset(0);
    if (on) zipInstalled_.store(false);
    installSocketAccelerator();
}

void EmulationController::setZipChipInstalled(const pom2::StateAccess&, bool on)
{
    zipInstalled_.store(on); zipChip_.onReset(0);
    if (on) fastInstalled_.store(false);
    installSocketAccelerator();
}

bool ClockCard::installSessionIdentity(const std::vector<uint8_t>& bytes)
{
    if (bytes.empty() || bytes[0] > 1 || bytes.size() != 257u + (bytes[0] ? 2048u : 0u)) return false;
    std::copy_n(bytes.data() + 1, rom.size(), rom.begin());
    expansionRomLoaded_ = bytes[0] != 0;
    if (expansionRomLoaded_) std::copy_n(bytes.data() + 257, expansionRom_.size(), expansionRom_.begin());
    romFromDump_ = expansionRomLoaded_; romSource_.clear();
    return true;
}

// The Sound/Speech I's SC-01A ROM travels in its session identity (`03` +
// 512 bytes, docs/session-format.md): the phoneme lengths come from it, and
// without it every phoneme ends one tick after its strobe (Sc01a::advance),
// so a card rebuilt on a computer with no `roms/sc01a.bin` — the browser
// never ships one — answered the guest on another timeline (bug hunt
// 2026-12-22). Defined here, beside the identity, as ClockCard's above.
std::vector<uint8_t> MockingboardCard::sc01aRom() const
{
    std::lock_guard<std::mutex> lk(mtx);
    std::array<uint8_t, pom2::Sc01a::kRomBytes> bytes{};
    if (!sc_ || !sc_->romBytes(bytes)) return {};
    return {bytes.begin(), bytes.end()};
}
bool MockingboardCard::loadSc01aRom(const std::vector<uint8_t>& bytes)
{
    std::lock_guard<std::mutex> lk(mtx);
    return sc_ && sc_->loadBytes(bytes.data(), bytes.size());
}
namespace pom2 {
namespace {
using Card = SessionArchive::Card;
using Blob = std::vector<uint8_t>;
bool coreConfiguration(const SessionArchive& s, Blob& environment, M6502::CpuMode& mode,
                       SystemProfile& profile, std::string& error)
{
    bool known = false, haveCpu = false;
    for (auto p : allProfiles()) if (snapshotMachineId(p) == s.machineId) { profile = p; known = true; break; }
    if (!known) { error = "unknown session machine profile"; return false; }
    SnapshotReader r(s.core.data(), s.core.size());
    if (!r.good() || r.machineId() != s.machineId) { error = "invalid session core identity"; return false; }
    std::string name; uint32_t size;
    while (r.nextSection(name, size)) {
        if (name == "ENV") {
            if (!environment.empty() || size < 8 || size > 65536) { error = "invalid session environment"; return false; }
            environment.resize(size); r.readBytes(environment.data(), size);
        } else if (name == "CPU") {
            if (haveCpu || size < 16 || size > 17) { error = "invalid session CPU configuration"; return false; }
            for (int i = 0; i < 7; ++i) r.readU8();
            const auto cpu = r.readU8();
            if (cpu > 1) { error = "invalid session CPU mode"; return false; }
            mode = cpu ? M6502::CpuMode::CMOS : M6502::CpuMode::NMOS; haveCpu = true;
        }
        r.skipCurrentSection();
    }
    if (!r.good() || environment.empty() || !haveCpu) { error = "session lacks machine configuration"; return false; }
    const auto& cfg = profileConfig(profile);
    if (bool(environment[1] & 1) != cfg.iieMode ||
        bool(environment[1] & 2) != cfg.noPhysicalSlots ||
        bool(environment[2]) != (cfg.videoStandard == VideoStandard::PAL)) {
        error = "session environment disagrees with its machine profile"; return false;
    }
    // The profile switch never puts an NMOS core under a soldered 65C02
    // (resolveCpuModeSetting), so no capture carries one: a file that does
    // would boot the //c / enhanced //e ROM into KIL opcodes and freeze.
    if (cfg.defaultCpu == M6502::CpuMode::CMOS && mode == M6502::CpuMode::NMOS) {
        error = "session CPU mode is NMOS on a 65C02-only machine"; return false;
    }
    return true;
}
std::unique_ptr<SlotPeripheral> makeCard(const SessionArchive::Slot& r, int slot, SystemProfile profile, std::string& error)
{
    const auto& id = r.identity;
    switch (r.kind) {
    case Card::Empty: return {};
    case Card::DiskII: {
        auto card = std::make_unique<DiskIICard>(slot);
        if (card->installSessionIdentity(id)) return card;
        break;
    }
    case Card::Mockingboard: case Card::SoundII: {
        auto variant = r.kind == Card::SoundII ? MockingboardCard::Variant::SoundII
                                               : MockingboardCard::Variant::AC;
        // A MEGA Audio rides kind 2 with identity {2} (its Variant value),
        // followed by its 2 KB panel when one is installed; an A/C or a
        // Sound II otherwise has none. A build older than the MEGA Audio
        // builds an A/C here and then refuses the record on the identity
        // compare ("session card type/firmware differs").
        // A Sound/Speech I is {3}, followed by its 512-byte SC-01A ROM when it
        // ran one, or by 0 when it ran none (2026-12-22); {3} alone, as every
        // session before wrote it, takes the loading computer's
        // roms/sc01a.bin as it always did. A //c's 4c with the held-byte
        // readback is {0, 1}.
        const bool held = id == Blob{0, 1};
        if (held && (r.kind != Card::Mockingboard ||
                     !isIicExpansionConnector(profileConfig(profile), slot))) break;
        const bool speechRom = !held && !id.empty() &&
            id[0] == uint8_t(MockingboardCard::Variant::SoundI) && id.size() == 1 + pom2::Sc01a::kRomBytes;
        const bool noSpeechRom = id == Blob{uint8_t(MockingboardCard::Variant::SoundI), 0};
        if (!held && !id.empty()) {
            const bool panel = id[0] == uint8_t(MockingboardCard::Variant::MegaAudio) &&
                               id.size() == 1 + MockingboardCard::kPanelBytes &&
                               !profileConfig(profile).noPhysicalSlots;
            if (r.kind != Card::Mockingboard || (id.size() != 1 && !panel && !speechRom && !noSpeechRom) ||
                (id[0] != uint8_t(MockingboardCard::Variant::MegaAudio) &&
                 id[0] != uint8_t(MockingboardCard::Variant::SoundI))) break;
            variant = static_cast<MockingboardCard::Variant>(id[0]);
        }
        auto card = std::make_unique<MockingboardCard>(slot, variant);
        if (speechRom) {
            if (!card->loadSc01aRom({id.begin() + 1, id.end()})) break;
        } else if (!held && !noSpeechRom && id.size() > 1 && !card->installPanelRom({id.begin() + 1, id.end()})) break;
        if (variant == MockingboardCard::Variant::SoundI && id.size() == 1)
            card->loadSc01a(pom2::findResource("roms/sc01a.bin"));
        // The //c's internal connector (virtual slot 3) holds the 4c: one
        // 6522, AY-3-8912s. Configuration, derived from the seating, as Slot
        // Config does it (MainWindow_SlotConfig.cpp) — not in the blob.
        if (isIicExpansionConnector(profileConfig(profile), slot))
            card->setMockingboard4c(true);
        if (held) card->setAyChip(Ay3_8910::Chip::HeldCoarse);
        return card;
    }
    case Card::SnesMax: return std::make_unique<SnesMaxCard>(slot);
    case Card::Slinky: {
        auto card = std::make_unique<SlinkyCard>(slot);
        if (card->loadRom(id)) return card;
        break;
    }
    case Card::Clock: {
        auto card = std::make_unique<ClockCard>(slot);
        if (card->installSessionIdentity(id)) return card;
        break;
    }
    case Card::Cffa: {
        auto card = std::make_unique<CffaCard>(slot);
        if (card->installSessionIdentity(id)) return card;
        break;
    }
    case Card::HardDisk: {
        auto card = std::make_unique<ProDOSHardDiskCard>(slot);
        if (card->installSessionFirmware(id)) return card;
        break;
    }
    case Card::IIcMouse: return std::make_unique<IIcMouse>(profile == SystemProfile::AppleIIcPlus ? 7 : 4);
    case Card::ChatMauve: {
        // {variant}, or a Video-7 off white: {variant, its text colour} — the
        // lo-res index its DIP switches select (6, 9 or 12; SessionIIc.cpp).
        const bool video7 = id.size() == 2 && id[0] == uint8_t(LeChatMauveCard::Variant::Video7) &&
                            (id[1] == 6 || id[1] == 9 || id[1] == 12);
        if ((id.size() == 1 && id[0] < LeChatMauveCard::kVariantCount) || video7) {
            auto card = std::make_unique<LeChatMauveCard>(slot, LeChatMauveCard::Variant(id[0]));
            if (video7) card->setVideo7TextColour(id[1]);
            return card;
        }
        break;
    }
    case Card::Serial: {
        // Identity 1: a //c built-in port; 2: the expansion card + firmware.
        const bool expansion = id.size() >= 9 && id[0] == 2 && id[8] <= 1 &&
            id.size() == 9 + (id[8] ? SuperSerialCard::kFirmwareBytes : 0) &&
            !profileConfig(profile).noPhysicalSlots;
        if ((!expansion && (id.size() != 8 || id[0] != 1)) ||
            id[1] > uint8_t(SuperSerialCard::Cable::NullModem) || id[4] > 1 || id[5] > 1 || id[6] > 1 || id[7] > 1) break;
        auto card = std::make_unique<SuperSerialCard>(slot);
        if (expansion && id[8] &&
            !card->loadFirmware(std::vector<uint8_t>(id.begin() + 9, id.end()))) break;
        card->setBuiltInPort(!expansion); card->setCable(SuperSerialCard::Cable(id[1]));
        card->setDipSwitches(id[2], id[3]); card->setPrinterTap(id[4]);
        card->setModemLinesTied(id[5]); card->setIrqDipEnabled(id[6]); card->setRawMode(id[7]);
        return card;
    }
    case Card::SmartPort: {
        // Identity 2 carries the Liron dump the card ran (SessionIIc.cpp).
        // The factory seats it only on a slotted machine and never in
        // SuperDrive mode, so neither does a restore.
        constexpr size_t kBase = 3 + SmartPortCard::kMaxUnits;
        // Identity 3 is the CFFA3000 (POM2's firmware, fixed bays).
        const bool liron = !id.empty() && id[0] == 2;
        const bool cffa3 = !id.empty() && id[0] == 3;
        if ((!liron && (id.size() != kBase || (id[0] != 1 && id[0] != 3))) ||
            (liron && (id.size() != kBase + 4096 || profileConfig(profile).noPhysicalSlots)) ||
            id[2] > 1 || ((liron || cffa3) && id[2])) break;
        std::unique_ptr<SmartPortCard> card;
        if (cffa3) card = std::make_unique<Cffa3000Card>(slot);
        else       card = std::make_unique<SmartPortCard>(slot);
        if (liron && !card->installLironRom(std::vector<uint8_t>(id.begin() + static_cast<std::ptrdiff_t>(kBase), id.end()))) break;
        card->setUnitCount(id[1]); card->setSuperDriveMode(id[2]);
        if (card->unitCount() != id[1]) break;
        // As the factory seats it (SlotCardFactory.cpp): $Cn07 and $CnFF differ.
        if (!cffa3) card->setSmartPortClass(!profileConfig(profile).noPhysicalSlots);
        for (size_t i = 0; i < SmartPortCard::kMaxUnits; ++i) {
            if (id[3 + i] > 2) { error = "invalid session SmartPort unit type"; return {}; }
            if (id[3 + i] == 2) card->setUnit(i, std::make_unique<SmartPortHdvUnit>());
            else if (id[3 + i] == 1) card->setUnit(i, std::make_unique<SmartPort35Unit>());
            else card->setUnit(i, nullptr);
        }
        return card;
    }
    default:
        // Kinds 33-41 and 46, the cards with their own processor: refused on a
        // //c-class machine (SessionCardsCpu.cpp).
        if (isCpuSessionKind(r.kind)) return makeCpuSessionCard(r, slot, profile, error);
        if (uint8_t(r.kind) >= uint8_t(Card::Transwarp)) return makeAdditionalSessionCard(r, slot, error);
        break;
    }
    error = "invalid session card identity in slot " + std::to_string(slot); return {};
}
void wire(EmulationController& c, SlotPeripheral* card, int slot)
{
    if (auto* d = dynamic_cast<DiskIICard*>(card)) {
        d->setCpu(&c.cpu()); d->setFloppySound(&c.floppySound525());
        if (slot == 6) d->setIWM(&c.iwm());
    }
    if (auto* mb = dynamic_cast<MockingboardCard*>(card)) {
        mb->setCpu(&c.cpu()); mb->setSampleRate(c.audio().getActualSampleRate());
    }
    if (auto* rgb = dynamic_cast<LeChatMauveCard*>(card)) rgb->setMemory(&c.memory());
    if (auto* port = dynamic_cast<SmartPortCard*>(card)) port->setFloppySound(&c.floppySound35());
    wireAdditionalSessionCard(c, card);
    wireCpuSessionCard(c, card);
}

// A card whose host worker a session load joins itself, with no lock held
// (stopOutgoingHostWorkers): an SSC's listener / VSDrive host, a FujiNet link.
bool hostWorkerCard(SlotPeripheral* card)
{
    return dynamic_cast<SuperSerialCard*>(card) || dynamic_cast<FujiNetCard*>(card);
}
// A drive of the RUNNING machine in the middle of a write does not hold the
// load back: the write ends with it, as at any change of disk (the new
// machine's cards and disks replace the drive; DiskIICard_Cycles.cpp has the
// model). What can still hold it back is the rule for every outgoing disk:
// unsaved changes must reach the file first. The timed autosave keeps a disk
// being written until the write ends (DiskIICard::writeSessionOpen, the
// autosave's DriveAutosave), so the load saves it itself, first, as the load
// will leave it (saveDisksBeingWritten below). Refused only when that save
// does not hold any more by the time the load runs — the program went on
// writing, the machine running — and then say THAT, not "unsaved changes":
// the write ends in a moment, or the machine can be stopped (or reset: a
// RESET drops Q7, and a program that died inside its write never finishes
// it). An empty or protected drive, a session's own copy, a disk already
// saved: nothing to wait for. Asked of the live slot bus only, never inside
// the card's prepareSessionState: the rebuild restores the session onto its
// cards twice, and the second pass would find the SAVED write — a session
// taken mid-sector.
bool diskWriteFinished(SlotPeripheral* card, int slot, std::string& error)
{
    if (auto* disk = dynamic_cast<DiskIICard*>(card))
        for (int d = 0; d < 2; ++d)
            if (disk->writeSessionOpen(d) && disk->owesWriteBack(d)) {
                error = "drive " + std::to_string(d + 1) + " of the Disk II in slot " + std::to_string(slot) +
                        " is being written to, and its disk has changes its file does not hold (written"
                        " after the save made for the load, or not savable); let the write end (or stop"
                        " the machine, or press RESET), then load again";
                return false;
            }
    return true;
}
// Before a load, the disk of every drive being written to that has unsaved
// changes is saved as the load will leave it: every sector the program
// finished, and the one it is in the middle of as it was before the write
// (DiskIICard::captureWriteForLoad). The two-phase path: the capture under
// the lock, the file written with none held. A save that fails refuses the
// load with its reason, the running machine as it was (the live tracks never
// left the write). `saved` lists what landed, for noteDisksSaved, which runs
// under the lock the load checks in: the card lets the drive go only while
// nothing has been written since.
struct SavedDiskWrite {
    int slot = 0, drive = 0;
    DiskIICard* card = nullptr;
    DiskIICard::LoadSaveStamp stamp;
    uint64_t lineage = 0;     ///< the mount the capture came from
    std::string divertedTo;   ///< the `.guest-…` sibling it went to, if the file had changed
};
// A save that went to a sibling, as every other commit path does it: the
// mount saves there from now on (its settings key follows the diversion
// epoch), and the user is told. Under the lock, on the card it came from.
void noteDiskDiversion(const StateAccess& state, const SavedDiskWrite& s)
{
    if (s.divertedTo.empty() || state.memory().slotBus().peripheral(s.slot) != s.card) return;
    s.card->driveImage(s.drive).noteDiversionFor(s.lineage, s.divertedTo);
    pom2::log().warn("Session", "drive " + std::to_string(s.drive + 1) + " of the Disk II in slot " +
                     std::to_string(s.slot) + ", saved before the load: " + describeDiversion(s.divertedTo));
}
bool saveDisksBeingWritten(EmulationController& c, std::vector<SavedDiskWrite>& saved, std::string& error)
{
    struct Job { SavedDiskWrite at; DiskImage::PendingWriteBack pending; };
    std::vector<Job> jobs;
    const auto name = [](int slot, int drive) {
        return "drive " + std::to_string(drive + 1) + " of the Disk II in slot " + std::to_string(slot);
    };
    {
        auto state = c.lockState();
        for (int i = 1; i <= 7; ++i) {
            auto* disk = dynamic_cast<DiskIICard*>(state.memory().slotBus().peripheral(i));
            for (int d = 0; disk && d < 2; ++d) {
                Job job;
                job.at.slot = i; job.at.drive = d; job.at.card = disk;
                std::string why;
                if (!disk->captureWriteForLoad(d, job.pending, job.at.stamp, why)) {
                    error = name(i, d) + " is being written to, and its disk could not be saved before the load: " + why;
                    return false;
                }
                job.at.lineage = job.pending.lineage;
                if (job.pending.valid) jobs.push_back(std::move(job));
            }
        }
    }
    for (auto& job : jobs) {
        std::string why;
        if (!DiskImage::commitWriteBack(std::move(job.pending), why, &job.at.divertedTo)) {
            error = name(job.at.slot, job.at.drive) +
                    " is being written to, and its disk could not be saved before the load: " + why;
            // The saves that did land, to a sibling, are noted all the same.
            auto state = c.lockState();
            for (const auto& done : saved) noteDiskDiversion(state, done);
            return false;
        }
        saved.push_back(job.at);
    }
    return true;
}
void noteDisksSaved(const StateAccess& state, const std::vector<SavedDiskWrite>& saved)
{
    for (const auto& s : saved) {
        noteDiskDiversion(state, s);
        if (state.memory().slotBus().peripheral(s.slot) == s.card) s.card->noteWriteSavedForLoad(s.drive, s.stamp);
    }
}
// `workersToStop`: the pre-check before stopOutgoingHostWorkers — those
// cards' workers are about to be joined, so they do not refuse yet.
bool outgoingSafe(EmulationController& c, std::string& error, bool workersToStop = false)
{
    if (!c.cassette().sessionReplaceable()) {
        error = "eject/clear the outgoing cassette before replacing the machine"; return false;
    }
    for (int i = 0; i < 3; ++i)
        if (c.sony35(i).isEjectPending() || !c.disk35(i).sessionReplaceable()) {
            error = "outgoing 3.5-inch medium has unsaved changes or pending writes"; return false;
        }
    // Slot 0 FIRST, and from here rather than from restoreSession: the //e
    // auxiliary slot can hold a card, `SlotBus::clear()` empties slot 0 along
    // with the rest, and restoreSession's own slot-0 guard runs AFTER that
    // clear — so it found an empty slot, passed, and the card was destroyed
    // without a word. docs/session-format.md: "No unsupported device is
    // silently omitted". The Premium SoftCard //e is a session card since
    // 2026-11-29 (kind 37): it is replaced like any card, and anything else
    // there is still refused by name.
    if (auto* aux = c.memory().slotBus().peripheral(0); aux && !isAuxSlotSessionCard(aux)) {
        error = slotZeroRefusal(aux); return false;
    }
    for (int i = 1; i <= 7; ++i) if (auto* card = c.memory().slotBus().peripheral(i)) {
        // A live network worker cannot be joined while holding stateMutex:
        // stopOutgoingHostWorkers joined it before this lock was taken. (Queued
        // bytes no longer matter: nothing on a card that is going is saved.)
        if (auto* serial = dynamic_cast<SuperSerialCard*>(card)) {
            if (!workersToStop && (serial->isListening() || serial->clientConnected() || serial->vsDriveActive())) {
                error = "stop the outgoing serial transport first"; return false;
            }
        }
        if (!diskWriteFinished(card, i, error)) return false;   // before the generic "busy"
        if (!card->sessionReplacementReady() && !(workersToStop && hostWorkerCard(card))) {
            error = "outgoing card is busy or requires removal before session replacement: " + std::string(card->name()); return false;
        }
        auto* disk = dynamic_cast<DiskIICard*>(card);
        // A Disk II's drives answer below, a disk saved for the load included
        // (DiskIICard::owesWriteBack); their persistence says the same.
        if (!disk) for (auto* medium : card->autosavedMedia()) if (medium) {
            const auto p = medium->persistence();
            if (p.state == "saving" || (p.pending && p.state != "session")) {
                error = "outgoing medium has unsaved changes or pending writes"; return false;
            }
        }
        for (auto* b : card->blockBackings()) if (b && !b->sessionReplaceable()) {
            error = "outgoing block medium has unsaved changes or pending writes"; return false;
        }
        if (disk)
            for (int d = 0; d < 2; ++d) if (disk->owesWriteBack(d)) {
                error = "outgoing floppy has unsaved changes or pending writes"; return false;
            }
        if (auto* port = dynamic_cast<SmartPortCard*>(card))
            for (size_t d = 0; d < SmartPortCard::kMaxUnits; ++d)
                if (auto* u = dynamic_cast<SmartPort35Unit*>(port->unit(d)))
                    if (!u->image().sessionReplaceable()) {
                        error = "outgoing SmartPort floppy has unsaved changes"; return false;
                    }
    }
    return true;
}
// Joins the outgoing machine's host workers on this (the owner) thread, with
// no lock held — the shape of Slot Config's rebuild (MainWindow::
// stopSlotNetworkWorkers) and of the FujiNet panel's Stop: a join under
// stateMutex would freeze the CPU worker and the window for its duration.
// Only called once everything else the replacement checks has passed.
// Returns what it stopped, so a load the final check still refuses can give
// the machine back as it found it (restartOutgoingHostWorkers).
struct StoppedHostWorker {
    int      slot = 0;
    bool     fujinet = false;   ///< else an SSC transport (TCP listener / VSDrive host)
    uint16_t port = 0;          ///< the SSC listener's port
};
std::vector<StoppedHostWorker> stopOutgoingHostWorkers(EmulationController& c)
{
    std::vector<StoppedHostWorker> stopped;
    for (int i = 1; i <= 7; ++i) {
        auto* card = c.memory().slotBus().peripheral(i);   // owner thread: topology read
        if (auto* serial = dynamic_cast<SuperSerialCard*>(card)) {
            if (serial->isListening()) stopped.push_back({i, false, serial->getPort()});
            serial->stopListening();
        }
        if (auto* fujinet = dynamic_cast<FujiNetCard*>(card)) {
            if (fujinet->transportLink().isRunning()) stopped.push_back({i, true, 0});
            fujinet->transportLink().stop();
        }
        // The ADTPro server on an Ethernet card (AdtGuestUdpBackend, the
        // card's backend): closed here, with no lock held — it commits its
        // volumes and gives up its claims — so that the card's destruction
        // under the lock finds nothing left to write. Not restarted on a
        // refusal: Tools > ADTPro Server shows it stopped (its owner,
        // MainWindow_AdtPro.cpp, puts the card's transport back).
        NetworkBackend* net = nullptr;
        if (auto* u1 = dynamic_cast<UthernetCard*>(card)) net = u1->backend();
        else if (auto* u2 = dynamic_cast<UthernetIICard*>(card)) net = u2->backend();
        if (auto* adt = dynamic_cast<AdtGuestUdpBackend*>(net)) adt->close();
    }
    // The same server on the cassette jacks (AdtCassetteLine, owned by
    // MainWindow): out of the deck under a brief lock, then closed with the
    // lock released. Its owner destroys it once it sees it unplugged.
    if (auto* line = dynamic_cast<AdtCassetteLine*>(c.cassette().line())) {
        { auto st = c.lockState(); c.cassette().setLine(nullptr); }
        line->close();
    }
    return stopped;
}
// The refusal path of the above: the cards are still the running machine's
// (nothing was replaced), so each worker stopped is started again — on the
// owner thread with no lock held, as it was stopped. A peer that was
// connected has to reconnect; a worker that cannot come back (its port taken
// meanwhile) is named in the refusal.
void restartOutgoingHostWorkers(EmulationController& c, const std::vector<StoppedHostWorker>& stopped,
                                std::string& error)
{
    for (const auto& w : stopped) {
        auto* card = c.memory().slotBus().peripheral(w.slot);
        std::string why;
        bool ok = false;
        if (w.fujinet) {
            if (auto* fujinet = dynamic_cast<FujiNetCard*>(card)) ok = fujinet->transportLink().start(why);
        } else if (auto* serial = dynamic_cast<SuperSerialCard*>(card)) {
            ok = serial->startListening(w.port);
        }
        if (!ok)
            error += std::string("; the ") + (w.fujinet ? "FujiNet link" : "serial transport") +
                     " in slot " + std::to_string(w.slot) + " could not be restarted" +
                     (why.empty() ? std::string() : ": " + why);
    }
}
// The host pointer is not machine state: a session carries none of it. A
// mouse the load built has its host counters at 0 while the GUI's and the
// AI server's run on, so their next update would land as one jump of up to
// 128 units on a guest whose mouse is ON. Every mouse takes the counters the
// host last routed as its baseline — no motion — and the button as the host
// holds it now (SlotPeripheral::seedHostMouse).
void seedHostMice(EmulationController& c)
{
    (void)c.seedHostMiceLocked(c.lastHostMouseLocked());
}
// The clock every card record is counted in: the accelerator multiplier the
// saved machine's cards last ran at (the BUSCLOCK section). A machine taking a
// session — rebuilt or the running one — goes on it once its core is
// restored and before any card takes its record (SessionClock): it used to
// start on the stock clock, or on whatever the running machine's accelerator
// was doing, so a card that rescales a remainder to its clock (the Porte
// Parole) or checks one against it (the Workstation Card) lost the record's
// exactness or refused it (session_catalog's accelerated passes,
// 2026-11-30). Only the accelerator comes from the session: the speed menu,
// slow motion and MAX are the host's pacing and stay as the user has them —
// machineClockHzAt/applyAcceleratorClock combine the two as every chunk does.
SessionClock sessionClockFor(EmulationController& target, double multiplier)
{
    SessionClock clock;
    clock.machineHz = target.machineClockHzAt(multiplier);
    clock.apply = [&target, multiplier] {
        // The machine already stands elsewhere in time (its core is in): a
        // recording or a playback ends here, as noteTimeJump — which the load
        // calls after — would end it. Before the clock moves: a playback pins
        // the clock to its recording's (applyAcceleratorClock does nothing
        // while one plays), and a recording would log this clock change at a
        // cycle that may lie before its last entry.
        target.endInputJournalLocked("the machine jumped in time (a rewind, a snapshot, a session)",
                                     /*machineAlreadyChanged=*/true);
        target.applyAcceleratorClock(multiplier);
    };
    return clock;
}
}

void wireSessionCard(EmulationController& c, SlotPeripheral* card, int slot)
{
    wire(c, card, slot);
}

namespace {
// A session rebuild builds the machine its file names, and nothing else
// checked that the slot plan is one the profile can hold: the identity check
// in restoreSession compares the candidate with the record it was built from.
// So a crafted file put a //c IOU mouse in a //e, a Phasor in a //c's modem
// port or a Videoterm in a //e (bug hunt 2026-12-22). These are the rules
// SlotConfigurationCoordinator::resolve applies to a saved plan (the profile's
// built-ins, the //c's two connectors, slots::profileConflict) — restated
// here because that class lives in the frontend layer, above this one; keep
// the two in step. An EMPTY slot is always accepted: a session never names a
// card the machine lacks, and tests build bare machines. The single-instance
// policy is not a rule of the machine (two Phasors fit any //e) and is left out.
bool slotPlanFits(const SessionArchive& session, SystemProfile profile, std::string& error)
{
    const auto& cfg = profileConfig(profile);
    for (int slot = 1; slot <= 7; ++slot) {
        const auto& r = session.slots[std::size_t(slot)];
        if (r.kind == Card::Empty) continue;
        const auto& id = r.identity;
        const auto& builtIn = cfg.builtInSlots[std::size_t(slot)];
        const std::string forced = builtIn ? builtIn->cardKey : std::string();
        bool fits = true;
        if (cfg.noPhysicalSlots) {
            if (forced == "ssc") fits = r.kind == Card::Serial;
            else if (forced == "iicmouse") fits = r.kind == Card::IIcMouse;
            // The factory's built-in SmartPort, never in SuperDrive mode
            // (whose key `superdrive` resolve() would replace).
            else if (forced == "smartport35")
                fits = r.kind == Card::SmartPort && id.size() > 2 && id[0] == 1 && id[2] == 0;
            else if (forced == "diskii") fits = r.kind == Card::DiskII;
            else if (forced == "chatmauve" || slot == 7) fits = r.kind == Card::ChatMauve;
            // The internal connector: the Mockingboard 4c (an A/C, the
            // held-byte readback its one option), or nothing.
            else if (slot == 3) fits = r.kind == Card::Mockingboard && (id.empty() || id == Blob{0, 1});
            else fits = false;
        } else if (forced.empty()) {
            fits = r.kind != Card::IIcMouse && r.kind != Card::SonyMedia &&
                   !(r.kind == Card::Serial && !id.empty() && id[0] == 1) &&   // a //c port
                   !(r.kind == Card::Videoterm && cfg.iieMode) &&
                   !(r.kind == Card::VidHD && !cfg.iieMode) &&
                   !(r.kind == Card::SmartPort && id.size() > 2 && id[2] != 0 &&
                     !superDriveFitsProfile(profile));
        }
        if (!fits) {
            error = "session slot " + std::to_string(slot) + " holds a card " +
                    std::string(cfg.displayName) + " cannot carry there";
            return false;
        }
    }
    return true;
}
bool rebuildFromSession(EmulationController& c, const SessionArchive& session, double multiplier,
                        std::string& error, const SessionMachineHooks& hooks);
}

bool reconstructSession(EmulationController& c, const SessionArchive& session,
                        std::string& error, const SessionMachineHooks& hooks)
{
    if (session.version < 7 && !session.cassette.empty()) {
        error = "cassette sessions require format version 7"; return false;
    }
    if (!c.cassette().loadSessionState(session.cassette, error, false)) return false;
    const double multiplier = sessionClockMultiplier(session);
    std::vector<SavedDiskWrite> saved;
    if (!saveDisksBeingWritten(c, saved, error)) return false;
    std::string inPlace;   // why the running machine could not take it
    {
        auto state = c.lockState();
        noteDisksSaved(state, saved);
        // Neither way can take a session while a drive being written to
        // holds unsaved changes: the rebuild's outgoingSafe refuses it too,
        // so say it once, here.
        for (int i = 1; i <= 7; ++i)
            if (!diskWriteFinished(state.memory().slotBus().peripheral(i), i, error)) return false;
        if (!c.cassette().sessionReplaceable()) {
            inPlace = "eject/clear the outgoing cassette before replacing the machine";
        } else if (restoreSession(session, state.cpu(), state.memory(), c.machineId(), inPlace,
                                  sessionClockFor(c, multiplier))) {
            seedHostMice(c);
            c.noteTimeJump(); c.rewind().clear();
            c.noteSessionLoadPath(true);
            return c.cassette().loadSessionState(session.cassette, error);
        }
    }
    if (rebuildFromSession(c, session, multiplier, error, hooks)) return true;
    // Both ways refused: say both, the in-place one first, when the session
    // is this machine's (otherwise the in-place refusal only says so).
    if (session.machineId == c.machineId() && !inPlace.empty() && inPlace != error)
        error = "it could not load in place (" + inPlace + "), nor by rebuilding the machine (" + error + ")";
    return false;
}

namespace {
// The load that replaces the running machine with one built from the session.
bool rebuildFromSession(EmulationController& c, const SessionArchive& session, double multiplier,
                        std::string& error, const SessionMachineHooks& hooks)
{
    Blob env;
    M6502::CpuMode mode = M6502::CpuMode::NMOS;   // set by coreConfiguration; GCC -O2 cannot see it
    SystemProfile profile;
    if (!coreConfiguration(session, env, mode, profile, error)) return false;
    if (!slotPlanFits(session, profile, error)) return false;
    const auto& config = session.configuration;
    if (((config.size() != 4 || config[0] != 1) &&
         (session.version < 7 || config.size() != 6 || config[0] != 2 ||
          !((config[4] == 1 && config[5] <= 1) || (config[4] == 2 && config[5] <= FastChip::kSpeedMax)))) || config[1] > 1 || config[2] > 1 ||
        (config[1] && config[3] != 255 && (config[3] < 1 || config[3] > 7)) || (!config[1] && (config[2] || config[3]))) {
        error = "invalid session clock configuration"; return false;
    }
    auto candidate = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    const int liveBase = c.getBaseCyclesPerFrame();
    const int liveFrame = pom2VideoTiming(c.getVideoStandard()).cyclesPerFrame;
    auto configure = [&](EmulationController& target, const StateAccess& state) {
        if (!target.memory().installSessionEnvironment(env, error)) return false;
        target.cpu().setCpuMode(mode);
        if (target.memory().isIIcPlus()) {
            // The //c Plus's accelerator is part of the machine, not the
            // user's socket Zip Chip option — restoring one must not switch that
            // option on (it would follow the user back to a //e profile).
            target.installSocketAccelerator();
        } else {
            const bool zip = config.size() == 6 && config[4] == 1;
            const bool fast = config.size() == 6 && config[4] == 2;
            target.setZipChipInstalled(state, zip);
            if (zip) target.zipChip().setBootFast(config[5]);
            target.setFastChipInstalled(state, fast);
            if (fast) target.fastChip().setPowerOnSpeed(config[5]);
        }
        target.memory().setNoSlotClock(config[1] ? &target.noSlotClock() : nullptr);
        target.noSlotClock().setEnabled(config[2]); target.noSlotClock().setSlot(config[3]);
        // A session rebuild keeps the user's host pacing across PAL and NTSC.
        target.setCyclesPerFrame(rescalePacingBudget(
            liveBase, liveFrame, profileConfig(profile).defaultCyclesPerFrame,
            POM2_MAX_CYCLES_PER_FRAME));
        target.setVideoStandard(profileConfig(profile).videoStandard);
        target.setMachineId(session.machineId);
        if (target.memory().isIIcClass()) {
            if (session.slots[0].identity.size() != 3 || session.slots[0].identity[0] != 1) {
                error = "invalid session Sony drive topology"; return false;
            }
            if (session.slots[0].identity[2] && !session.slots[0].identity[1]) {
                error = "invalid session Sony drive chain"; return false;
            }
            for (int i = 1; i < 3; ++i) {
                if (session.slots[0].identity[i] > 1) { error = "invalid session external drive topology"; return false; }
                target.connectExternalSony35(i, session.slots[0].identity[i] != 0);
            }
        }
        return true;
    };
    { auto state = candidate->lockState(); if (!configure(*candidate, state)) return false; }
    for (int i = 1; i <= 7; ++i) {
        auto card = makeCard(session.slots[i], i, profile, error);
        if (!card && session.slots[i].kind != Card::Empty) return false;
        wire(*candidate, card.get(), i);
        candidate->memory().slotBus().plug(i, std::move(card));
    }
    // The //e auxiliary slot (SlotBus slot 0; on a //c-class machine slot 0
    // is the on-board Sony record): the Premium SoftCard //e, wired before
    // the plug — its onPlug seats it on this machine's aux RAM.
    if (!profileConfig(profile).noPhysicalSlots) {
        auto aux = makeAuxSlotSessionCard(session.slots[0], profile, error);
        if (!aux && session.slots[0].kind != Card::Empty) return false;
        if (aux) {
            wire(*candidate, aux.get(), 0);
            candidate->memory().slotBus().plug(0, std::move(aux));
        }
    }
    candidate->setVideoStandard(profileConfig(profile).videoStandard);
    if (!restoreSession(session, candidate->cpu(), candidate->memory(), session.machineId, error,
                        sessionClockFor(*candidate, multiplier))) return false;
    // The entire incoming machine is now proven, without touching the running
    // controller. The outgoing cards' host workers (an SSC listener, a FujiNet
    // link) are joined with no lock held — only once everything else the
    // final check refuses has passed — then the final check and the
    // replacement are serialised.
    {
        auto pre = c.lockState();
        if (!outgoingSafe(c, error, /*workersToStop=*/true)) return false;
    }
    const std::vector<StoppedHostWorker> stopped = stopOutgoingHostWorkers(c);
    auto state = c.lockState();
    if (!outgoingSafe(c, error)) {
        // Refused after the workers went down (something changed between the
        // two checks): the load gives the machine back as it was found, links
        // included. Restarted with the lock released, as they were stopped.
        { StateAccess release = std::move(state); }
        restartOutgoingHostWorkers(c, stopped, error);
        return false;
    }
    if (hooks.detach) hooks.detach(state);
    // A write in progress ends with the machine (diskWriteFinished): the
    // teardown below then has nothing of it to fold into a saved disk.
    for (int i = 1; i <= 7; ++i)
        if (auto* disk = dynamic_cast<DiskIICard*>(c.memory().slotBus().peripheral(i)))
            disk->endWritesForReplacement();
    c.iwm().setFloppy(nullptr, 0); c.iwm().reset();
    c.externalSmartPort().reset();
    c.floppySound525().reset(); c.floppySound35().reset();
    c.memory().slotBus().clear();
    for (int i = 0; i < 3; ++i) { c.disk35(i).eject(); c.sony35(i).reset(/*newMechanism=*/true); }
    // From here the outgoing machine is gone. Everything below was proven on
    // the candidate — but it runs AGAIN on the live controller, allocations
    // included (the media copies, while the candidate's are still alive: on a
    // 32-bit browser heap a bad_alloc is realistic). A refusal or a throw
    // used to leave the new cards on the old core, detached and never
    // published — the "half replaced" class `session_machine` documents for
    // one cause. There is no going back to the machine that was, so the way
    // out is forward: the new configuration is cold-booted and published,
    // and the load reports the failure (bug hunt 2026-12-03).
    const auto replace = [&]() -> bool {
        if (!configure(c, state)) return false; // identical, previously validated bytes
        for (int i = 1; i <= 7; ++i) {
            auto card = candidate->memory().slotBus().unplug(i);
            wire(c, card.get(), i);
            c.memory().slotBus().plug(i, std::move(card));
        }
        if (auto aux = candidate->memory().slotBus().unplug(0)) {
            wire(c, aux.get(), 0);
            c.memory().slotBus().plug(0, std::move(aux));
        }
        c.setVideoStandard(profileConfig(profile).videoStandard);
        if (!restoreSession(session, state.cpu(), state.memory(), session.machineId, error,
                            sessionClockFor(c, multiplier))) return false;
        seedHostMice(c);
        c.noteTimeJump(); c.rewind().clear();
        c.noteSessionLoadPath(false);
        return c.cassette().loadSessionState(session.cassette, error);
    };
    bool replaced = false;
    try {
        replaced = replace();
    } catch (const std::exception& e) {
        error = std::string("the session could not be installed: ") + e.what();
    } catch (...) {
        error = "the session could not be installed";
    }
    if (!replaced) {
        c.coldBootHeld(state);
        c.noteTimeJump();
        c.noteSessionLoadPath(false);
        error += " (the machine it was replacing is gone: the session's "
                 "configuration was started from a cold boot instead)";
        pom2::log().error("Session", error);
    }
    if (hooks.publish) hooks.publish(state, profile);
    return replaced;
}
}
}
