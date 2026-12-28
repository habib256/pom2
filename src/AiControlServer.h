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

// AiControlServer — HTTP/1.1 localhost bridge for AI-agent control of POM2.
//
// Inspired by `paleotronic/microm8-cln` (`remint/`, `fastserv/`) and by
// modern MCP/AI-agent emulator drivers. Lets an external process — typically
// an AI agent via curl/MCP — drive POM2 the same way a
// human drives it from the UI: type at the keyboard, reset, mount disks,
// peek/poke RAM, save and load snapshots, scrub speed, grab the framebuffer.
//
// Wire format: plain HTTP/1.1 with JSON bodies. Hand-rolled parser, no
// third-party dependency — the SSC already proved a 200-line TCP listener
// is the right scope for POM2's "minimum external deps" policy.
//
// Endpoints (all opt-in via settings.ai_control_enable; default off):
//
//   GET  /status              → {profile, cpu_mode, mode, cycles_per_frame,
//                                cpu:{pc,a,x,y,p,sp,cycles}, disks:[...],
//                                block_storage:[...], floppy_storage:[...]}
//   POST /reset               → body {"kind":"soft|hard|cold"} (default hard)
//   GET  /cpu                 → CPU register dump
//   POST /cpu                 → body {"pc":?, "a":?, "x":?, "y":?, "p":?, "sp":?}
//                                pc 0..65535, other registers 0..255;
//                                validates all supplied values before mutation.
//   GET  /mem?addr=N&len=N[&bank=main|aux|cpu]
//                             → {"addr":N,"bank":"…","data":"FFEE…"} (hex, len ≤ 4096)
//                             main = the raw main 64 KiB array (default),
//                             aux  = the //e aux / active RamWorks bank,
//                             cpu  = what the 6502 would fetch right now
//                                    (ALTZP/RAMRD/80STORE/Language Card
//                                    resolved) — the view the Debugger panel
//                                    and the Memory viewer show.
//                             An unknown bank is a 400, never a silent "main".
//   POST /mem?addr=N[&bank=main|aux] → body {"data":"FFEE…"} — bulk write (RAM
//                             below $C000 only; a write is bank-explicit, so
//                             `cpu` is refused with a 400)
//   POST /keyboard            → body {"text":"..."} or {"raw":"..."} — paste
//   POST /disk                → body {"drive":0,"path":"..."} — insert
//   POST /eject               → body {"drive":0} — eject
//                                Both target the primary (lowest-slot) Disk II;
//                                optional slot must match it, drives are 0/1.
//   POST /disk/sync           → flush mounted block/floppy media; wait for commits
//   POST /snapshot/save       → body {"path":"....pom2snap"} — save path MUST
//                                end with `.pom2snap` so an agent can't
//                                clobber unrelated files inside cwd.
//   POST /snapshot/load       → body {"path":"..."} — any fenced path (cwd, user data, install tree: see below);
//                                magic-byte check inside rejects non-snapshots.
//   POST /session/save        → body {"path":"....pom2session"}; atomic bundle save
//   POST /session/load        → body {"path":"..."}; reconstruct supported machine
//                                and detached media; see docs/session-format.md.
//   POST /program/load        → body {"path":"...", "addr":?, "session":"...",
//                                "run":?} — [session load,] program store, [jump]
//                                with the CPU held between them (ProgramLoad.h);
//                                no addr = the name's #06AAAA tag.
//   Printer/slot-log routes and full response shapes are listed in DEV.md.
//   POST /speed               → body {"cycles_per_frame":N} OR {"preset":"1x|2x|4x|8x|max"}
//   GET  /screen/text         → JSON Apple text RAM, columns/rows/first_row/page
//   GET  /screen.ppm          → P6 RGB of the emulated framebuffer at native
//                             dimensions; no window chrome; 503 without display
//   POST /mouse               → body {"dx":?,"dy":?} signed Apple-cursor delta
//                                (±127/call) OR {"x":?,"y":?} absolute counter,
//                                {"btn":0|1}, {"reset":1}. Drives the Mouse
//                                Card's or //c IOU mouse's host-motion input as
//                                MainWindow::onMouseMove would — lets an agent
//                                exercise mouse-driven apps headlessly.
//   POST /mcp                 → JSON-RPC 2.0 (MCP Streamable HTTP); its tools
//                                mirror these routes (McpProtocol.h).
//   GET  /debug/stack, POST /debug/<verb>
//                             → debugger (pause, continue, step, step_over,
//                                step_out, run_until, step_back, run_back…;
//                                DEV.md § MCP debugger workflow).
//
// JSON successes include ok:true; failures include ok:false and error. Paths are
// fenced after canonicalization (cwd unless it is $HOME or above, the user data
// directory, the install tree for reads — safeCwdRelativePath). The full client
// contract and request examples are in DEV.md, under AI control server.
//
// Authentication: optional shared-secret in the `X-POM2-Token` header. When
// the configured token is empty, requests are accepted unauthenticated
// (loopback-only listener already limits exposure to local processes; an
// AI agent on the same machine doesn't need to fight a token round-trip).
// That perimeter used to include the EMULATED MACHINE: a guest could reach
// 127.0.0.1 here and look native. Every path out is fenced by default now —
// the Uthernet II's host sockets (`checkDestination`, W5100Device.cpp),
// libslirp (`SlirpOptions::allowHostLoopback`), the built-in NAT
// (`nat::routeDestination`: the gateway is loopback only under
// `uthernet_allow_loopback`), FujiNet's N: (`destinationAllowed`,
// FujiNetNetDevice.cpp), the FujiNet peer's MODEM unit (FujiNetCard) and the
// SSC's Hayes dial (`HayesDialFence`) — part of this listener's threat model.
//
// Both modes ALSO require a loopback `Host` header (or none at all). A token
// is a secret, not an origin proof: a DNS-rebound page that guessed it would
// otherwise reach every endpoint from the browser. The token compare is
// constant-time and five failures inside five seconds put the listener into a
// 429 backoff, so a page cannot grind a human-typed secret. No CORS headers
// are emitted at all — a native client needs none, and `Access-Control-Allow-
// Origin: *` was what made the grinding cross-origin-readable in the first
// place.
//
// Threading: one worker thread, one client at a time. Each request acquires
// `EmulationController::stateMutex()` for the slice of work that touches
// CPU/Memory/slot state, mirrors the rule the UI thread already follows.
// Memory's own paste-queue mutex covers /keyboard without needing stateMtx.

