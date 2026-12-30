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

// SuperSerialCard — Apple Super Serial Card (slot 2 by convention).
// Models a 6551 ACIA register set wired to a TCP listener so a host
// terminal (telnet, screen, minicom-over-tty) can talk to the running
// Apple II/IIe as a serial peer.
//
// Soft-switch map (slot N at $C080+N*16; for slot 2 → $C0A0-$C0AF).
// [B] SSC manual (1981), Table 4-5 (p. 47) and Table A-7 (p. 54), page images:
//
//   $C0n1         DIPSW1 — SW1-1..6 through a 74LS365 (read)
//   $C0n2         DIPSW2 — SW2-1..5 through a 74LS365, and bit 0 = the CTS
//                 pin, true when 0 (read)
//   $C0n0, $C0n3-$C0n7   the same two buffers, incompletely decoded
//   $C0n8         ACIA receive (read) / transmit (write)
//   $C0n9         ACIA status (read) / programmed reset (write)
//                   bit 7 IRQ · 6 DSR (0 = ready) · 5 DCD (0 = carrier)
//                   bit 4 TDRE · 3 RDRF · 2 overrun · 1 framing · 0 parity
//   $C0nA         ACIA command (read/write)
//   $C0nB         ACIA control (read/write) — baud code 0 is 115,200 here
//   $C0nC-$C0nF   $FF on an SSC (A2 deselects the 6551); a //c port
//                 mirrors the ACIA there
//
// This block described another card until 2026-11-05: DIP switches "at
// $C0nA-$C0nB", an "ACIA reset / status mirror" at $C0nC-$C0nD, TDRE "always
// 1", DSR "1 when client connected". None of it was the code any more.
//
// A DELIBERATE DEPARTURE FROM THE SILICON — the receiver. The 6551
// "single-buffers data transfers" (manual p. 47): one byte in RDR, and a
// second arriving before the first is read sets OVERRUN and is lost
// (glossary, p. 116). POM2 queues up to 4 KB on the host side and hands the
// guest the next byte as soon as it reads the last one; overrun is raised
// only when that queue overflows. A TCP peer is not a 19,200-baud line — it
// delivers a screenful in one segment — and the two wires a real card uses
// to hold a sender off (RTS, DTR to the peer's CTS/DSR) have no counterpart
// on a telnet stream. Modelling the one-byte RDR faithfully without them
// would lose data that no real set-up loses. [F] what it costs: a program
// that RELIES on overrun (to measure the line, or as copy protection) does
// not see it. Settled by: modelling RTS/DTR as flow control toward the peer,
// then pacing arrival at the programmed baud.
//
// ANOTHER: bytes are received with DTR off (command bit 0 = 0). [B] SSC manual
// p. 54, Table A-7 (page image): DTR is "enable (1) or disable (0) receiver and
// all interrupts". Kept for the telnet console, which types before any PR#n:
// those bytes then wait in the ring for IN#n.
//
// A THIRD: bytes are received with DCD off. [B] Synertek SY6551, 1981-1982 Data
// Catalog p. 3-174 (page image): DCD "must be low for the Receiver to operate";
// DSR has no effect. Kept: a modem on AT&C1 would answer no command between
// calls, and on Cable::Auto a peer's first bytes could beat its carrier.
//
// With Apple's EPROM loaded (`loadFirmware`) the card runs the real firmware
// and everything below about the slot ROM is moot. Without it, the
// hand-assembled slot ROM ($Cs00-$CsFF, s=2 → $C200-$C2FF) advertises the SSC
// auto-detection signature ($Cn05 = $38, $Cn07 = $18, $Cn0B = $01,
// $Cn0C = $31), the Pascal 1.1 firmware-protocol entry table at $Cn0D-$Cn10
// (PINIT/PREAD/PWRITE/PSTATUS routine offsets). [C] 341-0065-A, file
// offsets $705/$707/$70B/$70C, has those same ID bytes. POM2 adds a tiny PR#n / IN#n hook
// that hands character I/O off to the device-select range. Boot from $Cs00
// isn't supported — the SSC was rarely a boot device on real hardware.
//
// TCP bridge: a worker thread listens on 127.0.0.1:`port` (default 6502)
// and accepts at most one client at a time. Bytes flow through two
// 4 KB ring buffers under a mutex. Inbound telnet IAC negotiation is
// silently dropped and line endings normalised so a vanilla `telnet`
// binary connects cleanly without hand-shaking; outbound data is
// telnet-escaped per RFC 854 ($FF → IAC IAC, bare CR → CR NUL). Raw mode
// (`ssc_raw_mode`) bypasses all of that in both directions for 8-bit
// binary protocols.

#ifndef POM2_SUPER_SERIAL_CARD_H
#define POM2_SUPER_SERIAL_CARD_H

#include "SlotPeripheral.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace pom2 { class SuperSerialTransport; class SerialMachinePeer; class AdtEngine; }

class SuperSerialCard : public SlotPeripheral
{
public:
    static constexpr int kDefaultSlot = 2;
    static constexpr uint16_t kDefaultPort = 6502;

    /// Construct with the slot number this card will be plugged into.
    /// The slot is baked into the slot ROM (PR#n / IN#n trampolines and
    /// the absolute device-select addresses inside the spin-on-TDRE
    /// output / spin-on-RDRF input routines), so changing it after
    /// construction would require rebuilding the ROM — pass the right
    /// slot up front.
    explicit SuperSerialCard(int slot = kDefaultSlot);
    ~SuperSerialCard() override;

    int getSlot() const { return slot; }

    /// True when the hand-assembled slot ROM did not fit its declared layout.
    bool romLayoutError() const { return romLayoutError_; }

    /// The real card's 2 KB EPROM, Apple 341-0065-A ([D] MAME `a2ssc.cpp:88-91 @ mame0289`,
    /// CRC b7539d4c). Its last page is the $Cn00 page and the whole 2 KB
    /// answers the $C800 window (`read_cnxx` / `read_c800`,
    /// `a2ssc.cpp:354-379 @ mame0289`). Loaded, it replaces the hand-assembled page
    /// entirely — the Apple firmware reads the DIP switches below and drives
    /// the same 6551, so the telnet bridge and the printer tap are unchanged.
    /// Anything but exactly 2048 bytes is refused and the card keeps its own
    /// page. The caller reads the file (`SlotCardFactory`).
    static constexpr std::size_t kFirmwareBytes = 2048;
    bool loadFirmware(const std::vector<uint8_t>& bytes);
    bool firmwareLoaded() const { return firmwareLoaded_; }
    const std::array<uint8_t, kFirmwareBytes>& firmware() const { return firmware_; }   // a session embeds it

