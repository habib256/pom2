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

// SpOverSlipLink implementation. See the header for the wire format and the
// threading contract.

#include "SpOverSlipLink.h"

#include "Logger.h"
#include "ThreadGuard.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace pom2 {

namespace {

/// Poll interval while looking for a peer. Short enough that plugging a
/// FujiNet in feels immediate, long enough that an idle POM2 is not spinning.
constexpr int kPeerPollMs = 200;
/// The bound of the worker's graceful close of a peer it dropped.
constexpr int kCloseDrainMs = 200;

/// The 11-byte request header every command shares.
constexpr std::size_t kRequestHeaderBytes = 11;
/// Response header: sequence number + status.
constexpr std::size_t kResponseHeaderBytes = 2;

/// A SmartPort DIB (Status code $03) as the spec's referenced manuals lay it
/// out: 4 bytes general status (status byte + 3-byte block count), a 1-byte
/// ID string length, 16 bytes of ID string, then type/subtype/version.
constexpr std::size_t kDibMinBytes = 21;

/// POM2_TRACE_FUJINET=1 turns on a per-call trace of everything crossing the
/// relay. This subsystem has three moving parts in two processes — the guest,
/// POM2, and a peer that may be a desktop build or a board on USB — and when
/// something does not work the only question that matters is WHICH of them
/// went quiet. Resolved once: the check is on the per-call path.
bool traceEnabled()
{
    static const bool on = [] {
        const char* v = std::getenv("POM2_TRACE_FUJINET");
        return v && *v && *v != '0';
    }();
    return on;
}

/// Names for the commands the trace prints, so a log line reads as protocol
/// rather than as hex.
const char* commandName(uint8_t c)
{
    switch (c) {
    case kSpStatus:     return "STATUS";
    case kSpReadBlock:  return "READ_BLOCK";
    case kSpWriteBlock: return "WRITE_BLOCK";
    case kSpFormat:     return "FORMAT";
    case kSpControl:    return "CONTROL";
    case kSpInit:       return "INIT";
    case kSpOpen:       return "OPEN";
    case kSpClose:      return "CLOSE";
    case kSpRead:       return "READ";
    case kSpWrite:      return "WRITE";
    default:            return "?";
    }
}

} // namespace

SpOverSlipLink::SpOverSlipLink() = default;

SpOverSlipLink::~SpOverSlipLink() { stop(); }

// ── Transport selection ──────────────────────────────────────────────────

void SpOverSlipLink::setTcpMode(uint16_t port)
{
    const bool wasRunning = isRunning();
    stop();
    mode_    = Mode::Tcp;
    tcpPort_ = port;
    if (wasRunning) { std::string err; start(err); }
}

void SpOverSlipLink::setSerialMode(std::string devicePath, int baud)
{
    const bool wasRunning = isRunning();
    stop();
    mode_       = Mode::Serial;
    serialPath_ = std::move(devicePath);
    serialBaud_ = baud;
    if (wasRunning) { std::string err; start(err); }
}

void SpOverSlipLink::setOff()
{
    stop();
    mode_ = Mode::Off;
}

bool SpOverSlipLink::start(std::string& errOut)
{
    if (running_.load()) return true;
    if (mode_ == Mode::Off) { errOut = "FujiNet link is disabled"; return false; }

    stopFlag_.store(false);

    if (mode_ == Mode::Tcp) {
        auto tcp = std::make_unique<SpTcpTransport>(tcpPort_);
        if (!tcp->startListening(errOut)) {
            std::lock_guard<std::mutex> lk(stateMtx_);
            lastError_ = errOut;
            return false;
        }
        // Under callMtx_ THEN transportMtx_ (the documented order): the CPU
        // thread's transact reads transport_ under callMtx_, the status
        // readers on the UI thread under transportMtx_ (bug hunt 2026-12-10:
        // the CPU-thread reader was unordered with this store).
        std::lock_guard<std::mutex> callLk(callMtx_);
        std::lock_guard<std::mutex> lk(transportMtx_);
        transport_ = std::move(tcp);
    } else {
        std::lock_guard<std::mutex> callLk(callMtx_);
        std::lock_guard<std::mutex> lk(transportMtx_);
        transport_ = std::make_unique<SpSerialTransport>(serialPath_, serialBaud_);
    }

    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        lastError_.clear();
    }
#ifdef __EMSCRIPTEN__
    // No pthreads in the browser: the spawn would abort() the module.
    errOut = "FujiNet needs a worker thread, which the browser build has not";
    return false;
#else
    running_.store(true);
    if (pom2::startGuardedThread(worker_, "FujiNet", [this] { workerLoop(); })) return true;
    // Refused by the system: not running, and the listener given back (stop()
    // with no worker resets the transport), or the next start() would say yes.
    running_.store(false);
    stop();
    errOut = "the system refused a thread for the FujiNet link";
    std::lock_guard<std::mutex> lk(stateMtx_);
    lastError_ = errOut;
    return false;
#endif
}