#ifndef POM2_AI_CONTROL_SERVER_H
#define POM2_AI_CONTROL_SERVER_H

#include "SocketCompat.h"   // socket_t / kInvalidSocket for the listener fd
#include "SessionMedia.h"    // SessionHostPath (reopenRecordedDisks)
#include "SessionDebugger.h" // DebuggerRestore (parseDebuggerRestore)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

class EmulationController;
class M6502;
class Memory;
class DiskIICard;
class ProDOSHardDiskCard;
class Apple2Display;
class MouseCard;

namespace pom2 {

struct SystemProfileSnapshot {
    std::string name;          // "Apple ][+", "Apple //e Enhanced", …
    std::string cpuMode;       // "nmos" or "65c02"
};

class AiControlServer
{
public:
    static constexpr uint16_t kDefaultPort = 6503;     // distinct from SSC's 6502
    /// The last port this process's server listened on, whatever chose it
    /// (`--ai-control=PORT`, the panel, settings); 0 before any start. Kept
    /// after a stop: the Uthernet II's fence keeps the guest off it, or a
    /// guest LISTEN took the port an agent dials (bug hunt 2026-12-09).
    static std::atomic<uint16_t>& lastListenPort()
    {
        static std::atomic<uint16_t> port{0};
        return port;
    }