    /// SW1:5-6, the mode switches: DSW1 bits $03 at $C0n1, [D] MAME
    /// `a2ssc.cpp:118-122 @ mame0289`. Only the Apple firmware acts on them; the
    /// hand-assembled page never reads them. Printer mode re-purposes three
    /// DSW2 switches (`a2ssc.cpp:128-144 @ mame0289`: SW2:2 = delay after CR, SW2:3-4 =
    /// line width), so setMode rewrites DSW2 for the mode it selects — 8N1
    /// in communications mode, 80 columns with no CR delay in printer mode;
    /// "no LF after CR" in both (the ImageWriter detects its own).
    enum class Mode : uint8_t {
        Communications = 0x00, SicP8 = 0x01, Printer = 0x02, SicP8A = 0x03,
    };
    void setMode(Mode m);
    Mode mode() const { return static_cast<Mode>(lastDip1 & 0x03); }
    /// Both DIP banks at once, exactly as `$C0n1` / `$C0n2` present them
    /// ([D] MAME `a2ssc.cpp:98-148 @ mame0289`):
    ///   DSW1  $F0 baud (SW1:4-1: $10 = 50 … $E0 = 9600, $F0 = 19200)
    ///         $03 mode (SW1:6,5: $00 comm, $01 SIC P8, $02 printer, $03 P8A)
    ///         $0C unused (reads high)
    ///   DSW2  $80 stop bits (SW2:1: set = 2)
    ///         $20 SW2:2 — comm: data bits (set = 7); printer: no delay after CR
    ///         $0C SW2:4,3 — comm: parity ($00 none, $04 odd, $08 none, $0C
    ///             even); printer: line width ($00 40, $04 72, $08 80, $0C 132)
    ///         $02 SW2:5 — end of line (CLEAR = add LF after CR)
    ///         $01 not a switch: the CTS pin, 0 = true (read live)
    ///         $50 unused (reads high)
    /// The interrupt switch (SW2:6) is not in either bank — see
    /// `setIrqDipEnabled`. Nothing in POM2 reads these but the guest.
    /// Bit 0 of DSW2 is not a switch: it is the CTS pin, read live at
    /// $C0n2 (SSC manual, Table A-7: "true when 0"). Whatever is passed
    /// there is dropped, so a saved `ssc_dsw2` cannot pin the line.
    void setDipSwitches(uint8_t dsw1, uint8_t dsw2)
    {
        lastDip1 = dsw1;
        lastDip2 = static_cast<uint8_t>(dsw2 & 0xFE);
    }
    uint8_t dipSwitch1() const { return lastDip1; }
    uint8_t dipSwitch2() const { return lastDip2; }

    /// What is plugged into the card's RS-232 connector, as the 6551's three
    /// handshake inputs see it ([D] MAME `mos6551.cpp`: DCD and DSR show in the
    /// status register, active low; an inactive CTS parks the transmitter
    /// and masks TDRE, `:286-289 @ mame0289`):
    ///
    ///   Auto            POM2's historical model: DCD+DSR active while a
    ///                   telnet peer is connected or the printer tap is armed
    ///                   (then following the printer's DTR, setPrinterDtr)
    ///                   (or `setModemLinesTied`), CTS always active.
    ///   Nothing         no cable. On an SSC every input reads ACTIVE: the
    ///                   card has 15 kΩ pull-ups to +12 V on CTS, DCD and
    ///                   DSR ([B] manual p. 48), so an unplugged card looks
    ///                   like a ready device and PR#n prints into the void.
    ///                   (A //c port: DCD active too, see below.)
    ///   PrinterReady    a printer on the usual null-modem printer cable: its
    ///                   DTR drives DCD and DSR, CTS active — live, from the
    ///                   ImageWriter's handshake (setPrinterDtr; [B]
    ///                   ImageWriter II Technical Reference Table E-3 p. 189).
    ///   PrinterOffline  the same printer offline, out of paper or buffer
    ///                   full: it drops DTR, so DCD and DSR go inactive; CTS
    ///                   stays active. The Apple firmware waits (`$CAF5`).
    ///   Modem           DSR and CTS active; DCD (carrier) follows the telnet
    ///                   connection.
    ///   NullModem       another computer: DCD, DSR and CTS all active.
    ///
    /// On a //c port (`setBuiltInPort`) only DCD comes from the cable — its
    /// CTS is grounded and its DSR is not on the connector — so there every
    /// cable, Auto included, sets DCD alone (active with nothing plugged, on
    /// a pull-up; inactive while a host line waits for a caller), CTS stays
    /// active, and DSR reads inactive on port 1 and ACTIVE on port 2 except
    /// after a key press (keyStrobe). Sources: inputLinesLocked.
    enum class Cable : uint8_t {
        Auto, Nothing, PrinterReady, PrinterOffline, Modem, NullModem,
    };
    void  setCable(Cable c);
    Cable cable() const;
    /// "auto" | "none" | "printer" | "printer-offline" | "modem" | "null-modem"
    static const char* cableKey(Cable c);
    static bool parseCableKey(std::string_view key, Cable& out);

    /// The three handshake inputs as the 6551 sees them now (true = active).
    struct InputLines { bool dcd; bool dsr; bool cts; };
    InputLines inputLines() const;
    /// TEST SEAM: pin the three handshake inputs to given levels, overriding
    /// the cable. No real cable in `Cable` holds CTS inactive on an SSC — the
    /// card's 15 kΩ pull-ups ([B] manual p. 48, page image) make an empty connector read all
    /// three ACTIVE — yet the 6551's "byte parked behind an inactive CTS,
    /// sent when CTS returns" path must stay pinned; this stands in for
    /// whatever device drives CTS OFF. Not persisted, not in the UI.
    void setInputLinesForTest(bool dcd, bool dsr, bool cts);
    void clearInputLinesForTest();

    /// A //c's two serial ports are this card with no card around it: no
    /// EPROM (the system ROM drives them) and no DIP switches to set. The
    /// panel hides the mode selector and the mode is not persisted for them.
    void setBuiltInPort(bool builtIn) { builtInPort_ = builtIn; }
    bool builtInPort() const { return builtInPort_; }
    /// A key has been pressed: on a //c's port 2 with DTR asserted, DSR reads
    /// inactive until the status is read, and both changes interrupt. No-op
    /// on anything else. CPU thread (advanceCycles watches the keyboard).
    void keyStrobe();
    /// "comm" | "sicp8" | "printer" | "sicp8a" — the `ssc_mode_slotN` value.
    static const char* modeKey(Mode m);
    static bool parseModeKey(std::string_view key, Mode& out);

    /// Start listening on 127.0.0.1:port. Returns false if the bind fails;
    /// the card stays plugged but `clientConnected()` will always be false.
    bool startListening(uint16_t port);
    /// Tear down the listener and any active connection. Safe to call from
    /// the UI thread; the worker is joined before returning.
    void stopListening();

    /// Replace the host transport. A card constructed without one creates the
    /// loopback TCP transport on first startListening(); a test injects a
    /// transport that opens no socket and starts no thread.
    void setTransport(std::unique_ptr<pom2::SuperSerialTransport> transport);

