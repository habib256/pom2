// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtEngine — POM2's ADTPro server: everything the ADTPro client can ask
// over one serial line, answered from a folder of the host and two VSDrive
// volumes. One engine serves either a REAL Apple II (AdtServer, a host
// serial port, its own thread) or the Apple II INSIDE POM2 (AdtMachineTransport,
// the emulated Super Serial Card, the CPU thread): the bytes are the same.
//
// What it answers ([D] ADTPro's own server, `src/org/adtpro/CommsThread.java`
// @ ADTPro 3580637b, and its protocol notes `doc/src/site/apt/
// protocolwide.apt` — the protocol's only description, which the server
// overrides where the two differ):
//   * the wide envelope 'A' ($C1) with its commands — CD 'C', DIR 'D', size
//     'Z', get 'G' (a disk image to the Apple), put 'P' and batch 'B' (a
//     disk to the host), nibble 'N' and multiple nibble 'M', home 'X', a
//     stray acknowledgement 'K', a bootstrap file 'F' (Speediboot);
//   * the VSDrive envelope 'E' ($C5), handed to VsDriveProtocol;
//   * the Speediboot loader (`grub2.dmp`), typed at the Apple's ] prompt
//     after `IN#2` (its CALL -151 enters the Monitor; the rest are Monitor
//     lines), line by line at ADTPro's pace (`startLoader`).
// The legacy single-byte commands of ADT and early ADTPro clients are not
// served: the ADTPro 2.x client speaks the envelope only.
//
// THREADS. `feed` and `take` touch memory only — no file I/O, no waiting —
// so the CPU thread may call them under the card's lock (the rule of
// CLAUDE.md, "never hold stateMutex across file I/O"). Everything that
// touches a file (list a folder, read an image, write one, commit a VSDrive
// block) runs on the engine's own worker thread, and the protocol waits for
// it: bytes that arrive meanwhile are kept and read once it is done.
//
// THE FENCE. The client names files and folders; the guest is inside POM2's
// trust boundary (CLAUDE.md, "The guest is inside the loopback perimeter").
// So a name is one path component, and CD never leaves the folder the user
// chose — where ADTPro's server goes wherever the client asks.
//
// TIME. `take` is told how much time passed: the MACHINE's for the Apple
// inside POM2 (the host-pacing law, HostPacing.h — the loader's pauses are
// in the guest's time), the host's for a real Apple II.

#ifndef POM2_ADT_ENGINE_H
#define POM2_ADT_ENGINE_H

#include "adtpro/VsDriveProtocol.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace pom2 {

/// What Speediboot sends, from an ADTPro distribution (AdtBootstrap.h).
struct AdtBootstrapFiles {
    std::string          loader;    ///< grub2.dmp: Monitor text, CR line ends
    std::vector<uint8_t> prodos;    ///< PDSpeed.raw       — request '2'
    std::vector<uint8_t> client;    ///< adtpro.raw        — request '6'
    std::vector<uint8_t> vsdrive;   ///< vsdrive_speed.raw — request '7'
    std::vector<uint8_t> basic;     ///< BSpeed.raw        — request '8'
    bool complete() const { return !loader.empty() && !prodos.empty() && !client.empty(); }
};

class AdtEngine
{
public:
    struct Config {
        /// The folder the client sees (DIR, CD, get, put). Empty: none — the
        /// transfers then answer "not found" / "cannot write".
        std::string                folder;
        std::array<std::string, 2> volumes;            ///< VSDrive; "" = none
        std::array<bool, 2>        readOnly{false, false};
        std::shared_ptr<const AdtBootstrapFiles> bootstrap;   ///< null: no Speediboot
        /// The client is the Apple II inside POM2 (true: the serial card, the
        /// network card, the cassette sockets) or a real one (AdtServer). Only
        /// the emulated one's VSDrive writes are effects its rewind must not
        /// cross; a real Apple II's cleared the emulated machine's history at
        /// every block (bug hunt 2026-12-09).
        bool peerIsEmulated = true;
        /// The replies leave as UDP datagrams (the Ethernet client), not as a
        /// byte stream. [C] That client reads one byte a datagram and takes a
        /// nibble track's verdict from the same buffer, so it can never see
        /// "read the track again" (GETREPLY2, ethproto.asm:81-102 @ ADTPro
        /// 3580637b): the engine must not ask.
        bool datagrams = false;
    };