    /// Shortest token worth calling one. Below this a brute force wins even
    /// against the backoff — 16 base32-ish characters is ~80 bits, which it
    /// does not. The panel warns about a shorter one but arms it all the same; the server itself
    /// still honours whatever it was handed (a config file the user wrote by
    /// hand is their call), it only warns.
    static constexpr std::size_t kMinTokenLength = 16;

    /// A fresh 32-character token from the platform CSPRNG. What the panel's
    /// "Generate" button calls so nobody has to invent one — the previous UI
    /// offered an empty text box, and an empty box is open mode.
    static std::string generateToken();
    /// The path fence every file-naming route goes through (safeCwdRelativePath
    /// in AiControlServer.cpp): the canonical path when `in` resolves under
    /// the working directory (unless that is $HOME or above), the user data
    /// directory, or — reading only — the install tree; nullopt otherwise.
    /// Public for the handlers in sibling files and for the tests that pin
    /// it with Windows spellings (session_machine).
    static std::optional<std::string> fencedPath(const std::string& in, bool mustExist);

    AiControlServer() = default;
    ~AiControlServer();

    AiControlServer(const AiControlServer&)            = delete;
    AiControlServer& operator=(const AiControlServer&) = delete;

    /// Wire the controller + display once the emulator is fully constructed.
    /// All pointers are non-owning; the server holds them across requests but
    /// never deletes them. The Disk II pointer may be null — /disk and /eject
    /// then return 503; the HDV pointer is stored but no route reads it.
    ///
    /// Threading: when `ctrl_` is already bound (i.e., this is a re-attach
    /// after a profile switch), the caller MUST hold `ctrl->stateMutex()`
    /// for the duration of the call. Handlers read disk6_/hdv5_ under the
    /// same mutex, so this serialises the pointer swap against in-flight
    /// requests. On the very first call (no worker thread alive yet) the
    /// lock is optional.
    void attach(EmulationController* ctrl,
                Apple2Display*       display,
                DiskIICard*          disk6,
                ProDOSHardDiskCard*  hdv5);

    /// Null the slot-card pointers. Caller MUST hold the controller's
    /// stateMutex. Use this BEFORE the slot bus tears down its plugged
    /// cards during a profile switch — between detach() and the next
    /// attach(), card-touching endpoints return 503 instead of
    /// dereferencing freed memory. Pairs with attach().
    void detach();

    /// Update the cached display-side metadata that `/status` reports.
    /// Called by MainWindow whenever the profile or token changes.
    void setProfileLabel(const std::string& label) {
        std::lock_guard<std::mutex> lk(mtx_);
        profileLabel_ = label;
    }
    /// The shared secret, TRIMMED of leading/trailing whitespace: the header
    /// a client sends is trimmed by the parser ([B] RFC 9112 § 5, was RFC 7230
    /// § 3.2 — OWS on both sides of a field value), so an untrimmed " SECRET" could never match — every
    /// request a 401, then the 429 brake for everyone. A token that is only
    /// whitespace is NO token (open mode, exactly as an empty one), and the
    /// log says so. AiControlServer.cpp.
    void setAuthToken(const std::string& token);
    /// The token setAuthToken would enforce for `token`: trimmed of SP, HTAB,
    /// CR, LF, FF and VT. What decides whether a token is in force or too
    /// short, so the CLI and the panel judge the same string the server does
    /// ("   " is open mode, "abc" plus spaces is the three-letter "abc").
    static std::string normalizeToken(const std::string& token) {
        const char* const kSpace = " \t\r\n\f\v";
        const std::size_t first = token.find_first_not_of(kSpace);
        if (first == std::string::npos) return std::string();
        return token.substr(first, token.find_last_not_of(kSpace) - first + 1);
    }
    /// `$POM2_AI_CONTROL_TOKEN` when it holds a token in force, else empty.
    /// It beats `ai_control_token` wherever the server starts — `--ai-control`,
    /// the panel's Start, the launch that re-arms `ai_control_enable` — and
    /// MainWindow reads it once, in its constructor. Until 2026-12-04 only
    /// `--ai-control` read it, and the other two started on the setting alone,
    /// token-less when it was empty. Only whitespace counts as unset.
    static std::string environmentToken() {
        const char* env = std::getenv("POM2_AI_CONTROL_TOKEN");
        return env && !normalizeToken(env).empty() ? std::string(env) : std::string();
    }