    /// Optional "telnet → keyboard" bridge (SuperSerialKeyboard.h). A byte the
    /// peer sends in telnet TEXT mode (raw mode is a binary protocol, not
    /// typing) waits in the receive ring. If the guest has not taken it from
    /// the card within kTypedDelayCycles, `sink` types it on the Apple's
    /// keyboard too: the host can telnet in and type `PR#2` / `IN#2`, or
    /// Ctrl-C at a running program. `takeBack` is told each byte taken from
    /// the card after it was typed. [B] SSC manual 1981 p. 55 Table A-9 (page
    /// image): the firmware's input is "from ACIA or keyboard", so a byte left
    /// in both was read twice (2026-12-30: `PRINT` came in as `PPRRIINNTT`).
    /// Both are called on the CPU thread, without the card's lock.
    void setKeyboardSink(std::function<void(uint8_t)> sink,
                         std::function<void(uint8_t)> takeBack = {})
    {
        std::lock_guard<std::mutex> lk(bufferMtx);
        keyboardSink = std::move(sink);
        keyboardTakeBack_ = std::move(takeBack);
        typed_.clear();
        typedArmed_.store(false, std::memory_order_relaxed);
    }
    /// Longer than Apple's input loop (341-0065-A $C8AA: the card, then the
    /// keyboard, well under 200 cycles), shorter than a keystroke.
    static constexpr int kTypedDelayCycles = 4096;

    bool hayesActive() const;
    std::string hayesHost() const;
    bool isListening()      const { return listening; }
    /// The user's listener as the settings keep it: running, or asked for and
    /// refused by the host (its port taken — by a second POM2, say). A telnet
    /// listener only: a Hayes modem or the ADTPro server that failed to start
    /// is not wanted. Written
    /// as `isListening()` until 2026-12-17, a launch that lost the port to
    /// another program turned the user's listener off for every launch after.
    bool listenWanted()     const { return listening || listenRefused_; }
    bool clientConnected()  const { return connected;  }
    bool vsDriveActive() const;
    std::string vsDrivePath(int drive) const;
    bool vsDriveReadOnly(int drive) const;
    /// POM2's ADTPro server on this card, when it is the transport (UI
    /// thread, like every transport access); null otherwise.
    pom2::AdtEngine* adtEngine();
    std::string adtFolder() const;
    uint16_t getPort()      const { return port;       }
    /// The port configured for a listener that is not running (the panel shows
    /// it and the settings keep it).
    void     setPort(uint16_t p) { if (!listening) port = p; }
    uint64_t bytesRx()      const { return rxCount;    }
    uint64_t bytesTx()      const { return txCount;    }

    /// Raw-mode toggle: when true, skip telnet IAC ($FF) stripping AND
    /// line-ending normalisation on RX, so 8-bit binary protocols
    /// (XMODEM / Kermit / ADTPro) see every byte verbatim. Default
    /// false (telnet text mode, expected for keyboard / terminal use).
    /// The TCP listener is always raw at the socket level — this flag
    /// only gates POM2's RX-side filtering. Persisted as
    /// `ssc_raw_mode`.
    void setRawMode(bool raw) { rawMode_ = raw; }
    bool rawMode()   const    { return rawMode_; }

    /// The cable's modem-control lines. By default the TCP peer IS the
    /// carrier: a connect/disconnect toggles DCD and DSR and, with DTR
    /// asserted, raises the 6551's DCD/DSR interrupt — a terminal program
    /// sees NO CARRIER when the far end hangs up. On a //c's built-in port
    /// DTR alone is enough; a slot's card also needs IRD clear, so there a
    /// polling driver at `$0B` is never interrupted
    /// (`lineEdgeInterruptsLocked`; sources at
    /// `connectionEdgeSourcesLocked`). A
    /// null-modem or USB-serial cable has those pins strapped active (or
    /// not wired), so a VDrive / VSDrive host going away is only silence:
    /// the driver's read times out and reports an I/O error. With the
    /// lines tied, a peer edge changes no status bit and raises no IRQ —
    /// which matters, because a block driver that owns no interrupt
    /// handler dies of ProDOS's "RESTART SYSTEM - $01" (unclaimed
    /// interrupt) the moment the peer closes. Host configuration, like
    /// raw mode; not machine state.
    void setModemLinesTied(bool tied) { modemLinesTied_ = tied; }
    bool modemLinesTied() const       { return modemLinesTied_; }

    /// Inject bytes as if they had just arrived on the TCP socket. The
    /// path matches the worker thread's: SR_OVERRUN on ring overflow,
    /// RX IRQ raise gated by `rxIrqEnable_`, echo-mode loopback into the
    /// TX queue. Test-only public entry point — production code uses the
    /// worker thread which calls the same method internally.
    void deliverRxBytes(const uint8_t* data, size_t n);

    // ── Transport hooks ──────────────────────────────────────────────────
    // The three calls a host transport makes into the card. They exchange
    // BYTES and connection edges only: the transport owns its socket and its
    // thread, the card owns the rings, the telnet parser and the pacing.
    //
    // Everything a transport needs is here, which is the test that the split
    // is in the right place — a transport that opens no socket at all (a
    // fake, driving the card directly) needs nothing else.

    /// Text-mode inbound filtering: strip telnet IAC negotiation, then
    /// normalise line endings. Returns the surviving byte count, in place.
    /// Raw mode skips this entirely — the point of raw mode is that nothing
    /// touches the stream.
    size_t processTransportTextRx(uint8_t* data, size_t n);

    /// Hand received bytes to the card: into the RX ring, and — in text mode
    /// only — to the keyboard sink. Raw mode deliberately does not reach the
    /// keyboard: a binary transfer is not typing.
    void deliverTransportBytes(const uint8_t* data, size_t n, bool textMode);

    /// Take whatever the guest has queued, honouring the emulated line rate.
    /// Appends to `out` (never clears it) because telnet escaping can EXPAND
    /// the stream — a literal $FF becomes IAC IAC — so a fixed-capacity
    /// buffer would have to be able to fail, and a partial escape sequence on
    /// the wire is a corrupt stream. Returns the number of guest bytes taken.
    /// `stamps`, when given, gets one entry per byte appended to `out`: the
    /// MACHINE time (lineSeconds) at which the guest wrote the byte the
    /// output byte came from — an IAC doubling or a CR's NUL carries its
    /// source byte's stamp — and NaN for a telnet negotiation answer, which
    /// the guest never wrote. The Hayes modem's escape guard reads them.
    size_t drainTransportTx(std::vector<uint8_t>& out, bool commandMode = false,
                            std::vector<double>* stamps = nullptr);
    /// The MACHINE's time on this card, in seconds: the CPU cycles it has
    /// been advanced by, each at the machine clock it ran at
    /// (setMachineCpuClock: the crystal times any accelerator, never the
    /// speed menu's pacing). It stands still while the machine is paused and
    /// runs fast under MAX. Host-side and monotonic: no snapshot, session or
    /// rewind carries it or moves it back. Any thread.
    double lineSeconds() const { return lineSecondsPub_.load(std::memory_order_acquire); }
    /// The stamp (lineSeconds) of the oldest byte still waiting in the TX
    /// ring, +infinity when it is empty.
    double nextTxStamp() const;

    /// Connection edges. `resetTelnet()` must run on every new connection:
    /// the IAC parser and the CR state persist across recv() chunks, so a
    /// half-parsed sequence from a dropped client would corrupt the next one.
    void onTransportConnected();
    // Drops of the connector's DTR (RTS* on a //c port, applyCommandReg): the
    // serial worker samples the count so even a short pulse survives.
    uint32_t dtrDrops() const { return dtrDrops_.load(); }
    /// The modem's AT&C0 (on at all times). A line like the others: it interrupts.
    void forceModemCarrier(bool high);
    void onTransportDisconnected();

