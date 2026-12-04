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

// AdtServer — POM2 as the HOST of a real Apple II: the VSDrive block
// protocol (VsDriveProtocol.h, the one POM2 serves to its own emulated
// Super Serial Card) on a real serial port (SerialPort.h). The Apple runs a
// VSDrive driver and sees the host's .po / .hdv images as two ProDOS drives.
// Step 1 of docs/adt_server_plan.md.
//
// One concern: the loop between a port and the protocol. It owns no thread
// — `pom2_adt` runs serve() in main, a window will run it on a
// `pom2::guardedThread` — and it never touches the emulated machine.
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

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace pom2 {

class AdtServer
{
public:
    struct Config {
        std::string                port;               ///< SerialPort::open's path
        int                        baud = 115200;
        std::array<std::string, 2> volumes;            ///< "" = no volume on that drive
        std::array<bool, 2>        readOnly{false, false};
        /// Who serves, as a refused mount names it (ServedMediaFiles.h).
        std::string                servedBy = "the Real hardware server (Tools > Real hardware)";
    };

    /// What the server has done so far; read from any thread.
    struct Counters {
        std::atomic<uint64_t> bytesIn{0}, bytesOut{0};
        std::atomic<uint64_t> requests{0};             ///< complete requests answered
        std::atomic<uint64_t> dropped{0};              ///< half-sent requests abandoned
    };

    /// A request left half-sent is dropped after this much silence, so that
    /// the next one is not swallowed as its tail (a cable pulled, the Apple
    /// reset in the middle of a block). [F] One second is a judgement: a
    /// VSDrive client sends its 5 or 518 bytes back to back, and at 300 baud
    /// a byte is 33 ms.
    static constexpr int kStaleRequestMs = 1000;

    /// One line per event worth telling the user (opened, a port error).
    using Log = std::function<void(const std::string&)>;

    /// Claim `config`'s volumes (see the file comment); false, with `error`
    /// saying which and why, when one is refused — nothing is then held.
    /// serve() claims by itself; a caller that wants the refusal at once, on
    /// its own thread (AdtHost::start, from the window), claims first, and
    /// serve() keeps that claim for the same volumes. File I/O (the claims'
    /// locks, the `stat`s): never under `stateMutex`.
    bool claim(const Config& config, std::string& error);
    /// Give the claims up (serve() does, when it returns).
    void releaseClaims();

    /// Serve until `stop` is set or the port goes away. Returns false with
    /// `error` filled when a volume is refused (`claim`), when the volumes
    /// or the port cannot be opened, or when the device disappears; true on
    /// a clean stop. The claims end with it.
    bool serve(const Config& config, const std::atomic<bool>& stop,
               std::string& error, const Log& log = {});

    const Counters& counters() const { return counters_; }

private:
    Counters                           counters_;
    std::array<ServedMediaFileHold, 2> claims_;
    std::array<std::string, 2>         claimedFor_;   ///< the volumes `claims_` hold
    bool                               claimed_ = false;
};

} // namespace pom2

#endif // POM2_ADT_SERVER_H
