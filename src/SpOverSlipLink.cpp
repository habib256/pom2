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

/// POM2_TRACE_FUJINET=1 traces every call crossing the relay, to tell WHICH of
/// the guest, POM2 and the peer went quiet. Resolved once: the check is on the
/// per-call path.
bool traceEnabled()
{
    static const bool on = [] {
        const char* v = std::getenv("POM2_TRACE_FUJINET");
        return v && *v && *v != '0';
    }();
    return on;
}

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
        // readers on the UI thread under transportMtx_.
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

    // The join settles the WORKER, not the CPU thread: a guest SmartPort call
    // can be inside transact() now, holding a raw `SpTransport*`, and stop()
    // runs off stateMutex (NetworkCoordinator), so without `callMtx_` the
    // teardown is a use-after-free.
    //
    // AFTER the join, never before: the worker reaches transact() through
    // enumerateDevices(), so holding callMtx_ across the join would park the
    // two threads on each other.
    std::lock_guard<std::mutex> callLk(callMtx_);

    if (transport_) {
        transport_->dropPeer();
        if (auto* tcp = dynamic_cast<SpTcpTransport*>(transport_.get()))
            tcp->stopListening();
    }
    {
        // Against the status readers. Lock order callMtx_ → transportMtx_.
        std::lock_guard<std::mutex> tl(transportMtx_);
        transport_.reset();
    }

    // A peer that left the framer mid-frame would have its stale body glue
    // onto the first $C0 of the next peer (as in peerLostLocked()).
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
                // Safe even for a board still booting: the sweep retries.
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

        // The CPU thread owns the conversation, the worker the peer's LIFETIME
        // (fujinet_plan.md §6.4), so it has to probe: a peer that closes while
        // the guest is idle would otherwise go unnoticed, and a replacement
        // wait unaccepted in the backlog, until the next SmartPort call. The
        // probe peeks without consuming, so it cannot steal a byte from an
        // in-flight transact().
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
    notePeerConnected();

    // SmartPort daisy-chain enumeration: INIT unit 1, then 2, … The firmware
    // answers the LAST device's INIT with $FF (ENDOFCHAIN) — that device
    // exists and has its bus ID — and sends nothing at all for an INIT once
    // every device has one ([C] fujinet-firmware lib/bus/iwm/iwm.cpp
    // handle_init :743-770 @ v1.5.2 a42569f, :880-896 @ 3e27b25 and master
    // 8fde0c2c). So the unit answering $FF is registered, then the walk stops,
    // as in the AppleWin fork (Listener::create_connection @ 67a5056).
    std::vector<SpDevice> found;

    for (uint8_t unit = 1; unit <= kMaxUnits; ++unit) {
        // Once per unit: a sweep is up to kMaxUnits round trips and `stop()`
        // joins this thread. A peer that answers INIT slowly, or drops the DIB
        // STATUS (each INIT resets the consecutive-timeout guard), costs one
        // timeout per unit: minutes at the panel's 5 s maximum. Nothing is
        // published on the way out: stop() clears `devices_` anyway.
        if (stopFlag_.load()) return;
        Response r = init(unit);

        if (!r.replied) {
            // The firmware of a board just plugged in may not be up yet, and a
            // live board can be slow on ONE unit: retry every unit, not just
            // the first.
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
            // this one: keep what answered and stop the sweep. Dropping the
            // link here livelocks (reconnect, same slow unit, drop again):
            // zero devices for ever, and on serial the CDC device, reopened
            // several times a second, drives the ESP32's auto-reset line.
            log().warn("FujiNet", "unit " + std::to_string(unit) +
                                  " did not answer within " +
                                  std::to_string(timeoutMs()) + " ms — keeping the " +
                                  std::to_string(found.size()) +
                                  " device(s) already enumerated");
            break;
        }
        // The LAST device answers $FF and is a device like the others (a
        // FujiNet's MODEM). Any other non-zero status ends the walk with
        // nothing to register.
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
/// Once per call, with the count: logging per bad byte would be hundreds of
/// stderr writes under the Logger mutex while the emulator's state mutex is
/// held.
void noteTruncatedFrames(unsigned n)
{
    if (!n) return;
    log().warn("FujiNet", "discarded " + std::to_string(n) +
                          " truncated SP-over-SLIP frame(s) during one call");
}
}  // namespace