    /// What the window shows.
    struct Status {
        std::string activity;      ///< "Waiting for the Apple II", "Receiving GAME.DSK", …
        std::string folder;        ///< the folder the client is in now
        uint32_t    done = 0, total = 0;   ///< of the transfer in hand, in `unit`
        /// What `done` and `total` count: 512-byte blocks (a disk sent or
        /// received), tracks (a nibble copy: 35), or nothing in hand.
        enum class Unit : uint8_t { None, Blocks, Tracks };
        Unit        unit = Unit::None;
        uint64_t    transfers = 0;         ///< disks moved since open
        /// The last of them, as its log line says it ("Sent GAMES.DSK (280
        /// blocks)", "Received LETTERS.PO"): set with `transfers`, under the
        /// same lock, so a window reads the two together.
        std::string lastCopied;
        uint64_t    requests = 0;          ///< envelopes and VSDrive requests answered
        uint64_t    dropped = 0;           ///< half-sent requests given up after silence
        uint64_t    bytesIn = 0, bytesOut = 0;
        /// Something the user must be told that is not an activity — a
        /// VSDrive volume whose writes now go to a `.guest-…` copy — and how
        /// many such there were since open (a window shows `notice` when the
        /// count moves). Also sent to the log given to open().
        std::string notice;
        uint64_t    notices = 0;
    };

    using Log = std::function<void(const std::string&)>;

    AdtEngine();
    ~AdtEngine();
    AdtEngine(const AdtEngine&) = delete;
    AdtEngine& operator=(const AdtEngine&) = delete;

    /// Open the VSDrive volumes (when any is named) and start the worker.
    /// False with `error` when a volume cannot be opened.
    bool open(const Config& config, std::string& error, Log log = {});
    /// Stop the worker; every VSDrive write already answered is committed
    /// first (or, if that keeps failing, rescued: VsDriveProtocol).
    void close();
    bool isOpen() const { return open_; }

    /// Bytes from the Apple. Memory only.
    void feed(const uint8_t* bytes, std::size_t count);
    /// Bytes for the Apple: at most `room` appended to `out`. `seconds` is
    /// the time since the last call (the loader's pauses, the stale rules).
    /// Read the clock AFTER feed(), just before this call. An interval in
    /// which feed() brought bytes is not counted as silence; a call with 0
    /// leaves the interval open.
    void take(std::vector<uint8_t>& out, std::size_t room, double seconds);
    /// A transport that KNOWS where a transmission of the Apple ends — the
    /// audio modem: the tone stopped (AdtAudioCodec.h) — says so. What the
    /// parser holds of an unfinished request is dropped at once instead of
    /// after kStaleEnvelopeSeconds, and a disk being received ends if its
    /// packet was cut or damaged: the cassette client cannot send it again
    /// (refuseDataLocked). Memory only.
    void endOfPacket();

    /// Queue the Speediboot loader: the Apple must be at BASIC's ] prompt
    /// reading the serial card (`IN#2`, then Ctrl-A 14B on a Super Serial
    /// Card). False with `error` when no ADTPro distribution is loaded.
    bool startLoader(std::string& error);
    /// The loader is still being typed, or its last line's pause is not over
    /// (the serial target runs its port at the bootstrap speed until then, as
    /// ADTPro's server does). Bytes from the Apple meanwhile are dropped.
    bool loaderSending() const;
    /// Nothing queued for the Apple and no file work pending.
    bool quiet() const;
    /// The worker is doing file work for a request, whose answer will follow.
    /// For a host that runs the Apple faster than real time (the tests):
    /// the client's timeouts are in ITS time, the file work in the host's.
    bool working() const;
    /// Answer bytes queued for the Apple, the Speediboot loader not counted
    /// (it paces itself): the emulated card's back-pressure.
    std::size_t pendingAnswers() const;

    Status status() const;
    /// The file VSDrive drive `drive` (0 or 1) is served from: the volume
    /// named, or the `.guest-…` copy once a write had to be diverted
    /// (VsDriveProtocol::servedPath). Empty when that drive has none.
    std::string vsDrivePath(std::size_t drive) const;
    /// Whether that drive is served read-only: asked for, or because the
    /// file could not be opened for writing (its host read-only bit).
    /// What was asked for once closed.
    bool vsDriveReadOnly(std::size_t drive) const;

