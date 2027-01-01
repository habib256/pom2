// POM2 — GPL-3.0-or-later
#pragma once
// What a quit saves is a frontend policy (it reads Settings): kept out of
// SessionMachine, which is runtime.
class SlotBus;
namespace pom2 {
class Settings;
class NoSlotClock;
// On a quit, writes to state.cfg the live machine's serial ports (per slot +
// the legacy primary-port keys) and No-Slot Clock. Writes NOTHING when the
// machine is a loaded session's: its ports and clock come from the session
// file and must not replace the user's own (telnet listener, port, clock) —
// the rule the slot and media keys follow (docs/session-format.md).
void persistSerialAndClockSettings(Settings& settings, SlotBus& bus,
                                   const NoSlotClock& clock, bool sessionMachineActive);
}
