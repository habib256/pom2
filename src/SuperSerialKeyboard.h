// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
//
// The telnet console's keyboard: what a peer types in text mode reaches the
// Apple's keyboard unless the program took it from the serial card
// (SuperSerialCard::setKeyboardSink). One wiring for the three places that
// make a card: the window, pom2_headless and a restored session.
//
// pasteKeyStream, not pasteText: the clipboard filter drops the control bytes
// a terminal has to be able to send.

#ifndef POM2_SUPER_SERIAL_KEYBOARD_H
#define POM2_SUPER_SERIAL_KEYBOARD_H

#include "Memory.h"
#include "SuperSerialCard.h"

namespace pom2 {

inline void wireTelnetKeyboard(SuperSerialCard& card, Memory& mem)
{
    card.setKeyboardSink(
        [&mem](uint8_t b) {
            const char buf[1] = { static_cast<char>(b) };
            mem.pasteKeyStream(buf, 1, /*fromCard=*/true);
        },
        [&mem](uint8_t b) { mem.takeBackStreamKey(b); });
}

} // namespace pom2

#endif // POM2_SUPER_SERIAL_KEYBOARD_H
