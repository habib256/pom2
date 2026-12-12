// POM2 — GPL-3.0-or-later
#pragma once
#include "SessionArchive.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class M6502;
class Memory;
class SlotPeripheral;
namespace pom2 {
// Core/card layer: call under the machine state lock, after the controller
// adapter checks cassette eligibility (SessionFiles). No I/O.
bool captureSession(SessionArchive& out, M6502& cpu, Memory& memory,
                    uint32_t machineId, std::string& error);
/// The clock a restore puts the cards on before any of them takes its
/// record (docs/session-format.md, "The clock a load starts at"): every
/// record is counted in the clock its card ran at. `machineHz` is the
/// machine clock the cards will have there, for the records checked against
/// it before anything is replaced (the Workstation Card's remainders); 0
/// keeps the live card's. `apply` puts the machine on it, called once the
/// core is restored — the last step that can refuse, so a refused load never
/// reaches it — and before the first card record.
struct SessionClock {
    double machineHz = 0.0;
    std::function<void()> apply;
};
bool restoreSession(const SessionArchive& session, M6502& cpu, Memory& memory,
                    uint32_t machineId, std::string& error, const SessionClock& clock = {});
/// The accelerator multiplier the saved machine's cards last ran at (the
/// core's `BUSCLOCK` section); 1 when it has none — a stock machine, or a
/// file from a POM2 older than the section — or when the section is
/// malformed (restoreSession then refuses the session).
double sessionClockMultiplier(const SessionArchive& session);
/// The optional `PREWRITE` section of a session's core, or of an SDK state's
/// machine snapshot (docs/session-format.md): for each Disk II writing to a
/// sector image, the copy of every track that write reached
/// (DiskIICard::appendPreWriteRecord), so the restored disk keeps the sector
/// being written as it was before the write. Written only then, under the
/// lock; an older POM2 skips it.
void appendDiskIIPreWriteSection(Memory& memory, std::vector<uint8_t>& core);
/// Each slot's entry (empty: none). False, `error` set, when the section is
/// malformed; the entries themselves are checked by prepareSessionState.
/// `version`, when given, receives the section's (1 or 2).
bool readDiskIIPreWriteSection(const std::vector<uint8_t>& core,
                               std::array<std::vector<uint8_t>, 8>& perSlot, std::string& error,
                               int* version = nullptr);
/// The optional `SSIPACE` section, of a session's core or of an SDK state's
/// machine snapshot: where the last RATEINF re-timing left the phoneme of an
/// SSI263 (Ssi263::getAnchors, the card's replay pacing), which no card
/// record holds. Without it the next re-timing, or a phone changed while
/// A/!R is low, moved the request of the restored chip. Written only while
/// one is re-timed; an older POM2 skips it.
void appendSpeechPacingSection(Memory& memory, std::vector<uint8_t>& core);
/// Each slot's entry (empty: none), checked against the card seated there.
bool readSpeechPacingSection(const std::vector<uint8_t>& core, Memory& memory,
                             std::array<std::vector<uint8_t>, 8>& perSlot, std::string& error);
/// Put the entries on the cards, after their records.
void applySpeechPacing(Memory& memory, const std::array<std::vector<uint8_t>, 8>& perSlot);
/// The refusal for a card in the //e AUXILIARY slot (SlotBus slot 0) that a
/// session cannot carry — every one but the Premium SoftCard //e, which is
/// kind 37 since 2026-11-29 (SessionCardsCpu.h). Shared with SessionMachine's
/// outgoing check, which has to refuse BEFORE the teardown: `SlotBus::clear()`
/// empties slot 0 too, so `restoreSession`'s own guard ran on a bus the card
/// had already been destroyed on and passed — the documented "no unsupported
/// device is silently omitted" (docs/session-format.md) was broken for exactly
/// the one device the refusal names.
std::string slotZeroRefusal(SlotPeripheral* card);
}
