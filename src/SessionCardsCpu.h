// POM2 — GPL-3.0-or-later
// SessionCardsCpu — the session records of the cards with a processor or a
// bus protocol of their own (kinds 33-41 and 46, docs/session-format.md § Version 7
// device records): the Microsoft SoftCard (33), the SoftCard II (34), the
// ALS CP/M Card (35), the PCPI Applicard (36), the Premium SoftCard //e in
// the //e auxiliary slot (37), the Apple II Workstation Card (38), the Liron
// card at silicon level (39), the DAN ][ Controller (40), the CCS 7710
// (41) and the Apple II SCSI Card Rev C (46).
//
// Each card's identity is what rebuilds it with no roms/ folder (its firmware
// verbatim, its configuration); its state is its rewind blob plus what that
// blob leaves out and an exact resume needs (a Z80's T-state debt, a bus
// phase, a coprocessor's pacing remainders), and its media in the block /
// 3.5" records every other card uses. The shared dispatch points
// (SessionIIc.cpp, SessionMachine.cpp, SessionSnapshot.cpp) call in here.
#pragma once
#include "SessionArchive.h"
#include "SystemProfile.h"
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class SlotPeripheral;
class EmulationController;

namespace pom2 {
/// Kinds 33-41 and 46 (the Apple SCSI Rev C).
bool isCpuSessionKind(SessionArchive::Card kind);
/// A card whose record is this file's.
bool isCpuSessionCard(const SlotPeripheral* card);
/// The record kind and identity of such a card; false + `error` when the
/// card cannot be rebuilt (no firmware, or the Premium SoftCard outside
/// the auxiliary slot).
bool describeCpuSessionCard(SlotPeripheral* card, SessionArchive::Slot& record, std::string& error);
/// A card rebuilt from `record` alone, refused on a profile whose factory
/// never builds it (a //c-class machine has no slot to put it in).
std::unique_ptr<SlotPeripheral> makeCpuSessionCard(const SessionArchive::Slot& record, int slot,
                                                   SystemProfile profile, std::string& error);
/// The record state; false + `error` on a transient refusal (media with
/// writes pending, a guest eject pending on a Liron bay).
bool captureCpuSessionCard(SlotPeripheral* card, std::vector<uint8_t>& out,
                           std::size_t& mediaBytes, std::string& error);
/// A detached card holding `record`, validated by a canonical round trip;
/// `live` is the card it will be applied to (its media must be replaceable).
/// `machineHz`, when not 0, is the machine clock the load puts the cards on
/// (SessionClock): a record counted in that clock is checked against it, not
/// against the clock the live card happens to run at.
std::unique_ptr<SlotPeripheral> prepareCpuSessionCard(const SessionArchive::Slot& record, int slot,
                                                      SlotPeripheral* live, std::size_t& mediaBytes,
                                                      std::string& error, double machineHz = 0.0);
/// `prepared` onto `live` — media moved, never re-read from a host file.
void applyCpuSessionCard(SlotPeripheral* live, SlotPeripheral* prepared);
/// As Slot Config wires each card (MainWindow_SlotConfig.cpp): the bus and
/// CPU of the DMA masters, the aux RAM of the Premium SoftCard (before it is
/// plugged: onPlug seats it on Memory), the 3.5" sound bank of the Liron.
void wireCpuSessionCard(EmulationController& controller, SlotPeripheral* card);

// ── The //e auxiliary slot (SlotBus slot 0) ─────────────────────────────
/// A card a session can carry there: the Premium SoftCard //e.
bool isAuxSlotSessionCard(const SlotPeripheral* card);
/// Slot 0's record on a slotted machine (`iie`: the machine is a //e).
/// False + `error` (naming the card, never "slot 0") for anything else.
bool captureAuxSlotSessionCard(SlotPeripheral* card, bool iie, SessionArchive::Slot& record,
                               std::string& error);
/// Checks slot 0's record against the live slot 0 (null = empty) and, for
/// kind 37, prepares the card to apply after the core restore.
bool prepareAuxSlotSessionCard(SlotPeripheral* live, bool iie, const SessionArchive::Slot& record,
                               std::unique_ptr<SlotPeripheral>& prepared, std::string& error);
/// Slot 0's card for a machine rebuilt as `profile` (null for an empty
/// record; null + `error` for one the profile cannot take).
std::unique_ptr<SlotPeripheral> makeAuxSlotSessionCard(const SessionArchive::Slot& record,
                                                       SystemProfile profile, std::string& error);
}
