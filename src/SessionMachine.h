// POM2 — GPL-3.0-or-later
#pragma once
#include "SessionArchive.h"
#include "SystemProfile.h"
#include <functional>
#include <memory>
class EmulationController;
class SlotPeripheral;
namespace pom2 {
class StateAccess;
// Frontends detach their non-owning views before replacement and publish the
// new inventory afterwards. Both callbacks run on the owning thread, locked.
struct SessionMachineHooks {
    std::function<void(const StateAccess&)> detach;
    std::function<void(const StateAccess&, SystemProfile)> publish;
};
bool reconstructSession(EmulationController& controller, const SessionArchive& session,
                        std::string& error, const SessionMachineHooks& hooks = {});
/// The runtime wiring a session rebuild gives a card before it is plugged
/// (the CPU and Memory pointers, audio rate, sound banks, the network
/// cards' host-less defaults). `session_catalog` wires the cards it builds
/// through SlotCardFactory with it, so the original and the restored
/// machine are wired alike.
void wireSessionCard(EmulationController& controller, SlotPeripheral* card, int slot);
}