    /// Start the TCP listener on `127.0.0.1:port`, and on `[::1]:port` when
    /// the host has an IPv6 loopback. Returns false on a bind/listen failure
    /// of the 127.0.0.1 socket (the previous instance, if any, is torn down
    /// first); the [::1] one is best effort and only logged.
    /// Thread-safe.
    bool start(uint16_t port);
    /// Stop the listener and join the worker. Safe to call repeatedly.
    void stop();

    /// How long a POST with no Content-Length waits, once its header block
    /// is read and nothing follows it, for bytes a client sent in a second
    /// write (readRequest refuses such a body rather than read the request
    /// as bodiless). `onWait`, when given, runs on the server's thread as
    /// that wait begins: a test sends its late body exactly then, under a
    /// window long enough for any runner, instead of guessing with a sleep.
    /// Thread-safe; `setLateBodyWait(kLateBodyWaitMs)` is the default back.
    static constexpr int kLateBodyWaitMs = 50;
    void setLateBodyWait(int waitMs, std::function<void()> onWait = {}) {
        std::lock_guard<std::mutex> lk(lateBodyMtx_);
        lateBodyWaitMs_ = std::clamp(waitMs, 0, 60000);
        onLateBodyWait_ = std::move(onWait);
    }

    bool     isRunning() const { return running_.load(); }
    uint16_t getPort()   const { return port_;           }
    uint64_t requestsServed() const { return requestsServed_.load(); }
    std::string lastClientAddr() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return lastClient_;
    }

private:
    // ─── Bound emulator handles (non-owning) ─────────────────────────────
    // `ctrl_` / `display_` point at objects that outlive every profile switch
    // (they are MainWindow members, not slot cards); attach() runs again on
    // each rebuild and writes them only when they differ, because the worker
    // reads them unlocked. The two CARD pointers
    // move at runtime — attach() republishes them, detach() nulls them — and
    // are read by the server thread, so they are atomic: a plain pointer
    // written by the UI thread and read by the worker is a data race even
    // when the stateMutex contract below is honoured, and a handler that
    // dereferenced the member twice could see two different cards.
    // Load ONCE into a local, then work with that local.
    EmulationController*             ctrl_    = nullptr;
    Apple2Display*                   display_ = nullptr;
    std::atomic<DiskIICard*>         disk6_   { nullptr };
    std::atomic<ProDOSHardDiskCard*> hdv5_    { nullptr };

    // ─── Listener state ──────────────────────────────────────────────────
    mutable std::mutex     mtx_;
    std::atomic<bool>      running_       { false };
    std::atomic<bool>      stopRequested_ { false };
    std::atomic<uint64_t>  requestsServed_{ 0 };
    // socket_t, not int: Winsock's SOCKET is an unsigned handle whose
    // failure value is INVALID_SOCKET rather than -1 (SocketCompat.h).
    std::atomic<socket_t>  listenFd_      { kInvalidSocket };
    // [::1] on the same port, so `localhost` over IPv6 cannot be squatted
    // by another process (AiControlServer.cpp, openLoopbackV6Listener).
    // kInvalidSocket on a host with no IPv6 loopback: the server is v4-only.
    std::atomic<socket_t>  listenFd6_     { kInvalidSocket };
    // Published only while the worker owns an accepted client. stop() uses
    // it to interrupt a handler blocked in recv/send before joining.
    mutable std::mutex     clientFdMtx_;
    socket_t               clientFd_      = kInvalidSocket;
    uint16_t               port_     = kDefaultPort;
    // Serialises start()/stop()/~AiControlServer against each other. Without
    // it two threads could both pass `worker_.joinable()` and join the same
    // thread twice (std::terminate), or a stop() could close the listener fd
    // a concurrent start() had just published. NOT `mtx_`: the worker takes
    // that one on every request, and stop() joins the worker while holding
    // this. Never taken by a handler.
    std::mutex             lifecycleMtx_;
    std::thread            worker_;
    std::string            authToken_;
    // Whether the last token handed to setAuthToken carried whitespace the
    // trim removed (under mtx_), so its warning follows the RAW input: "   "
    // after "" trims to the same empty token and must still be reported.
    bool                   authTokenHadSpace_ = false;
    std::string            profileLabel_;
    std::string            lastClient_;