void SpOverSlipLink::stop()
{
    if (!running_.load() && !worker_.joinable()) {
        std::lock_guard<std::mutex> callLk(callMtx_);
        {
            std::lock_guard<std::mutex> tl(transportMtx_);
            transport_.reset();
        }
        rx_.reset();
        imageMounted_.fill(false);
        return;
    }
    stopFlag_.store(true);
    // Wake a worker parked in accept()/poll() WITHOUT closing anything under
    // it — the descriptor must stay alive until the thread is gone.
    if (transport_) transport_->shutdown();
    if (worker_.joinable()) worker_.join();
    running_.store(false);

    // The join settles the WORKER; it says nothing about the CPU thread. A
    // guest SmartPort call can be inside transact() at this instant, holding
    // a raw `SpTransport*` — so destroying the transport from here without
    // `callMtx_` is a use-after-free. It was survivable only by accident:
    // the panel's stop ran under the emulator's stateMutex, which the CPU
    // thread also holds for the whole SmartPort call, so the two could never
    // overlap. Moving that stop off stateMutex (NetworkCoordinator, so a 2 s
    // helper teardown stops freezing the machine) removed the accident, and
    // this mutex is what replaces it.
    //
    // AFTER the join, never before: the worker reaches transact() through
    // enumerateDevices(), so holding callMtx_ across the join would park the
    // two threads on each other.
    std::lock_guard<std::mutex> callLk(callMtx_);

    // Only now is it safe to tear the transport down: nothing else can be
    // inside it.
    if (transport_) {
        transport_->dropPeer();
        if (auto* tcp = dynamic_cast<SpTcpTransport*>(transport_.get()))
            tcp->stopListening();
    }
    {
        // The readers hold nothing but this while they call isOpen() /
        // describe(), so it is granted immediately — and it is what makes the
        // reset below safe against them. Lock order callMtx_ → transportMtx_.
        std::lock_guard<std::mutex> tl(transportMtx_);
        transport_.reset();
    }

    // Same invariant peerLostLocked() documents, for the same reason: a peer
    // that left the framer mid-frame (partial packet, then silence past the
    // timeout) would otherwise have its stale body glue onto the FIRST $C0 of
    // the next peer after a stop/start, costing that peer one whole frame.
    // Safe here — the worker is joined, so no other thread is inside the link.
    rx_.reset();
    imageMounted_.fill(false);

    std::lock_guard<std::mutex> lk(stateMtx_);
    devices_.clear();
}

// ── Worker ───────────────────────────────────────────────────────────────

void SpOverSlipLink::workerLoop()
{
    workerId_.store(std::this_thread::get_id());
    while (!stopFlag_.load()) {
        SpTransport* t = transport_.get();
        if (!t) break;
        // A peer this thread dropped (peerLostLocked) is closed here, where
        // no lock is held: the wait for its FIN must not reach the CPU thread.
        t->finishRetired(kCloseDrainMs);

        if (!t->isOpen()) {
            if (t->pollForPeer(kPeerPollMs)) {
                if (stopFlag_.load()) {
                    t->dropPeer();
                    break;
                }
                // A peer just appeared. Enumerating immediately is safe even
                // for a board that is still booting: enumerateDevices()
                // retries the sweep.
                enumerateDevices();
            } else if (!stopFlag_.load() && mode_ == Mode::Serial) {
                // A serial pollForPeer does not wait on anything (the device
                // node is either there or not), so pace the retry ourselves
                // rather than spinning a core looking for an unplugged board.
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(kPeerPollMs));
            }
            continue;
        }

        // Peer is attached and the CPU thread owns the conversation. The
        // worker still owns peer LIFETIME (fujinet_plan.md §6.4), so it has to
        // probe: relying on the CPU thread's failed reads means a peer that
        // closes while the guest sits at the BASIC prompt is never noticed —
        // isOpen() stays true forever, the panel keeps naming a corpse, and
        // because pollForPeer() is gated behind !isOpen() a replacement peer
        // waits unaccepted in the listen backlog until the guest happens to
        // issue a SmartPort call. The probe peeks without consuming, so it
        // cannot steal a byte from an in-flight transact().
        if (!t->checkPeerAlive()) {
            log().info("FujiNet", "SP-over-SLIP peer went away while idle");
            handlePeerLost();
            continue;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kPeerPollMs));
    }
    workerId_.store(std::thread::id{});
}

