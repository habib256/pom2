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

// AdtServer — POM2 as the HOST of a real Apple II: POM2's ADTPro server
// (AdtEngine.h: the ADTPro client's disk transfers, VSDrive, Speediboot) on a
// real serial port (SerialPort.h). docs/adt_server_plan.md.
//
// One concern: the loop between a port and the engine. It runs no loop
// thread of its own (its engine starts one worker for the file work)
// — `pom2_adt` runs serve() in main, the ADTPro Server window runs it on a
// `pom2::guardedThread` (AdtHost) — and it never touches the emulated
// machine.
//
// THE LINE, as ADTPro's own server holds it ([D] ADTPro SerialTransport.java
// @ 3580637b): DTR and RTS ASSERTED once the port is open (jSSC's 4-argument
// `setParams` raises both; through a null-modem cable they are the Apple
// card's DSR, DCD and CTS — POM2's SerialPort::open lowers them for the
// FujiNet's sake, so the server raises them itself). [B] Super Serial Card
// Installation and Operating Manual (Apple, 1981) p. 48 (OCR; page image
// checked 2026-12-10): CTS, DCD and DSR "have 15K ohm pullup resistors so
// the SSC will work with devices that do not assert those signals"; [C] its
// firmware listing, $CAF7-$CAFE: `AND #$70 / CMP #$10 ;EQU IF TDR EMPTY,
// DCD, DSR, & CTS`. So an UNWIRED line is asserted; a card stops only when
// the cable carries the host's DTR/RTS there and the host drives them low
// (RS-232 negative beats the pull-ups) — which a lowered line does. RTS/CTS
// flow control only when asked
// (ADTPro's "hardware handshaking", off by default); the Speediboot loader at
// the bootstrap speed (9600 by default, the speed the user typed as Ctrl-A
// 14B), then — once its last line's pause is over and what came back
// meanwhile is flushed — the run speed (CommsThread.Worker.run:
// setSlowSpeed, sleep, flushReceiveBuffer, setFullSpeed).
//
// NOT verified on real hardware (docs/adt_server_plan.md § 4): the test
// drives it through a pseudo-terminal, which proves the plumbing and says
// nothing about a cable, a baud rate or an adapter's handshake lines.
//
// ONE IMAGE, ONE WRITER. A served volume is a file the real Apple writes
// into, so the server CLAIMS each one before it reads it (`claim`,
// ServedMediaFiles.h) and keeps the claim until serve() returns:
//   * refused at the claim: a file a drive of this process holds or saves
//     into beside its image, one another POM2 process on this computer has
//     in a drive or serves (its lock, MediaFileLock.h), and one file on both
//     of the Apple's drives;
//   * refused while served, in THIS process: every mount that obeys "one
//     image, one drive" (`pom2::imageMountedElsewhere`, MediaMount.h — the
//     drive pickers, a drop, the Disk Library, `--mount`, the AI control
//     server, a session's reopened disks), the error naming `servedBy`;
//     a slot rebuild's settings restore that takes it back empties that
//     drive again (`pom2::dropDuplicateMounts`). Read-only volumes too: the
//     rule refuses a second mount whatever its protection;
//   * refused while served, in ANOTHER POM2 process on this computer: the
//     claim holds a second lock that says "served"
//     (`pom2::mediaFileServedElsewhere`, ServedMediaFiles.h), which the same
//     rule reads — two windows may still share a MOUNTED image. A lock file
//     is advisory: where it is missed, the two writers' own checks stand —
//     the drive's commit sees another program's change and diverts the
//     guest's disk to a `.guest-…` sibling (MediaAutosave.h), and the
//     server diverts too (`VsDriveProtocol::commitBlock`): nothing lost
//     silently, the writes in two files;
//   * the //c+'s on-board 3.5" drives, which are not on the slot bus,
//     refuse a served file in `EmulationController::mount35`.
// A claim is checked against the drives AFTER it is registered, so a mount
// whose own claim already landed is seen. The one mount that runs its two
// phases on another thread (the AI control server's Disk II insert) asks
// the rule again once its image holds its claim: the server claims and
// then looks at the drives, the mount claims and then looks at the
// servers, and one of the two sees the other.