    // ─── Auth-failure backoff ────────────────────────────────────────────
    // A human-typed token is short. Without a brake, a page (or any local
    // process) can try one per connection as fast as the listener accepts
    // them. Five failures inside the window arm a lockout: every further
    // request answers 429 until the window expires, whatever it carries.
    static constexpr int  kAuthFailureLimit  = 5;
    static constexpr long kAuthWindowMs      = 5000;
    mutable std::mutex    authMtx_;
    int                   authFailures_ = 0;
    std::chrono::steady_clock::time_point authWindowStart_{};

    // ─── Late request body (setLateBodyWait) ─────────────────────────────
    // A leaf lock: both are copied out and the hook runs unlocked.
    std::mutex            lateBodyMtx_;
    int                   lateBodyWaitMs_ = kLateBodyWaitMs;
    std::function<void()> onLateBodyWait_;
    /// readRequest's late-body wait begins: runs the hook, returns the window.
    int beginLateBodyWait() {
        std::function<void()> onWait;
        int waitMs = kLateBodyWaitMs;
        {
            std::lock_guard<std::mutex> lk(lateBodyMtx_);
            waitMs = lateBodyWaitMs_;
            onWait = onLateBodyWait_;
        }
        if (onWait) onWait();
        return waitMs;
    }

    // /mouse keeps no state of its own: the counters and the button both come
    // from the controller's live host state (`lastHostMouseLocked`,
    // AiControlServer_Mouse.cpp).

    void runWorker();
    void handleClient(socket_t fd);
    /// stop() with `lifecycleMtx_` already held (start() reuses it).
    void stopLocked();

    /// True while the backoff window is armed — answer 429 and touch nothing.
    bool authBackoffArmed();
    /// Count one rejected request; arms the backoff on the fifth inside the
    /// window. `noteAuthSuccess` does not clear a live window (a guesser's
    /// failures would go with it); the window expires by itself.
    void noteAuthFailure();
    void noteAuthSuccess();

    // HTTP request shape (parsed in-place from the socket).
    struct Request {
        std::string method;             // "GET", "POST", …
        std::string path;               // path portion of the URL
        std::string query;              // raw query string (no leading '?')
        std::vector<std::pair<std::string, std::string>> headers;
        std::string body;
        /// Why readRequest refused the framing, when it can say (else the
        /// reply is a bare "malformed request"), and the status: 400, or 411
        /// for a body with no Content-Length.
        std::string framingError;
        int framingStatus = 400;
        std::string headerValue(const std::string& name) const;
    };

    /// True when the request's Host header names the loopback interface (or
    /// is absent). The token-less path needs this on top of the Origin test:
    /// a same-origin GET from a DNS-rebound page carries no Origin.
    static bool hostHeaderIsLoopback(const Request& req);