void SpOverSlipLink::enumerateDevices()
{
    // The worker calls this the moment a peer appears, so it is the natural
    // place to start the clock on that peer's session.
    notePeerConnected();

    // SmartPort daisy-chain enumeration: INIT unit 1, then 2, … The firmware
    // answers the LAST device's INIT with $FF (ENDOFCHAIN) — that device
    // exists and has its bus ID — and sends nothing at all for an INIT once
    // every device has one ([C] fujinet-firmware lib/bus/iwm/iwm.cpp
    // handle_init :743-770 @ v1.5.2 a42569f, :880-896 @ 3e27b25 and master
    // 8fde0c2c). So
    // the unit answering $FF is registered, then the walk stops. The AppleWin
    // fork registers it too (Listener::create_connection @ 67a5056); POM2
    // called that "one high" and dropped the last device until 2026-12-03.
    std::vector<SpDevice> found;

    for (uint8_t unit = 1; unit <= kMaxUnits; ++unit) {
        // Once per unit, because a sweep is up to kMaxUnits round trips and
        // `stop()` joins this thread. A peer that answers every INIT but is
        // slow about it — or one that answers INIT and drops the DIB STATUS,
        // where the consecutive-timeout guard never trips because each INIT
        // resets it — costs one timeout per unit, and with the panel's 5 s
        // maximum that is minutes of a stop() that cannot return. Bail with
        // whatever has been found; stop() clears `devices_` anyway.
        if (stopFlag_.load()) return;
        Response r = init(unit);

        if (!r.replied) {
            // A board that just enumerated its USB endpoint may not have its
            // firmware up yet, and a live board can be slow on ONE unit while
            // it brings its own device stack up. Retry before concluding
            // anything — for every unit, not just the first.
            for (int attempt = 0; attempt < 2 && !r.replied; ++attempt) {
                // Sliced, so a stop() lands INSIDE the retry pause rather
                // than after it — this pause is on the path stop() joins.
                for (int slept = 0; slept < 200; slept += 25) {
                    if (stopFlag_.load()) return;
                    std::this_thread::sleep_for(std::chrono::milliseconds(25));
                }
                if (stopFlag_.load()) return;
                r = init(unit);
            }
        }
        if (!r.replied) {
            if (found.empty()) {
                // Nothing answered at all — there is no peer to talk to. The
                // third unanswered INIT already dropped it, inside transact()
                // (kMaxConsecutiveTimeouts); this is for the other ways here.
                // Either way workerLoop() closes it gracefully.
                handlePeerLost();
                return;
            }
            // Units already answered, so the peer is ALIVE and merely slow on
            // this one. Dropping the connection here used to throw away every
            // device found so far (the publish below is never reached), after
            // which the worker reconnected, hit the same slow unit and dropped
            // again — a livelock where the panel and the guest both saw ZERO
            // devices for ever, and where the serial transport reopened the
            // CDC device several times a second, driving the ESP32's
            // auto-reset line. Raising kMaxUnits 8 -> 32 made this far easier
            // to hit. Keep what answered and stop the sweep.
            log().warn("FujiNet", "unit " + std::to_string(unit) +
                                  " did not answer within " +
                                  std::to_string(timeoutMs()) + " ms — keeping the " +
                                  std::to_string(found.size()) +
                                  " device(s) already enumerated");
            break;
        }
        // The LAST device answers $FF and is a device like the others: it
        // was dropped until 2026-12-03 (a FujiNet's MODEM never appeared, and
        // a one-device peer looked empty). Any other non-zero status ends the
        // walk with nothing to register.
        const bool lastOfChain = r.status == kSpEndOfChain;
        if (r.status != kSpOk && !lastOfChain) break;

        SpDevice dev;
        dev.unit = unit;

        // Ask for the DIB so the panel can name the device. A failure here is
        // not fatal: the unit exists and works, we just have no label.
        const Response dib = status(unit, 0x03);
        if (dib.ok() && dib.data.size() >= kDibMinBytes) {
            dev.blocks = static_cast<uint32_t>(dib.data[1]) |
                         (static_cast<uint32_t>(dib.data[2]) << 8) |
                         (static_cast<uint32_t>(dib.data[3]) << 16);
            const std::size_t nameLen = std::min<std::size_t>(dib.data[4], 16);
            dev.name.assign(reinterpret_cast<const char*>(dib.data.data() + 5),
                            nameLen);
            while (!dev.name.empty() && dev.name.back() == ' ') dev.name.pop_back();
            if (dib.data.size() >= 22) dev.type    = dib.data[21];
            if (dib.data.size() >= 23) dev.subtype = dib.data[22];
        }
        if (traceEnabled())
            log().info("FujiNet",
                       "  unit " + std::to_string(unit) + " \"" + dev.name +
                       "\" type=" + std::to_string(dev.type) +
                       " blocks=" + std::to_string(dev.blocks));
        found.push_back(dev);
        if (lastOfChain) break;
    }

    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        devices_ = found;
    }
    log().info("FujiNet", "enumerated " + std::to_string(found.size()) +
                              " SmartPort device(s) on " + describe());
}

namespace {
/// Say it once, with the count, on the way out of a call. Logging per bad
/// byte turned a garbling peer into hundreds of stderr writes under the
/// Logger mutex while the emulator's state mutex was held.
void noteTruncatedFrames(unsigned n)
{
    if (!n) return;
    log().warn("FujiNet", "discarded " + std::to_string(n) +
                          " truncated SP-over-SLIP frame(s) during one call");
}
}  // namespace

void SpOverSlipLink::peerLostLocked()
{
    // A peer dying is the single most consequential event in this subsystem
    // and it used to slip past as one INFO line among hundreds: every symptom
    // downstream (the guest's "FujiNet not found", a boot that reads no
    // blocks, a control call answered "no device") is really this, seen
    // later and from further away. So say it LOUDLY and say how long it
    // lasted and how much work it did — a peer that dies after two calls is a
    // different bug from one that dies after ten thousand.
    // Snapshot and clear the whole triple under ONE lock: the worker can be
    // in notePeerConnected() at the same moment (this path runs on the CPU
    // thread too, via transact()), and reading the timestamp outside the
    // mutex that guards its counters is what paired one peer's connect with
    // another's loss.
    bool     hadPeer  = false;
    long long secs    = 0;
    uint64_t calls    = 0;
    uint64_t timeouts = 0;
    {
        std::lock_guard<std::mutex> sl(statsMtx_);
        if (peerSince_ != std::chrono::steady_clock::time_point{}) {
            hadPeer  = true;
            secs     = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::steady_clock::now() - peerSince_).count();
            calls    = stats_.calls    - peerCallsAtConnect_;
            timeouts = stats_.timeouts - peerTimeoutsAtConnect_;
            peerSince_ = {};
        }
    }
    if (hadPeer) {
        log().warn("FujiNet",
                   "peer LOST after " + std::to_string(secs) + " s — " +
                   std::to_string(calls) + " call(s) served, " +
                   std::to_string(timeouts) + " timeout(s)");
    }

    consecutiveTimeouts_ = 0;      // a replacement peer starts with a clean slate
    imageMounted_.fill(false);
    // Devices first, socket second. isConnected() reads the transport and
    // deviceCount() reads devices_ under a different mutex, so the order
    // here is the only thing that keeps an observer from seeing "not
    // connected, two devices" in between — which the panel would show, and
    // which sp_over_slip_link caught once on a slow macOS runner (the
    // worker's dropPeer() landed, the test's poll saw it, and the clear was
    // still a few instructions away).
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        devices_.clear();
    }
    // On the worker the peer is only detached here (callMtx_ is held) and
    // closed gracefully by workerLoop(). On the CPU thread the close is
    // abrupt: that thread never waits for a peer that stopped answering.
    if (transport_) {
        if (workerId_.load() == std::this_thread::get_id()) transport_->retirePeer();
        else transport_->dropPeer();
    }
    // Bytes from the dead peer must not glue themselves to the first packet
    // of the next one.
    rx_.reset();
}

