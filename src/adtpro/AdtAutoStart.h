// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// AdtAutoStart — ADTPro started on the Apple II INSIDE POM2 with one button
// (the ADTPro Server window, step 3): what a person types and clicks for an
// Apple II that has no ADTPro disk, done in order by the machine itself.
//
//   serial    IN#<slot> Return, Ctrl-A <code>B (Return but on a //c), wait
//             for the keys to be taken, then the server's start-up program
//             (Speediboot: the loader, ProDOS, the client).
//   cassette  CALL -151 Return; ProDOS played while its Monitor line reads
//             it; 2003G; the chosen ADTPro client played the same way; 800G.
//
// [B] The keys and their order: ADTPro's own pages (D. Schmidt), "Starting
// from bare metal" — serial, bootstrap.apt:69-81 @ v_2_1_0 = 31227fe4;
// audio, bootstrapaudio.apt:129-215 @ 3580637b, whose 2003G at :182 is
// also the 2.1.0 server's dialog (messagesOrig.properties:147 @ v_2_1_0;
// the 2.1.0 tag's page still says 2000G, AdtAudioBootstrap.h). The waits
// are POM2's: a line typed
// is taken when the paste queue is empty (Keyboard's line-at-a-time hold
// lets the next line go only once the screen has settled), then a margin;
// [F] the margins (1 s, 8 s after 2003G for ProDOS to move itself) are the
// ones adt_speediboot and adt_cassette run with, not measured minimums.
//
// No user interface and no machine: a Driver does the typing, the playing
// and the start-up program, and gives the time — the window's
// (AdtMachineAccess) or a test's (adt_speediboot, adt_cassette). The Apple
// II must be at the ] prompt with nothing loaded: that is left to the user,
// whose program it may be.

#ifndef POM2_ADT_AUTO_START_H
#define POM2_ADT_AUTO_START_H

#include "adtpro/AdtAudioBootstrap.h"

#include <cstddef>
#include <string>
#include <vector>

namespace pom2 {

class AdtAutoStart
{
public:
    class Driver
    {
    public:
        virtual ~Driver() = default;
        /// Type keys on the Apple II ("\r" is Return); false when refused.
        virtual bool type(const std::string& keys) = 0;
        /// Keys typed and not yet read by the Apple II.
        virtual std::size_t keysPending() = 0;
        /// The serial server's start-up program (AdtEngine::startLoader).
        virtual bool startLoader(std::string& error) = 0;
        /// Queue a bootstrap file on the cassette line (sendFile).
        virtual bool play(AdtAudioBoot which, std::string& error) = 0;
        /// A file is waiting for the Apple II or being read.
        virtual bool playing() = 0;
        /// Seconds, of the machine's time where it can be had.
        virtual double now() = 0;
    };

    struct Step {
        enum class Kind { Type, Settle, Loader, Play, Played };
        Kind         kind = Kind::Type;
        std::string  keys;            ///< Type
        double       seconds = 0.0;   ///< Settle: the margin once the keys are taken
        AdtAudioBoot boot = AdtAudioBoot::ProDOS;   ///< Play
        std::string  say;             ///< what the window shows while it runs
    };

    /// The serial way: `slot` of the serial card, `code` the Ctrl-A speed
    /// code (AdtProServerPanel::sscBaudCode), `iic` a //c's port.
    static std::vector<Step> serial(int slot, int code, bool iic);
    /// The cassette way, with the client chosen; the Monitor lines come
    /// from the files (AdtAudioBootFile::readCommand / runCommand).
    static std::vector<Step> cassette(const AdtAudioBootFile& prodos, const AdtAudioBootFile& client,
                                      AdtAudioBoot clientWhich);

    void begin(std::vector<Step> steps, double now);
    /// Advance as far as it can now; call often (each frame). True while
    /// running.
    bool advance(Driver& driver);
    void cancel();
    /// Stop with a reason the caller found (the server went away).
    void fail(const std::string& why) { error_ = why; cancel(); }

    bool running() const { return next_ < steps_.size(); }
    /// What it is doing ("" when idle), and why it stopped (a refusal, a
    /// step that waited past its limit).
    const std::string& state() const { return state_; }
    const std::string& error() const { return error_; }
    /// It ran to the end since the last begin().
    bool finished() const { return finished_; }

    /// The longest any one step waits before it gives up.
    static constexpr double kStepLimitSeconds = 600.0;

private:
    std::vector<Step> steps_;
    std::size_t       next_ = 0;
    double            stepStart_ = 0.0;
    double            settledAt_ = -1.0;   ///< Settle: when the keys were all taken
    std::string       state_, error_;
    bool              finished_ = false;
};

} // namespace pom2

#endif // POM2_ADT_AUTO_START_H