    /// Printer tap — the //c's real printer port IS this card (slot 1),
    /// so the host-side ImageWriter needs to see the TX byte stream the
    /// way it sees a PrinterCard/GrapplerCard spool. When the tap is on,
    /// every byte the ACIA accepts for transmit (i.e. past the DTR gate)
    /// is *also* appended to a host-visible spool with the exact
    /// `drainSpoolFrom` shape of `PrinterCard::drainSpoolFrom`, which is
    /// what `PrinterCoordinator` consumes. The TCP bridge is
    /// unaffected — tap and telnet can run at once (a serial printer and
    /// a terminal can't share a real port either, but the tap is a
    /// host-side wiretap, not a second DB-25). Persisted per slot as
    /// `ssc_printer_tap_slotN`; defaults ON for a //c's built-in slot 1
    /// (its printer port) and, for a slotted card, whenever the card is in
    /// printer mode (`SlotCardFactory.cpp`, `tapDefault`).
    void setPrinterTap(bool on);
    bool printerTap() const;
    /// Append every spooled byte at index >= `from` to `out`; returns the
    /// spool's total size (the caller's next `from`). Same contract as
    /// `PrinterCard::drainSpoolFrom`, including the resync-on-clear rule:
    /// `from` past the end hands back the whole spool.
    size_t drainPrinterSpoolFrom(size_t from, std::vector<uint8_t>& out) const;
    size_t printerSpoolBytes() const;
    void   clearPrinterSpool();

    /// The ImageWriter's DTR as Apple's cable lands it on this port
    /// (ImageWriterSerialLink.h). [B] ImageWriter II Technical Reference
    /// Table E-3 p. 189 (page image): the printer's DTR (mini-circular pin 1,
    /// an output, Table E-2) goes to "DSR ... 6" and "DCD ... 8" of the
    /// computer's RS-232 connector, "Connect together at DB25" — so on a
    /// card it is DCD and DSR, the two lines `Cable::PrinterOffline` drops;
    /// on a //c port only DCD reaches the ACIA (inputLinesLocked). Applies
    /// with the tap armed under `Cable::Auto` and under `PrinterReady`.
    /// Default ready: nothing changes unless the printer's real handshake is
    /// on (`imagewriter_backpressure`).
    void setPrinterDtr(bool ready);
    /// Characters the printer sends back (XON / XOFF, the `ESC ?` answer):
    /// delivered to the receiver one character time apart at the programmed
    /// rate, in MACHINE cycles (advanceCycles), like a machine peer's.
    void   queuePrinterReply(const uint8_t* data, size_t n);
    size_t pendingPrinterReply() const;

    /// Telnet RX line-ending normaliser (drop NUL, CR LF → CR, LF → CR).
    /// Public + static so it is unit-testable in isolation; the RX worker
    /// calls it on every non-raw inbound chunk. Mutates `data` in place,
    /// returns the new length. RFC 854: a bare CR arrives as CR NUL.
    /// `prevCR` is the persistent saw-a-CR state — the CALLER owns it so a
    /// CR LF pair split across two recv() chunks still collapses (the RX
    /// worker passes telnetPrevCR_; a per-call local reset the state at
    /// every ≤256-byte chunk and a split \r|\n delivered CR CR — one
    /// spurious ENTER per straddled line ending).
    static size_t normalizeLineEndings(uint8_t* data, size_t n, bool& prevCR);

    /// Telnet IAC filter — a PERSISTENT state machine (member state) so an
    /// IAC sequence split across recv() chunks, and the variable-length
    /// IAC SB … IAC SE subnegotiation, are handled correctly. Mutates `data`
    /// in place, returns the kept length. Public for unit testing (the RX
    /// worker calls it on every non-raw inbound chunk). Call resetTelnet()
    /// at the start of each connection.
    size_t processTelnetRx(uint8_t* data, size_t n);
    void   resetTelnet()
    {
        telnetState_   = TelnetState::Text;
        telnetPrevCR_  = false;
        telnetCommand_ = 0;
        telnetBinaryRx_ = false;
        telnetBinaryTx_ = false;
        telnetSgaRx_ = false;
        telnetSgaTx_ = false;
        std::lock_guard<std::mutex> lk(bufferMtx);
        telnetReply_.clear();   // a new peer negotiates from scratch
        txPendingCr_ = false;
    }

    /// Answer a WILL/WONT/DO/DONT requesting an option change (RFC 854).
    /// Duplicate requests for the current state are silent to prevent loops.
    /// BINARY and SGA are accepted, everything else refused.
    /// The reply is queued RAW, ahead of guest data, by drainTransportTx.
    void answerTelnetOption(uint8_t command, uint8_t option);

    /// What the card has queued in answer to telnet negotiation, for tests.
    std::vector<uint8_t> pendingTelnetReply() const
    {
        std::lock_guard<std::mutex> lk(bufferMtx);
        return telnetReply_;
    }

    /// Telnet TX escaping (RFC 854): append `b` to `out`, doubling $FF
    /// (IAC IAC) and following a bare CR with NUL (the Apple II's newline
    /// is a lone CR, which telnet transmits as CR NUL). Applied by the TX
    /// drain only in telnet text mode — raw mode sends bytes verbatim.
    /// Public + static for unit testing.
    static void appendTelnetTxEscaped(std::vector<uint8_t>& out, uint8_t b);
    /// The drain's form: RFC 854 wants the NUL after a BARE CR only, so a CR
    /// waits for the next byte — CR LF goes out as CR LF, not CR NUL LF. The
    /// drain settles a CR left pending at its end (`drainTransportTx`).
    /// `bufferMtx` held.
    void appendTelnetTx(std::vector<uint8_t>& out, uint8_t b)
    {
        if (txPendingCr_) {
            txPendingCr_ = false;
            if (b != '\n') out.push_back(0x00);
        }
        out.push_back(b);
        if (b == 0xFF)      out.push_back(0xFF);
        else if (b == '\r') txPendingCr_ = true;
    }
    bool txPendingCr_ = false;

    // Test/debug introspection — read-only reflection of the decoded
    // command/control register state.
    double  bytesPerSecond() const { return bytesPerSecond_; }
    bool    dtrAsserted()    const { return dtrAsserted_;    }
    bool    echoMode()       const { return echoMode_;       }
    bool    rxIrqEnabled()   const { return rxIrqEnable_;    }
    /// SW2-6: does the card's IRQ output reach the slot at all?
    bool    irqDipEnabled()  const { return irqSwitchOn_; }
    void    setIrqDipEnabled(bool on);
    uint8_t statusErrorBits()const { return statusErrors_;   }
    uint8_t irqState()       const { return irqState_;       }
    size_t  rxQueueDepth()   const;
    /// Bytes received from the peer and not yet read by the guest are not in
    /// the machine snapshot: a Step Back's replay would read them early, and
    /// they could not be put back (SlotPeripheral.h).
    bool holdsHostConnection() const override { return rxQueueDepth() != 0; }
    size_t  txQueueDepth()   const;
    /// Snapshot of "what the Apple II most recently received" (RX) and
    /// "most recently sent over TCP" (TX). Cheap circular ring of the last
    /// ~256 bytes; used by the status panel as a debug peephole.
    struct TrafficByte {
        std::chrono::steady_clock::time_point time;
        uint8_t value;
    };
    struct SerialDiagnostics {
        InputLines lines{};
        double baud = 0;
        uint64_t bytesRx = 0;
        uint64_t bytesTx = 0;
        std::vector<TrafficByte> rx;
        std::vector<TrafficByte> tx;
    };
    SerialDiagnostics captureSerialDiagnostics() const;
    std::string recentTxText() const;     // Apple II → telnet
    std::string recentRxText() const;     // telnet  → Apple II

