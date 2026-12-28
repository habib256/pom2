// POM2 — GPL-3.0-or-later
#include "SessionCards.h"
#include "EmulationController.h"
#include "TranswarpCard.h"
#include "PhasorCard.h"
#include "EchoPlusCard.h"
#include "EchoPlusTMS5220Card.h"
#include "SamCard.h"
#include "AlfMusicCard.h"
#include "MountainMusicSystem.h"
#include "PorteParoleCard.h"
#include "FourPlayCard.h"
#include "PassportMidiCard.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "GrapplerCard.h"
#include "GrapplerClassicCard.h"
#include "AppleParallelCard.h"
#include "PrinterCard.h"
#include "VidHDCard.h"
#include "SaturnCard.h"
#include "VidexVideotermCard.h"
#include "VidexUltratermCard.h"
#include "EzColorCard.h"
#include "CpuClock.h"
#include "Via6522.h"
#include <algorithm>
#include <cstring>
namespace pom2 {
namespace {
using Card = SessionArchive::Card;
uint32_t word(const std::vector<uint8_t>& b, size_t offset) {
    uint32_t value = 0; for (int i = 0; i < 4; ++i) value |= uint32_t(b[offset + i]) << (8 * i); return value;
}
// Identity = a version byte, the card's configuration, then its firmware
// verbatim, so a restore needs none of roms/ (as Disk II, Slinky, TransWarp).
template <typename Rom>
void appendRom(std::vector<uint8_t>& out, const Rom& rom) { out.insert(out.end(), rom.begin(), rom.end()); }
std::vector<uint8_t> tail(const std::vector<uint8_t>& id, size_t from) {
    return std::vector<uint8_t>(id.begin() + static_cast<std::ptrdiff_t>(from), id.end());
}
// The parallel cards' rewind blobs end with the byte their printer holds
// (flag, value). A session never carries one held (captureAdditional...), so
// the flag must read 0 — loading a 1 would hand the byte to the printer at
// once (CentronicsPrinter::restorePending), host output from a validator.
bool parallelStateShape(const SessionArchive::Slot& r, std::string& error) {
    size_t size = 0, heldFlag = 0;
    if (r.kind == Card::GrapplerPlus)         { size = 8;  heldFlag = 6; }
    else if (r.kind == Card::GrapplerClassic) { size = 9;  heldFlag = 7; }
    else if (r.kind == Card::AppleParallel)   { size = 11; heldFlag = 9; }
    else return true;
    if (r.state.size() == size && r.state[heldFlag] == 0) return true;
    error = "invalid session parallel printer card state"; return false;
}
}
bool describeAdditionalSessionCard(SlotPeripheral* card, SessionArchive::Slot& r)
{
    if (describeNetSessionCard(card, r)) return true;   // 42-44, SessionCardsNet.cpp
    if (auto* tw = dynamic_cast<TranswarpCard*>(card)) {
        r.kind = Card::Transwarp; r.identity = tw->sessionRom();
    } else if (dynamic_cast<PhasorCard*>(card)) r.kind = Card::Phasor;
    else if (dynamic_cast<EchoPlusCard*>(card)) r.kind = Card::EchoPlus;
    else if (auto* sam = dynamic_cast<SamCard*>(card)) {
        // The original S.A.M. has no identity; the MEGA Audio's four-DAC one
        // is {1}, its Variant value (as the MEGA Audio's Mockingboard rides
        // kind 2 with {2}), followed by the 2 KB panel dump when one is
        // installed. A build older than it refuses {1} below.
        r.kind = Card::Sam;
        if (sam->getVariant() == SamCard::Variant::MegaAudio)
            r.identity = {uint8_t(SamCard::Variant::MegaAudio)};
        if (sam->takesC800())
            r.identity.insert(r.identity.end(), sam->panelRom().begin(), sam->panelRom().end());
    }
    else if (auto* alf = dynamic_cast<AlfMusicCard*>(card)) {
        r.kind = Card::Alf;
        r.identity = alf->panelRom();
    }
    else if (dynamic_cast<MusicSystemCard1*>(card)) r.kind = Card::MusicSystem1;
    else if (dynamic_cast<MusicSystemCard2*>(card)) r.kind = Card::MusicSystem2;
    else if (dynamic_cast<FourPlayCard*>(card)) r.kind = Card::FourPlay;
    else if (dynamic_cast<EchoPlusTMS5220Card*>(card)) r.kind = Card::EchoTms;
    else if (dynamic_cast<PorteParoleCard*>(card)) r.kind = Card::PorteParole;
    else if (dynamic_cast<PassportMidiCard*>(card)) r.kind = Card::PassportMidi;
    // Cards with no firmware never reach a slot through the factory (the
    // mice and the 1981 cards are ROM-gated); one built by hand without it
    // is refused as unsupported rather than restored as a working card.
    else if (auto* aw = dynamic_cast<MouseCardAppleWin*>(card)) {
        if (!aw->isReady()) return false;
        r.kind = Card::MouseAppleWin; r.identity = {1, uint8_t(aw->iicHost())};
        appendRom(r.identity, aw->rom());
    } else if (auto* mcu = dynamic_cast<MouseCard*>(card)) {
        if (!mcu->isReady()) return false;
        r.kind = Card::MouseMcu; r.identity = {1};
        appendRom(r.identity, mcu->slotRomImage()); appendRom(r.identity, mcu->mcuRomImage());
    } else if (auto* gp = dynamic_cast<GrapplerCard*>(card)) {
        // The S1 DIPs are jumpers, like the serial ports' (configuration):
        // the printer-type bits read back at $C0n0 bits 6-4.
        r.kind = Card::GrapplerPlus;
        r.identity = {1, uint8_t(gp->isRomLoaded()), uint8_t(gp->printerType()), uint8_t(gp->msbSoftwareControl())};
        if (gp->isRomLoaded()) appendRom(r.identity, gp->rom());
    } else if (auto* g1 = dynamic_cast<GrapplerClassicCard*>(card)) {
        if (!g1->romLoaded()) return false;
        r.kind = Card::GrapplerClassic; r.identity = {1};
        appendRom(r.identity, g1->rom());
    } else if (auto* pic = dynamic_cast<AppleParallelCard*>(card)) {
        if (!pic->promLoaded()) return false;
        r.kind = Card::AppleParallel; r.identity = {1, uint8_t(pic->parallelPrinterFirmware())};
        appendRom(r.identity, pic->prom());
    }
    // 27-32: the rewind blob is the whole bus state; the identity is the
    // firmware (the Videx cards, ROM-gated: one without it never plugs) or a
    // jumper (E-Z Color's JP2).
    else if (dynamic_cast<PrinterCard*>(card)) r.kind = Card::Printer;
    else if (dynamic_cast<VidHDCard*>(card)) r.kind = Card::VidHD;
    else if (dynamic_cast<SaturnCard*>(card)) r.kind = Card::Saturn;
    else if (auto* vt = dynamic_cast<VidexVideotermCard*>(card)) {
        if (!vt->firmwareLoaded()) return false;
        r.kind = Card::Videoterm; vt->appendSessionIdentity(r.identity);
    } else if (auto* ut = dynamic_cast<VidexUltratermCard*>(card)) {
        r.kind = Card::UltraTerm; ut->appendSessionIdentity(r.identity);
    } else if (auto* ez = dynamic_cast<EzColorCard*>(card)) {
        r.kind = Card::EzColor; r.identity = {1, uint8_t(ez->interruptWiring())};
    }
    else return false;
    return true;
}
std::unique_ptr<SlotPeripheral> makeAdditionalSessionCard(const SessionArchive::Slot& r, int slot, std::string& error)
{
    if (isNetSessionKind(r.kind)) return makeNetSessionCard(r, slot, error);
    switch (r.kind) {
    case Card::Transwarp: {
        auto card = std::make_unique<TranswarpCard>(slot);
        if (r.identity.empty() || card->setRom(r.identity)) return card;
        break;
    }
    case Card::Phasor: if (r.identity.empty()) return std::make_unique<PhasorCard>(slot); break;
    case Card::EchoPlus: if (r.identity.empty()) return std::make_unique<EchoPlusCard>(slot); break;
    case Card::Sam:
        if (r.identity.empty()) return std::make_unique<SamCard>(slot);
        if (r.identity[0] == uint8_t(SamCard::Variant::MegaAudio)) {
            auto sam = std::make_unique<SamCard>(slot, SamCard::Variant::MegaAudio);
            if (r.identity.size() == 1 || sam->installPanelRom({r.identity.begin() + 1, r.identity.end()}))
                return sam;
        }
        break;
    case Card::Alf: {
        auto alf = std::make_unique<AlfMusicCard>(slot);
        if (r.identity.empty() || alf->installPanelRom(r.identity)) return alf;
        break;
    }
    case Card::MusicSystem1: if (r.identity.empty()) return std::make_unique<MusicSystemCard1>(); break;
    case Card::MusicSystem2: if (r.identity.empty()) return std::make_unique<MusicSystemCard2>(); break;
    case Card::FourPlay: if (r.identity.empty()) return std::make_unique<FourPlayCard>(slot); break;
    case Card::EchoTms: if (r.identity.empty()) return std::make_unique<EchoPlusTMS5220Card>(slot); break;
    case Card::PorteParole: if (r.identity.empty()) return std::make_unique<PorteParoleCard>(slot); break;
    case Card::PassportMidi: if (r.identity.empty()) return std::make_unique<PassportMidiCard>(slot); break;
    case Card::MouseAppleWin: {
        const auto& id = r.identity;
        if (id.size() != 2 + 0x800 || id[0] != 1 || id[1] > 1) break;
        auto card = std::make_unique<MouseCardAppleWin>(slot);
        if (!card->installRom(id.data() + 2, 0x800)) break;
        // Its VBL period follows the machine's beam: wireAdditionalSessionCard.
        card->setIicHost(id[1] != 0);
        return card;
    }
    case Card::MouseMcu: {
        const auto& id = r.identity;
        if (id.size() != 1 + 2 * 0x800 || id[0] != 1) break;
        auto card = std::make_unique<MouseCard>(slot);
        if (card->installRoms(id.data() + 1, 0x800, id.data() + 1 + 0x800, 0x800)) return card;
        break;
    }
    case Card::GrapplerPlus: {
        const auto& id = r.identity;
        if (id.size() < 4 || id[0] != 1 || id[1] > 1 || id[2] > 7 || id[3] > 1 ||
            id.size() != 4 + (id[1] ? GrapplerCard::kRomBytes : 0)) break;
        auto card = std::make_unique<GrapplerCard>(slot);
        if (id[1] && !card->installRom(tail(id, 4))) break;
        card->setPrinterType(GrapplerCard::PrinterType(id[2]));
        card->setMsbSoftwareControl(id[3] != 0);
        return card;
    }
    case Card::GrapplerClassic: {
        auto card = std::make_unique<GrapplerClassicCard>(slot);
        if (r.identity.size() == 1 + GrapplerClassicCard::kRomBytes && r.identity[0] == 1 &&
            card->loadRom(tail(r.identity, 1))) return card;
        break;
    }
    case Card::AppleParallel: {
        const auto& id = r.identity;
        if (id.size() != 2 + AppleParallelCard::kPromBytes || id[0] != 1 || id[1] > 1) break;
        auto card = std::make_unique<AppleParallelCard>(slot);
        card->setParallelPrinterFirmware(id[1] != 0);   // its firmware page is in the state
        if (card->loadProm(tail(id, 2))) return card;
        break;
    }
    case Card::Printer: if (r.identity.empty()) return std::make_unique<PrinterCard>(slot); break;
    case Card::VidHD: if (r.identity.empty()) return std::make_unique<VidHDCard>(slot); break;
    case Card::Saturn: if (r.identity.empty()) return std::make_unique<SaturnCard>(); break;
    case Card::Videoterm: {
        auto card = std::make_unique<VidexVideotermCard>(slot);
        if (card->installSessionIdentity(r.identity)) return card;
        break;
    }
    case Card::UltraTerm: {
        auto card = std::make_unique<VidexUltratermCard>(slot);
        if (card->installSessionIdentity(r.identity)) return card;
        break;
    }
    case Card::EzColor: {
        if (r.identity.size() != 2 || r.identity[0] != 1 ||
            r.identity[1] > uint8_t(EzColorCard::InterruptWiring::Open)) break;
        auto card = std::make_unique<EzColorCard>();
        card->setInterruptWiring(EzColorCard::InterruptWiring(r.identity[1]));
        return card;
    }
    default: break;
    }
    error = "invalid session expansion card identity"; return {};
}
std::unique_ptr<SlotPeripheral> prepareAdditionalSessionCard(const SessionArchive::Slot& r, int slot,
                                                            SlotPeripheral* live, std::string& error)
{
    if (isNetSessionKind(r.kind)) return prepareNetSessionCard(r, slot, live, error);
    auto card = makeAdditionalSessionCard(r, slot, error);
    if (!card) return {};
    if (r.kind == Card::MouseAppleWin) {
        // Its own session form (MAW1 + the VBL stamp), strict, canonical —
        // and the frame length it carries must be this machine's beam: the
        // MAW1 loader trusts any positive one.
        auto* mouse = static_cast<MouseCardAppleWin*>(card.get());
        const auto* liveMouse = dynamic_cast<const MouseCardAppleWin*>(live);
        std::vector<uint8_t> canonical;
        if (liveMouse && mouse->loadSessionState(r.state.data(), r.state.size()) &&
            mouse->vblCycles() == liveMouse->vblCycles())
            mouse->appendSessionState(canonical);
        if (canonical.empty() || canonical != r.state) { error = "invalid session Mouse Card state"; return {}; }
        return card;
    }
    if (r.kind == Card::MouseMcu && r.state.size() != MouseCard::kSnapshotBytes) {
        error = "invalid session Mouse Card state"; return {};
    }
    if (!parallelStateShape(r, error)) return {};
    // VIA counters must remain in their 16-bit timer range; the rewind
    // loaders otherwise accept arbitrary signed counters from the blob.
    if (r.kind == Card::Phasor) {
        const size_t expected = 6 + 2 * Via6522::kSnapshotBytes + 4 * Ay3_8910::kSnapshotBytes + 2 * Ssi263::kSnapshotBytes;
        if (r.state.size() != expected || r.state[3] != 3 || r.state[5] != 255) {
            error = "invalid session Phasor layout"; return {};
        }
        for (int i = 0; i < 2; ++i) {
            const size_t p = 6 + i * Via6522::kSnapshotBytes;
            if (word(r.state, p + 9) > 65537 || word(r.state, p + 17) > 65537) {
                error = "invalid session Phasor timer"; return {};
            }
        }
    }
    if (auto* pp = dynamic_cast<PorteParoleCard*>(card.get())) {
        // PPA v3 ends with the CPU frequency its quartz remainder is counted
        // in. A detached card starts at the NTSC nominal, so a PAL machine's
        // record — remainder in PAL cycles, 1 015 625 Hz — was rescaled by the
        // load and re-written at 1 022 727: never canonical, and every Porte
        // Parole session saved on a PAL //e was refused by its own loader
        // (found by session_catalog, 2026-11-30). The record is checked at
        // the clock it states; the live card then takes it at the loading
        // machine's own clock, rescaling the remainder as a rewind across a
        // clock change does (exact when the two clocks agree, as they do for
        // a session rebuilt as the machine it records). An out-of-range
        // clock leaves the default and fails the round trip below.
        if (r.state.size() >= 8) {
            uint64_t bits = 0;
            for (int i = 0; i < 8; ++i)
                bits |= uint64_t(r.state[r.state.size() - 8 + size_t(i)]) << (8 * i);
            double hz = 0.0;
            std::memcpy(&hz, &bits, sizeof hz);
            pp->setCpuClock(hz);
        }
    }
    if (auto* tms = dynamic_cast<EchoPlusTMS5220Card*>(card.get())) {
        if (r.state.size() < 4) { error = "invalid session Echo+ layout"; return {}; }
        const auto rate = word(r.state, r.state.size() - 4);
        if (rate < 8000 || rate > 192000) { error = "invalid session Echo+ sample rate"; return {}; }
        tms->setSampleRate(rate);
    }
    card->loadSnapshotState(r.state.data(), r.state.size());
    std::vector<uint8_t> canonical;
    // The Echo+'s session form (its host-side PSG state neutral); a record
    // an older build wrote with the live state still loads in full.
    if (auto* tms = dynamic_cast<EchoPlusTMS5220Card*>(card.get())) {
        tms->appendSessionState(canonical);
        if (canonical != r.state) { canonical.clear(); card->appendSnapshotState(canonical); }
    } else if (auto* vhd = dynamic_cast<VidHDCard*>(card.get());
               vhd && VidHDCard::isVersion2Blob(r.state.data(), r.state.size())) {
        // A VidHD saved before VDHD v3 (2026-12-05): its four registers, the
        // rest at power-on. Canonical in its own form, as it was written.
        vhd->appendVersion2Blob(canonical);
    } else {
        card->appendSnapshotState(canonical);
    }
    if (canonical != r.state) { error = "invalid session expansion card state"; return {}; }
    return card;
}
void wireAdditionalSessionCard(EmulationController& c, SlotPeripheral* card)
{
    const auto rate = c.audio().getActualSampleRate();
    if (auto* tw = dynamic_cast<TranswarpCard*>(card)) tw->setMemory(&c.memory());
    if (auto* p = dynamic_cast<PhasorCard*>(card)) { p->setCpu(&c.cpu()); p->setSampleRate(rate); }
    if (auto* p = dynamic_cast<EchoPlusCard*>(card)) { p->setCpu(&c.cpu()); p->setSampleRate(rate); }
    if (auto* p = dynamic_cast<SamCard*>(card)) { p->setCpu(&c.cpu()); p->setSampleRate(rate); }
    if (auto* p = dynamic_cast<AlfMusicCard*>(card)) { p->setCpu(&c.cpu()); p->setSampleRate(rate); }
    if (auto* p = dynamic_cast<MusicSystemCard1*>(card)) { p->setMemory(&c.memory()); p->setSampleRate(rate); }
    if (auto* p = dynamic_cast<MusicSystemCard2*>(card)) p->setMemory(&c.memory());
    if (auto* p = dynamic_cast<EchoPlusTMS5220Card*>(card)) { p->setCpu(&c.cpu()); p->setSampleRate(rate); }
    if (auto* p = dynamic_cast<PorteParoleCard*>(card)) { p->setCpu(&c.cpu()); p->setSampleRate(rate); }
    if (auto* m = dynamic_cast<MouseCardAppleWin*>(card)) {
        // As SlotCardFactory seats it: the VBL period is the beam's frame.
        const auto& timing = pom2VideoTiming(c.memory().videoStandard());
        m->setVblCycles(timing.scanlinesPerFrame * timing.cyclesPerScanline);
    }
    // As MainWindow_SlotConfig plugs them: the Saturn drives the bus INH line
    // (its onPlug seats it on Memory), the E-Z Color reads the PC for its
    // access-window histogram.
    if (auto* sat = dynamic_cast<SaturnCard*>(card)) sat->setMemory(&c.memory());
    if (auto* ez = dynamic_cast<EzColorCard*>(card)) ez->setCpu(&c.cpu());
    wireNetSessionCard(c, card);   // Uthernets, SSC, FujiNet: SessionCardsNet.cpp
}
bool captureAdditionalSessionCard(SlotPeripheral* card, std::vector<uint8_t>& out, std::string& error)
{
    // A byte strobed while the printer could not take it waits for an /ACK.
    // Restoring it would print it on load — host output no session may
    // cause (paper is irreversible, CLAUDE.md) — and dropping it would leave
    // the guest waiting for that /ACK. The same rule as the serial ports'
    // "idle only": the cable must be quiet. It clears once the printer takes
    // the byte (back on line, paper in, or — the 1981 Grappler and the PIC —
    // its buffer drained).
    int held = 0;
    if (auto* gp = dynamic_cast<GrapplerCard*>(card); gp && gp->holdsUnacceptedByte()) held = gp->getSlot();
    if (auto* g1 = dynamic_cast<GrapplerClassicCard*>(card); g1 && g1->printer().hasPending()) held = g1->getSlot();
    if (auto* pic = dynamic_cast<AppleParallelCard*>(card); pic && pic->printer().hasPending()) held = pic->getSlot();
    if (held) {
        error = "the printer card in slot " + std::to_string(held) +
                " holds a byte its printer has not taken (off line, out of paper, busy or disconnected): "
                "let the printer take it, then save";
        return false;
    }
    if (captureNetSessionCard(card, out)) return true;   // incl. the SSC's session form
    if (auto* mouse = dynamic_cast<MouseCardAppleWin*>(card)) mouse->appendSessionState(out);
    // The Echo+: the machine without its host-side PSG synthesis, which the
    // speed menu's pacing shapes (EchoPlusTMS5220Snapshot.cpp).
    else if (auto* tms = dynamic_cast<EchoPlusTMS5220Card*>(card)) tms->appendSessionState(out);
    else card->appendSnapshotState(out);
    return true;
}
bool applyAdditionalSessionCard(SlotPeripheral* live, SlotPeripheral* prepared)
{
    if (applyNetSessionCard(live, prepared)) return true;
    auto* mouse = dynamic_cast<MouseCardAppleWin*>(live);
    if (!mouse) return false;
    std::vector<uint8_t> state;
    static_cast<MouseCardAppleWin*>(prepared)->appendSessionState(state);
    (void)mouse->loadSessionState(state.data(), state.size());   // prepared = validated
    return true;
}
}