void SpOverSlipLink::notePeerConnected()
{
    // Under statsMtx_ with the counters it is reported next to. The worker
    // writes it here while the CPU thread can be reading and clearing it in
    // peerLostLocked() (transact() calls that path when a write to a
    // just-reset connection fails), so an unlocked store was a real race —
    // and the symptom was a "peer LOST after <nonsense> s" line pairing one
    // peer's connect with another's loss.
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> sl(statsMtx_);
    peerSince_             = now;
    peerCallsAtConnect_    = stats_.calls;
    peerTimeoutsAtConnect_ = stats_.timeouts;
}

void SpOverSlipLink::handlePeerLost()
{
    std::lock_guard<std::mutex> lk(callMtx_);
    peerLostLocked();
}

// ── State ────────────────────────────────────────────────────────────────

// The three status readers. All of them dereference `transport_`, all of them
// run on threads that do not own it, and all three therefore take
// `transportMtx_` — see the header for why that is a mutex of its own and not
// `callMtx_`.

bool SpOverSlipLink::isConnected() const
{
    std::lock_guard<std::mutex> lk(transportMtx_);
    return transport_ && transport_->isOpen();
}

std::string SpOverSlipLink::describe() const
{
    std::lock_guard<std::mutex> lk(transportMtx_);
    if (!transport_) return "off";
    return transport_->describe();
}

std::string SpOverSlipLink::lastError() const
{
    {
        std::lock_guard<std::mutex> lk(stateMtx_);
        if (!lastError_.empty()) return lastError_;
    }
    // A serial transport's open failures are the interesting ones (device
    // missing, permission denied) and it keeps its own text.
    std::lock_guard<std::mutex> lk(transportMtx_);
    if (auto* ser = dynamic_cast<SpSerialTransport*>(transport_.get()))
        return ser->lastError();
    return std::string{};
}

std::vector<SpDevice> SpOverSlipLink::devices() const
{
    std::lock_guard<std::mutex> lk(stateMtx_);
    return devices_;
}

std::size_t SpOverSlipLink::deviceCount() const
{
    std::lock_guard<std::mutex> lk(stateMtx_);
    return devices_.size();
}

SpOverSlipLink::Stats SpOverSlipLink::stats() const
{
    std::lock_guard<std::mutex> lk(statsMtx_);
    return stats_;
}

void SpOverSlipLink::setTimeoutMs(int ms)
{
    timeoutMs_.store(std::max(kMinTimeoutMs, std::min(kMaxTimeoutMs, ms)));
}

// ── The round trip ───────────────────────────────────────────────────────

uint8_t SpOverSlipLink::nextSequence()
{
    // Skip 0 so a zeroed buffer can never look like a valid sequence number.
    if (++sequence_ == 0) sequence_ = 1;
    return sequence_;
}

namespace {
/// Consecutive unanswered calls before the peer is declared lost. Three, not
/// one: a single timeout is an ordinary hiccup on a busy helper, and dropping
/// a live peer for one slow reply would be its own bug. Three at the 250 ms
/// default is 0.75 s of freeze before the link goes quiet — bounded, and after
/// that every call fails instantly instead of costing another quarter second.
constexpr unsigned kMaxConsecutiveTimeouts = 3;

// FujiNet's TNFS operations can spend seconds resolving a host, negotiating
// TCP/UDP, or reading a remote directory. The ordinary 250 ms SmartPort
// budget is right for local block I/O but made CONFIG lose the peer just as
// it opened an online host. These are FujiNet's published command codes.
// Keep the longer budget on the calls that actually touch remote storage.
bool isRemoteFujiCall(uint8_t command, uint8_t code)
{
    if (command == kSpStatus)
        return code == 0xF6 || code == 0xE5; // READ_DIR_ENTRY/POSITION
    if (command != kSpControl) return false;
    return (code >= 0xF5 && code <= 0xF9) // close/read/open dir, mount image/host
        || code == 0xE9             // unmount image can close a TNFS file
        || (code >= 0xE4 && code <= 0xE7) // seek/position, unmount, new disk
        || code == 0xD8 || code == 0xD7;  // copy file, mount all
}
constexpr int kRemoteFujiTimeoutMs = 5000;
// One call to the peer's own N: device. [C] fujinet-firmware v1.5.2 a42569f:
// lib/device/iwm/network.cpp opens inside CONTROL 'O', and TCP.cpp:335 lets the
// connect run 5000 ms, so its refusal comes just after five seconds; HTTP.cpp
// runs its transaction inside STATUS, READ or CLOSE. A 20 s HTTP stall
// (mgHttpClient.h:14) is NOT waited out: the machine is stopped meanwhile.
constexpr int kNetworkTimeoutMs = 6000;
}  // namespace

bool SpOverSlipLink::isNetworkCall(uint8_t command, uint8_t unit, uint8_t code) const
{
    // General status and the DIB are answered from memory, as are INIT and OPEN.
    if (command == kSpStatus ? (code == 0x00 || code == 0x03)
                             : command != kSpControl && command != kSpRead &&
                               command != kSpWrite && command != kSpClose)
        return false;
    std::lock_guard<std::mutex> lk(stateMtx_);
    for (const SpDevice& d : devices_)
        if (d.unit == unit) return d.type == kSpTypeNetwork || d.name == "NETWORK";
    return false;
}