    // ─── SlotPeripheral overrides ────────────────────────────────────────
    std::string_view name() const override { return "Super Serial"; }
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    uint8_t slotRomRead(uint8_t low8) override;
    // Side-effect-free view for the debugger (bug hunt 2026-11-18: without
    // it the stepper read $00 here and F8 over a call into this ROM ran away).
    bool peekSlotRom(uint8_t low8, uint8_t& out) const override
    {
        out = firmwareLoaded_ ? firmware_[0x700u + low8] : rom[low8];
        return true;
    }
    bool peekExpansionRom(uint16_t offset, uint8_t& out) const override
    {
        if (!firmwareLoaded_) return false;
        out = firmware_[offset & 0x7FFu];
        return true;
    }

    /// The EPROM's 2 KB, when loaded; $FF otherwise.
    uint8_t expansionRomRead(uint16_t offset) override;
    /// MAME `a2ssc.cpp:50 @ mame0289` `take_c800() const override { return true; }` — the
    /// real SSC's 2 KB EPROM answers /IOSTB, so the card claims the window
    /// even without the dump, when `expansionRomRead` serves $FF.
    /// [B] Apple II Miscellaneous TN #3 documents simultaneous drivers when
    /// software omits the release before entering the SSC Pascal firmware.
    bool    takesC800() const override { return true; }
    C800Driver c800Driver() const override { return C800Driver::SuperSerial; }
    /// [B] SSC manual p. 46 (page image): "The latch is set by an access to the $Csxx
    /// space, and is reset by access to the $CFxx space or by a reset" — the
    /// LS279 at 1B decodes the page, not the one address $CFFF. That is also
    /// why the ROM's last page is remapped to $Cs00: "the $CFxx addresses are
    /// unusable. (Access to them disables use of the $C800 address space.)"
    /// The byte READ at $CFxx is $FF: [A by report] $CF00 on a real ][+
    /// (@retro-mike, MAME PR #15619, 2026-06-30, screen photo).
    bool    releasesC800At(uint16_t offset) const override { return offset >= 0x700; }
    uint8_t releasingRead(uint16_t) override { return 0xFF; }
    bool    releasesC800OnReset() const override { return true; }
    void    onPlug() override;
    void    onReset() override;
    void    onPowerCycle() override;
    void    onUnplug() override;
    // CPU-thread hook: apply a worker-thread-pending IRQ-line change here so
    // assertIrq() (which mutates non-atomic SlotPeripheral state) is only
    // ever called from the CPU thread. See raiseIrqSource()/pushIrqLine().
    void    advanceCycles(int cycles) override;
    /// Hang (or, with nullptr, unhang) a peer that is part of the machine
    /// (SerialMachinePeer, SuperSerialTransport.h): from then on the bytes
    /// the guest transmits go to it at the line's rate in the machine's time,
    /// and its answers come back at that rate. After the call returns with
    /// nullptr the CPU thread no longer reaches the old peer.
    void    attachMachinePeer(pom2::SerialMachinePeer* peer);
    bool    awaitsHostWork() const override;   ///< the machine peer's worker is reading a file
    /// The character time of the idle TDRE interrupt is counted in CPU
    /// cycles at the MACHINE clock (setMachineCpuClock, which follows this
    /// one in the controller's fan-out): the speed menu's pacing scales the
    /// whole universe, so the guest's line runs at its programmed baud in
    /// the guest's own time. Until 2026-11-30 it counted the PACED clock and
    /// at x2 a 9600-baud line ticked at 4800 in the guest's time. The bytes
    /// that leave over the socket keep their wall-clock pace
    /// (drainTransportTx): the far end is the real world. A peer that is
    /// part of the machine (VSDrive, attachMachinePeer) runs on these
    /// MACHINE cycles both ways, since 2026-11-30.
    void    setCpuClock(double hz) override;
    void    setMachineCpuClock(double hz) override { setCpuClock(hz); }

    /// Snapshot/rewind: 'SSC1'-tagged blob with the guest-visible ACIA
    /// register state (command/control decode + sticky status errors).
    /// The TCP connection, ring buffers and printer spool are host-side
    /// and deliberately NOT serialized — a rewind cannot un-send bytes
    /// that already left over the socket. Without this the guest's
    /// restored firmware saw whatever baud/DTR/IRQ config the LIVE card
    /// had drifted to.
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// A replay's check (SlotPeripheral.h): the 6551's command and control
    /// registers, which a program writes and reads back at $C0nA / $C0nB.
    /// Nothing else of the blob: the status errors, the receive latch, the
    /// held transmit byte and the IRQ sources follow the PEER (a byte in,
    /// CTS, a connection edge), which a replay does not see again.
    void appendReplayWitness(std::vector<uint8_t>& out) const override
    {
        out.push_back(cmdReg);
        out.push_back(ctlReg);
    }
    /// Session form (serial kind 7, defined in SessionCardsNet.cpp): the
    /// rewind blob, then — while a received byte waits for the guest — 1
    /// and that byte (the RDR's; what the host ring holds behind it was
    /// still on the wire). Taken as the guest would find the card with its
    /// cable pulled: a peer that was connected raises the edge
    /// onTransportDisconnected would, and the transmit ring (bytes already
    /// "sent") is not kept. The transport is the host's and is not in it.
    void appendSessionState(std::vector<uint8_t>& out) const;
    /// Strict: 17 bytes, or 19 with [17] = 1. Replaces both rings.
    bool loadSessionState(const uint8_t* data, std::size_t len);

private:
    /// The rewind blob's body, `bufferMtx` held (appendSnapshotState is the
    /// locked wrapper): the session form reads the rings in the same hold.
    void appendSnapshotStateLocked(std::vector<uint8_t>& out) const;
    /// The IRQ sources a connection edge raises (onConnectionEdge), as a
    /// mask, `bufferMtx` held — shared with the session capture's unplug.
    uint8_t connectionEdgeSourcesLocked(bool nowConnected) const;
    /// May a DCD or DSR edge interrupt now? A //c's port: DTR asserted is
    /// enough. A slot's card: IRD clear as well. The sources, and why the two
    /// differ, are at `connectionEdgeSourcesLocked`. Caller holds `bufferMtx`.
    bool lineEdgeInterruptsLocked() const
    { return builtInPort_ ? dtrAsserted_ : rxIrqEnable_; }
    int slot;
    std::array<uint8_t, 256> rom{};
    std::array<uint8_t, kFirmwareBytes> firmware_{};
    bool                     firmwareLoaded_ = false;
    bool                     builtInPort_ = false;
    bool                     dsrHeld_ = false;   ///< a key strobe not yet read; `bufferMtx`
    const std::atomic<uint32_t>* keyStrobes_ = nullptr;   ///< Keyboard::strobeCount
    uint32_t                 keyStrobesSeen_ = 0;         ///< CPU thread
    /// Set by buildRom() when a hand-assembled region overran its budget or
    /// stopped ending where the Pascal entry table / branch targets assume.
    bool                     romLayoutError_ = false;
    /// The host bridge. Null until startListening() creates the default TCP
    /// transport, or a test injects one. The card keeps `listening` as a
    /// mirror so the existing ACIA/status paths are unchanged.
    std::unique_ptr<pom2::SuperSerialTransport> transport_;
    std::atomic<bool> listening { false };
    /// The last startListening() on a telnet listener failed; cleared by a stop or a new transport.
    std::atomic<bool> listenRefused_ { false };
    std::atomic<bool> connected { false };
    std::atomic<bool> forcedCarrier_{false};
    std::atomic<uint32_t> dtrDrops_{0};
    uint16_t port = kDefaultPort;

