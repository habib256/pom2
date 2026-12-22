// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// CassetteLine — something other than a tape deck plugged into the Apple
// II's two cassette jacks: a modem on the audio lines (the ADTPro Server's
// cassette transport, adtpro/AdtCassetteLine.h). While one is set on the
// CassetteDevice, the deck is out of the circuit: $C020 edges go to the
// line instead of the recording, and $C060 reads the line instead of the
// tape. Nothing of it is saved in a session: it is host plumbing, like a
// serial card's transport.
//
// Both calls come from the CPU thread with `stateMutex` held, stamped with
// the deck's cycle counter (the machine's time: beam cycles,
// Memory::cassetteAdvanceCycles) — never wall clock (the host-pacing law).
// They must be memory work only.

#ifndef POM2_CASSETTE_LINE_H
#define POM2_CASSETTE_LINE_H

#include <cstdint>

namespace pom2 {

class CassetteLine
{
public:
    virtual ~CassetteLine() = default;
    /// $C020 was accessed: the output flip-flop changed state at `cycle`.
    virtual void outputToggled(uint64_t cycle) = 0;
    /// $C060 is read at `cycle`: is the input positive? (Positive reads
    /// bit 7 = 0, as the deck's own path has it. [B] Gayler, The Apple II
    /// Circuit Description p. 96 (page image): the input goes to the
    /// inverting input of comparator K13, "the signal is inverted by K13".)
    virtual bool inputPositive(uint64_t cycle) = 0;
};

} // namespace pom2

#endif // POM2_CASSETTE_LINE_H