SpOverSlipLink::Response
SpOverSlipLink::transact(uint8_t command, uint8_t paramCount, uint8_t unit,
                         const uint8_t fields[5],
                         const uint8_t* data, std::size_t dataLen,
                         int maxBudgetMs)
{
    // Read the transport UNDER callMtx_, never before it. stop() destroys it
    // with this same mutex held, so a pointer sampled outside the lock can be
    // dangling by the time the lock is granted — the window the emulator's
    // stateMutex used to hide.
    std::lock_guard<std::mutex> lk(callMtx_);
    return transactLocked(command, paramCount, unit, fields, data, dataLen,
                          maxBudgetMs);
}

SpOverSlipLink::Response
SpOverSlipLink::transactLocked(uint8_t command, uint8_t paramCount, uint8_t unit,
                               const uint8_t fields[5],
                               const uint8_t* data, std::size_t dataLen,
                               int maxBudgetMs)
{
    Response out;
    SpTransport* t = transport_.get();
    if (!t || !t->isOpen()) return out;      // replied = false → no device

    const uint8_t seq = nextSequence();

    uint8_t header[kRequestHeaderBytes] = {};
    header[0] = seq;
    header[1] = command;
    header[2] = paramCount;
    header[3] = unit;
    header[4] = 0x00;                        // reserved
    header[5] = 0x00;
    std::memcpy(header + 6, fields, 5);

    std::vector<uint8_t> packet;
    packet.reserve(kRequestHeaderBytes + dataLen);
    packet.insert(packet.end(), header, header + kRequestHeaderBytes);
    if (data && dataLen) packet.insert(packet.end(), data, data + dataLen);

    if (traceEnabled()) {
        // The packet bytes, not just a summary: when a peer dies mid-session
        // the only useful question is what the LAST request looked like, and
        // a summary cannot answer it.
        std::string hex;
        for (std::size_t i = 0; i < packet.size() && i < 24; ++i) {
            char b[4];
            std::snprintf(b, sizeof b, "%02X ", packet[i]);
            hex += b;
        }
        log().info("FujiNet", std::string("-> ") + commandName(command) +
                   " unit=" + std::to_string(unit) +
                   " code=" + std::to_string(fields[0]) +
                   " len=" + std::to_string(packet.size()) + " : " + hex);
    }

    txBuf_.clear();
    SlipFramer::encode(packet, txBuf_);

    {
        std::lock_guard<std::mutex> sl(statsMtx_);
        ++stats_.calls;
        stats_.bytesOut += txBuf_.size();
    }

    // ONE budget for the whole call, write half included. The read loop below
    // already honoured `timeoutMs_`; the write did not, and carried a fixed
    // 2 s deadline of its own on top of it — see SpTransport::
    // setWriteDeadlineMs for what that cost the machine.
    const int configuredMs = timeoutMs_.load();
    // After CONFIG mounts an image, its SmartPort block requests may read a
    // TNFS file. They need the same network budget as directory operations.
    const bool blockIo = command == kSpReadBlock || command == kSpWriteBlock;
    const bool mountedBlockIo = blockIo && unit >= 1 && unit <= imageMounted_.size() &&
        imageMounted_[unit - 1];
    const bool networkCall = isRemoteFujiCall(command, fields[0]) || mountedBlockIo;
    int budgetMs = networkCall
        ? std::max(configuredMs, kRemoteFujiTimeoutMs) : configuredMs;
    // Once per silence: after an unanswered call the next ones get the local
    // budget until the peer speaks, so a dead peer costs the guest 6 s plus two
    // local budgets (6.5 s by default) before the link drops it, not 18 s.
    if (consecutiveTimeouts_ == 0 && isNetworkCall(command, unit, fields[0]))
        budgetMs = std::max(budgetMs, kNetworkTimeoutMs);
    if (maxBudgetMs > 0) budgetMs = std::min(budgetMs, maxBudgetMs);
    t->setWriteDeadlineMs(budgetMs);

    // ARMED BEFORE THE WRITE, and that is the whole point of "one budget".
    // Started after writeAll returned, the read half got a FRESH budgetMs on
    // top of whatever the write had just spent, so a peer that accepts the
    // connection and stops reading cost `write + read` — with the panel's 5 s
    // maximum that is the TCP transport's 2 s write cap plus 5 s of read =
    // 7000 ms of the CPU thread inside one `$C0n2` access, holding
    // stateMutex, which is exactly the number the comment on
    // SpTransport::setWriteDeadlineMs says was eliminated. On the serial
    // transport, which does not cap its write deadline at 2 s, it was 10 s.
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(budgetMs);

    // Every exchange starts the framer clean. A reply is returned as soon as
    // it completes, and the rest of that read is not fed — so the framer was
    // left inside the next frame, and a stale frame split across two reads
    // came back as one whose first TAIL byte was taken for the sequence
    // number (bug hunt 2026-11-17). Idle ignores everything up to a $C0, so
    // a leftover tail is skipped up to its closer, which only opens an empty
    // frame; nothing of ours can be in flight before our own request.
    rx_.reset();

    if (!t->writeAll(txBuf_.data(), txBuf_.size())) {
        peerLostLocked();          // callMtx_ is ours right now
        return out;
    }

    // Wait for OUR response. The deadline covers the whole exchange, not each
    // read, so a peer dribbling bytes cannot extend the stall indefinitely.

    uint8_t buf[1024];
    unsigned truncated = 0;                  // reported once, when we leave
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            noteTruncatedFrames(truncated);
            {
                std::lock_guard<std::mutex> sl(statsMtx_);
                ++stats_.timeouts;
            }
            // A peer that accepts writes and never answers is gone in every
            // way that matters here. Declaring it lost closes the socket, so
            // the next call returns at the isOpen() gate instead of paying
            // another `timeoutMs_` — which is the difference between a boot
            // that stalls once and one that stalls on every block.
            if (++consecutiveTimeouts_ >= kMaxConsecutiveTimeouts) {
                log().warn("FujiNet",
                           "peer stopped answering (" +
                           std::to_string(consecutiveTimeouts_) +
                           " consecutive timeouts) — dropping the link so "
                           "calls fail fast instead of freezing the machine");
                peerLostLocked();            // callMtx_ is ours right now
            }
            return out;                      // replied = false
        }
        const int waitMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
                .count());

        const int got = t->readSome(buf, sizeof(buf), waitMs > 0 ? waitMs : 1);
        if (got < 0) { noteTruncatedFrames(truncated); peerLostLocked(); return out; }
        if (got == 0) continue;              // nothing yet; deadline re-checked

        {
            std::lock_guard<std::mutex> sl(statsMtx_);
            stats_.bytesIn += static_cast<uint64_t>(got);
        }

        for (int i = 0; i < got; ++i) {
            switch (rx_.feed(buf[static_cast<std::size_t>(i)])) {
            case SlipFramer::Feed::NeedMore:
                break;

            case SlipFramer::Feed::Truncated:
                // A frame cut short — exactly what a guest reset mid-transfer
                // looks like. Not fatal: resync and keep waiting for ours.
                //
                // Counted always, logged ONCE per call. The framer reports
                // this for every $DB not followed by an escape byte, so a
                // garbling peer sending `C0 DB 00` over and over produced one
                // unthrottled stderr write per three bytes — each under
                // Logger's mutex while callMtx_ and the emulator's state mutex
                // are both held, for the whole 250 ms budget. Hundreds of
                // syscalls stalling the emulated CPU, to say the same sentence
                // hundreds of times.
                ++truncated;
                break;

            case SlipFramer::Feed::Frame: {
                const auto& f = rx_.frame();
                if (f.size() < kResponseHeaderBytes) break;   // runt, ignore
                if (f[0] != seq) {
                    // THE reason the sequence number exists: a response left
                    // over from before a guest reset. Drop it and keep
                    // waiting for the one we asked for.
                    std::lock_guard<std::mutex> sl(statsMtx_);
                    ++stats_.stale;
                    break;
                }
                out.replied = true;
                out.status  = f[1];
                consecutiveTimeouts_ = 0;    // the peer is answering again
                out.data.assign(f.begin() + kResponseHeaderBytes, f.end());
                if (out.status == 0 && command == kSpControl) {
                    // FujiNet control lists have a two-byte length prefix.
                    // Mount/unmount name disk slots 0..7 in their first byte.
                    if ((fields[0] == 0xF8 || fields[0] == 0xE9) &&
                        dataLen >= 3 && data[2] < imageMounted_.size())
                        imageMounted_[data[2]] = fields[0] == 0xF8;
                    else if (fields[0] == 0xD7) // MOUNT ALL
                        imageMounted_.fill(true);
                }
                if (traceEnabled())
                    log().info("FujiNet",
                               "<- " + std::string(commandName(command)) +
                               " unit=" + std::to_string(unit) +
                               " status=" + std::to_string(out.status) +
                               " data=" + std::to_string(out.data.size()) + "o");
                noteTruncatedFrames(truncated);
                return out;
            }
            }
        }
    }
}