    // Persistent telnet IAC parser state (worker thread only). Survives
    // recv() chunk boundaries so a split IAC / SB sequence parses correctly.
    enum class TelnetState { Text, Iac, Opt, Sb, SbIac };
    TelnetState telnetState_ = TelnetState::Text;
    /// CR-seen state for normalizeLineEndings, persistent across recv()
    /// chunks for the same reason telnetState_ is (see resetTelnet()).
    bool telnetPrevCR_ = false;
    /// The WILL/WONT/DO/DONT byte whose option byte has not arrived yet —
    /// persistent because a recv() chunk can end between the two.
    uint8_t telnetCommand_ = 0;
    /// RFC 856 BINARY, agreed per DIRECTION. Answering WILL/DO BINARY and
    /// then still applying RFC 854's NVT translation is the one combination
    /// that is always wrong: the peer stops escaping because we said it
    /// could, and we went on eating its NULs and rewriting its LFs — a
    /// regression the 2026-09-07 "answer option requests" change introduced,
    /// and one that hits exactly the 8-bit transfers (XMODEM, ADTPro) the
    /// clean TDR path exists for.
    bool telnetBinaryRx_ = false;   ///< peer→guest is 8-bit clean
    bool telnetBinaryTx_ = false;   ///< guest→peer is 8-bit clean
    bool telnetSgaRx_ = false;      ///< negotiated SGA, peer→guest
    bool telnetSgaTx_ = false;      ///< negotiated SGA, guest→peer
    /// Telnet PROTOCOL bytes owed to the peer (option answers). Kept apart
    /// from txBuf because guest data is IAC-escaped on the way out and these
    /// must not be; drained ahead of it, under `bufferMtx`.
    std::vector<uint8_t> telnetReply_;

    // Atomic so the UI/dtor thread can shutdown() these to wake the worker
    // out of accept()/recv() without a torn read, and so close() happens
    // exactly once (the worker is the sole closer of clientFd). See
    // stopListening()/closeClient().
    // 6551 status-register bit layout ([D] MAME `mos6551.h:67-75 @ mame0289`).
    static constexpr uint8_t SR_PARITY_ERROR  = 0x01;
    static constexpr uint8_t SR_FRAMING_ERROR = 0x02;
    static constexpr uint8_t SR_OVERRUN       = 0x04;
    static constexpr uint8_t SR_RDRF          = 0x08;
    static constexpr uint8_t SR_TDRE          = 0x10;
    static constexpr uint8_t SR_DCD           = 0x20;
    static constexpr uint8_t SR_DSR           = 0x40;
    static constexpr uint8_t SR_IRQ           = 0x80;

    // 6551 internal IRQ-source mask ([D] MAME `mos6551.h:87-93 @ mame0289`). All four
    // sources are generated: RX IRQ, DCD/DSR change, and TDRE — the last one
    // the moment a byte is accepted into TDR, since TDRE reads 1 again at once
    // unless CTS is inactive or a paced peer's ring is full (then it reads 0).
    static constexpr uint8_t IRQ_DCD  = 0x01;
    static constexpr uint8_t IRQ_DSR  = 0x02;
    static constexpr uint8_t IRQ_RDRF = 0x04;
    static constexpr uint8_t IRQ_TDRE = 0x08;

    // Both modem levels at the first unacknowledged line IRQ, under bufferMtx.
    // Bit 7 distinguishes a captured pair of zeroes from an older SSC1 record.
    static constexpr uint8_t kLineSampleValid = 0x80;
    uint8_t heldLineStatus_ = 0;
    static uint8_t lineStatusBits(InputLines pins)
    { return (pins.dcd ? 0 : SR_DCD) | (pins.dsr ? 0 : SR_DSR); }

    // ACIA register state.
    uint8_t cmdReg     = 0x00;
    uint8_t ctlReg     = 0x00;
    /// The 6551's receive data register itself. POM2's `rxBuf` is the host
    /// ring feeding it; THIS is the byte the guest last pulled out, and it
    /// survives the pull — [D] MAME `read_rdr` returns `m_rdr` whatever the
    /// status (mos6551.cpp:275-280 @ mame0289). Reset to $00 by a hardware reset only.
    uint8_t rdrLatch_  = 0x00;
    // The two DIP banks the two 74LS365 buffers (2B, 3B — SSC manual,
    // Table 4-5) present at $C0n1 / $C0n2, 1 = switch OFF. [B] SSC manual 1981
    // Table A-7 p. 54 (page image); schematic 050-0045-A (page image) wires 3B
    // the same way. [D] MAME `a2ssc.cpp` INPUT_PORTS @ mame0289: the same.
    //
    //   DSW1  $F0 baud rate (SW1:4,3,2,1)   $03 mode (SW1:6,5)   $0C unused
    //   DSW2  $80 stop bits (SW2:1)  $20 data bits (SW2:2)
    //         $0C parity (SW2:4,3)   $02 end of line (SW2:5)   $50 unused
    //
    // DSW1 was 0xA8: under that layout its baud nibble is $A0, which is 2400,
    // not the 19200 the comment claimed. $F0 is 19200 (the top of the 50-19200
    // ladder). [B] 050-0045-A (page image): neither LS365 drives DSW1 $0C or
    // DSW2 $50, and 3.3 kOhm pull-ups on the card's bus make them read 1. DSW2 keeps SW2-2 (data bits) where the hardware has it — see
    // `irqSwitchOn_` for what used to sit on that bit.
    uint8_t lastDip1   = 0xFC;     // 19200, communications mode
    uint8_t lastDip2   = kDip2Communications;
    static constexpr uint8_t kDip2Communications = 0x52;  // 8N1, no LF after CR
    // SW2:2 open (no delay after CR) + SW2:3-4 = 80 columns, no LF after CR.
    static constexpr uint8_t kDip2Printer        = 0x7A;

