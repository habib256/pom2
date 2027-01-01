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

// FujiNetNetDevice — POM2's OWN `N:` network device.
//
// `N:` is a deported TCP/IP stack the guest drives with simple commands. POM2
// normally relays it to a real FujiNet, but the desktop firmware build answers
// the guest's open with success and never opens a socket ([C] observed
// 2026-08-21 on the peer's own descriptors; the same firmware opens real TCP
// for TNFS on the same machine), so relaying to that peer cannot work.
//
// When the built-in network device is enabled, POM2 serves the `N:` unit
// itself, out of host sockets. The rest of the chain — disks, CONFIG, the
// clock — still goes to the peer: the "native + relay coexisting" decision,
// docs/backlog/network.md § NETWORK-001.
//
// ── Protocol ──────────────────────────────────────────────────────────────
//
// Command bytes are ASCII letters, from the firmware's own table
// ([C] fujinet-firmware `include/fujiCommandID.h:126-137` @ 3e27b25):
//
//     'O' 0x4F  OPEN    control list carries the devicespec, e.g.
//                       "N:HTTP://THEOLDNET.COM/"
//     'C' 0x43  CLOSE
//     'S' 0x53  STATUS  4-byte reply: bytes-waiting (LE 16), connected, error
//     'R' 0x52  READ    (data itself comes back through SmartPort READ)
//     'W' 0x57  WRITE
//     'E' 0x45  GET_ERROR
//
// The firmware caps the status reply's byte count at 512 ([C] fujinet-firmware
// device/iwm/network.cpp:516-517 @ a42569f), as here: guest code sizes its buffer from that number.
//
// ── Scope, deliberately ───────────────────────────────────────────────────
//
// HTTP over plain TCP, which is what the retro web serves (theoldnet.com is
// the reason this exists). No TLS (it would mean carrying a TLS stack, and
// reimplementing the firmware's whole network stack buys nothing:
// `docs/archive/fujinet_plan.md` § 2), no SSH, no JSON parser, no `N:`
// filesystem verbs: a peer whose own `N:` works remains the way to get those
// (outside POM2's loopback fence: docs/dev/card-fujinet.md § FujiNet card: the guest side).

#ifndef POM2_FUJINET_NET_DEVICE_H
#define POM2_FUJINET_NET_DEVICE_H

#include "FujiNetNetwork.h"
#include "SocketCompat.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace pom2 {

// The kNet* command bytes live in FujiNetNetwork.h — they are protocol,
// and the card decodes them without knowing this implementation exists.

class FujiNetNetDevice : public FujiNetNetwork {
public:
    /// The firmware caps a status reply's byte count at 512 ([C] network.cpp:516-517
    /// @ a42569f) and guest code sizes its buffer from it: more would overrun the guest.
    static constexpr uint16_t kMaxStatusAvail = 512;

    ~FujiNetNetDevice();

    /// Open a devicespec: "N:HTTP://host[:port]/path" (the "N:" and the
    /// scheme are case-insensitive, as the guest usually shouts them). The
    /// whole response body is fetched and buffered — the guest then drains it
    /// with STATUS/READ, which is exactly the shape its code expects and
    /// avoids holding a socket open across an emulated machine's lifetime.
    ///
    /// THE FETCH DOES NOT HAPPEN HERE: this runs on the CPU thread with the
    /// emulator's state mutex held, and a fetch (DNS + connect + body) may
    /// take the 12 s of `deadlineMs_`, freezing machine and window. `open()`
    /// STARTS it on a worker and returns at once.
    ///
    /// The return value is therefore "accepted", not "succeeded": false only
    /// for a spec that cannot be served at all (not HTTP over plain TCP, no
    /// host, a bad port). The verdict arrives through `status()` (the guest
    /// polls STATUS until bytes are waiting, then READs), which says
    /// "connected, nothing waiting yet" while the fetch is in flight.
    /// Refused too: an open `mode` that is not a GET, and a translation other
    /// than 0-3 (the .cpp). A 301/302 is followed, each hop behind the fence.
    bool open(const std::string& devicespec, uint8_t mode = 4,
              uint8_t translation = 0) override;
    void close() override;

    /// True from `open()` until `close()`, a fetch still in flight included:
    /// the session exists, whatever its bytes are doing.
    bool isOpen() const override { pump(); return open_ || fetch_ != nullptr; }

    /// A fetch started by `open()` has not landed yet. Nothing is readable
    /// while this is true, and `status()` says "connected, 0 waiting".
    bool busy() const { pump(); return fetch_ != nullptr; }

    /// 4-byte status: bytes waiting (LE 16), connected flag, error code.
    void status(uint8_t out[4]) const override;

    /// Copy up to `n` buffered bytes out. Returns how many were copied.
    std::size_t read(uint8_t* dst, std::size_t n) override;