#ifndef POM2_ADT_SERVER_H
#define POM2_ADT_SERVER_H

#include "ServedMediaFiles.h"
#include "adtpro/AdtEngine.h"
#include "adtpro/AdtLink.h"
#include "adtpro/AdtVolumeClaim.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace pom2 {

class AdtServer
{
public:
    struct Config {
        std::string                port;               ///< SerialPort::open's path
        int                        baud = 115200;      ///< the run speed
        /// The Speediboot loader's speed: the one the user typed on the Apple
        /// (Ctrl-A 14B = 9600). [B] ADTPro bootstrap.apt:73, :232 @
        /// v_2_1_0: <ctrl-A>14B; "150ms pacing and 9600 baud".
        int                        bootBaud = 9600;
        bool                       hardwareFlow = false;   ///< RTS/CTS
        /// The folder the ADTPro client sees (DIR, CD, Send, Receive).
        std::string                folder;
        std::array<std::string, 2> volumes;            ///< VSDrive; "" = no volume on that drive
        std::array<bool, 2>        readOnly{false, false};
        std::shared_ptr<const AdtBootstrapFiles> bootstrap;   ///< null: no Speediboot
        /// Who serves, as a refused mount names it (ServedMediaFiles.h).
        std::string                servedBy = "the ADTPro Server (Tools > ADTPro Server), for a real Apple II";
    };

    /// One line per event worth telling the user (opened, a port error).
    using Log = std::function<void(const std::string&)>;

    /// Claim `config`'s VSDrive volumes (see the file comment); false, with
    /// `error` saying which and why, when one is refused — nothing is then
    /// held. serve() claims by itself; a caller that wants the refusal at
    /// once, on its own thread (AdtHost::start, from the window), claims
    /// first, and serve() keeps that claim for the same volumes. File I/O
    /// (the claims' locks, the `stat`s): never under `stateMutex`.
    bool claim(const Config& config, std::string& error);
    /// Give the claims up (serve() does, when it returns).
    void releaseClaims();

    /// Serve until `stop` is set or the port goes away. Returns false with
    /// `error` filled when there is nothing to serve, when a volume is
    /// refused (`claim`), when the volumes or the port cannot be opened, or
    /// when the device disappears; true on a clean stop. The claims end
    /// with it.
    bool serve(const Config& config, const std::atomic<bool>& stop,
               std::string& error, const Log& log = {});

    /// The same server over another link than a serial port — UDP
    /// (AdtUdpLink.h), the sound card (AdtAudioLink.h): claims, engine and
    /// stop exactly as serve(); `config.port`, `baud`, `bootBaud` and
    /// `hardwareFlow` are not read. The link is opened and closed here, on
    /// the calling thread.
    bool serveOn(const Config& config, AdtLink& link, const std::atomic<bool>& stop,
                 std::string& error, const Log& log = {});

    /// Type the Speediboot loader into the Apple's Monitor (AdtEngine::
    /// startLoader); any thread, while serve() runs.
    bool startLoader(std::string& error);
    /// What the engine is doing; any thread. The last values once stopped.
    AdtEngine::Status status() const { return engine_.status(); }
    /// The file VSDrive drive `drive` is really served from (the `.guest-…`
    /// copy once diverted) and whether read-only in effect; any thread.
    std::string vsDrivePath(std::size_t drive) const { return engine_.vsDrivePath(drive); }
    bool        vsDriveReadOnly(std::size_t drive) const { return engine_.vsDriveReadOnly(drive); }

    /// One read's wait for the Apple: the stop flag, the pacing and the
    /// speed switch are looked at between reads.
    static constexpr int kReadSliceMs = 5;
    /// How long the output queue may stand still before a speed change
    /// gives the unsent bytes up (SerialPort::drain). [F] POM2's own: long
    /// against a character at 300 baud (33 ms), short against a person
    /// waiting for Stop to answer.
    static constexpr int kDrainStallMs = 3000;

private:
    AdtEngine                          engine_;
    AdtVolumeClaim                     claim_;        ///< AdtVolumeClaim.h
};

} // namespace pom2

#endif // POM2_ADT_SERVER_H