void SpOverSlipLink::peerLostLocked()
{
    // Logged as a WARNING with the peer's age and work: every downstream
    // symptom ("FujiNet not found", a boot that reads no blocks, "no device")
    // is this event seen later, and a peer that dies after two calls is a
    // different bug from one that dies after ten thousand.
    // Snapshot and clear the whole triple under ONE lock: this path runs on
    // the CPU thread too (transact()), while the worker can be in
    // notePeerConnected(); split, one peer's connect pairs with another's loss.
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
    // Devices first, socket second. isConnected() and deviceCount() read
    // under different mutexes, so this order is the only thing that keeps an
    // observer from seeing "not connected, two devices" (sp_over_slip_link
    // can catch it on a slow runner).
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
    // Under statsMtx_ with its counters: the CPU thread can be reading and
    // clearing them in peerLostLocked() at the same moment.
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

// The three status readers dereference `transport_` from threads that do not
// own it, so they take `transportMtx_` (see the header for why not `callMtx_`).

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
/// one: a single timeout is an ordinary hiccup on a busy helper. At the 250 ms
/// default that is 0.75 s of freeze, after which every call fails instantly.
constexpr unsigned kMaxConsecutiveTimeouts = 3;

// FujiNet's TNFS operations can spend seconds resolving a host, negotiating
// TCP/UDP, or reading a remote directory; on the ordinary 250 ms budget CONFIG
// loses the peer as it opens an online host. These are FujiNet's published
// command codes, only those that touch remote storage.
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
    // Read the transport UNDER callMtx_, never before it: stop() destroys it
    // with this same mutex held, so a pointer sampled outside can dangle.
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
        // The bytes too: when a peer dies mid-session, the question is what
        // the LAST request looked like.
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

    // ONE budget for the whole call, write half included (SpTransport::
    // setWriteDeadlineMs).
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

    // ARMED BEFORE THE WRITE: started after it, the read half would get a
    // fresh budget on top of the write's. At the panel's 5 s maximum that is
    // 7 s on TCP (write capped at 2 s) and 10 s on serial, of the CPU thread
    // inside one `$C0n2` access, holding stateMutex.
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(budgetMs);

    // Every exchange starts the framer clean. A reply is returned as soon as
    // it completes and the rest of that read is not fed, so a stale frame
    // split across two reads would leave its first TAIL byte to be taken for
    // the sequence number. Idle ignores everything up to a $C0, so a leftover
    // tail is skipped up to its closer, which only opens an empty frame;
    // nothing of ours can be in flight before our own request.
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
            // A peer that accepts writes and never answers is gone: declaring
            // it lost makes the next calls return at the isOpen() gate, so a
            // boot stalls once and not on every block.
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
                // A frame cut short, as by a guest reset mid-transfer. Not
                // fatal: resync and keep waiting for ours. Counted always,
                // logged ONCE per call (noteTruncatedFrames): a garbling peer
                // sending `C0 DB 00` over and over reports one per three bytes.
                ++truncated;
                break;

            case SlipFramer::Feed::Frame: {
                const auto& f = rx_.frame();
                if (f.size() < kResponseHeaderBytes) break;   // runt, ignore
                if (f[0] != seq) {
                    // A response left over from before a guest reset: drop it
                    // and keep waiting for ours.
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
/// POM2 relays verbatim as a rule; this is the documented exception, with the
/// printer unit, which the firmware advertises with the modem's type byte and
/// POM2 matches on the name (see docs/dev/card-fujinet.md § FujiNet card: the guest side).
/// Both are upstream bugs. Deliberately narrow: only "FUJINET_DISK_" + two
/// decimal digits whose value is 48..55, which no correct firmware can emit.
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
    // $03 is the DIB. Repaired here, not at the call sites, so POM2's device
    // table and the bytes the guest reads cannot disagree.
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
    // prefix, as the guest laid it out in its own memory. The reference parser:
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
    // A bare list shorter than two bytes runs that iterator past the end of
    // the packet: the peer throws an uncaught std::length_error and the whole
    // FujiNet process ABORTS (seen in the trace as `cmd=04 unit=00 len=12`, a
    // 1-byte control list). A longer bare list has its first two bytes eaten
    // as the length (CONFIG then shows empty host and drive slots). Pinned by
    // sp_over_slip_link's control-framing case.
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
    // starts with a fresh sequence number and a reset framer.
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
    // tried, and skipping both halves below loses nothing: every exchange
    // starts with a new sequence number and a reset framer (transactLocked),
    // and a peer still being enumerated has no modem line or printer page of
    // this guest's open yet.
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
        // The broadcast goes out on EVERY guest reset and boot, so an affected
        // peer would die each time, with symptoms that do not point here
        // ("connection error", "FujiNet not found"); skipping a no-op reset
        // costs the guest nothing. Remove once upstream stops aborting;
        // `isPrinter()` matches on the DIB name, so a fixed firmware needs no
        // change here.
        //
        // NOT the Fuji control unit either: it assigns $00 to REBOOT, which
        // would disconnect the peer while its CONFIG disk is booting.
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