    /// Bytes still unread.
    std::size_t available() const override
    { pump(); return body_.size() - cursor_; }

    /// Last error, in the firmware's numbering (kNetErr*, FujiNetNetwork.h).
    uint8_t lastError() const { return error_; }

    /// Wall-clock budget for a whole fetch — DNS, connect, request and body
    /// together. A hard ceiling: a server that drip-feeds one byte just inside
    /// a per-recv timeout would keep a worker and a socket alive for ever.
    /// Lowered by the tests so the truncation rule can be pinned in under a
    /// second.
    void setFetchDeadlineMs(int ms) { deadlineMs_ = ms; }

    /// Let the guest reach 127.0.0.0/8 through the built-in `N:`.
    ///
    /// OFF by default, like W5100Device::setAllowLoopback: an `N:` OPEN is a
    /// HOST socket at a GUEST-CHOSEN address, so
    /// `N:HTTP://127.0.0.1:6503/mem?...` would reach POM2's own AI control
    /// server, which reads a loopback peer with no Origin as native. Same
    /// `uthernet_allow_loopback` opt-in as the other fences of CLAUDE.md's
    /// loopback perimeter: they only hold together.
    void setAllowLoopback(bool allow) { allowLoopback_ = allow; }

    /// Tests only: let the first address, and no redirect after it, be on
    /// loopback — a stub server can then try to send the guest back there.
    void setFirstHopLoopbackForTest(bool on) { firstHopLoopbackForTest_ = on; }

    /// Fetch workers alive in the whole process, cancelled ones included,
    /// and the cap `open()` enforces on them (see open()).
    static constexpr int kMaxInFlightFetches = 4;
    static std::atomic<int>& inFlightFetches();

private:
    /// A fetch in flight, shared with the worker that performs it.
    ///
    /// Shared rather than owned so the DEVICE can be destroyed mid-fetch:
    /// `~FujiNetCard` runs inside `SlotBus::plug()` with the emulator's state
    /// mutex held, and must not join a 12-second fetch there. The device sets
    /// `cancel` and lets go; the worker notices at its next wait slice, frees
    /// its own socket and exits. Same shape as SocketUtil.h's BoundedLookup.
    struct Fetch {
        std::mutex           mtx;
        bool                 done  = false;   ///< guarded by mtx
        bool                 ok    = false;   ///< guarded by mtx
        uint8_t              error = kNetErrGeneral;   ///< guarded by mtx
        std::vector<uint8_t> body;             ///< guarded by mtx
        std::atomic<bool>    cancel{false};
        /// Log causes (kFetchSaid* in the .cpp) this device has already
        /// reported: set before the worker starts, read-only after.
        unsigned             quiet = 0;
        /// Log causes this fetch reported; guarded by mtx, folded into the
        /// device's fetchWarned_ by harvest().
        unsigned             said  = 0;
    };

    /// The whole fetch. Static, and it touches nothing but its own `Fetch`:
    /// the device may be gone by the time it finishes.
    static void fetchInto(Fetch& out, std::string host, uint16_t port,
                          std::string path, int deadlineMs, bool allowLoopback,
                          bool firstHopLoopback);

    /// Publish a finished fetch into the readable state. Called by every
    /// accessor, which is what makes "the answer arrived" visible to a guest
    /// that is polling STATUS.
    void harvest();
    /// harvest() from a const accessor. The mutation is entirely of members
    /// this object owns and the alternative is marking six of them mutable.
    void pump() const { const_cast<FujiNetNetDevice*>(this)->harvest(); }

    int                  deadlineMs_ = 12000;
    bool                 allowLoopback_ = false;
    bool                 firstHopLoopbackForTest_ = false;
    bool                 open_   = false;
    uint8_t              error_  = 1;      ///< 1 = SUCCESS ([C] status_error_codes.h:11 @ a42569f)
    std::vector<uint8_t> body_;
    std::size_t          cursor_ = 0;
    std::string          spec_;            ///< what open() was asked for
    uint8_t              translation_ = 0; ///< the OPEN's end-of-line translation
    std::shared_ptr<Fetch> fetch_;         ///< null when nothing is in flight
    /// An unsupported devicespec has been logged. Host-side only: lives as
    /// long as the device (the card's plug), never in a session record.
    bool                 specWarned_ = false;
    /// The same rule for a fetch's failures, one bit per cause (a name that
    /// will not resolve, a fenced destination, the "failed" line): otherwise a
    /// guest re-OPENing a refused URL in a loop writes a line per lap, and the
    /// worker cap does not slow it (a refused fetch ends in microseconds).
    /// Folded in from each finished Fetch; same lifetime as specWarned_.
    unsigned             fetchWarned_ = 0;
};

}  // namespace pom2

#endif  // POM2_FUJINET_NET_DEVICE_H