    /// SW2-6, the interrupt-enable switch. On a real Super Serial Card it
    /// physically gates the 6551's IRQ output before it reaches the slot's IRQ
    /// pin, so with it OFF an interrupt-driven driver never fires however the
    /// ACIA's command register is programmed — the two are independent, which
    /// is exactly the confusion the switch causes on real hardware. [B] SSC
    /// manual p. 47 (page image): SW2-6, "when ON, passes interrupt requests from
    /// the ACIA to the Apple II", and is not connected to the LS365s; schematic
    /// 050-0045-A: in series from the 6551's pin 26 to slot pin 30.
    ///
    /// NOT A BIT OF DSW2, and that is the correction: MAME puts this switch in
    /// a THIRD port, `DSWX` ($04, SW2:6), read only by the IRQ gate and never
    /// exposed at $C0n2 — the memory-mapped DSW2's bit 5 is Data Bits (SW2:2).
    /// POM2 spent bit 5 on the interrupt switch, so toggling interrupts in the
    /// panel rewrote the word length a driver reads back from the card.
    bool irqSwitchOn_ = true;      // shipped default: SW2-6 on

    // Decoded command-register state (mirrors MAME `mos6551.cpp::write_command`).
    // dtrAsserted_  := cmd bit 0 == 1 (real DTR pin pulled low = device ready)
    // rxIrqEnable_  := !cmd[1] && dtrAsserted_. [B] Apple, "Super Serial Card:
    //                  Manual Errata (12/96)", page 54: bit 1 "should be set to 0
    //                  to enable the receiver to cause interrupts". The manual's
    //                  Table A-7 prints the opposite: do not follow it.
    // echoMode_     := cmd bit 4 — see MAME `mos6551.cpp:373 @ mame0289`
    bool dtrAsserted_ = false;
    bool rxIrqEnable_ = false;
    // txIrqEnable_ := kTxIrqEnableByCmd[cmd[3:2]] && dtrAsserted_ — MAME
    // `mos6551.cpp:362-363 @ mame0289`. Only cmd[3:2] == 01 enables it. TDRE reads 1
    // while the host ring has room (0 behind an inactive CTS or a full ring
    // to a paced peer), so this gates a transmit interrupt raised the moment
    // a byte is accepted into TDR, the immediate one a command write that
    // ARMS it produces, and the once-a-character-time re-interrupt of an idle
    // transmitter (advanceCycles; [B] R6551 figure 7). Never the
    // W65C51N's always-1 TDRE, a WDC erratum — the SSC carries an SY6551.
    bool txIrqEnable_ = false;
    bool echoMode_    = false;
    // Raw mode: bypass telnet IAC strip + LF/CR normalisation on RX.
    // For 8-bit binary protocols (XMODEM / Kermit / ADTPro). Persisted
    // as `ssc_raw_mode`. Atomic so the TCP worker thread can read it
    // without holding bufferMtx.
    std::atomic<bool> rawMode_{false};

    // Decoded control-register state: the baud-rate index, word length and
    // stop bits set the character time (charsPerSecond), the word length
    // also masks RX data and bounds the parity check (evaluateRxFraming).
    uint8_t  wordLength_     = 8;
    bool     extraStop_      = false;
    uint8_t  baudIndex_      = 0;       // ctl[3:0]
    /// [B] Rockwell R6551, 1987 databook p. 2-119 (page image), "Transmit Data
    /// Register Not Loaded by Processor", figure 7: "IRQ interrupts continue to
    /// occur at the same rate as previously, except no data is transmitted",
    /// and the caption — "interrupts continue at character rate, even though
    /// no data is transmitted". This wakes a driver whose queue ran dry.
    /// `docs/audits/parite-mos6551-2026-11-01.md`, constat 2.
    double   cpuClockHz_     = 1022727.0;
    double   txIdleAcc_      = 0.0;     ///< cycles since the last idle TDRE
    // The machine peer (attachMachinePeer), under bufferMtx; the flag is the
    // CPU thread's lock-free test. The accumulators count MACHINE cycles of
    // the character in flight each way; `peerRx_` is what the peer answered
    // and has not yet sent down the line.
    pom2::SerialMachinePeer* machinePeer_ = nullptr;
    std::atomic<bool>        machinePeerArmed_{false};
    double                   peerTxAcc_ = 0.0;
    double                   peerRxAcc_ = 0.0;
    double                   peerPollAcc_ = 0.0;   ///< cycles since the last pollToGuest
    std::deque<uint8_t>      peerRx_;
    /// serviceMachinePeer feeds the peer nothing once `peerRx_`, the replies
    /// gathered in the same call and the answers the peer still holds
    /// (`pendingToGuest`) reach this many bytes (one 522-byte VSDrive answer
    /// and change), and asks `pollToGuest` for no more than the room left
    /// below it: back-pressure.
    static constexpr std::size_t kPeerRxBackPressure = 1024;
    void serviceMachinePeer(int cycles);
    /// deliverRxBytes' body, bufferMtx held (rxCount not counted).
    void deliverRxBytesLocked(const uint8_t* data, size_t n);
    double   bytesPerSecond_ = 0.0;     // 0 until the control register is written

    // Persistent status flags (RDRF/TDRE/DCD/DSR computed dynamically at
    // read-time, but OVERRUN/FRAMING/PARITY are sticky — cleared only by
    // read of RDR per [D] MAME `mos6551.cpp:278 @ mame0289`).
    uint8_t statusErrors_ = 0;

    // IRQ state (MAME-style mask). The pin level pushed to the bus is
    // simply `irqState_ != 0`; edge debouncing is handled by the base
    // class's `assertIrq()` so we don't cache an extra bool here.
    // Atomic: the TCP worker raises IRQ sources while the CPU thread reads
    // status / clears them. (The CPU IRQ *line* is only ever driven from the
    // CPU thread — see raiseIrqSource/advanceCycles.)
    std::atomic<uint8_t> irqState_{0};
    // Set by the worker when it changes irqState_; the CPU thread's
    // advanceCycles() consumes it to drive assertIrq() on the CPU thread.
    std::atomic<bool> irqLineDirty_{false};

    // Connection-edge tracking for DCD/DSR IRQ generation. Both bits move
    // together in this model (SSC + telnet has no separate carrier-vs-DTR
    // signalling), but we keep two IRQ source bits to mirror MAME.
    bool prevConnected_ = false;

    // TX rate-limit accounting (worker thread). `lastDrainTime_` is the
    // last wall-clock at which we replenished `sendBudget_`. Both reset on
    // every control-reg write so a change of baud rate doesn't dump a
    // backlog at once.
    double sendBudget_ = 0.0;
    std::chrono::steady_clock::time_point lastDrainTime_;


