// POM2 — GPL-3.0-or-later
#pragma once
#include "SessionArchive.h"
#include <memory>
class SlotPeripheral;
class EmulationController;
class SuperSerialCard;
namespace pom2 {
bool describeAdditionalSessionCard(SlotPeripheral* card, SessionArchive::Slot& record);
std::unique_ptr<SlotPeripheral> makeAdditionalSessionCard(const SessionArchive::Slot& record,
                                                         int slot, std::string& error);
std::unique_ptr<SlotPeripheral> prepareAdditionalSessionCard(const SessionArchive::Slot& record,
                                                            int slot, SlotPeripheral* live, std::string& error);
void wireAdditionalSessionCard(EmulationController& controller, SlotPeripheral* card);
/// The record state of any card without media (the cards above, the //c
/// built-in serial ports, IOU mouse, RGB adapter): false + `error` when the
/// card is in a state a session refuses (a parallel card holding a byte its
/// printer has not taken).
bool captureAdditionalSessionCard(SlotPeripheral* card, std::vector<uint8_t>& out, std::string& error);
/// Applies `prepared` onto `live` when the card's session form is not its
/// rewind blob (the AppleWin Mouse Card); false = use the rewind blob.
bool applyAdditionalSessionCard(SlotPeripheral* live, SlotPeripheral* prepared);

// ── The cards wired to the outside world (SessionCardsNet.cpp): kinds 42-44
//    and the Super Serial Card's session form. The cable is unplugged at a
//    restore (docs/session-format.md). Each returns false / null for a card
//    or kind that is not one of them, so the callers above chain them.
bool isNetSessionKind(SessionArchive::Card kind);
bool describeNetSessionCard(SlotPeripheral* card, SessionArchive::Slot& record);
std::unique_ptr<SlotPeripheral> makeNetSessionCard(const SessionArchive::Slot& record, int slot, std::string& error);
std::unique_ptr<SlotPeripheral> prepareNetSessionCard(const SessionArchive::Slot& record, int slot,
                                                      SlotPeripheral* live, std::string& error);
/// Runtime wiring with no host settings: the Uthernets' host socket
/// factory / resolver and a "none" backend, the SSC's transport and keyboard
/// bridge, the FujiNet's bus. A desktop then applies its settings on top.
void wireNetSessionCard(EmulationController& controller, SlotPeripheral* card);
/// True = `card` is one of these and `out` holds its session state.
bool captureNetSessionCard(SlotPeripheral* card, std::vector<uint8_t>& out);
/// True = `card` is one of these and `prepared`'s state is now on it.
bool applyNetSessionCard(SlotPeripheral* live, SlotPeripheral* prepared);
/// Serial kind 7's runtime record checked on a detached `validator`: the
/// exact form, and a canonical round trip.
bool prepareSerialSessionState(::SuperSerialCard& validator, const std::vector<uint8_t>& state,
                               std::string& error);
}
