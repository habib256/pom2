// SPDX-License-Identifier: GPL-3.0-or-later
#include "BasicListing.h"
#include "IntegerBasicListing.h"

namespace pom2 {
BasicListing readBasicListing(const std::function<uint8_t(uint16_t)>& peek)
{
    BasicListing result;
    auto& [text, which, report] = result;
    const uint16_t txttab = uint16_t(peek(0x67) | peek(0x68) << 8);
    const uint16_t vartab = uint16_t(peek(0x69) | peek(0x6A) << 8);
    if (vartab > txttab && txttab >= 0x0200) {
        text = pom2::applesoft::list(txttab, peek,
                                     std::size_t(vartab - txttab), &report);
        // Zero-page pointers can describe unrelated RAM in Integer BASIC.
        // A partial line is useful for raw inspection, not dialect detection.
        if (report.complete && !text.empty()) which = "Applesoft";
        else {
            text.clear();
            report = {};
        }
    }
    if (text.empty()) {
        // Integer BASIC: [PP, HIMEM). The program sits high in memory,
        // so a PP below the text page is not one.
        const uint16_t pp    = uint16_t(peek(0xCA) | peek(0xCB) << 8);
        const uint16_t himem = uint16_t(peek(0x4C) | peek(0x4D) << 8);
        if (himem > pp && pp >= 0x0800 &&
            pom2::integerbasic::looksLikeProgram(
                pp, peek, std::size_t(himem - pp))) {
            text = pom2::integerbasic::list(pp, peek,
                                            std::size_t(himem - pp));
            if (!text.empty()) which = "Integer BASIC";
        }
    }
    return result;
}
}
