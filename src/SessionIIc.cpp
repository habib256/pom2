// POM2 — GPL-3.0-or-later
#include "SessionIIc.h"
#include "IIcMouse.h"
#include "CffaCard.h"
#include "Cffa3000Card.h"
#include "SessionCards.h"
#include "SessionCardsCpu.h"
#include "LeChatMauveCard.h"
#include "Memory.h"
#include "SessionIO.h"
#include "SessionMedia.h"
#include "ProDOSHardDiskCard.h"
#include "SmartPort35Unit.h"
#include "SmartPortHdvUnit.h"
#include "SmartPortCard.h"
#include "SessionMediaBudget.h"
#include "SmartPortHub.h"
#include "Sony35Drive.h"
#include "SuperSerialCard.h"
#include <utility>

namespace pom2 {
namespace {
using Blob = std::vector<uint8_t>;
using Card = SessionArchive::Card;
bool budget(size_t& total, const Disk35Image& image, std::string& error) {
    total += image.sessionStorageBytes();
    if (total <= (128u << 20)) return true;
    error = "session media expansion exceeds 128 MiB"; return false;
}
bool budget(size_t& total, const Block512Backing& image, std::string& error) {
    total += image.blockCount() * Block512Backing::kBlockBytes;
    if (total <= (128u << 20)) return true;
    error = "session media expansion exceeds 128 MiB"; return false;
}
// A block record counted from its header, BEFORE its loader allocates the
// image (SessionMediaBudget.h); the load that follows adds nothing again.
bool budgetBefore(size_t& total, const Blob& media, std::string& error) {
    const uint64_t add = sessionBlockMediaBytes(media);
    if (total <= (128u << 20) && add <= uint64_t((128u << 20) - total)) { total += size_t(add); return true; }
    error = "session media expansion exceeds 128 MiB"; return false;
}
Sony35Drive* sony(Memory& memory, int index) {
    auto* hub = memory.getSmartPortHub();
    return !hub ? nullptr : index == 0 ? hub->internal35() :
        index == 1 ? hub->external35() : hub->external35Second();
}
} // namespace

const Disk35Image* liveSonyImage(Memory& memory, const std::string& path) {
    for (int i = 0; i < 3; ++i)
        if (auto* drive = sony(memory, i); drive && drive->image() && drive->image()->isLoaded() &&
            drive->image()->path() == path)
            return drive->image();
    return nullptr;
}

namespace {
bool sonyReady(Sony35Drive* drive, std::string& error) {
    if (!drive || (!drive->isEjectPending() && (!drive->image() || drive->image()->sessionCaptureReady()))) return true;
    error = "3.5-inch disk has pending writes/eject"; return false;
}
// Session media use a private name. Rebase only the snapshot's path hashes,
// preserving partially received WRITE blocks, offsets and protocol results.
void sessionIdentities(SmartPortCard& card, Blob& runtime) {
    const size_t offset = runtime.size() - SmartPortCard::kMaxUnits * 8;
    for (size_t i = 0; i < SmartPortCard::kMaxUnits; ++i) {
        uint64_t hash = 14695981039346656037ULL;
        if (card.unit(i) && card.unit(i)->isLoaded())
            for (unsigned char c : std::string("(session disk)")) { hash ^= c; hash *= 1099511628211ULL; }
        for (int j = 0; j < 8; ++j) runtime[offset + i * 8 + j] = uint8_t(hash >> (j * 8));
    }
}
}
bool describeIIcSessionDevice(SlotPeripheral* card, SessionArchive::Slot& out, std::string& error) {
    if (auto* cffa = dynamic_cast<CffaCard*>(card)) {
        out.kind = Card::Cffa; cffa->appendSessionIdentity(out.identity);
    } else if (auto* serial = dynamic_cast<SuperSerialCard*>(card)) {
        // A live listener, connection or VSDrive host no longer refuses the
        // save (2026-11-29): the runtime record is the card as the guest
        // finds it with the cable pulled (SuperSerialCard::appendSessionState).
        // Identity 1: a //c built-in port. Identity 2 (2026-11-29): the
        // expansion card, followed by its firmware flag and Apple's EPROM
        // when it runs it (an older build refuses 2: "invalid session card
        // identity").
        const bool builtIn = serial->builtInPort();
        out.kind = Card::Serial;
        out.identity = {uint8_t(builtIn ? 1 : 2), uint8_t(serial->cable()), serial->dipSwitch1(), serial->dipSwitch2(),
                        uint8_t(serial->printerTap()), uint8_t(serial->modemLinesTied()),
                        uint8_t(serial->irqDipEnabled()), uint8_t(serial->rawMode())};
        if (!builtIn) {
            out.identity.push_back(uint8_t(serial->firmwareLoaded()));
            if (serial->firmwareLoaded())
                out.identity.insert(out.identity.end(), serial->firmware().begin(), serial->firmware().end());
        }
    } else if (auto* hdv = dynamic_cast<ProDOSHardDiskCard*>(card)) {
        out.kind = Card::HardDisk;
        out.identity.assign(hdv->firmware().begin(), hdv->firmware().end());
    } else if (dynamic_cast<IIcMouse*>(card)) out.kind = Card::IIcMouse;
    else if (auto* rgb = dynamic_cast<LeChatMauveCard*>(card)) {
        out.kind = Card::ChatMauve; out.identity = {uint8_t(rgb->variant())};
        // The Video-7's DIP switches (its text colour, `chatmauve_video7_text`)
        // are the board's configuration, like the Grappler's and the SSC's
        // (2026-11-30, found by session_catalog). Written only when they are
        // off white, the factory default, so every session saved before
        // reads the same; a build older than it refuses the 2-byte identity
        // ("invalid session card identity").
        if (rgb->variant() == LeChatMauveCard::Variant::Video7 && rgb->video7TextColour() != 15)
            out.identity.push_back(rgb->video7TextColour());
    } else if (auto* port = dynamic_cast<SmartPortCard*>(card)) {
        // Identity 1: POM2's own firmware. Identity 2 (2026-11-29): the same
        // HLE card on Apple's Liron dump, which only supplies the slot page's
        // identity bytes and the $C800 bank under POM2's service overlays —
        // its runtime state is the same record. The 4 KB dump rides in the
        // identity, so a restore needs no roms/liron.rom; a build older than
        // this refuses identity 2 ("invalid session card identity").
        // Identity 3 (also 2026-11-29): the CFFA3000, POM2's firmware on
        // fixed bays (no chain compaction) — rebuilt as itself, not as a
        // SmartPort card that would renumber its devices.
        const bool liron = port->isLironRomLoaded();
        const bool cffa3 = dynamic_cast<Cffa3000Card*>(card) != nullptr;
        out.kind = Card::SmartPort;
        out.identity = {uint8_t(liron ? 2 : cffa3 ? 3 : 1), uint8_t(port->unitCount()), uint8_t(port->isSuperDriveMode())};
        for (size_t i = 0; i < SmartPortCard::kMaxUnits; ++i) {
            auto* unit = port->unit(i);
            const bool isHdv = dynamic_cast<SmartPortHdvUnit*>(unit) != nullptr;
            if (unit && !isHdv && !dynamic_cast<SmartPort35Unit*>(unit)) {
                error = "unsupported session SmartPort unit type"; return false;
            }
            out.identity.push_back(isHdv ? 2 : unit ? 1 : 0);
        }
        if (liron) out.identity.insert(out.identity.end(), port->lironRom().begin(), port->lironRom().end());
    } else if (isCpuSessionCard(card)) {
        // Kinds 33-41 and 46: the cards with their own processor (SessionCardsCpu.cpp).
        if (!describeCpuSessionCard(card, out, error)) return false;
    } else if (describeAdditionalSessionCard(card, out)) {
    } else { error = "sessions do not support card: " + std::string(card->name()); return false; }
    return true;
}
bool captureIIcSessionDevice(SlotPeripheral* card, Blob& out, size_t& mediaBytes, std::string& error) {
    if (isCpuSessionCard(card)) return captureCpuSessionCard(card, out, mediaBytes, error);
    if (auto* cffa = dynamic_cast<CffaCard*>(card)) {
        return budget(mediaBytes, *cffa->blockBacking(), error) && cffa->appendSessionState(out, error);
    }
    if (auto* hdv = dynamic_cast<ProDOSHardDiskCard*>(card)) {
        Blob runtime; hdv->appendSnapshotState(runtime); sessionio::blob(out, runtime);
        for (int i = 0; i < 2; ++i) {
            Blob media;
            if (!budget(mediaBytes, hdv->backing(i), error) || !hdv->backing(i).appendSessionMedia(media, error)) return false;
            sessionio::blob(out, media);
        }
        return true;
    }
    auto* port = dynamic_cast<SmartPortCard*>(card);
    if (!port) return captureAdditionalSessionCard(card, out, error);
    Blob runtime;
    port->appendSnapshotState(runtime);
    sessionIdentities(*port, runtime);
    sessionio::blob(out, runtime);
    for (size_t i = 0; i < SmartPortCard::kMaxUnits; ++i) {
        auto* unit = dynamic_cast<SmartPort35Unit*>(port->unit(i));
        Blob media;
        if (auto* hdv = dynamic_cast<SmartPortHdvUnit*>(port->unit(i))) {
            if (!budget(mediaBytes, *hdv->blockBacking(), error) ||
                !hdv->blockBacking()->appendSessionMedia(media, error)) return false;
        } else if (unit && (!budget(mediaBytes, unit->image(), error) ||
                     !unit->image().appendSessionMedia(media, error))) return false;
        sessionio::blob(out, media);
    }
    return true;
}
bool prepareIIcSessionDevice(SlotPeripheral* card, const SessionArchive::Slot& record, int slot,
                             std::unique_ptr<SlotPeripheral>& out, size_t& mediaBytes, std::string& error, bool allowWritable, bool allowBlocks,
                             double machineHz) {
    Blob runtime = record.state;
    if (isCpuSessionKind(record.kind)) {
        out = prepareCpuSessionCard(record, slot, card, mediaBytes, error, machineHz);
        return bool(out);
    }
    if (uint8_t(record.kind) >= uint8_t(Card::Transwarp)) {
        out = prepareAdditionalSessionCard(record, slot, card, error);
        return bool(out);
    } else if (record.kind == Card::Cffa) {
        auto prepared = std::make_unique<CffaCard>(slot);
        auto* live = static_cast<CffaCard*>(card);
        if (!prepared->installSessionIdentity(record.identity) ||
            !live->prepareSessionState(record.state, *prepared, error) ||
            !budget(mediaBytes, *prepared->blockBacking(), error)) return false;
        out = std::move(prepared); return true;
    } else if (record.kind == Card::Serial) {
        auto serial = std::make_unique<SuperSerialCard>(slot);
        serial->setBuiltInPort(static_cast<SuperSerialCard*>(card)->builtInPort());
        // Its session form (the rewind blob, then the RDR's waiting byte):
        // checked and round-tripped in SessionCardsNet.cpp, applied by
        // applyAdditionalSessionCard.
        if (!prepareSerialSessionState(*serial, runtime, error)) return false;
        out = std::move(serial);
        return true;
    } else if (record.kind == Card::HardDisk) {
        if (!allowBlocks) { error = "HDV sessions require format version 6"; return false; }
        auto* live = static_cast<ProDOSHardDiskCard*>(card);
        auto hdv = std::make_unique<ProDOSHardDiskCard>(slot);
        sessionio::Reader r(record.state.data(), record.state.size());
        if (!r.blob(runtime, ProDOSHardDiskCard::kSnapshotMaxBytes)) { error = "invalid session HDV runtime"; return false; }
        for (int i = 0; i < 2; ++i) {
            Blob media;
            if (!live->backing(i).sessionReplaceable()) { error = "HDV medium has pending host writes"; return false; }
            if (!r.blob(media, kMaxSessionCardBytes)) { error = "invalid session HDV media length"; return false; }
            if (!budgetBefore(mediaBytes, media, error) ||
                !hdv->backing(i).loadSessionMedia(media.data(), media.size(), error)) return false;
        }
        if (!r.done()) { error = "trailing session HDV data"; return false; }
        out = std::move(hdv);
    } else if (record.kind == Card::IIcMouse) {
        // Keep the live card's firmware slot: 7 on a //c Plus (its mouse
        // firmware and screen holes moved there, TN Misc #8), 4 otherwise.
        // The default ctor said 4, so after a session load a //c Plus's
        // Mouse inspector and the AI /mouse reported the wrong port.
        out = std::make_unique<IIcMouse>(static_cast<IIcMouse*>(card)->getSlot());
    }
    else if (record.kind == Card::ChatMauve) {
        auto* rgb = static_cast<LeChatMauveCard*>(card);
        out = std::make_unique<LeChatMauveCard>(slot, rgb->variant());
    } else if (record.kind == Card::SmartPort) {
        auto* live = static_cast<SmartPortCard*>(card);
        auto port = std::make_unique<SmartPortCard>(slot);
        // Count before mode: the live card's count stands even past the
        // SuperDrive's two (SmartPortCard::setUnitCount keeps a restored one).
        port->setUnitCount(live->unitCount());
        port->setSuperDriveMode(live->isSuperDriveMode());
        sessionio::Reader r(record.state.data(), record.state.size());
        if (!r.blob(runtime, 1u << 20)) { error = "invalid session SmartPort runtime"; return false; }
        for (size_t i = 0; i < SmartPortCard::kMaxUnits; ++i) {
            Blob media;
            if (!r.blob(media, kMaxSessionCardBytes)) { error = "invalid session SmartPort media length"; return false; }
            if (auto* hdv = dynamic_cast<SmartPortHdvUnit*>(live->unit(i))) {
                if (!allowBlocks || !hdv->blockBacking()->sessionReplaceable()) {
                    error = "SmartPort HDV requires version 6 and no pending host writes"; return false;
                }
                auto unit = std::make_unique<SmartPortHdvUnit>();
                if (!budgetBefore(mediaBytes, media, error) ||
                    !unit->blockBacking()->loadSessionMedia(media.data(), media.size(), error)) return false;
                port->setUnit(i, std::move(unit)); continue;
            }
            auto* existing = dynamic_cast<SmartPort35Unit*>(live->unit(i));
            if (!existing) {
                if (!media.empty()) { error = "unexpected session SmartPort medium"; return false; }
                continue;
            }
            if (!existing->image().sessionReplaceable()) { error = "SmartPort medium has pending writes"; return false; }
            auto unit = std::make_unique<SmartPort35Unit>();
            unit->setMfmCapable(live->isSuperDriveMode());
            if (!unit->image().loadSessionMedia(media.data(), media.size(), error, allowWritable) ||
                !budget(mediaBytes, unit->image(), error)) return false;
            port->setUnit(i, std::move(unit));
        }
        if (!r.done()) { error = "trailing session SmartPort data"; return false; }
        out = std::move(port);
    } else { error = "invalid session peripheral type"; return false; }
    out->loadSnapshotState(runtime.data(), runtime.size());
    Blob canonical;
    out->appendSnapshotState(canonical);
    if (canonical != runtime) { error = "invalid session peripheral state in slot " + std::to_string(slot); return false; }
    return true;
}
void applyIIcSessionDevice(SlotPeripheral* card, SlotPeripheral* prepared) {
    if (isCpuSessionCard(card)) { applyCpuSessionCard(card, prepared); return; }
    if (auto* cffa = dynamic_cast<CffaCard*>(card)) {
        cffa->applySessionState(*static_cast<CffaCard*>(prepared)); return;
    }
    if (applyAdditionalSessionCard(card, prepared)) return;
    Blob runtime;
    prepared->appendSnapshotState(runtime);
    if (auto* hdv = dynamic_cast<ProDOSHardDiskCard*>(card)) {
        auto* source = static_cast<ProDOSHardDiskCard*>(prepared);
        for (int i = 0; i < 2; ++i) hdv->backing(i).swapSessionMedia(source->backing(i));
    }
    if (auto* port = dynamic_cast<SmartPortCard*>(card)) {
        auto* source = static_cast<SmartPortCard*>(prepared);
        for (size_t i = 0; i < SmartPortCard::kMaxUnits; ++i) port->setUnit(i, source->setUnit(i, nullptr));
    }
    card->loadSnapshotState(runtime.data(), runtime.size());
}
bool captureSessionSonyMedia(Memory& memory, SessionArchive::Slot& record, size_t& mediaBytes, std::string& error) {
    record.kind = Card::SonyMedia;
    for (int i = 0; i < 3; ++i) {
        auto* drive = sony(memory, i);
        auto* image = drive ? drive->image() : nullptr;
        if (!sonyReady(drive, error)) return false;
        record.identity.push_back(image ? 1 : 0);
        Blob media;
        if (image && (!budget(mediaBytes, *image, error) || !image->appendSessionMedia(media, error))) return false;
        sessionio::blob(record.state, media);
        Blob writeState;
        if (drive) drive->appendSessionWriteState(writeState);
        sessionio::blob(record.state, writeState);
    }
    return true;
}
bool prepareSessionSonyMedia(Memory& memory, const SessionArchive::Slot& record, SessionSonyMedia& out,
                             size_t& mediaBytes, std::string& error, bool allowWritable, bool replaceUnsaved) {
    if (record.kind != Card::SonyMedia || record.identity.size() != 3 || record.state.size() > kMaxSessionCardBytes) {
        error = "invalid session motherboard media"; return false;
    }
    sessionio::Reader r(record.state.data(), record.state.size());
    for (int i = 0; i < 3; ++i) {
        auto* drive = sony(memory, i);
        auto* image = drive ? drive->image() : nullptr;
        Blob media;
        if (record.identity[size_t(i)] != uint8_t(image != nullptr) || !sonyReady(drive, error) ||
            // An SDK restore (replaceUnsaved) may replace a medium with unsaved
            // writes: its host flushes the disks the state does not hold
            // before the commit (beforeRestore), and the one it holds goes
            // back to the state's timeline. Refusing made every restore fail
            // for up to the autosave interval after a write (bug hunt
            // 2026-11-25). A session file keeps the strict rule.
            (image && !(replaceUnsaved ? image->sessionCaptureReady() : image->sessionReplaceable())) ||
            !r.blob(media, (16u << 20) + 32) || (!image && !media.empty())) {
            error = "session motherboard drive configuration differs or has pending writes"; return false;
        }
        if (image) {
            out[size_t(i)] = std::make_unique<Disk35Image>();
            if (!out[size_t(i)]->loadSessionMedia(media.data(), media.size(), error, allowWritable) ||
                !budget(mediaBytes, *out[size_t(i)], error)) return false;
        }
        if (allowWritable) {
            auto& writeState = out.writes[size_t(i)];
            if (!r.blob(writeState, (1u << 20) + 64) ||
                (!drive && !writeState.empty()) ||
                (drive && !drive->loadSessionWriteState(writeState.data(), writeState.size(), false))) {
                error = "invalid session Sony write state"; return false;
            }
            mediaBytes += writeState.size();
            if (mediaBytes > (128u << 20)) { error = "session media expansion exceeds 128 MiB"; return false; }
        }
    }
    if (!r.done()) { error = "trailing session motherboard media"; return false; }
    return true;
}
namespace {
constexpr char kSonyFormatSection[] = "D35FMT";
}
void appendSessionSonyFormats(Memory& memory, std::vector<uint8_t>& core) {
    std::vector<uint8_t> payload{1, 0};
    for (int i = 0; i < 3; ++i) {
        auto* drive = sony(memory, i);
        const auto* image = drive ? drive->image() : nullptr;
        const int declared = image && image->isLoaded() ? image->declaredFormatByte() : -1;
        if (declared < 0) continue;
        payload.push_back(uint8_t(i));
        payload.push_back(uint8_t(declared));
        ++payload[1];
    }
    if (payload[1]) appendSessionCoreSection(core, kSonyFormatSection, payload);
}
bool readSessionSonyFormats(const std::vector<uint8_t>& core, SessionSonyMedia& out, std::string& error) {
    out.declared = {{-1, -1, -1}};
    std::vector<uint8_t> payload;
    bool found = false;
    if (!findSessionCoreSection(core, kSonyFormatSection, 8, payload, found, error)) return false;
    if (!found) return true;
    if (payload.size() < 2 || payload[0] != 1 || payload[1] < 1 || payload[1] > 3 ||
        payload.size() != 2 + 2 * size_t(payload[1])) {
        error = "invalid session D35FMT section"; return false;
    }
    int previous = -1;
    for (size_t k = 0; k < payload[1]; ++k) {
        const int drive = payload[2 + 2 * k];
        if (drive <= previous || drive > 2) { error = "invalid session D35FMT section"; return false; }
        out.declared[size_t(drive)] = payload[3 + 2 * k];
        previous = drive;
    }
    return true;
}
void applySessionSonyMedia(Memory& memory, SessionSonyMedia& prepared) {
    for (int i = 0; i < 3; ++i) {
        if (prepared[size_t(i)]) {
            if (prepared.declared[size_t(i)] >= 0)
                prepared[size_t(i)]->setDeclaredFormatByte(prepared.declared[size_t(i)]);
            *sony(memory, i)->image() = std::move(*prepared[size_t(i)]);
            // Core MEX restored the mechanism; replace only its media/cache.
            sony(memory, i)->invalidateSessionCache();
        }
        const auto& writeState = prepared.writes[size_t(i)];
        if (!writeState.empty()) sony(memory, i)->loadSessionWriteState(writeState.data(), writeState.size());
    }
}
}