    /// The longest a half-received envelope waits for its next byte before
    /// the parser starts over. It must be shorter than the client's own wait
    /// for an answer, or the packet it sends again is read as the end of the
    /// cut one. [C] SSCGET, adtpro.raw 2.1.0 $2B8A-$2BAD: 65536 turns of 31
    /// cycles, 1.99 s NTSC, 2.00 s PAL. [D] ADTPro's server waits 1 s for a
    /// payload or data byte (`waitForData(1)`), 5 s for an envelope one.
    /// This was 2 s until 2026-12-25.
    static constexpr double kStaleEnvelopeSeconds = 1.0;
    /// A transfer the client stopped answering is abandoned after this.
    /// [D] ADTPro's server: 15 s an attempt (`pullEnvelopeWide`), 3 attempts
    /// and their pauses (`receivePacketWide`, `sendPacketWide` @ 3580637b).
    /// [C] The client reads 40 blocks before it sends any, bad ones retried
    /// (prodos/rw.asm): a damaged floppy is silent for long.
    static constexpr double kStaleTransferSeconds = 60.0;
    /// [D] ADTPro's server `_maxRetries` = 3 ATTEMPTS at a packet, either
    /// way (`sendPacketWide`, `receivePacketWide` @ 3580637b). POM2 gives up
    /// on the failure AFTER the third (`++retries_ > kMaxRetries`): one
    /// attempt more than ADTPro, kept — more patient on a bad line, and the
    /// same bytes on the wire up to there.
    static constexpr int kMaxRetries = 3;
    /// [D] ADTPro's `sendDiskWide`: never more than 40 blocks before the
    /// client's buffer is written out. [C] the client's own buffer: sr.asm
    /// :171-178, :407 @ v_2_1_0 ("Send or receive from zero to 40 ($28)
    /// blocks", from BIGBUF = $6600, prodosvars.asm:45).
    static constexpr unsigned kClientBufferBlocks = 40;
    /// [D] ADTPro's text bootstrap pacing: 500 ms after each of the first 4
    /// lines (`slowFirstLines`), 250 ms after the others
    /// (`CommPortBootstrapPacing`'s default). [B] bootstrap.apt:232 @
    /// v_2_1_0: "You should be able to run with 150ms pacing and 9600 baud
    /// on an unaccelerated Apple" — so these are conservative.
    static constexpr double kLoaderSlowPause = 0.5;
    static constexpr double kLoaderPause     = 0.25;
    static constexpr int    kLoaderSlowLines = 4;

private:
    enum class Parse { Idle, Header, Payload, DataBlock, DataPages, DataCrc, VsDrive };
    enum class Context { None, DirAck, GetStartAck, GetAck, Put, Nibble, NibbleTrackAck };

    struct Chunk {
        std::vector<uint8_t> bytes;
        std::size_t          pos = 0;
        double               pauseAfter = 0.0;
        bool                 loader = false;
    };

    // ── parsing (mtx_ held) ─────────────────────────────────────────────
    void byteLocked(uint8_t b);
    void envelopeLocked();
    void dataPacketLocked();
    void commandLocked(uint8_t command, const std::vector<uint8_t>& payload);
    void ackLocked(const std::vector<uint8_t>& payload);
    void resetParseLocked();
    void cancelLocked(const std::string& why);
    void sendLocked(std::vector<uint8_t> bytes, double pauseAfter = 0.0, bool loader = false);
    void sendByteLocked(uint8_t b) { sendLocked({b}); }
    void refuseDataLocked();
    void sendGetPacketLocked();
    void sendDirPacketLocked();
    std::string nameFromPayloadLocked(const std::vector<uint8_t>& payload, std::size_t trailing) const;

    // ── the worker ─────────────────────────────────────────────────────
    void post(std::function<void()> job);   // mtx_ held: the parser waits for it
    void finishJobLocked();                 // the job is done: read what waited
    void runWorker();

