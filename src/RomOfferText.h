// POM2 — GPL-3.0-or-later
//
// RomOfferText — the first sentence of the first-launch ROM offer
// (MainWindow_RomOffer.cpp), apart from ImGui so a test reads it
// (`rom_fetch`).
//
// The offer is also what a user upgrading POM2 sees when the catalogue grew
// and they never answered it (their tree was complete, so it never opened):
// v1.3.3 added four dumps. Until 2026-12-17 the sentence said "the machines
// (][, ][+, //e, //c, //c Plus), the card firmware and the international
// character sets are 4 ROM files" to someone whose machines all booted. It
// now gives the catalogue's size and how many of them are missing, which is
// true for a fresh install and for an upgrade alike.

#ifndef POM2_ROM_OFFER_TEXT_H
#define POM2_ROM_OFFER_TEXT_H

#include <string>

namespace pom2 {

/// `missing`: what a download would fetch (romsToFetch). `known`: the
/// catalogued dumps a download can supply.
inline std::string romOfferSummary(int missing, int known)
{
    std::string s = "POM2 does not ship Apple's firmware: it is copyrighted. It knows " +
                    std::to_string(known) +
                    " ROM files \xe2\x80\x94 the machines (][, ][+, //e, //c, //c Plus), the "
                    "card firmware and the international character sets \xe2\x80\x94 and ";
    if (missing >= known)
        s += "none of them is installed here yet.";
    else
        s += std::to_string(missing) + (missing == 1 ? " of them is" : " of them are") +
             " not installed here.";
    return s;
}

/// What follows a finished ROM download (MainWindow::finishRomDownload).
struct RomDownloadEnd {
    bool startMachine = false;   ///< no machine runs: start this install's one
    bool closePanel   = false;   ///< once it runs: put ROM Status away
};

/// A download never touches a machine that runs: the user may be in the middle
/// of something, and takes the new dumps at the next profile switch. With none
/// running, the new user had 61 ROMs and an empty screen until they found a
/// menu or restarted (2026-12-18). `saved` / `complete`: the run's outcome.
/// `openedForDownload`: ROM Status is on screen because the offer or the empty
/// screen's button opened it; a panel the user opened stays.
inline RomDownloadEnd romDownloadEnd(bool machineRuns, int saved, bool complete,
                                     bool openedForDownload)
{
    RomDownloadEnd end;
    end.startMachine = !machineRuns && saved > 0;
    end.closePanel   = end.startMachine && complete && openedForDownload;
    return end;
}

} // namespace pom2

#endif // POM2_ROM_OFFER_TEXT_H