// ── Typed calls ──────────────────────────────────────────────────────────
//
// Field layouts are the spec's tables, verbatim. The parameter count is the
// guest's own for STATUS / CONTROL / READ / WRITE (FujiNetCard reads it):
// fujinet-lib's one-larger form carries a NETWORK unit (kSpStatusParams,
// FujiNetLink.h). The other commands send the spec's fixed count.

namespace {

/// Repair an upstream malformation in the DIB name, in place.
///
/// The fujinet-go-apple2-desktop build measured on 2026-08-21 (revision not
/// recorded) built a disk's SmartPort ID string as
///
///     char disk_num;
///     std::string name = "FUJINET_DISK_" + std::to_string(disk_num);
///
/// [C] Neither revision checked has it: v1.5.2 a42569f builds
/// `std::string("FUJINET_DISK_") + disk_num` (lib/device/iwm/disk.cpp:170),
/// HEAD 3e27b25 `"FUJINET_DISK_" + std::string(1, disk_num)` (:104).
///
/// `disk_num` holds an ASCII DIGIT ('0'..'7'), and `std::to_string` has no
/// `char` overload, so the char promotes to int: the device that means to
/// call itself FUJINET_DISK_0 goes on the wire as **FUJINET_DISK_48**, and
/// 1..7 as 49..55. Guest software finds the FujiNet by that exact name, so
/// against an affected build it simply does not: NETCAT prints
/// "FUJINET_DISK_0 NOT FOUND" and stops.
///
/// POM2 relays verbatim as a rule, and this is the documented exception —
/// the same call the printer unit already gets, where the firmware advertises
/// it with the modem's type byte and POM2 matches on the name instead (see
/// DEV.md § FujiNet). Both are upstream bugs that would otherwise make the
/// relay look broken. The rewrite is deliberately narrow: only the exact
/// shape "FUJINET_DISK_" + two decimal digits whose value is 48..55, which
/// no correct firmware can emit, so this evaporates on its own the day
/// upstream fixes the `to_string`.
void repairDibName(std::vector<uint8_t>& dib)
{
    // status(1) + blocks(3) + name_len(1) + name(16) …
    if (dib.size() < 22) return;
    const std::size_t nameLen = dib[4];
    if (nameLen != 15 || dib.size() < 5 + 16) return;

    static const char kPrefix[] = "FUJINET_DISK_";
    constexpr std::size_t kPrefixLen = sizeof(kPrefix) - 1;   // 13
    if (std::memcmp(dib.data() + 5, kPrefix, kPrefixLen) != 0) return;

    const uint8_t d0 = dib[5 + kPrefixLen];
    const uint8_t d1 = dib[5 + kPrefixLen + 1];
    if (d0 < '0' || d0 > '9' || d1 < '0' || d1 > '9') return;
    const int value = (d0 - '0') * 10 + (d1 - '0');
    if (value < '0' || value > '7') return;      // 48..55 only

    dib[5 + kPrefixLen] = static_cast<uint8_t>(value);   // the digit it meant
    dib[5 + kPrefixLen + 1] = ' ';                       // pad, name is fixed
    dib[4] = static_cast<uint8_t>(kPrefixLen + 1);       // …and shorten it
}

} // namespace