    /// Drain a single HTTP request from `fd` into `req`. Returns false if
    /// the peer closed before a full request landed, or if the request
    /// looks malformed (oversized body, missing terminator, etc.) — in
    /// which case the caller should send a 400 and close.
    bool readRequest(socket_t fd, Request& req);
    /// Send a response. Body may be binary; pass the right Content-Type.
    /// `allow`: the methods of an `Allow` header ("POST" → `Allow: POST,
    /// OPTIONS`), which every 405 must carry ([B] RFC 9110 § 15.5.6).
    void sendResponse(socket_t fd,
                      int status,
                      const std::string& contentType,
                      const std::string& body,
                      const char* allow = nullptr);
    void sendJsonError(socket_t fd, int status, const std::string& message,
                       const char* allow = nullptr);
    void sendJsonOk   (socket_t fd, const std::string& body);

    // ─── Request handlers ────────────────────────────────────────────────
    void dispatch(socket_t fd, const Request& req);
    void handleMcp(socket_t fd, const Request& req);
    void handleDebug(socket_t fd, const Request& req);
    // Owned by the sole HTTP worker. Dispatching a tool uses no second socket.
    std::string toolBody_;
    int toolStatus_ = 0;
    void handleStatus  (socket_t fd, const Request& req);
    void handleReset   (socket_t fd, const Request& req);
    void handleCpuGet  (socket_t fd, const Request& req);
    void handleCpuSet  (socket_t fd, const Request& req);
    void handleMemGet  (socket_t fd, const Request& req);
    void handleMemSet  (socket_t fd, const Request& req);
    void handleKeyboard(socket_t fd, const Request& req);
    void handleDiskInsert(socket_t fd, const Request& req);
    void handleDiskEject (socket_t fd, const Request& req);
    void handleSnapshotSave(socket_t fd, const Request& req);
    void handleSnapshotLoad(socket_t fd, const Request& req);
    void handleSpeed   (socket_t fd, const Request& req);
    void handleScreenText(socket_t fd, const Request& req);
    void handleScreen  (socket_t fd, const Request& req);
    void handleMouse   (socket_t fd, const Request& req);
    // AiControlServer_Program.cpp — a session, a program and a jump, held.
    void handleProgramLoad(socket_t fd, const Request& req);
    /// `"reopen_disks":true` (/session/load, /program/load): the recorded
    /// source files back into their drives, as swaps. Returns the reply's
    /// `"reopened":N,"kept":[…]` fields (each kept drive and why).
    std::string reopenRecordedDisks(const std::vector<SessionHostPath>& recorded,
                                    const std::vector<std::pair<int, int>>& explicitDrives);
    /// A path a session RECORDS (a disk, a symbol file), through fencedPath
    /// for reading: true with `path` made canonical, or false with `why`
    /// ("is outside the allowed folder", "is missing" only inside it — the
    /// notes must not tell which files exist outside the fence).
    static bool fenceRecordedPath(std::string& path, std::string& why);
    /// `"debugger":"auto|keep|replace"` (absent: auto). False: another value.
    static bool parseDebuggerRestore(const std::string& body, DebuggerRestore& out);
    /// `"notes":[…]` — what a session load did besides the machine.
    static std::string notesJson(const std::vector<std::string>& notes);
    // AiControlServer_Printer.cpp — docs/printer-detection.md.
    void handlePrinterPort (socket_t fd, const Request& req);
    void handleSlotLog     (socket_t fd, const Request& req);
    /// GET /slot-log's paging state (AiControlServer_Printer.cpp). A
    /// shared_ptr, not a unique_ptr: its type is complete only there, and a
    /// shared_ptr's deleter is bound where it is made.
    struct SlotLogBacklog;
    std::shared_ptr<SlotLogBacklog> slotLog_;
    void handlePrinterSpool(socket_t fd, const Request& req);

    /// True when the request carries a valid auth token (or when no token
    /// is configured server-side). Caller still has to send the 401 — this
    /// is just the predicate.
    bool checkAuth(const Request& req) const;
    // Fetch metadata / Origin present: a browser sent it (AiControlServer.cpp).
    static bool requestFromBrowser(const Request& req);
};

} // namespace pom2

#endif // POM2_AI_CONTROL_SERVER_H