    mutable std::mutex      mtx_;
    std::condition_variable cv_;
    std::thread             worker_;
    bool                    stop_ = false;           // mtx_
    std::deque<std::function<void()>> jobs_;          // mtx_
    struct Pending { std::size_t drive; uint32_t block; std::array<uint8_t, 512> data; };
    std::deque<Pending>     writes_;                  // mtx_: VSDrive commits
    bool                    commitFailing_ = false;   // worker only
    std::array<std::string, 2> divertedSeen_;         // mtx_: the copies already announced
    std::atomic<bool>       open_{false};

    Config                  config_;
    Log                     log_;
    VsDriveProtocol         vs_;
    bool                    vsOpen_ = false;
    std::array<std::string, 2> closedPaths_;   // vsDrivePath once closed (mtx_)

    // Parser state (mtx_).
    Parse                   parse_ = Parse::Idle;
    std::vector<uint8_t>    header_;     // lo, hi, command, check
    std::vector<uint8_t>    payload_;
    std::size_t             payloadLen_ = 0;
    uint8_t                 check_ = 0;
    // A data packet ('S'): its block, its pages as they decode, its CRC.
    uint32_t                dataBlock_ = 0;
    std::vector<uint8_t>    dataBytes_;
    std::size_t             dataSize_ = 0;
    std::size_t             dataPos_ = 0;    // within the current page
    uint8_t                 dataPrev_ = 0;
    bool                    dataRunPending_ = false;
    std::vector<uint8_t>    crcBytes_;
    std::vector<uint8_t>    blockBytes_;

    bool                    waiting_ = false;          // a job is running
    std::deque<uint8_t>     inbox_;                    // bytes that arrived meanwhile
    double                  silence_ = 0.0;            // seconds since the last byte in
    bool                    heard_ = false;            // a byte came in since time was last told

    // The transfer in hand.
    Context                 ctx_ = Context::None;
    std::string             ctxName_;          // what the window shows
    std::vector<uint8_t>    image_;            // get: the volume; put/nibble: what arrived
    uint32_t                blocks_ = 0;       // get/put: total blocks
    uint32_t                next_ = 0;         // get: next block to send; put: next expected
    uint32_t                sending_ = 0;      // get: blocks in the packet in flight
    unsigned                fortyCount_ = 0;
    unsigned                bao_ = 1;          // get: blocks per packet the client asked for
    int                     retries_ = 0;
    bool dataRefused_ = false;         // the last data packet was not taken (refuseDataLocked)
    std::string             target_;           // put/nibble: the file to write
    bool                    dosOrder_ = false; // put: a 140 KB disk, saved as .dsk
    bool                    numbered_ = false; // batch: the name carries a number
    bool                    putDone_ = false;  // every block is in; the client may not know
    bool                    bestFound_ = false;// nibble: bestTrack_ had its repeat
    unsigned                badTracks_ = 0;    // nibble: tracks with none
    static bool saveReceived(std::string& target, const std::vector<uint8_t>& disk, bool numbered,
                             std::error_code& ec);
    unsigned                track_ = 0;        // nibble: the track in hand
    bool                    trackRetry_ = false;
    std::vector<uint8_t>    trackBytes_;
    std::vector<uint8_t>    bestTrack_;
    double                  bestAccuracy_ = -1.0;
    // nibble: the packet that ended the last track, and what answers it when
    // its ACK was lost. `lastReply_` empty: none.
    uint32_t                lastBlock_ = 0;
    std::vector<uint8_t>    lastBytes_;
    std::vector<uint8_t>    lastReply_;
    void trackEndedLocked(std::vector<uint8_t> replyToRepeat);
    void forgetTrackEndLocked();
    bool repeatsTrackEndLocked() const;
    // DIR: the listing the client pages through (and names by index).
    std::vector<std::string> files_;
    std::vector<uint8_t>    dirPacket_;
    uint32_t                dirPage_ = 0;
    std::string             cwd_;              // relative to config_.folder, "" = the folder
    // A size query's image, kept for the get that follows it.
    std::string             cachedName_;
    std::vector<uint8_t>    cachedImage_;

    std::deque<Chunk>       outbox_;
    double                  pause_ = 0.0;
    bool                    loaderTail_ = false;   // the pause after a loader line
    bool loaderActiveLocked() const;

    Status                  status_;
};

} // namespace pom2

#endif // POM2_ADT_ENGINE_H