SpOverSlipLink::Response SpOverSlipLink::status(uint8_t unit, uint8_t statusCode,
                                                uint8_t paramCount, uint8_t netUnit)
{
    const uint8_t fields[5] = { statusCode, netUnit, 0, 0, 0 };
    Response r = transact(kSpStatus, paramCount, unit, fields, nullptr, 0);
    // Status code $03 is the DIB. Repaired here rather than at either call
    // site so POM2's own device table and the bytes the guest reads cannot
    // disagree about what a device is called.
    if (statusCode == 0x03 && r.ok()) repairDibName(r.data);
    return r;
}

SpOverSlipLink::Response SpOverSlipLink::readBlock(uint8_t unit, uint32_t block)
{
    const uint8_t fields[5] = {
        static_cast<uint8_t>(block & 0xFF),
        static_cast<uint8_t>((block >> 8) & 0xFF),
        static_cast<uint8_t>((block >> 16) & 0xFF),
        0, 0 };
    return transact(kSpReadBlock, 0x03, unit, fields, nullptr, 0);
}

SpOverSlipLink::Response
SpOverSlipLink::writeBlock(uint8_t unit, uint32_t block,
                           const uint8_t* data, std::size_t n)
{
    const uint8_t fields[5] = {
        static_cast<uint8_t>(block & 0xFF),
        static_cast<uint8_t>((block >> 8) & 0xFF),
        static_cast<uint8_t>((block >> 16) & 0xFF),
        0, 0 };
    return transact(kSpWriteBlock, 0x03, unit, fields, data, n);
}

SpOverSlipLink::Response SpOverSlipLink::format(uint8_t unit)
{
    const uint8_t fields[5] = { 0, 0, 0, 0, 0 };
    return transact(kSpFormat, 0x01, unit, fields, nullptr, 0);
}

SpOverSlipLink::Response
SpOverSlipLink::control(uint8_t unit, uint8_t controlCode,
                        const uint8_t* list, std::size_t n,
                        uint8_t paramCount, uint8_t netUnit)
{
    const uint8_t fields[5] = { controlCode, netUnit, 0, 0, 0 };

    // The control list goes on the wire WITH its 2-byte little-endian length
    // prefix — the shape the guest already laid out in its own memory, and
    // what the peer expects. The reference parser is explicit about it:
    //
    //     case CMD_CONTROL:
    //         // +2 for control list length bytes we need to skip
    //         std::vector<uint8_t> payload(packet.begin() + 11+2, packet.end());
    //
    // ([D] FujiNetWIFI/AppleWin source/devrelay/types/Request.cpp @ 67a5056;
    // [C] the same line in fujinet-firmware lib/devrelay/types/Request.cpp
    // @ v1.5.2 a42569f, 3e27b25 and master 8fde0c2c (:48-50) — the peer's
    // own parser.)
    //
    // Sending the bare list was a protocol bug with two faces, and it cost
    // most of a day to corner. A list SHORTER than two bytes made that
    // iterator run past the end of the packet, so the peer threw
    // std::length_error, did not catch it, and **aborted the whole FujiNet
    // process** — every "the firmware keeps dying" symptom in this subsystem
    // traced back to exactly this packet (`cmd=04 unit=00 len=12`, a 1-byte
    // control list). A longer list did not crash it but had its first two
    // bytes eaten as the length, which is why the guest-side CONFIG program
    // showed empty host and drive slots while the peer's own web UI showed
    // them populated. Pinned by sp_over_slip_link's control-framing case.
    std::vector<uint8_t> framed;
    framed.reserve(2 + n);
    framed.push_back(static_cast<uint8_t>(n & 0xFF));
    framed.push_back(static_cast<uint8_t>((n >> 8) & 0xFF));
    if (list && n) framed.insert(framed.end(), list, list + n);

    return transact(kSpControl, paramCount, unit, fields, framed.data(), framed.size());
}

SpOverSlipLink::Response SpOverSlipLink::init(uint8_t unit)
{
    const uint8_t fields[5] = { 0, 0, 0, 0, 0 };
    return transact(kSpInit, 0x01, unit, fields, nullptr, 0);
}

SpOverSlipLink::Response SpOverSlipLink::open(uint8_t unit)
{
    const uint8_t fields[5] = { 0, 0, 0, 0, 0 };
    return transact(kSpOpen, 0x01, unit, fields, nullptr, 0);
}

SpOverSlipLink::Response SpOverSlipLink::close(uint8_t unit)
{
    const uint8_t fields[5] = { 0, 0, 0, 0, 0 };
    return transact(kSpClose, 0x01, unit, fields, nullptr, 0);
}