    /// Apply a write to the command register: decode DTR/echo/RX-IRQ,
    /// clear pending RX IRQ when its enable bit goes off ([D] MAME
    /// `mos6551.cpp:354-359 @ mame0289`), force TX MARK when DTR de-asserts.
    /// Caller must hold `bufferMtx`.
    void applyCommandReg(uint8_t v);
    /// Apply a write to the control register: decode word length, stop
    /// bits, baud-rate divider, recompute `bytesPerSecond_`, reset the
    /// rate-limit accumulator. Caller must hold `bufferMtx`. The rate counts
    /// the whole frame (start + data + parity + stop bits); applyCommandReg
    /// recomputes it too, parity being enabled there.
    void applyControlReg(uint8_t v);
    /// Programmed reset (write to status register): clear OVERRUN, then command
    /// bits 0-4 (parity bits 5-7 stay). A pending DCD/DSR interrupt stays too,
    /// [B] against [D] MAME: both sources are in the definition.
    /// Caller must hold `bufferMtx`.
    void applyProgrammedReset();
    /// The data bits of a byte at the programmed word length — the mask the
    /// receiver's shift register imposes. 8 bits = 0xFF, i.e. no clipping.
    /// Caller must hold `bufferMtx`.
    uint8_t receiveDataMask() const;
    /// Present the byte now at the head of the RX queue the way the 6551's
    /// receiver would, and set or clear SR_PARITY_ERROR for it.
    ///
    /// A host TCP stream has no wire parity of its own, so what is modelled is
    /// what the CHIP does with the byte it is handed: with fewer than 8 data
    /// bits programmed, the bit above them IS the parity bit, and the receiver
    /// strips it and compares it against the mode in the command register
    /// (odd/even, cmd[7:6], enabled by cmd[5]; mark/space: no check — [D] MAME
    /// `mos6551.cpp:375-380, 657-661 @ mame0289`). That is the whole of a 7E1 or 7O1 link, which
    /// is what period terminal software configures for a BBS.
    ///
    /// NOT modelled at 8 data bits: 8+parity is a 9-bit frame and a byte off a
    /// socket cannot carry the ninth. Caller must hold `bufferMtx`.
    void evaluateRxFraming();
    /// Called from the TCP worker when a client connects or disconnects.
    /// [D] MAME's "DCD/DSR pin change → status XOR → IRQ if DTR is asserted"
    /// logic (`mos6551.cpp:534-555 @ mame0289`) but driven by connect events rather
    /// than per-bit-clock polling.
    void onConnectionEdge(bool nowConnected);

    /// Is anything actually cabled to the port? DCD/DSR are active-low
    /// "device present" pins, and two different devices can hold them
    /// down: a telnet peer on the modem side, or an ImageWriter on the
    /// printer side. The tap counts because a printer is a DCE that is
    /// simply *there* — it has no carrier to acquire, so a firmware that
    /// waits for one (the //c's built-in printer port does, on every
    /// character) must not be told the line is dead.
    /// Caller must hold `bufferMtx` (reads `printerTap_`).
    bool deviceAttached() const { return connected || printerTap_; }

    Cable cable_ = Cable::Auto;              // guarded by bufferMtx
    /// The byte in TDR while CTS is inactive: the 6551 keeps it and sends it
    /// when CTS returns. A second write replaces it, as on the chip.
    bool    tdrHeld_     = false;
    uint8_t tdrHeldByte_ = 0;
    /// `inputLines()` with `bufferMtx` already held.
    InputLines inputLinesLocked() const;
    /// The 6551-side consequences of the handshake inputs moving: a DCD/DSR
    /// edge interrupts (`lineEdgeInterruptsLocked`), CTS returning releases a
    /// parked TDR byte. Caller holds `bufferMtx`.
    void applyInputLineChangeLocked(InputLines before, InputLines after);
    /// Put one byte on the line: TX ring, recent-bytes tail, printer spool,
    /// transmit interrupt. Caller holds `bufferMtx`.
    void transmitByte(uint8_t v);
    /// Latch new IRQ sources and push the line if it transitioned.
    /// Caller must hold `bufferMtx`.
    void raiseIrqSource(uint8_t mask);
    /// Clear specific IRQ sources (a status read clears all; a command write
    /// that disables RX interrupts clears IRQ_RDRF). Caller must hold
    /// `bufferMtx`.
    void clearIrqSource(uint8_t mask);
    /// Apply `irqState_ != 0` to the CPU pin if it differs from the
    /// previously asserted level. Caller must hold `bufferMtx`.
    void pushIrqLine();

    // TX (Apple II → TCP) and RX (TCP → Apple II) ring buffers.
    mutable std::mutex bufferMtx;
    std::deque<uint8_t> txBuf;     // bytes the CPU wrote, awaiting socket send
    /// Parallel to txBuf, one entry per byte: the lineSeconds at which it
    /// went onto the line. Only pushTxLocked / popTxLocked / clearTxLocked
    /// change the pair (a bare txBuf.clear() desynchronises it).
    std::deque<double>  txStamp_;
    void pushTxLocked(uint8_t b, double stamp);
    uint8_t popTxLocked();
    void clearTxLocked();
    /// The machine time (lineSeconds): written by the CPU thread only
    /// (advanceCycles), published for the transport's worker.
    double lineSeconds_ = 0.0;
    double secondsPerCycle_ = 1.0 / 1022727.0;
    std::atomic<double> lineSecondsPub_{0.0};
    std::deque<uint8_t> rxBuf;     // bytes from the socket, awaiting CPU read
    std::atomic<uint64_t> rxCount { 0 };
    std::atomic<uint64_t> txCount { 0 };
    // Recent-bytes peephole (latest ~256 bytes in each direction).
    std::deque<TrafficByte> rxTail;
    std::deque<TrafficByte> txTail;
    // Optional keyboard injection (setKeyboardSink). `typed_`: the text bytes
    // not handed over yet, by their number in the receive ring (0 = the ring
    // was full); `typedUpTo_`: the last number handed over. Under bufferMtx.
    std::function<void(uint8_t)> keyboardSink;
    std::function<void(uint8_t)> keyboardTakeBack_;
    struct TypedByte { uint64_t number; uint8_t byte; int wait; };
    std::deque<TypedByte> typed_;
    std::atomic<bool> typedArmed_{false};
    uint64_t rxPushed_ = 0, typedUpTo_ = 0;
    void serviceTypedBytes(int cycles);

    // Printer tap (see setPrinterTap). Guarded by bufferMtx like the TX
    // ring; the spool intentionally survives onReset() — it is host-side
    // paper trail, not machine state (same rule as PrinterCard's spool).
    bool printerTap_ = false;
    std::atomic<bool> modemLinesTied_{false};   // see setModemLinesTied
    bool       linesForTestSet_ = false;        // setInputLinesForTest
    InputLines linesForTest_{true, true, true};
    std::vector<uint8_t> printerSpool_;
    // Absolute offset of printerSpool_[0] in the ever-spooled byte stream —
    // lets the 1 MiB cap trim the consumed prefix without breaking the
    // drain cursor (see drainPrinterSpoolFrom).
    size_t printerSpoolBase_ = 0;
    // The cap drops half a megabyte out of the middle of a printout; warn
    // once so it is not silent, but only once (a guest that trips it will
    // trip it again immediately, and a log storm helps nobody).
    bool   printerSpoolTrimWarned_ = false;
    // What the printer side was before POM2's ADTPro server borrowed the
    // port (setTransport), restored when the server's transport leaves.
    struct PrinterLinkSaved {
        bool valid = false, tap = false;
        Cable cable = Cable::Auto;
        uint8_t dip1 = 0, dip2 = 0;
    } printerLinkSaved_;
    // The printer's side of the cable (setPrinterDtr / queuePrinterReply).
    bool                 printerDtr_ = true;
    std::deque<uint8_t>  printerReply_;
    double               printerReplyAcc_ = 0.0;
    std::atomic<bool>    printerReplyArmed_{false};
    void servicePrinterReply(int cycles);

    void buildRom();
};

#endif // POM2_SUPER_SERIAL_CARD_H