SpOverSlipLink::Response
SpOverSlipLink::read(uint8_t unit, uint16_t byteCount, uint32_t address,
                     uint8_t paramCount)
{
    const uint8_t fields[5] = {
        static_cast<uint8_t>(byteCount & 0xFF),
        static_cast<uint8_t>(byteCount >> 8),
        static_cast<uint8_t>(address & 0xFF),
        static_cast<uint8_t>((address >> 8) & 0xFF),
        static_cast<uint8_t>((address >> 16) & 0xFF) };
    return transact(kSpRead, paramCount, unit, fields, nullptr, 0);
}

SpOverSlipLink::Response
SpOverSlipLink::write(uint8_t unit, uint16_t byteCount, uint32_t address,
                      const uint8_t* data, std::size_t n, uint8_t paramCount)
{
    const uint8_t fields[5] = {
        static_cast<uint8_t>(byteCount & 0xFF),
        static_cast<uint8_t>(byteCount >> 8),
        static_cast<uint8_t>(address & 0xFF),
        static_cast<uint8_t>((address >> 8) & 0xFF),
        static_cast<uint8_t>((address >> 16) & 0xFF) };
    return transact(kSpWrite, paramCount, unit, fields, data, n);
}

// ── Guest reset ──────────────────────────────────────────────────────────

void SpOverSlipLink::resync()
{
    // try_lock: a rewind or a session load calls this under the emulator's
    // state lock, and the worker can hold callMtx_ for a whole call budget
    // while it enumerates. Nothing is lost by not waiting: every transact()
    // already starts with a fresh sequence number and a reset framer, so
    // the call in flight ends the same way and the next one starts clean.
    std::unique_lock<std::mutex> lk(callMtx_, std::try_to_lock);
    if (!lk.owns_lock()) return;
    nextSequence();
    rx_.reset();
}

void SpOverSlipLink::notifyGuestReset()
{
    // NEVER WAITS. This runs in onReset, under the emulator's state lock, and
    // the worker can hold callMtx_ for a whole call budget (250 ms, or 5 s)
    // while it enumerates a peer that just connected. So the lock is only
    // tried: when the worker has it, the reset skips both halves below. That
    // loses nothing — the stale-reply safety does not depend on them, since
    // every exchange already starts with a new sequence number and a reset
    // framer (transactLocked), and a peer still being enumerated has just
    // connected: no modem line or printer page of this guest's is open on it
    // yet. (Until 2026-12-04 the sweep waited for the lock.)
    std::unique_lock<std::mutex> lk(callMtx_, std::try_to_lock);
    if (!lk.owns_lock()) return;
    nextSequence();      // tidiness: the next exchange takes a fresh one anyway
    rx_.reset();

    if (!transport_ || !transport_->isOpen()) return;

    // The courtesy: tell ordinary devices the machine reset, so a modem
    // drops its connection (the spec asks the Apple II side to send Control
    // code $00 for this; the printer exception is explained below).
    // [C] What the bundled FujiNet-PC v1.5.2 a42569f answered (live run,
    // 2026-12-04, 10-device chain): $21 from the disks and the clock, $27
    // from CPM, $00 from NETWORK and MODEM.
    //
    // This courtesy must not hold the CPU thread for one timeout PER unit.
    // A slow but responsive chain can contain 32 devices, so cap the whole
    // sweep and pass each call only the time still available.
    constexpr auto kCourtesyBudget = std::chrono::milliseconds(400);
    const auto deadline = std::chrono::steady_clock::now() + kCourtesyBudget;
    const auto list = devices();
    for (const auto& d : list) {
        // NOT the printer. Sending it the reset the spec asks for ABORTED the
        // peer: measured three runs out of three on fujinet-go-apple2-desktop
        // (2026-08-21, build not recorded), the whole FujiNet process died,
        // while units either side answered a byte-identical request normally.
        // [F] Mechanism unknown: Request::from_packet does not depend on the
        // unit, so it cannot be the culprit for one unit alone, and [C]
        // v1.5.2 a42569f answers CONTROL to its printer with $21
        // (printer.cpp:141-160 has no CONTROL case → iwm_return_badcmd,
        // iwm.cpp:255-289; an empty framed list is harmless there,
        // iwm_slip.cpp:210-231); master 8fde0c2c the same (iwm.cpp:327-356).
        // So the abort belongs to the go-desktop build, not to the firmware
        // revisions read. Settled by: re-running the reset against the
        // bundled v1.5.2 or master.
        //
        // This mattered far more than a skipped courtesy: POM2 sends this
        // broadcast on EVERY guest reset, so every Ctrl-Reset and every boot
        // killed the peer a moment later. The guest then reported whatever it
        // was doing when the corpse stopped answering — "connection error",
        // "FujiNet not found", a browser that loads and then cannot fetch —
        // and none of those point here. Skipping one no-op reset for a
        // printer that has printed nothing costs the guest nothing.
        //
        // Remove once upstream stops aborting; `isPrinter()` already matches
        // on the DIB name so a fixed firmware needs no change here.
        // FujiNet's own control unit assigns $00 to REBOOT, not to the
        // peripheral reset courtesy. Sending it on every Apple II reset
        // disconnects the peer precisely while its CONFIG disk is booting.
        if (d.isPrinter() || d.type == kSpTypeFuji) continue;
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (remaining <= 0) break;
        // A zero-length SmartPort control list still has its two-byte length
        // prefix on the wire, just like control().
        const uint8_t fields[5] = { 0, 0, 0, 0, 0 };
        const uint8_t emptyList[2] = { 0, 0 };
        const Response r = transactLocked(kSpControl, 0x03, d.unit, fields,
                                          emptyList, sizeof emptyList,
                                          static_cast<int>(remaining));
        if (!r.replied) break;
    }
}

} // namespace pom2
