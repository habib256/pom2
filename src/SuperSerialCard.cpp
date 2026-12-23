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

#include "SuperSerialCard.h"
#include "HostIoEpoch.h"
#include "Block512Backing.h"   // pom2::noteMediaWrite
#include "SlotRomAsm.h"

#include "SuperSerialTransport.h"
#include "Pom2Build.h"
#include "Logger.h"
#include "M6502.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <initializer_list>
#include <limits>
#if POM2_HAS_SOCKETS
// POSIX socket stack — used for the telnet bridge listener. Under
// Emscripten there is no BSD-socket API in the browser, so the
// listener / worker thread is compiled out and startListening()
// becomes a logged no-op. The rest of the SSC (6551 ACIA registers,
// slot ROM, Pascal 1.1 block) is fully functional in WASM; only the
// host-side TCP plumbing is dropped.
// Host socket stack for both families — POSIX and Winsock. SocketUtil.h
// (included above) is built on it and carries the accept/SIGPIPE idioms.
#endif

namespace {

constexpr size_t kBufCap   = 4096;     // bounded ring buffer (TX and RX)
constexpr size_t kTailCap  = 256;      // recent-bytes peephole

// MAME `mos6551.cpp:52-55 @ mame0289` — internal baud-rate divider table indexed by
// control bits 0-3: baud = xtal / (divider * 16) with the SSC's 1.8432 MHz
// crystal — fifteen standard rates from 50 baud (index 1) to 19200
// (index 15).
//
// Index 0 is 115,200 baud ON THIS CARD, and that is a correction: POM2 read
// it as "unconstrained" and paced nothing.
// [B] SSC manual, Table A-7 (p. 53): "Baud rate: $0 = 16 times external
//     clock; $1-$F = decimal in Table 2-5". With code 0 the divider is
//     bypassed, so the bit rate is the 16x clock itself / 16; on the SSC
//     that clock is the card's own 1.8432 MHz crystal (p. 46: "It and the
//     crystal at 3A form a 1.8432 MHz oscillator") — 115,200.
// [C] ADTPro @ 3580637b53fa, src/client/prodos/serial/ssc.asm:130 —
//     `BPSCTRL: .byte $1F,$10 ; 19200, 115200`: the driver programs $10 for
//     its 115,200 setting, and that is the rate its host side then talks.
// [D] AppleWin SerialComms.cpp reads it the same ("undoc'd 115.2K").
// The manual lists FIFTEEN supported rates and calls the external clock
// "not supported" (same table, bit 4): 115,200 is what the silicon does,
// not what Apple documented. The divider of 1 below already said so; only
// the special case in the old baud-to-rate helper contradicted it.
constexpr int kInternalDivider[16] = {
    1, 2304, 1536, 1048, 856, 768, 384, 192, 96, 64, 48, 32, 24, 16, 12, 6
};
constexpr double kSscXtalHz = 1843200.0;

// MAME `mos6551.cpp:57-64 @ mame0289`: per-cmd[2:3] table of {tx_irq, rts_active, brk}.
// Only `tx_irq` is consulted in POM2. It drives a real transmit interrupt:
// TDRE reads 1 while the host ring has room (0 behind an inactive CTS or a
// ring a paced peer filled), the write that empties TDR raises it, arming it
// on an empty transmitter raises it at once, and an idle armed transmitter
// re-interrupts once a character time (advanceCycles, the R6551's
// "Continuous Data Transmit"). This comment said until 2026-12-10 that TDRE
// was pinned high so the IRQ "never fires" — stale. The SSC's chip is a
// Synertek SY6551 (schematic 050-0045-A): the W65C51N data sheet's "TDRE is
// always a 1 … Transmitter Interrupts should never be enabled" (March 18,
// 2024, Bit 4) is that WDC part's erratum and is not cited here.
//
// DELIBERATELY NOT MODELLED, the other two columns:
//   * RTS. The card's RTS pin has no counterpart on a TCP stream (and the
//     telnet peer's flow control is TCP's own window), so `cmd[3:2] == 00`
//     — "RTS high, transmitter disabled" — cannot be distinguished from a
//     transmitter with nothing to say. A guest that de-asserts RTS still
//     gets its bytes; the silicon holds them ([B] Synertek SY6551, 1981-1982
//     Data Catalog p. 3-176, page image: 00 is "Transmitter: Off").
//   * BREAK. `cmd[3:2] == 11` holds TxD at SPACE for as long as it is set,
//     which is a LINE CONDITION, not a byte: there is nothing to put in the
//     stream that means it, and a telnet peer would have to be sent the
//     IAC BRK command to be told about it, which is a terminal-protocol
//     decision rather than a UART one. The command register still reads
//     back what the guest wrote, so a driver that programs a break and
//     clears it sees its own state; the peer simply never notices.
// Both matter only to hardware-handshaking software talking to a real modem,
// which is exactly the configuration the telnet bridge replaces.
constexpr bool kTxIrqEnableByCmd[4] = { false, true, false, false };

double baudIndexToBaud(uint8_t idx)
{
    const int divider = kInternalDivider[idx & 0xF];
    if (divider <= 0) return 0.0;
    return kSscXtalHz / (divider * 16.0);
}

// Characters per second on the line as the guest programmed it: one start
// bit, the data bits, the parity bit when the command register enables it
// (PME, bit 5), and the stop bits (control bit 7, SBN): 2, except 1 at 8 data
// WITH parity and 1½ at 5 data WITHOUT. [B] MOS 6551 data sheet Fig. 6 p. 7;
// [B] Rockwell R6551 (Jan 1981) p. 2 — page images, quoted in
// ssc_acia_smoke_test.cpp testControlRegBaud. (WDC's W65C51N, p. 12, has no
// parity and cannot decide those cases.) A frame is 7 to 11 bit times. [B]
// Synertek SY6551, the SSC's part (1981-1982 Data Catalog p. 3-175, page
// image): the same three cases. It paces the peer and the TDRE re-interrupt
// in machine cycles, not only the TCP drain.
double charsPerSecond(uint8_t baudIdx, uint8_t wordLength, bool extraStop, bool parity)
{
    const double baud = baudIndexToBaud(baudIdx);
    if (baud <= 0.0) return 0.0;
    const double stop = (!extraStop || (wordLength == 8 && parity)) ? 1.0
                      : (wordLength == 5 && !parity) ? 1.5 : 2.0;
    return baud / (1.0 + wordLength + (parity ? 1.0 : 0.0) + stop);
}

// Telnet IAC = $FF. We swallow IAC + 2 bytes (the most common 3-byte
// commands: WILL/WONT/DO/DONT) so a stock `telnet` client's option
// negotiation doesn't leak garbage bytes into the Apple II keyboard.
// IAC IAC ($FF $FF) is a literal escaped $FF — pass one $FF through.
// swallowTelnetIac replaced by the persistent member state machine
// SuperSerialCard::processTelnetRx (see header) — a stateless per-call
// function can neither span a recv() chunk boundary nor handle the
// variable-length IAC SB … IAC SE subnegotiation. Definition follows the
// anonymous namespace.

// normalizeLineEndings moved to a public static member (see header) so it
// can be unit-tested directly; definition follows the anonymous namespace.

}  // namespace

// Line-ending normalisation for telnet-sourced RX: a stock telnet client
// sends CR LF on ENTER and bare LF on some line-mode tools, but the Apple
// II expects CR alone. Applying once here on RX symmetrises the rxBuf and
// keyboard-sink consumers.
// Transformations:
//   * drop NUL ($00) FIRST — per RFC 854 a telnet client transmits a bare
//     carriage return as the two-byte sequence CR NUL. The NUL must be
//     dropped before it can touch `prevCR`; otherwise the CR-state is lost
//     and a following LF (CR NUL LF) is wrongly emitted as a second CR.
//   * collapse CR LF → CR (strip the LF after a CR).
//   * map bare LF → CR.
// Buffer mutated in place, returns new length.
size_t SuperSerialCard::normalizeLineEndings(uint8_t* data, size_t n,
                                             bool& prevCR)
{
    size_t w = 0;
    for (size_t r = 0; r < n; ++r) {
        uint8_t c = data[r];
        if (c == 0) continue;                       // drop NUL before prevCR
        if (c == '\n' && prevCR) { prevCR = false; continue; }
        prevCR = (c == '\r');
        if (c == '\n') c = '\r';
        data[w++] = c;
    }
    return w;
}

// Telnet TX escaping (RFC 854). Two transformations, applied byte-by-byte
// as the worker drains txBuf in telnet text mode (raw mode sends verbatim —
// same flag that gates the RX-side IAC/CR filters):
//   * $FF → IAC IAC ($FF $FF). A literal data $FF would otherwise start an
//     IAC command sequence at the peer and corrupt the stream.
//   * bare CR → CR NUL. RFC 854 requires a carriage return that is not part
//     of CR LF to be transmitted as the two-byte sequence CR NUL; the Apple
//     II's newline is a bare CR, so every CR it emits gets the NUL.
void SuperSerialCard::appendTelnetTxEscaped(std::vector<uint8_t>& out, uint8_t b)
{
    out.push_back(b);
    if (b == 0xFF)      out.push_back(0xFF);    // IAC IAC
    else if (b == '\r') out.push_back(0x00);    // CR NUL
}

// RFC 854 §"Telnet Options": a party that receives a request to enable an
// option it does not want MUST refuse it, and refusing means answering — WONT
// to a WILL, DONT to a DO. Silence is not a legal answer and it is not an
// inert one either: a stock `telnet` client sends its opening WILL/DO burst,
// waits for the replies, and with none arriving it settles into LINE MODE and
// local echo. The user then types a whole line before the Apple II sees any of
// it, and sees every character twice.
//
// The two options POM2 does want are the ones that make the link an 8-bit
// character-at-a-time pipe, which is what a serial port is:
//   * BINARY (0)   — RFC 856, no 7-bit or NVT translation.
//   * SGA    (3)   — RFC 858, suppress go-ahead; a client that gets WILL SGA
//                    leaves line mode.
// Everything else is refused. `swallowed` is what the caller already did and
// stays done; only the ANSWER is new.
void SuperSerialCard::answerTelnetOption(uint8_t command, uint8_t option)
{
    constexpr uint8_t kIac  = 0xFF;
    constexpr uint8_t kWill = 0xFB, kWont = 0xFC, kDo = 0xFD, kDont = 0xFE;
    constexpr uint8_t kOptBinary = 0x00, kOptSga = 0x03;

    const bool accept = (option == kOptBinary || option == kOptSga);
    uint8_t answer;
    switch (command) {
    // "You may" / "You must not": we answer about OUR OWN side.
    case kDo:   answer = accept ? kWill : kWont; break;
    case kDont: answer = kWont; break;
    // "I will" / "I won't": we answer about THEIR side.
    case kWill: answer = accept ? kDo : kDont;   break;
    case kWont: answer = kDont; break;
    default: return;
    }

    // RFC 854, General Considerations 3(b): acknowledge changes, not a
    // request for a mode already in effect. Track each direction of BOTH
    // accepted options; even SGA needs state to prevent acknowledgment loops.
    const bool local = command == kDo || command == kDont;
    bool* enabled = nullptr;
    if (option == kOptBinary)
        enabled = local ? &telnetBinaryTx_ : &telnetBinaryRx_;
    else if (option == kOptSga)
        enabled = local ? &telnetSgaTx_ : &telnetSgaRx_;
    if (enabled) {
        const bool requested = command == kDo || command == kWill;
        if (*enabled == requested) return;
    } else if (command == kDont || command == kWont) {
        return;  // unsupported options are already disabled
    }

    std::lock_guard<std::mutex> lk(bufferMtx);
    // Straight into the raw reply queue, not txBuf: these bytes are telnet
    // PROTOCOL and must reach the wire unescaped, whereas everything in txBuf
    // is guest data and gets IAC-doubled on the way out.
    constexpr size_t kReplyCap = 256;      // a negotiation burst, not a stream
    if (telnetReply_.size() + 3 > kReplyCap) return;
    // Change state only when its answer fits. Otherwise a retry must still
    // be able to obtain the acknowledgment that was not queued this time.
    if (enabled) *enabled = command == kDo || command == kWill;
    telnetReply_.push_back(kIac);
    telnetReply_.push_back(answer);
    telnetReply_.push_back(option);
}

size_t SuperSerialCard::processTelnetRx(uint8_t* data, size_t n)
{
    size_t w = 0;
    for (size_t r = 0; r < n; ++r) {
        const uint8_t b = data[r];
        switch (telnetState_) {
        case TelnetState::Text:
            if (b == 0xFF) telnetState_ = TelnetState::Iac;   // start of command
            else           data[w++] = b;                     // data byte
            break;
        case TelnetState::Iac:
            if (b == 0xFF) {                                  // IAC IAC → literal 0xFF
                data[w++] = 0xFF;
                telnetState_ = TelnetState::Text;
            } else if (b >= 0xFB && b <= 0xFE) {              // WILL/WONT/DO/DONT
                // Persistent, like telnetState_: a chunk boundary can fall
                // between the command and its option byte.
                telnetCommand_ = b;
                telnetState_ = TelnetState::Opt;              // one option byte follows
            } else if (b == 0xFA) {                           // SB — subnegotiation
                telnetState_ = TelnetState::Sb;
            } else {                                          // 2-byte command (GA, NOP, …)
                telnetState_ = TelnetState::Text;
            }
            break;
        case TelnetState::Opt:
            // Swallow the option byte — and ANSWER it. See answerTelnetOption.
            answerTelnetOption(telnetCommand_, b);
            telnetCommand_ = 0;
            telnetState_ = TelnetState::Text;
            break;
        case TelnetState::Sb:
            if (b == 0xFF) telnetState_ = TelnetState::SbIac; // maybe IAC SE
            // else: subnegotiation payload — dropped
            break;
        case TelnetState::SbIac:
            if (b == 0xF0)      telnetState_ = TelnetState::Text; // IAC SE → end SB
            else                telnetState_ = TelnetState::Sb;   // IAC IAC / nested cmd → stay in SB
            break;
        }
    }
    return w;
}

SuperSerialCard::SuperSerialCard(int slotNum)
    : slot(slotNum)
{
    buildRom();
}

SuperSerialCard::~SuperSerialCard()
{
    stopListening();
}

std::string SuperSerialCard::hayesHost() const
{
    return hayesActive() ? transport_->hayesHost() : std::string{};
}

bool SuperSerialCard::hayesActive() const
{
    return transport_ && transport_->isHayes() && transport_->isListening();
}

bool SuperSerialCard::startListening(uint16_t newPort)
{
    // The card does not know how to MAKE a transport — that would be a device
    // reaching into the runtime for a socket and a thread, which the
    // configure-time layer guard rejects. Whoever plugs the card gives it one
    // (MainWindow, pom2_headless), and a card with none simply has nothing on
    // the far end: the ACIA still works, PR#n output still fills the TX
    // counter, there is just no peer.
    if (!transport_) {
        port = newPort;
        return false;
    }
    const bool ok = transport_->start(newPort);
    port = transport_->port();
    listening = transport_->isListening();
    // Only a telnet listener stays wanted when refused: a Hayes modem dials
    // (its port is the BBS's) and the ADTPro server is not a socket, so a
    // failed start of either kept "wanted" wrote ssc_listening on and the
    // next launch opened a listener nobody asked for (bug hunt pass 9).
    listenRefused_ = !listening && !transport_->isHayes() && !transport_->isVsDrive();
    return ok;
}

void SuperSerialCard::stopListening()
{
    listenRefused_ = false;
    if (!transport_) { listening = false; return; }
    transport_->stop();
    listening = transport_->isListening();
    connected = false;
}

void SuperSerialCard::setTransport(std::unique_ptr<pom2::SuperSerialTransport> t)
{
    // Replacing a live transport must not leave its thread running.
    if (transport_) transport_->stop();
    // POM2's ADTPro server borrows the port from the printer: the window
    // that starts it turns the printer tap off, cables a null modem and (on
    // a card) selects communications mode — and its Stop put back only the
    // transport. PR#1 then never reached the ImageWriter again until a
    // relaunch (hunt 2026-12-09, finding 32, already in v1.3.1). So the card
    // keeps the printer side as it was when a server transport arrived and
    // restores it when an ordinary transport replaces the server.
    const bool wasServer = transport_ && transport_->isVsDrive();
    const bool isServer  = t && t->isVsDrive();
    if (isServer && !wasServer) {
        std::lock_guard<std::mutex> lk(bufferMtx);
        printerLinkSaved_ = { true, printerTap_, cable_, lastDip1, lastDip2 };
    }
    transport_ = std::move(t);
    listening = transport_ && transport_->isListening();
    listenRefused_ = false;
    if (wasServer && !isServer && printerLinkSaved_.valid) {
        std::lock_guard<std::mutex> lk(bufferMtx);
        const InputLines before = inputLinesLocked();
        printerTap_ = printerLinkSaved_.tap;
        cable_      = printerLinkSaved_.cable;
        lastDip1    = printerLinkSaved_.dip1;
        lastDip2    = printerLinkSaved_.dip2;
        printerLinkSaved_.valid = false;
        applyInputLineChangeLocked(before, inputLinesLocked());
    }
}

bool SuperSerialCard::vsDriveActive() const
{
    return transport_ && transport_->isVsDrive() && transport_->isListening();
}

std::string SuperSerialCard::vsDrivePath(int drive) const
{
    return transport_ ? transport_->vsDrivePath(drive) : std::string{};
}

bool SuperSerialCard::vsDriveReadOnly(int drive) const
{
    return transport_ && transport_->vsDriveReadOnly(drive);
}

pom2::AdtEngine* SuperSerialCard::adtEngine()
{
    return transport_ ? transport_->adtEngine() : nullptr;
}

std::string SuperSerialCard::adtFolder() const
{
    return transport_ ? transport_->adtFolder() : std::string{};
}

// ── Transport hooks ─────────────────────────────────────────────────────
//
// Moved verbatim out of runWorker(): the filtering, the delivery fan-out and
// the paced drain are card behaviour, and they stayed inside the worker only
// because the worker was a card member. Every lock they take is the card's.

size_t SuperSerialCard::processTransportTextRx(uint8_t* data, size_t n)
{
    // Apply each BINARY transition at its position in the stream (RFC 856
    // section 5, https://www.rfc-editor.org/rfc/rfc856#section-5). Parsing
    // the entire buffer first used its FINAL mode for earlier data too,
    // making CR/LF/NUL handling depend on TCP recv() boundaries.
    size_t written = 0;
    for (size_t i = 0; i < n; ++i) {
        uint8_t byte = data[i];
        const size_t produced = processTelnetRx(&byte, 1);
        // IAC unescaping still applies in BINARY; only NVT normalization
        // stops. Clear CR history even if this byte only enabled BINARY.
        if (telnetBinaryRx_) {
            telnetPrevCR_ = false;
            if (produced) data[written++] = byte;
        } else if (produced && normalizeLineEndings(&byte, 1, telnetPrevCR_)) {
            data[written++] = byte;
        }
    }
    return written;
}

void SuperSerialCard::deliverTransportBytes(const uint8_t* data, size_t n,
                                            bool textMode)
{
    if (n == 0) return;
    deliverRxBytes(data, n);
    if (!textMode) return;

    // Copy the sink under the lock and call it outside: it is host-supplied
    // (the paste / keyboard path) and must not run with bufferMtx held.
    std::function<void(uint8_t)> sink;
    {
        std::lock_guard<std::mutex> lk(bufferMtx);
        sink = keyboardSink;
    }
    if (!sink) return;
    for (size_t i = 0; i < n; ++i) sink(data[i]);
}

void SuperSerialCard::pushTxLocked(uint8_t b, double stamp)
{
    if (txBuf.size() >= kBufCap) popTxLocked();
    txBuf.push_back(b);
    txStamp_.push_back(stamp);
}

void SuperSerialCard::clearTxLocked()
{
    txBuf.clear();
    txStamp_.clear();
}

uint8_t SuperSerialCard::popTxLocked()
{
    const uint8_t b = txBuf.front();
    txBuf.pop_front();
    txStamp_.pop_front();
    return b;
}

double SuperSerialCard::nextTxStamp() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return txStamp_.empty() ? std::numeric_limits<double>::infinity() : txStamp_.front();
}

size_t SuperSerialCard::drainTransportTx(std::vector<uint8_t>& out, bool commandMode,
                                         std::vector<double>* stamps)
{
    // AT commands terminate at CR. Telnet quoting belongs to the data link.
    const bool raw = commandMode || rawMode_.load(std::memory_order_relaxed);
    size_t taken = 0;

    std::lock_guard<std::mutex> lk(bufferMtx);
    const bool wasFull = txBuf.size() >= kBufCap;

    // Telnet option answers first, VERBATIM — they are protocol, not guest
    // data, so they must not be IAC-escaped, and they must not wait behind a
    // rate-limited TX ring either: a peer still negotiating has nothing to
    // send us until it has our answer.
    if (!telnetReply_.empty() && !raw) {
        out.insert(out.end(), telnetReply_.begin(), telnetReply_.end());
        if (stamps) stamps->resize(out.size(), std::numeric_limits<double>::quiet_NaN());
        telnetReply_.clear();
    }
    // One stamp per output byte: the source byte's (see the header).
    auto stampTo = [&](double t) { if (stamps) stamps->resize(out.size(), t); };

    const auto now = std::chrono::steady_clock::now();
    if (bytesPerSecond_ > 0.0) {
        // Credit accrues with wall time and is capped at 50 ms of line time,
        // so a long pause cannot burst the whole ring onto the wire at once —
        // the emulated line has a speed and the far end should see it. The
        // cap used to be kBufCap, the ring's own size: after 2.5 s idle at
        // 19200 baud one drain sent all 4000 queued bytes (bug hunt
        // 2026-09-29). The worker drains every ~2 ms, so 50 ms never starves.
        const double dt =
            std::chrono::duration<double>(now - lastDrainTime_).count();
        sendBudget_ += dt * bytesPerSecond_;
        const double cap = std::max(1.0, bytesPerSecond_ * 0.05);
        if (sendBudget_ > cap) sendBudget_ = cap;
        const size_t take = static_cast<size_t>(sendBudget_);
        while (taken < take && !txBuf.empty()) {
            const double t = txStamp_.front();
            const uint8_t b = popTxLocked();
            if (raw || telnetBinaryTx_) {
                out.push_back(b);
                if (!raw && b == 0xFF) out.push_back(0xFF);   // IAC IAC survives BINARY
            } else {
                appendTelnetTx(out, b);
            }
            stampTo(t);
            ++taken;
        }
        sendBudget_ -= static_cast<double>(taken);
    } else if (!txBuf.empty()) {
        // Unthrottled: the guest asked for no rate limit.
        out.reserve(out.size() + txBuf.size());
        while (!txBuf.empty()) {
            const double t = txStamp_.front();
            const uint8_t b = popTxLocked();
            if (raw || telnetBinaryTx_) {
                out.push_back(b);
                if (!raw && b == 0xFF) out.push_back(0xFF);   // IAC IAC survives BINARY
            } else {
                appendTelnetTx(out, b);
            }
            stampTo(t);
            ++taken;
        }
    }
    // A CR with no LF already queued behind it is a bare CR: its NUL goes
    // out now rather than with the next byte (the Apple II's newline IS a
    // lone CR, and the peer should not wait a keystroke for it).
    if (txPendingCr_ && (txBuf.empty() || txBuf.front() != '\n')) {
        out.push_back(0x00);
        // The CR's own stamp: the last one handed out (or, when the CR left
        // in an earlier drain, the NUL is protocol and the guard ignores it).
        if (stamps) {
            const double t = stamps->empty() ? std::numeric_limits<double>::quiet_NaN()
                                             : stamps->back();
            stamps->resize(out.size(), t);
        }
        txPendingCr_ = false;
    }
    lastDrainTime_ = now;
    // Room again in a ring that held TDRE low: the transmitter is empty,
    // which on a 6551 is the transmit interrupt (see transmitByte).
    if (wasFull && taken > 0 && txIrqEnable_) raiseIrqSource(IRQ_TDRE);
    return taken;
}

void SuperSerialCard::onTransportConnected()
{
    resetTelnet();   // fresh IAC + CR state per connection
    {
        // ...and a fresh RECEIVER, for the same reason. A real 6551 has a
        // one-byte RDR, so bytes a peer sent and the guest never read are
        // gone the moment the carrier drops; POM2's 4 KB host-side ring kept
        // them, and the NEXT telnet client was answered with the previous
        // one's unread typing (`p4_ssc_hostile` S1: connect, send "OLD",
        // hang up, reconnect — the guest reads "OLD" from the new session).
        // The TX ring is deliberately NOT cleared: those are bytes the GUEST
        // wrote and has already been told went out (TDRE read 1), and
        // dropping them would lose a PR#2 listing that was mid-flight.
        std::lock_guard<std::mutex> lk(bufferMtx);
        rxBuf.clear();
        statusErrors_ &= static_cast<uint8_t>(~SR_OVERRUN);
        // Transport worker thread: drop the source, let the CPU thread move
        // the line. clearIrqSource() drives assertIrq() directly, which is
        // CPU-thread-only state (see raiseIrqSource).
        irqState_ &= static_cast<uint8_t>(~IRQ_RDRF);
        irqLineDirty_.store(true, std::memory_order_release);
    }
    connected = true;
    onConnectionEdge(true);
}

void SuperSerialCard::onTransportDisconnected()
{
    connected = false;
    onConnectionEdge(false);
}

void SuperSerialCard::deliverRxBytes(const uint8_t* data, size_t n)
{
    if (n == 0) return;
    std::lock_guard<std::mutex> lk(bufferMtx);
    deliverRxBytesLocked(data, n);
    rxCount += n;
}

void SuperSerialCard::deliverRxBytesLocked(const uint8_t* data, size_t n)
{
    const auto now = std::chrono::steady_clock::now();
    bool armRxIrq = false;
    bool echoLoopback = false;
    {
        for (size_t i = 0; i < n; ++i) {
            // MAME `mos6551.cpp:651-652 @ mame0289`: SR_RDRF still set on the next
            // byte's arrival → set SR_OVERRUN. We model the same on ring
            // overflow — a host driver that hasn't drained rxBuf loses
            // the oldest unread byte and gets OVERRUN flagged on its
            // next status read. Critical for Kermit-CRC / XMODEM-CRC
            // retransmit logic.
            if (rxBuf.size() >= kBufCap) {
                rxBuf.pop_front();
                statusErrors_ |= SR_OVERRUN;
            }
            rxBuf.push_back(data[i]);
            rxTail.push_back({now, data[i]});
            if (rxTail.size() > kTailCap) rxTail.pop_front();
        }
        armRxIrq = rxIrqEnable_;
        // ECHO STILL NEEDS DTR. MAME's transmitter is gated on `!m_dtr`
        // throughout (`mos6551.cpp:384-388 @ mame0289` parks it at MARK when DTR is
        // de-asserted, and the echo path in `:703-713 @ mame0289` transmits through that
        // same gate), and POM2's own TDR write already honours it — so a card
        // with DTR down dropped bytes the guest wrote but happily echoed bytes
        // the peer sent, which is the transmitter running with its enable off.
        echoLoopback = echoMode_ && dtrAsserted_;
        // MAME `mos6551.cpp:703-713 @ mame0289`: REM=1 routes the RX line to TX
        // (unless OVERRUN is set, in which case the line idles high).
        // POM2 doesn't have bit-time accuracy, so the byte-level
        // equivalent is to push each received byte straight into txBuf.
        if (echoLoopback && !(statusErrors_ & SR_OVERRUN)) {
            for (size_t i = 0; i < n; ++i) {
                pushTxLocked(data[i], lineSeconds());
                txTail.push_back({now, data[i]});
                if (txTail.size() > kTailCap) txTail.pop_front();
                ++txCount;
            }
        }
        if (armRxIrq) raiseIrqSource(IRQ_RDRF);
    }
}

bool SuperSerialCard::awaitsHostWork() const
{ std::lock_guard<std::mutex> lk(bufferMtx); return machinePeer_ && machinePeer_->hostWorkInFlight(); }
void SuperSerialCard::attachMachinePeer(pom2::SerialMachinePeer* peer)
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    machinePeer_ = peer;
    peerTxAcc_ = 0.0;
    peerRxAcc_ = 0.0;
    peerPollAcc_ = 0.0;
    peerRx_.clear();
    machinePeerArmed_.store(peer != nullptr, std::memory_order_relaxed);
}

void SuperSerialCard::serviceMachinePeer(int cycles)
{
    {
        std::lock_guard<std::mutex> lk(bufferMtx);
        if (!machinePeer_) return;
        // One character time at the programmed rate, in MACHINE cycles
        // (cpuClockHz_ is the machine clock: setMachineCpuClock): the same
        // at x1 and x2 in the guest's time. Unprogrammed (no rate yet): at
        // once.
        const double perChar = bytesPerSecond_ > 0.0 ? cpuClockHz_ / bytesPerSecond_ : 0.0;
        // Down the line to the guest, one character time each.
        if (peerRx_.empty()) {
            peerRxAcc_ = 0.0;
        } else {
            peerRxAcc_ += cycles;
            while (!peerRx_.empty() && peerRxAcc_ >= perChar) {
                const uint8_t b = peerRx_.front();
                peerRx_.pop_front();
                deliverRxBytesLocked(&b, 1);
                ++rxCount;
                peerRxAcc_ -= perChar;
            }
            if (peerRx_.empty()) peerRxAcc_ = 0.0;
        }
        // Up the line to the peer: a byte reaches it when its last bit has
        // left, and what it answers starts down one character time later.
        if (txBuf.empty()) {
            peerTxAcc_ = 0.0;
        } else {
            const bool wasFull = txBuf.size() >= kBufCap;
            peerTxAcc_ += cycles;
            std::vector<uint8_t> replies;
            size_t taken = 0;
            // Back-pressure: the peer takes no more while it still holds
            // more than kPeerRxBackPressure bytes to send down the line. A
            // VSDrive read request is 5 bytes and its answer 522, so a guest
            // that sent requests and never took the answers grew this queue
            // without bound: ~1.2 MB per emulated second at 115 200 baud
            // (bug hunt 2026-12-04). [F] What a real host does is not
            // measured: an ADTPro server blocked in its serial write stops
            // reading, which is the shape taken here; how much its OS
            // buffers first is the host's, and this bound is POM2's.
            while (!txBuf.empty() && peerTxAcc_ >= perChar &&
                   peerRx_.size() + replies.size() + machinePeer_->pendingToGuest() <
                       kPeerRxBackPressure) {
                const uint8_t b = popTxLocked();
                peerTxAcc_ -= perChar;
                ++taken;
                machinePeer_->receiveFromGuest(b, replies);
                // An answer the byte completed starts down the line one
                // character time after it (the ADTPro engine queues its
                // answers instead of returning them), within the same bound.
                const std::size_t held = peerRx_.size() + replies.size();
                if (held < kPeerRxBackPressure)
                    machinePeer_->pollToGuest(replies, kPeerRxBackPressure - held, 0.0);
            }
            if (txBuf.empty()) peerTxAcc_ = 0.0;
            // Held back, the line is idle: no burst of banked character
            // times when the peer catches up.
            else if (peerTxAcc_ > perChar) peerTxAcc_ = perChar;
            if (!replies.empty()) {
                if (peerRx_.empty()) peerRxAcc_ = 0.0;
                peerRx_.insert(peerRx_.end(), replies.begin(), replies.end());
            }
            if (wasFull && taken > 0 && txIrqEnable_) raiseIrqSource(IRQ_TDRE);
        }
        // What the peer sends on its own, asked about once a character time
        // (a poll per instruction would take the peer's lock a million times
        // a second for nothing), in the machine's seconds, and only while the
        // line down to the guest has room (the same back-pressure).
        peerPollAcc_ += cycles;
        const double pollEvery = perChar > 0.0 ? perChar : 512.0;
        if (peerPollAcc_ >= pollEvery && peerRx_.size() < kPeerRxBackPressure) {
            std::vector<uint8_t> more;
            machinePeer_->pollToGuest(more, kPeerRxBackPressure - peerRx_.size(),
                                      cpuClockHz_ > 0.0 ? peerPollAcc_ / cpuClockHz_ : 0.0);
            peerPollAcc_ = 0.0;
            if (!more.empty()) {
                if (peerRx_.empty()) peerRxAcc_ = 0.0;
                peerRx_.insert(peerRx_.end(), more.begin(), more.end());
            }
        }
    }
    // On the CPU thread already: drive the line now.
    if (irqLineDirty_.exchange(false, std::memory_order_acquire)) pushIrqLine();
}

size_t SuperSerialCard::rxQueueDepth() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return rxBuf.size();
}

size_t SuperSerialCard::txQueueDepth() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return txBuf.size();
}

void SuperSerialCard::onPowerCycle()
{
    // Power off kills the line: what the host ring was still pacing out goes
    // with it. Then everything a reset does.
    {
        std::lock_guard<std::mutex> lk(bufferMtx);
        clearTxLocked();
        txPendingCr_ = false;
    }
    onReset();
}

void SuperSerialCard::onReset()
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    // The TX ring SURVIVES a reset. TDRE read 1 the moment each byte was
    // written, so every byte in it has left the 6551 as far as the guest can
    // tell; the ring only paces them onto the wire. A 6551 losing RESET stops
    // its transmitter and loses at most the byte in the shift register — the
    // reading the DTR path already follows (applyCommandReg, 2026-10-23).
    // Clearing it here lost up to 4 KB (13 s at 300 baud) of a listing whose
    // program ended with Ctrl-Reset. onPowerCycle clears it.
    rxBuf.clear();
    tdrHeld_      = false;
    rdrLatch_     = 0;
    statusErrors_ = 0;
    sendBudget_   = 0.0;
    lastDrainTime_ = std::chrono::steady_clock::now();
    // Full hardware reset (Ctrl-Reset). MAME `mos6551.cpp:139-161 @ mame0289`:
    //   write_command(0); write_control(0); m_irq_state = 0;
    // applyCommandReg(0) will lower DTR (→ disable both IRQs), force MARK,
    // and clear any pending IRQ source.
    // [B] Synertek SY6551 (the SSC's part; 1981-1982 Data Catalog pp. 3-175,
    // 3-176, page images) resets the command register to $00, as Rockwell
    // R6551 p. 2, W65C51N p. 13 and [D] MAME; only MOS 6551 Fig. 7 gives $02.
    applyCommandReg(0);
    applyControlReg(0);
    irqState_ = 0;
    pushIrqLine();
}

void SuperSerialCard::onUnplug()
{
    // Drop this slot's contribution to the wire-OR IRQ so the
    // aggregator doesn't keep the bit stuck once the card vanishes.
    irqState_ = 0;
    pushIrqLine();
}

void SuperSerialCard::applyCommandReg(uint8_t v)
{
    // MAME `mos6551.cpp:346-391 @ mame0289`. `m_dtr` in MAME tracks the inverted pin
    // (output_dtr(!(cmd&1))), so dtrAsserted_ here = (cmd & 1) — the
    // "device ready, please interrupt me" state.
    cmdReg = v;
    const bool prevDtr = dtrAsserted_;
    dtrAsserted_ = (v & 0x01) != 0;
    rxIrqEnable_ = !((v >> 1) & 1) && dtrAsserted_;
    const int txCtl = (v >> 2) & 0x3;
    const bool txIrqEnable = kTxIrqEnableByCmd[txCtl] && dtrAsserted_;
    txIrqEnable_ = txIrqEnable;
    echoMode_ = (v & 0x10) != 0;
    // The parity bit (PME, bit 5) is part of the character time. Only the
    // rate: the pacing budget stays, a command write is no new line speed.
    // And only once the control register has set a rate: until then the
    // line is unpaced (`bytesPerSecond_` 0, SuperSerialCard.h), and a
    // command write alone must not start pacing it at the reset divider.
    if (bytesPerSecond_ > 0.0)
        bytesPerSecond_ = charsPerSecond(baudIndex_, wordLength_, extraStop_, (v & 0x20) != 0);

    // Pending-IRQ cleanup when an enable bit goes off, MAME
    // `mos6551.cpp:354-370 @ mame0289`.
    if (!rxIrqEnable_ && (irqState_ & IRQ_RDRF)) {
        irqState_ &= ~uint8_t{IRQ_RDRF};
    }
    if (!txIrqEnable && (irqState_ & IRQ_TDRE)) {
        irqState_ &= ~uint8_t{IRQ_TDRE};
    }
    // ...and the other way round: arming the transmit interrupt while TDRE
    // reads 1 raises it at once (POM2's own; [D] MAME `mos6551.cpp:363-370 @
    // mame0289` only clears it here and raises it at STATE_START, :758-762).
    // A driver that enables the TX interrupt, then waits in WFI for the ISR
    // to feed the next byte needs that first one. Not while TDRE reads 0: a
    // byte held behind an inactive CTS, or a paced peer's ring full.
    if (txIrqEnable && !(irqState_ & IRQ_TDRE) && !tdrHeld_ &&
        !(connected && txBuf.size() >= kBufCap)) {
        irqState_ |= uint8_t{IRQ_TDRE};
    }

    // DTR transitions: MAME `mos6551.cpp:384-388 @ mame0289` — when DTR is
    // de-asserted (m_dtr=1, i.e. cmd bit 0 == 0 here), force TX MARK +
    // output_txd(1): the transmitter stops. ([D] MAME keeps the byte in
    // TDR and sends it once DTR returns, :715-719, :737-746; POM2 drops it.)
    //
    // In POM2 that is the CTS-held byte and nothing else. The TX ring is NOT
    // the 6551: every byte in it left the chip as far as the guest can tell,
    // and the ring is only the pacing onto the wire. Clearing it here lost whole
    // messages on any driver that closes right after writing — A2osX's
    // CLOSE is a programmed reset straight after the last byte, so
    // `echo HELLO > /dev/com2` sent nothing at all (2026-10-23; real
    // hardware loses at most the byte being shifted out). Going the other
    // way (de-assert → assert) doesn't auto-resume: the driver writes new
    // bytes to TDR which we'll then send.
    if (prevDtr && !dtrAsserted_) {
        ++dtrDrops_;
        // Leaving the CTS-held byte would let a later cable change transmit
        // stale data after the port was closed.
        tdrHeld_ = false;
    }
    pushIrqLine();
}

uint8_t SuperSerialCard::receiveDataMask() const
{
    if (wordLength_ >= 8) return 0xFF;
    return static_cast<uint8_t>((1u << wordLength_) - 1u);
}

void SuperSerialCard::evaluateRxFraming()
{
    // The flag describes the byte in RDR, so it is recomputed for whichever
    // byte is at the head now — the sticky ones (OVERRUN) are untouched.
    statusErrors_ &= static_cast<uint8_t>(~SR_PARITY_ERROR);

    if (rxBuf.empty()) return;
    if (!(cmdReg & 0x20)) return;      // PME clear: the frame carries no parity
    if (wordLength_ >= 8) return;      // see the header: no ninth bit to carry it

    const uint8_t raw  = rxBuf.front();
    const uint8_t data = static_cast<uint8_t>(raw & receiveDataMask());
    const bool received =
        (raw & static_cast<uint8_t>(1u << wordLength_)) != 0;

    // Parity of the data bits — Kernighan's bit count, parity of the count.
    bool ones = false;
    for (uint8_t m = data; m; m = static_cast<uint8_t>(m & (m - 1)))
        ones = !ones;

    // [B] Apple III Service Reference Manual, SY6551 Command Register table:
    // receive checks odd and even parity. Mark and space select a fixed
    // transmit bit and disable the receive check.
    const uint8_t pmc = static_cast<uint8_t>((cmdReg >> 6) & 0x03);
    if (pmc >= 2) return;
    const bool expected = (pmc == 0) ? !ones : ones;    // odd : even
    if (received != expected) statusErrors_ |= SR_PARITY_ERROR;
}

void SuperSerialCard::applyControlReg(uint8_t v)
{
    // MAME `mos6551.cpp:325-344 @ mame0289`. We don't model rx/tx clock direction
    // (bit 4) since POM2 has no external clock source; word length and
    // extra-stop are not enforced on TX (a TX bit-clip would break the
    // 8-bit-clean policy we already documented in the previous bit-7-strip
    // removal); with the baud-rate divider they set the character time
    // (charsPerSecond, 2026-12-17).
    ctlReg = v;
    baudIndex_       = v & 0x0F;
    wordLength_      = static_cast<uint8_t>(8 - ((v >> 5) & 0x3));
    extraStop_       = (v & 0x80) != 0;
    bytesPerSecond_  = charsPerSecond(baudIndex_, wordLength_, extraStop_, (cmdReg & 0x20) != 0);
    sendBudget_      = 0.0;
    lastDrainTime_   = std::chrono::steady_clock::now();
}

void SuperSerialCard::applyProgrammedReset()
{
    // MAME `mos6551.cpp:316-323 @ mame0289`. Programmed reset clears OVERRUN +
    // DCD/DSR IRQ sources, then write_command(cmd & ~0x1F) — preserves
    // parity bits 5-7. The previous POM2 code wiped cmdReg entirely,
    // leaving any parity config in undefined state.
    statusErrors_ &= ~uint8_t{SR_OVERRUN};
    irqState_ &= ~uint8_t{IRQ_DCD | IRQ_DSR};
    applyCommandReg(cmdReg & ~uint8_t{0x1F});
}

void SuperSerialCard::onConnectionEdge(bool nowConnected)
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    if (prevConnected_ == nowConnected) return;
    prevConnected_ = nowConnected;
    if (const uint8_t sources = connectionEdgeSourcesLocked(nowConnected))
        raiseIrqSource(sources);
}

uint8_t SuperSerialCard::connectionEdgeSourcesLocked(bool nowConnected) const
{
    uint8_t sources = 0;
    // A paced peer that filled the ring held TDRE low, with the transmit
    // interrupt deferred to drainTransportTx. If the peer hangs up instead,
    // no drain comes, but TDRE reads 1 again (the gate needs `connected`):
    // the bit going high is the interrupt, or a driver in WFI never wakes.
    if (!nowConnected && txIrqEnable_ && !tdrHeld_ && txBuf.size() >= kBufCap)
        sources = static_cast<uint8_t>(sources | IRQ_TDRE);
    // MAME `mos6551.cpp:534-555 @ mame0289`: a DCD or DSR pin change toggles the
    // matching status bit and raises IRQ_DCD/IRQ_DSR — but only when DTR
    // is asserted. ProTERM, MODEM.MGR and similar carrier-aware drivers
    // arm DTR before watching for IRQ-driven connect/disconnect notices;
    // a plain `IN#2 / PR#2` listing run leaves DTR low and won't be
    // woken by us.
    // A cable with DCD/DSR strapped shows the guest no edge at all
    // (setModemLinesTied): the peer going away is silence, not NO CARRIER.
    // An explicit cable decides for itself: only a modem's carrier follows
    // the connection, and every other cable ignores it.
    // [B] WDC W65C51N datasheet (March 18, 2024) p. 10, "Data Carrier Detect (Bit 5)
    // and Data Set Ready (Bit 6)": "Whenever either of these inputs change
    // state, an immediate processor interrupt (IRQ) occurs, **unless bit 1 of
    // the Command Register (IRD) is set to a 1 to disable IRQB**." Same
    // sentence in the Rockwell R6551 and R65C51: DTR asserted AND IRD clear,
    // `rxIrqEnable_`, the rule here since 2026-11-01.
    // The makers DISAGREE: [B] Synertek SY6551, the SSC's part (1981-1982 Data
    // Catalog p. 3-174, page image): "Command Register Bit 0 = 1" is enough;
    // [B] Apple IIc TRM App. E pp. 338-345 (OCR) enables the line interrupts
    // with $0F, IRD set; [D] MAME tests `m_dtr` alone (mos6551.cpp:534-555 @
    // mame0289). Open, the owner's choice. Masked meanwhile: POM2 ships SW2-6
    // ON (Apple's SSC manual p. 24: OFF), and DTR alone would interrupt a
    // ProDOS that has no handler when a peer leaves: RESTART SYSTEM - $01.
    if (!rxIrqEnable_) return sources;
    if (cable_ == Cable::Modem && !forcedCarrier_) {
        sources = static_cast<uint8_t>(sources | IRQ_DCD);
    } else if (cable_ == Cable::Auto &&
               !modemLinesTied_.load(std::memory_order_relaxed) &&
               !printerTap_) {
        // Only a real pin change interrupts: with the printer tap armed the
        // Auto cable already holds DCD/DSR up (`inputLinesLocked`), so a peer
        // coming or going changes neither pin — the //c printer port's
        // default, which used to take a DCD|DSR interrupt per connection.
        sources = static_cast<uint8_t>(sources | IRQ_DCD | IRQ_DSR);
    }
    return sources;
}

void SuperSerialCard::raiseIrqSource(uint8_t mask)
{
    // Worker-thread path (RX arrival, connection edge). Update the source
    // bits atomically but DON'T touch the CPU IRQ line here — assertIrq()
    // mutates non-atomic SlotPeripheral state and must run on the CPU
    // thread. advanceCycles() (CPU thread) applies it within a frame.
    irqState_ |= mask;
    irqLineDirty_.store(true, std::memory_order_release);
}

void SuperSerialCard::clearIrqSource(uint8_t mask)
{
    // CPU-thread path (guest read of status/data clears the source) — apply
    // the line immediately so the clear is responsive.
    irqState_ &= ~mask;
    pushIrqLine();
}

void SuperSerialCard::setCpuClock(double hz)
{
    if (hz > 0.0) { cpuClockHz_ = hz; secondsPerCycle_ = 1.0 / hz; }
}

void SuperSerialCard::advanceCycles(int cycles)
{
    // Drive the CPU IRQ line from a worker-thread-pending change. Runs on the
    // CPU thread (Memory::advanceCycles → SlotBus fan-out), so assertIrq() is
    // CPU-thread-only across the whole card.
    if (irqLineDirty_.exchange(false, std::memory_order_acquire)) {
        pushIrqLine();
    }
    // The machine's time on the line (lineSeconds): what a Hayes modem's
    // escape guard counts. cpuClockHz_ is the MACHINE clock here
    // (setMachineCpuClock follows setCpuClock), so an accelerator's faster
    // cycles count for what they last and the speed menu does not enter.
    if (cycles > 0) {
        lineSeconds_ += static_cast<double>(cycles) * secondsPerCycle_;
        lineSecondsPub_.store(lineSeconds_, std::memory_order_release);
    }
    // A peer that is part of the machine (VSDrive) runs on its cycles.
    // Not during a Step Back replay: its answers would be delivered into the
    // receive ring, and the restore after the replay drops them (HostIoEpoch.h).
    if (machinePeerArmed_.load(std::memory_order_relaxed) && cycles > 0 &&
        !pom2::HostReplayMute::active())
        serviceMachinePeer(cycles);
    // The printer's answers down the line, on the same clock.
    if (printerReplyArmed_.load(std::memory_order_relaxed) && cycles > 0 &&
        !pom2::HostReplayMute::active())
        servicePrinterReply(cycles);

    // [B] R6551 "Continuous Data Transmit", figure 7: with the transmit
    // interrupt armed and nothing to send, "IRQ interrupts continue to occur
    // at the same rate as previously, except no data is transmitted". The
    // empty transmit register re-interrupts once per character time, so a
    // driver whose queue ran dry is woken again as soon as it refills it.
    // ([D] MAME models it by cycling through STATE_START, mos6551.cpp:725-762
    // @ mame0289; AppleWin raises nothing, and diverges the other way.)
    // Not while TDRE reads 0 ([B] R6551 p. 3 "Not Empty"; [D] MAME :735-762
    // raises IRQ_TDRE only as it sets SR_TDRE): a byte held behind an inactive
    // CTS, or a paced peer's full ring (the drain raises it then; 2026-12-22).
    if (txIrqEnable_ && !tdrHeld_ && bytesPerSecond_ > 0.0 && cycles > 0) {
        txIdleAcc_ += cycles;
        const double cyclesPerChar = cpuClockHz_ / bytesPerSecond_;
        if (txIdleAcc_ >= cyclesPerChar) {
            txIdleAcc_ = 0.0;
            const bool txBusy = [&] { std::lock_guard<std::mutex> lk(bufferMtx);
                                      return connected && txBuf.size() >= kBufCap; }();
            if (!txBusy && !(irqState_ & IRQ_TDRE)) {
                irqState_ |= uint8_t{IRQ_TDRE};
                pushIrqLine();
            }
        }
    } else {
        txIdleAcc_ = 0.0;
    }
}

void SuperSerialCard::pushIrqLine()
{
    // Edge debounce + slot routing live in SlotPeripheral::assertIrq; this
    // method maps the mask down to a boolean line level — and applies SW2-6,
    // which on real hardware sits between the 6551's IRQ output and the
    // slot's IRQ pin. With it OFF the ACIA still raises its internal sources
    // and still shows them in the status register's bit 7; what does not
    // happen is the CPU interrupt. Modelling the source but not the gate made
    // a card configured for polling behave like one configured for
    // interrupts. MAME `a2ssc.cpp:429-445 @ mame0289`.
    assertIrq(irqState_ != 0 && irqDipEnabled());
}

void SuperSerialCard::setIrqDipEnabled(bool on)
{
    // Its own switch, not a bit of the memory-mapped DSW2 — see irqSwitchOn_.
    irqSwitchOn_ = on;
    // Flipping the switch takes effect on the line immediately, exactly as
    // moving it on a powered card does — the 6551's own state is untouched.
    pushIrqLine();
}

uint8_t SuperSerialCard::slotRomRead(uint8_t low8)
{
    // MAME `a2ssc.cpp:354-357 @ mame0289`: the $Cn00 page is the EPROM's last 256 bytes.
    return firmwareLoaded_ ? firmware_[0x700u + low8] : rom[low8];
}

uint8_t SuperSerialCard::expansionRomRead(uint16_t offset)
{
    // MAME `a2ssc.cpp:376-379 @ mame0289`: the whole 2 KB, from $C800.
    return firmwareLoaded_ ? firmware_[offset & 0x7FFu] : 0xFF;
}

bool SuperSerialCard::loadFirmware(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() != kFirmwareBytes) return false;
    std::copy(bytes.begin(), bytes.end(), firmware_.begin());
    firmwareLoaded_ = true;
    return true;
}

void SuperSerialCard::setMode(Mode m)
{
    lastDip1 = static_cast<uint8_t>((lastDip1 & ~0x03u) |
                                    static_cast<uint8_t>(m));
    lastDip2 = (m == Mode::Printer) ? kDip2Printer : kDip2Communications;
}

namespace {
struct CableName { SuperSerialCard::Cable cable; const char* key; };
constexpr CableName kCableNames[] = {
    { SuperSerialCard::Cable::Auto,           "auto" },
    { SuperSerialCard::Cable::Nothing,        "none" },
    { SuperSerialCard::Cable::PrinterReady,   "printer" },
    { SuperSerialCard::Cable::PrinterOffline, "printer-offline" },
    { SuperSerialCard::Cable::Modem,          "modem" },
    { SuperSerialCard::Cable::NullModem,      "null-modem" },
};
}  // namespace

const char* SuperSerialCard::cableKey(Cable c)
{
    for (const auto& n : kCableNames)
        if (n.cable == c) return n.key;
    return "auto";
}

bool SuperSerialCard::parseCableKey(std::string_view key, Cable& out)
{
    for (const auto& n : kCableNames) {
        if (key == n.key) { out = n.cable; return true; }
    }
    return false;
}

void SuperSerialCard::setInputLinesForTest(bool dcd, bool dsr, bool cts)
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    const InputLines before = inputLinesLocked();
    linesForTest_ = { dcd, dsr, cts };
    linesForTestSet_ = true;
    applyInputLineChangeLocked(before, inputLinesLocked());
}

void SuperSerialCard::clearInputLinesForTest()
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    const InputLines before = inputLinesLocked();
    linesForTestSet_ = false;
    applyInputLineChangeLocked(before, inputLinesLocked());
}

SuperSerialCard::InputLines SuperSerialCard::inputLinesLocked() const
{
    if (linesForTestSet_) return linesForTest_;
    // A //c port wires only DCD to the connector (pin 5, "DSR" on the
    // label): its CTS is grounded, and DSR is the disk port's EXTINT on
    // port 1 and the keyboard strobe on port 2 ([B] //c Technical Reference
    // 2nd ed., ch. 3 pp. 103-105 and Table 11-37; neither a cable signal).
    // This rule is for an EXPLICIT cable; with the default Cable::Auto a
    // built-in port still follows whether a device is attached, as a slot
    // card does (the last lines of this function).
    // Port 1's DSR is held inactive, as before. Port 2's reads ACTIVE
    // (2026-12-08). [B] Apple IIc Technical Reference 2nd ed. (1987), App. E
    // p. 346, "Using ACIA interrupts without the firmware": "Port 1 DSR line
    // connected to the EXTINT line on the external disk port … Port 2 DSR
    // line goes high when a key is pressed" — so port 2's DSR idles LOW,
    // which is active (status bit 6: "0 = DSR* low", Fig. 11-33); and ch. 11
    // p. 276: port 1's DSR is EXTINT*, "tied to +5V through a 3.3-KΩ pullup"
    // — idle high, inactive; Table 11-19, pin 17 "KSTRB Keyboard strobe
    // input (port 2 ACIA)" (all read on OCR, archive.org
    // Apple_IIc_Technical_Reference_Manual). [C] ADTPro's Speediboot loader
    // (grub2.dmp @ 2.1.0, the send loop at $73F6-$7405: LDA $C0A9 at $73FD,
    // the slot patched in at $73FE / AND #$50 / CMP #$10 / BNE $73F6) sends
    // only while DSR is active — what the software expects; held inactive,
    // the loader hung at "LOADING MLI:" (adt_speediboot). [D] MAME (mame0287
    // apple2e.cpp:5297-5301) takes the modem port's DSR from the cable, an
    // active null modem included: the same answer for ADTPro, another
    // reading of the wiring. [B] p. 346 has a key press take port 2's DSR
    // high, and p. 339 (OCR) lists the strobe's clearing as an ACIA interrupt
    // of its own: read as a level that follows the strobe. This (the //c's
    // keyboard interrupt) is not modelled. [F] Not measured. Settled by: the
    // status register read on a real //c's modem port during a key press.
    if (builtInPort_ && cable_ != Cable::Auto) {
        bool dcd = true;
        switch (cable_) {
            case Cable::Nothing:
            case Cable::PrinterOffline: dcd = false; break;
            case Cable::Modem:          dcd = connected.load() || forcedCarrier_; break;
            case Cable::PrinterReady:   dcd = printerDtr_; break;   // setPrinterDtr
            default:                    dcd = true; break;
        }
        return { dcd, slot == 2, true };
    }
    switch (cable_) {
        // [B] SSC manual (1981) p. 48, "Data Input and Output": "Three of
        // the received handshake lines (Clear To Send, Data Carrier Detect,
        // and Data Set Ready) have 15K ohm pullup resistors so the SSC will
        // work with devices that do not assert those signals." Schematic
        // 050-0045-A sheet 2, read at 600 dpi: R6, R2 and R5 (15K) to +12 V
        // on MC1489 (7A) inputs 1, 4 and 13, card-side of the jumper block
        // (R2 sits on the 1489 side of SW1-7, so it pulls with SW1-7 OFF
        // too). The step from there is electrical, not quoted: +12 V is
        // RS-232 ON, the 1489 inverts, the 6551 sees /CTS /DCD /DSR LOW =
        // ACTIVE. So with NOTHING plugged the card believes a ready device
        // is there, and the Apple firmware's $CAF5 wait falls through.
        // [D] MAME plugs an empty rs232_port (lines inactive) and AppleWin
        // reports DCD/DSR inactive with no TCP client; POM2 copied that and
        // hung PR#n in communications mode. A real SSC prints into the
        // void and returns. `docs/audits/parite-a2ssc-2026-11-01.md`, 1.
        case Cable::Nothing:        return { true,  true,  true  };
        case Cable::PrinterReady:   return { printerDtr_, printerDtr_, true };  // setPrinterDtr
        case Cable::PrinterOffline: return { false, false, true  };
        case Cable::Modem:          return { connected.load() || forcedCarrier_, true, true };
        case Cable::NullModem:      return { true,  true,  true  };
        case Cable::Auto:           break;
    }
    bool up = deviceAttached() ||
              modemLinesTied_.load(std::memory_order_relaxed);
    // An ImageWriter on the tap holds its lines with its own DTR
    // (setPrinterDtr) — not when a telnet peer or tied lines answer instead.
    if (printerTap_ && !printerDtr_ && !connected &&
        !modemLinesTied_.load(std::memory_order_relaxed))
        up = false;
    return { up, up, true };
}

SuperSerialCard::InputLines SuperSerialCard::inputLines() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return inputLinesLocked();
}

SuperSerialCard::Cable SuperSerialCard::cable() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return cable_;
}

void SuperSerialCard::setCable(Cable c)
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    const InputLines before = inputLinesLocked();
    cable_ = c;
    applyInputLineChangeLocked(before, inputLinesLocked());
}

void SuperSerialCard::applyInputLineChangeLocked(InputLines before, InputLines after)
{
    // A DCD or DSR change interrupts only with DTR asserted AND IRD clear
    // (`rxIrqEnable_`): connectionEdgeSourcesLocked, other reading included.
    uint8_t edges = 0;
    if (before.dcd != after.dcd) edges |= IRQ_DCD;
    if (before.dsr != after.dsr) edges |= IRQ_DSR;
    if (edges && rxIrqEnable_) raiseIrqSource(edges);
    // CTS back: the byte parked in TDR goes out now.
    if (after.cts && tdrHeld_) {
        tdrHeld_ = false;
        transmitByte(tdrHeldByte_);
    }
}

const char* SuperSerialCard::modeKey(Mode m)
{
    switch (m) {
        case Mode::Communications: return "comm";
        case Mode::SicP8:          return "sicp8";
        case Mode::Printer:        return "printer";
        case Mode::SicP8A:         return "sicp8a";
    }
    return "comm";
}

bool SuperSerialCard::parseModeKey(std::string_view key, Mode& out)
{
    for (Mode m : { Mode::Communications, Mode::SicP8, Mode::Printer,
                    Mode::SicP8A }) {
        if (key == modeKey(m)) { out = m; return true; }
    }
    return false;
}

uint8_t SuperSerialCard::deviceSelectRead(uint8_t low4)
{
    // Address decode. [B] SSC manual p. 47 (Table 4-5 and the text under
    // it): "While address lines A2 and A3 select the chip, A0 and A1 select
    // the actual register" — schematic 050-0045-A puts the SY6551's CS0
    // (pin 2, active high) on A3 and /CS1 (pin 3, active low) on A2, so the
    // ACIA answers at $C0n8-$C0nB ONLY. $C0nC-$C0nF select nothing and read
    // the floating bus. **Not on a //c port**: there the 6551's CS0 is A4/A5
    // and /CS1 is SER* from the GLU, whose address inputs are A0 and A3-A7
    // with no A2 (//c Technical Reference, Table 11-10 and p. 276), and
    // Tables 7-3/8-3 mark $C09C-$C09F only "Reserved" — so the built-in
    // ports plausibly mirror, and the mirror is kept for them (not measured).
    // [D] MAME a2ssc.cpp (since
    // 810a143a, 2020-12-30) mirrors on `BIT(offset, 3)` alone and POM2
    // copied it; the mirror was not inert — a read of $C0nC popped a
    // received byte, $C0nD acknowledged the IRQ, a write to $C0nC sent.
    // AppleWin returns IO_Null there, as the schematic says.
    // `docs/audits/parite-a2ssc-2026-11-01.md`, constat 2.
    //   $C0n0-$C0n7 → DIP-switch reads through two 74LS365 buffers (2B,
    //     3B: SSC manual Table 4-5 — not a 74LS259, which this comment
    //     named and which is not on the card), with bits 1/0 selecting
    //     which DSW to AND-mask: bit 1 clear ⇒ AND DSW1, bit 0 clear ⇒
    //     AND DSW2 (so $C0n0 = DSW1 & DSW2, $C0n1 = DSW1, $C0n2 = DSW2,
    //     $C0n3 = $FF). A //c port has no DIP switches at all: those eight
    //     addresses decode nothing there ([D] MAME apple2c_map maps only
    //     the two ACIA windows; the repo already said so in
    //     PrinterPortControl.cpp and printer-detection.md § 6, and this
    //     function contradicted both). Constat 3 of the same audit,
    //     PLAUSIBLE: not measured on a //c.
    if (low4 & 0x08) {
        if ((low4 & 0x04) && !builtInPort_)
            return openBus();                   // SSC $C0nC-$C0nF: no chip select
        const uint8_t reg = low4 & 0x03;
        switch (reg) {
            case 0x0: {  // RDR (data register)
                std::lock_guard<std::mutex> lk(bufferMtx);
                if (!rxBuf.empty() && pom2::HostReplayMute::active()) {
                    // A Step Back replay takes nothing off the host's ring:
                    // counted, the take gives the replay up and the byte
                    // stays for the live machine (HostIoEpoch.h).
                    pom2::noteHostExchange();
                } else if (!rxBuf.empty()) {
                    // The receiver's shift register is `wordLength_` bits
                    // wide: at 7 data bits the eighth bit is the parity bit
                    // and never reaches the guest's RDR. (The TRANSMIT side
                    // deliberately stays 8-bit clean — see the TDR write.)
                    rdrLatch_ = static_cast<uint8_t>(rxBuf.front() & receiveDataMask());
                    rxBuf.pop_front();
                    pom2::noteHostExchange();     // a received byte is taken (HostIoEpoch.h)
                }
                // RDR IS A LATCH, not a tap on the queue. MAME
                // `mos6551.cpp::read_rdr` clears the status bits and then
                // `return m_rdr;` — the register keeps the last byte the
                // receiver assembled, so a driver that reads $C0n8 twice (or
                // reads it without first checking RDRF, which the SSC's own
                // Pascal firmware protocol allows once a status read has said
                // a byte is there) gets that byte again. POM2 handed back $00
                // on the second read, which reads as "the peer sent a NUL".
                const uint8_t b = rdrLatch_;
                // MAME `mos6551.cpp:275-280 @ mame0289` read_rdr: a read of RDR clears
                // PARITY_ERROR / FRAMING_ERROR / OVERRUN / RDRF in the
                // STATUS — RDRF here is computed from `rxBuf.empty()` at
                // read time, so it clears for free; the sticky error flags
                // need an explicit reset. It does NOT release the IRQ line:
                // only a status read does (`read_status`, :282-298 @ mame0289, and the
                // [B] W65C51N data sheet, Mar 2024, p. 10: Interrupt (Bit 7)
                // "is cleared when the Status Register is read"). POM2 used to drop IRQ_RDRF here too,
                // under a comment crediting MAME with it (MEMORY-004).
                statusErrors_ &= ~uint8_t{SR_PARITY_ERROR |
                                          SR_FRAMING_ERROR |
                                          SR_OVERRUN};
                // Re-arm while bytes remain queued. Real hardware has a
                // ONE-byte RDR, so MAME's mos6551 raises IRQ_RDRF for
                // every byte the receiver assembles (mos6551.cpp:668-674 @ mame0289)
                // and "queue" cannot desynchronise from "IRQ". POM2 holds
                // a 4 KB host-side ring and used to raise the IRQ once per
                // delivered TCP chunk, so an interrupt-driven guest driver
                // (ProTERM / MODEM.MGR / GS-OS class) got ONE interrupt,
                // read one byte, and never woke again — the rest of the
                // chunk sat unread until the next chunk arrived. Every
                // re-arm consumes a byte, so this cannot storm.
                if (!rxBuf.empty() && rxIrqEnable_) raiseIrqSource(IRQ_RDRF);
                return b;
            }
            case 0x1: {  // status register
                // A tapped printer's DTR at THIS instruction
                // (MachineTimeDevice.h), asked with the ring's lock free:
                // the mechanism's drain takes it.
                bool tap = false;
                {
                    std::lock_guard<std::mutex> lk(bufferMtx);
                    tap = printerTap_;
                }
                if (tap) syncHostPrinter(-1);
                std::lock_guard<std::mutex> lk(bufferMtx);
                // Parity belongs to the byte sitting in RDR, and a driver
                // reads STATUS before RDR — so the check runs here, where the
                // answer is still able to reach it.
                evaluateRxFraming();
                const InputLines lines = inputLinesLocked();
                // TCP buffers TX, so the transmitter is empty the moment a
                // byte lands — unless CTS is inactive, which parks the byte
                // in TDR and masks TDRE (MAME `mos6551.cpp:286-289 @ mame0289`).
                // A connected peer is paced at the programmed baud: with the
                // ring full the transmitter is busy, as the real one is until
                // its shift register empties. Reporting "empty" anyway let a
                // fast LIST overrun the ring and lose bytes mid-stream. With
                // no peer the line goes nowhere, and the 6551 never stalls.
                const bool txBusy = connected && txBuf.size() >= kBufCap;
                uint8_t s = (lines.cts && !tdrHeld_ && !txBusy) ? SR_TDRE : 0;
                s |= statusErrors_;
                if (!rxBuf.empty()) s |= SR_RDRF;
                // DCD/DSR are ACTIVE-LOW pins: the status BIT is set when
                // the line is INACTIVE (no carrier / not ready). MAME
                // mos6551.cpp:37-39 @ mame0289 inits `m_dsr(1), m_dcd(1)` and
                // device_reset sets both status bits; AppleWin is explicit
                // ("DSR is active low (see SY6551 datasheet)",
                // SerialComms.cpp:818-819, 862-863 @ d3c98bae — it returns ST_DSR|ST_DCD when
                // nothing is attached). POM2 had the sense inverted, so a
                // carrier-aware guest saw "online" with an idle listener
                // and "NO CARRIER" the instant a client connected.
                //
                // "Nothing is attached" is the operative phrase: an
                // ImageWriter cabled to the port IS a DCE sitting there
                // with its lines up, and a printer has no carrier to
                // lose. The //c has no physical slots, so its built-in
                // printer port (slot 1) is the only route to the
                // ImageWriter — and its firmware gates every character on
                // this exact status read, spinning until DCD reads
                // active. Reporting "no carrier" at an armed printer tap
                // therefore hangs the guest on `PR#1` and no byte ever
                // reaches the spool. deviceAttached() is what the pins
                // answer to: a telnet peer OR a tapped printer, unless the
                // cable says otherwise (setCable).
                if (!lines.dcd) s |= SR_DCD;
                if (!lines.dsr) s |= SR_DSR;
                if (irqState_ != 0) s |= SR_IRQ;
                // MAME `mos6551.cpp:291-295 @ mame0289`: status read clears
                // `m_irq_state` and re-evaluates the line. Without this,
                // every IRQ-driven driver (ProTERM, MODEM.MGR, GS/OS
                // SerialPort) spins forever waiting for the ACK.
                clearIrqSource(0xFF);
                return s;
            }
            case 0x2: return cmdReg;
            case 0x3: return ctlReg;
        }
    }
    // DIP-switch readback ($C0n0-$C0n7) — a slot card only.
    if (builtInPort_) return openBus();
    uint8_t result = 0xFF;
    if (!(low4 & 0x02)) result &= lastDip1;
    if (!(low4 & 0x01)) {
        // [B] SSC manual, Table 4-5 (p. 46): the LS365 at 3B stores "state
        //     of SW2 and state of CTS"; Table A-7 (p. 53), DIPSW2 bit 0:
        //     "Clear To Send (CTS) is true (-) when 0". The bit is the PIN,
        //     not a switch — it was a constant of the settings file here,
        //     so `dsw2=0x53` could make $C0n2 say "CTS false" while the
        //     6551 two addresses away saw it true.
        std::lock_guard<std::mutex> lk(bufferMtx);
        const uint8_t cts = inputLinesLocked().cts ? 0x00 : 0x01;
        result &= static_cast<uint8_t>((lastDip2 & 0xFE) | cts);
    }
    return result;
}

void SuperSerialCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    // Only $C0n8-$C0nB carries the ACIA registers on an SSC (A3=1, A2=0 —
    // see the read decode); $C0nC-$C0nF select nothing there, while a //c
    // port keeps the mirror. Writes to $C0n0-$C0n7 reach nothing: the two
    // 74LS365s there are read buffers, there is no latch to write.
    if (!(low4 & 0x08)) return;
    if ((low4 & 0x04) && !builtInPort_) return;
    const uint8_t reg = low4 & 0x03;
    std::unique_lock<std::mutex> lk(bufferMtx);
    const size_t tapBefore = printerSpoolBase_ + printerSpool_.size();
    switch (reg) {
        case 0x0: {  // TDR (data register) — push to TX queue.
            // Real 6551 transmits all 8 bits up to `m_wordlength`.
            // Previously POM2 stripped bit 7 unconditionally, which
            // broke any 8-bit-clean transfer (XMODEM, YMODEM, ZMODEM,
            // Kermit-binary, BinSCII, ADTPro upload). The bit-7 strip
            // is a *terminal* policy, not a UART one — let the host
            // terminal decide via telnet binary mode if it wants 7-bit.
            //
            // DTR de-asserted (cmd bit 0 == 0) parks the transmitter at
            // MARK in MAME (`mos6551.cpp:384-388 @ mame0289`) — drop the byte on
            // the floor rather than queue it for a future re-assert.
            if (!dtrAsserted_) break;
            // CTS inactive: the transmitter does not start, the byte waits
            // in TDR (a second write replaces it) and goes out when CTS
            // returns — `setCable`. MAME `mos6551.cpp:715-746 @ mame0289`.
            if (!inputLinesLocked().cts) {
                tdrHeld_ = true;
                tdrHeldByte_ = v;
                break;
            }
            transmitByte(v);
            break;
        }
        case 0x1: applyProgrammedReset(); break;
        case 0x2: applyCommandReg(v);     break;
        case 0x3: applyControlReg(v);     break;
    }
    // A byte the printer tap took goes to the printer's mechanism at this
    // instant, the ring's lock released (the drain takes it): MachineTimeDevice.h.
    const size_t tapAfter = printerSpoolBase_ + printerSpool_.size();
    lk.unlock();
    if (tapAfter != tapBefore) syncHostPrinter(static_cast<int>(tapAfter - tapBefore));
}

void SuperSerialCard::transmitByte(uint8_t v)
{
    pom2::noteHostIo();             // a byte leaves for the peer: no replay across it
    // A Step Back replay hands the peer (and the printer tap) nothing: the
    // count just made gives it up; an exact replay never gets here.
    if (pom2::HostReplayMute::active()) return;
    pushTxLocked(v, lineSeconds());   // the machine time now (setCable may call from the UI)
    txTail.push_back({std::chrono::steady_clock::now(), v});
    if (txTail.size() > kTailCap) txTail.pop_front();
    ++txCount;
    // The byte is accepted and the transmitter is empty again the
    // instant it is — the host side buffers TX, which is why SR_TDRE
    // reads 1 in the status read while the ring has room. On a 6551
    // that transition is exactly what raises the transmit interrupt (MAME
    // `mos6551.cpp:668-674 @ mame0289` does the same for the receiver). It used
    // to be computed and thrown away, so a driver programmed with
    // command $05 (DTR on, RX IRQ on, TX IRQ on) wrote one byte,
    // slept waiting for the ISR to ask for the next, and never woke.
    // …unless a paced peer has filled the ring: TDRE then reads 0 and the
    // interrupt waits for the drain to make room (drainTransportTx).
    if (txIrqEnable_ && !(connected && txBuf.size() >= kBufCap)) raiseIrqSource(IRQ_TDRE);
    // Printer tap: mirror the accepted byte into the host-visible
    // spool the ImageWriter drains (see setPrinterTap in the header).
    // The spool is capped: the drain cursor speaks absolute offsets
    // (printerSpoolBase_ + index), so trimming the consumed prefix
    // never desynchronises the consumer. Uncapped, a runaway guest
    // print loop grew this vector without bound (the tx ring above
    // is capped; this one wasn't).
    if (printerTap_) {
        printerSpool_.push_back(v);
        pom2::noteMediaWrite();   // printed output is irreversible: bump at the leaf (see PrinterCoordinator::notePrinted)
        constexpr size_t kSpoolCap = 1u << 20;
        if (printerSpool_.size() > kSpoolCap) {
            const size_t drop = kSpoolCap / 2;
            printerSpool_.erase(
                printerSpool_.begin(),
                printerSpool_.begin() + static_cast<std::ptrdiff_t>(drop));
            printerSpoolBase_ += drop;
            // Half a megabyte just fell out of the middle of a
            // printout. That has to leave a mark somewhere: it is
            // silent data loss otherwise, and the paper only shows
            // a job that stops mid-sentence. Logged once per
            // session — a guest that trips this once will trip it
            // repeatedly, and a log storm helps nobody.
            if (!printerSpoolTrimWarned_) {
                printerSpoolTrimWarned_ = true;
                pom2::log().warn("SSC",
                    "printer spool hit its 1 MiB cap — dropping the "
                    "oldest " + std::to_string(drop / 1024) +
                    " KiB. The ImageWriter is falling behind the "
                    "guest; the printout will have a gap.");
            }
        }
    }
}

void SuperSerialCard::setPrinterDtr(bool ready)
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    if (printerDtr_ == ready) return;
    const InputLines before = inputLinesLocked();
    printerDtr_ = ready;
    applyInputLineChangeLocked(before, inputLinesLocked());
}

bool SuperSerialCard::printerDtr() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return printerDtr_;
}

void SuperSerialCard::queuePrinterReply(const uint8_t* data, size_t n)
{
    if (!data || n == 0) return;
    std::lock_guard<std::mutex> lk(bufferMtx);
    // A host bound: the queue drains at the programmed baud while a guest
    // can ask (`ESC ?`, 6 bytes of answer) every few cycles — about 1.4 GB
    // an emulated hour unbounded. [F] What a real ImageWriter does with a
    // flood of identity requests is unknown; settled by sending them to one.
    constexpr size_t kMaxPrinterReply = 4096;
    if (printerReply_.size() >= kMaxPrinterReply) return;
    n = std::min(n, kMaxPrinterReply - printerReply_.size());
    printerReply_.insert(printerReply_.end(), data, data + n);
    printerReplyArmed_.store(true, std::memory_order_relaxed);
}

size_t SuperSerialCard::pendingPrinterReply() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return printerReply_.size();
}

void SuperSerialCard::servicePrinterReply(int cycles)
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    // One character time at the programmed rate, in machine cycles — the
    // printer answers "at the current communication rate" ([B] ImageWriter
    // II Technical Reference p. 89), which must be the card's for the two
    // to talk at all: the baud rate is the card's business. Unprogrammed:
    // at once. A received byte lands in the 6551 like any other (RDRF, IRQ).
    const double perChar = bytesPerSecond_ > 0.0 ? cpuClockHz_ / bytesPerSecond_ : 0.0;
    printerReplyAcc_ += cycles;
    while (!printerReply_.empty() && printerReplyAcc_ >= perChar) {
        const uint8_t b = printerReply_.front();
        printerReply_.pop_front();
        deliverRxBytesLocked(&b, 1);
        ++rxCount;
        printerReplyAcc_ -= perChar;
    }
    if (printerReply_.empty()) {
        printerReplyAcc_ = 0.0;
        printerReplyArmed_.store(false, std::memory_order_relaxed);
    }
}

void SuperSerialCard::setPrinterTap(bool on)
{
    // DCD/DSR follow the tap under Cable::Auto: the edge every other line
    // mover raises (bug hunt 2026-12-09).
    std::lock_guard<std::mutex> lk(bufferMtx);
    if (printerTap_ == on) return;
    const InputLines before = inputLinesLocked();
    printerTap_ = on;
    applyInputLineChangeLocked(before, inputLinesLocked());
}

bool SuperSerialCard::printerTap() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return printerTap_;
}

size_t SuperSerialCard::drainPrinterSpoolFrom(size_t from,
                                              std::vector<uint8_t>& out) const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    // Offsets are absolute (bytes ever spooled), so the cap's front-trim
    // keeps the count monotonic. Same resync rule as
    // PrinterCard::drainSpoolFrom: `from` past the end means the spool was
    // cleared behind the caller's back — hand back everything so the
    // consumer resynchronises instead of going deaf. `from` below the base
    // means the cap already trimmed bytes the caller never drained (host
    // fell > 1 MiB behind): resume at the oldest byte still held.
    const size_t total = printerSpoolBase_ + printerSpool_.size();
    size_t start = (from > total) ? printerSpoolBase_
                                  : std::max(from, printerSpoolBase_);
    start -= printerSpoolBase_;
    out.insert(out.end(),
               printerSpool_.begin() + static_cast<std::ptrdiff_t>(start),
               printerSpool_.end());
    return total;
}

size_t SuperSerialCard::printerSpoolBytes() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return printerSpoolBase_ + printerSpool_.size();
}

void SuperSerialCard::clearPrinterSpool()
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    printerSpool_.clear();
    printerSpoolBase_ = 0;
}

SuperSerialCard::SerialDiagnostics SuperSerialCard::captureSerialDiagnostics() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    return {inputLinesLocked(), bytesPerSecond_ > 0.0 ? baudIndexToBaud(baudIndex_) : 0.0, rxCount.load(), txCount.load(),
            {rxTail.begin(), rxTail.end()}, {txTail.begin(), txTail.end()}};
}

std::string SuperSerialCard::recentTxText() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    std::string out;
    out.reserve(txTail.size());
    for (const auto& byte : txTail) {
        const uint8_t c = byte.value & 0x7F;
        out.push_back((c >= 0x20 && c < 0x7F) ? static_cast<char>(c) :
                      (c == '\r' || c == '\n') ? '\n' : '.');
    }
    return out;
}

std::string SuperSerialCard::recentRxText() const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    std::string out;
    out.reserve(rxTail.size());
    for (const auto& byte : rxTail) {
        const uint8_t b = byte.value;
        out.push_back((b >= 0x20 && b < 0x7F) ? static_cast<char>(b) :
                      (b == '\r' || b == '\n') ? '\n' : '.');
    }
    return out;
}

void SuperSerialCard::buildRom()
{
    rom.fill(0xEA);     // NOP padding

    const uint8_t devLo      = static_cast<uint8_t>(0x80 + slot * 16);
    const uint8_t statusReg  = static_cast<uint8_t>(devLo + 0x9);
    const uint8_t dataReg    = static_cast<uint8_t>(devLo + 0x8);
    const uint8_t cmdRegAddr = static_cast<uint8_t>(devLo + 0xA);

    pom2::SlotRomAsm a(rom, slot, "SuperSerialCard");

    // Apple-II PR#n / IN#n auto-config protocol. The autodetect bytes sit at
    // addresses the platform mandates ($Cn05, $Cn07, $Cn0B, $Cn0C), so
    // execution is routed AROUND them with a JMP rather than through them.
    //   $Cn05 = $38   (sig 1)
    //   $Cn07 = $18   (sig 2)
    //   $Cn0B = $01   (firmware revision)
    //   $Cn0C = $31   (device class: serial-port aka "Communications")
    a.region("prEntry", 0x00, 0x05).jmp("dispatch");

    // IN#n entry at $Cn08. Apple BASIC calls $Cn00 for both PR# and IN# but
    // distinguishes by zero-page contents; many ROMs publish IN#n at $Cn00+8.
    a.region("inEntry", 0x08, 0x0B).jmp("inBind");

    a.region("pascalSig", 0x05, 0x08).poke(0x05, 0x38).poke(0x07, 0x18);

    // ── Pascal 1.1 firmware protocol entry block ─────────────────────────
    // Apple II Pascal recognises a Pascal-1.1 card by the ID bytes above,
    // then dispatches through four single-byte entry OFFSETS at $Cn0D-$Cn10
    // (each the LOW byte of a routine in this page; the interpreter forms
    // $Cn00|offset). Layout + calling convention verified against the real
    // SSC ROM disassembly (6502disassembly.com/a2-rom/SSC):
    //   PINIT   X = error (0 = OK)
    //   PREAD   returns char in A, high bit cleared
    //   PWRITE  char to send in A
    //   PSTATUS A=0 → "ready for output?", A=1 → "input available?";
    //           carry SET = ready, X = 0.
    // Without this block POM2's SSC published the ID bytes but no entry
    // table, so a Pascal program detected the card then jumped into NOP fill.
    //
    // These four bytes are why the page is assembled rather than typed. They
    // are addresses of routines defined LOWER DOWN this function, and each
    // used to be a literal repeated at both ends; a routine that moved left
    // the interpreter dispatching into the middle of an instruction, with
    // nothing to notice it.
    a.region("pascalId", 0x0B, 0x0D)
     .poke(0x0B, 0x01)      // generic Pascal 1.1 signature
     .poke(0x0C, 0x31);     // device signature (comms, class 3)

    a.region("pascalTable", 0x0D, 0x11)
     .byteOf("pinit").byteOf("pread").byteOf("pwrite").byteOf("pstatus");

    // $Cn00 is BOTH hooks: the Monitor's PR#n stores $Cn00 in CSW and its
    // IN#n stores $Cn00 in KSW, so the $Cn08 entry above is never what IN#n
    // reaches. The decision is the real firmware's (341-0065-A, $C245-$C25C
    // with the card in slot 2):
    //   CSWH == $Cn and CSW not yet bound → bind CSW, output;
    //   else KSWH == $Cn                  → input;
    //   else                              → output, CSW left alone.
    // The page used to call everything but "CSW = $Cn00" input. DOS 3.3
    // survives either rule — it puts the true hook back in CSW around the
    // call (`ssc_fallback_dos`) — but a host that calls the card through a
    // hook of its own would have spun on RDRF, where the real card prints.
    // Output without a bind there: binding CSW would cut that host out.
    // Both paths keep A and carry on into the routine the call was for.
    a.region("dispatch", 0x11, 0x28)
     .emit({ 0x48,                   // PHA         (the char, for output)
             0xA5, 0x37,             // LDA $37     (CSWH)
             0xC9, a.pageHi() })     // CMP #$Cn
     .branch(0xD0, "checkKsw")       // BNE checkKsw
     .emit({ 0xA5, 0x36 })           // LDA $36     (CSWL)
     .branch(0xF0, "prBind")         // BEQ prBind  (CSW = $Cn00: bind it)
     .label("checkKsw")
     .emit({ 0xA5, 0x39,             // LDA $39     (KSWH)
             0xC9, a.pageHi() })     // CMP #$Cn
     .branch(0xF0, "toInput")        // BEQ toInput
     .jmp("prOut");                  // someone else's hook: just print

    // PR#n bind — patch CSWL/CSWH to point at the output routine, then
    // initialise the ACIA and continue into it with the character the call
    // carried (it was dropped when this returned with RTS).
    //
    // The ACIA init (cmd=$0B: DTR asserted, RX IRQ off, RTS low) mirrors what
    // the real SSC firmware does on first entry — it programs the 6551 from
    // the DIP switches before any I/O (the BASICINIT path in the real ROM
    // disassembly). Without it a plain `PR#n : PRINT` writes the TDR with DTR
    // de-asserted and the transmitter (correctly, per MAME
    // `mos6551.cpp:384-388, 701 @ mame0289`) drops every byte on the floor — only Pascal,
    // whose PINIT does the same $0B write, could ever transmit.
    a.region("prBind", 0x28, 0x50)
     .emit({ 0xA9 }).byteOf("cout")  // LDA #<cout
     .emit({ 0x85, 0x36,             // STA $36   (CSWL)
             0xA9, a.pageHi(),       // LDA #>cout
             0x85, 0x37 })           // STA $37   (CSWH)
     .label("prOut")
     .emit({ 0xA9, 0x0B,             // LDA #$0B    (DTR on, RX IRQ off)
             0x8D, cmdRegAddr, 0xC0, // STA $C0nA   (command register)
             0x68 })                 // PLA         (dispatch pushed the char)
     .jmp("cout")
     .label("toInput")
     .emit({ 0x68 })                 // PLA
     .jmp("inBind");

    // IN#n bind — same ACIA init, then patch KSWL/KSWH (input vector) and
    // read the key the caller is waiting for.
    a.region("inBind", 0x50, 0x60)
     .emit({ 0xA9, 0x0B,
             0x8D, cmdRegAddr, 0xC0,
             0xA9 }).byteOf("cin")   // LDA #<cin
     .emit({ 0x85, 0x38,             // STA $38   (KSWL)
             0xA9, a.pageHi(),
             0x85, 0x39 })           // STA $39   (KSWH)
     .jmp("cin");                    // the caller wanted a key: read one

    // PINIT — assert DTR + RTS-low/TX-IRQ-off (cmd=$0B) so the port can
    // transmit, then return success (X=0).
    a.region("pinit", 0x60, 0x68)
     .emit({ 0xA9, 0x0B,             // LDA #$0B
             0x8D, cmdRegAddr, 0xC0, // STA $C0nA   (command register)
             0xA2, 0x00,             // LDX #$00    (no error)
             0x60 });                // RTS

    // PREAD — spin until RDRF, return the byte in A with the high bit
    // cleared (Pascal wants 7-bit ASCII), X=0.
    a.region("pread", 0x68, 0x78)
     .label("preadWait")
     .emit({ 0xAD, statusReg, 0xC0,  // LDA $C0n9
             0x29, 0x08 })           // AND #$08  (RDRF)
     .branch(0xF0, "preadWait")      // BEQ preadWait
     .emit({ 0xAD, dataReg, 0xC0,    // LDA $C0n8
             0x29, 0x7F,             // AND #$7F  (strip high bit)
             0xA2, 0x00,             // LDX #$00
             0x60 });                // RTS

    // PWRITE — spin until TDRE, send the char in A, X=0.
    a.region("pwrite", 0x78, 0x88)
     .emit({ 0x48 })                 // PHA
     .label("pwriteWait")
     .emit({ 0xAD, statusReg, 0xC0,  // LDA $C0n9
             0x29, 0x10 })           // AND #$10  (TDRE)
     .branch(0xF0, "pwriteWait")     // BEQ pwriteWait
     .emit({ 0x68,                   // PLA
             0x8D, dataReg, 0xC0,    // STA $C0n8
             0xA2, 0x00,             // LDX #$00
             0x60 });                // RTS

    // PSTATUS — A=0 → output-ready (TDRE), A=1 → input-avail (RDRF).
    // LSR moves the request code into carry; CMP #$01 maps "masked bit set"
    // back into the carry flag (ready). X=0.
    a.region("pstatus", 0x88, 0xB0)
     .emit({ 0x4A,                   // LSR A       (C=0 output, C=1 input)
             0xAD, statusReg, 0xC0 })// LDA $C0n9
     .branch(0xB0, "psInput")        // BCS psInput
     .emit({ 0x29, 0x10 })           // AND #$10    (TDRE)
     .jmp("psTest")
     .label("psInput").emit({ 0x29, 0x08 })   // AND #$08  (RDRF)
     .label("psTest").emit({ 0xC9, 0x01,      // CMP #$01  (A!=0 → C = ready)
                             0xA2, 0x00,      // LDX #$00
                             0x60 });         // RTS

    // Output routine — Apple monitor convention: the byte to write is in A
    // (high bit set per the OUT vector spec). PHA once, spin on TDRE (the
    // branch goes back to the LDA *after* the PHA so we don't push a stack
    // frame per iteration), then PLA + write.
    a.region("cout", 0xB0, 0xE0)
     .emit({ 0x48 })                 // PHA
     .label("coutWait")
     .emit({ 0xAD, statusReg, 0xC0,  // LDA $C0n9
             0x29, 0x10 })           // AND #$10  (TDRE)
     .branch(0xF0, "coutWait")       // BEQ coutWait
     .emit({ 0x68,                   // PLA
             0x8D, dataReg, 0xC0,    // STA $C0n8
             0x60 });                // RTS

    // Input routine — spin until RDRF, return the byte in A with bit 7 set
    // (Apple keyboard convention).
    a.region("cin", 0xE0, pom2::kSlotRomBytes)
     .label("cinWait")
     .emit({ 0xAD, statusReg, 0xC0,  // LDA $C0n9
             0x29, 0x08 })           // AND #$08  (RDRF)
     .branch(0xF0, "cinWait")        // BEQ cinWait
     .emit({ 0xAD, dataReg, 0xC0,    // LDA $C0n8
             0x09, 0x80,             // ORA #$80  (Apple keys are high-bit-set)
             0x60 });                // RTS

    romLayoutError_ = !a.finish();
}

// ── Snapshot / rewind ─────────────────────────────────────────────────────
// Only the ACIA's guest-visible register state travels. The TCP socket,
// the RX/TX rings and the printer spool are host-side: a rewind cannot
// un-send bytes that already left the socket, and re-delivering buffered
// input would duplicate it. Pre-fix, none of this was serialized at all,
// so a restored machine kept the live card's baud/DTR/IRQ configuration.

namespace {
constexpr uint8_t kSscSnapMagic[4] = { 'S', 'S', 'C', '1' };
}

void SuperSerialCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    std::lock_guard<std::mutex> lk(bufferMtx);
    appendSnapshotStateLocked(out);
}

void SuperSerialCard::appendSnapshotStateLocked(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), kSscSnapMagic, kSscSnapMagic + 4);
    out.push_back(cmdReg);
    out.push_back(ctlReg);
    out.push_back(statusErrors_);
    out.push_back(dtrAsserted_ ? 1 : 0);
    out.push_back(rxIrqEnable_ ? 1 : 0);
    out.push_back(echoMode_    ? 1 : 0);
    out.push_back(wordLength_);
    out.push_back(extraStop_ ? 1 : 0);
    out.push_back(baudIndex_);
    out.push_back(irqState_.load());
    // Appended 2026-09-17: the receive latch. A re-read of RDR with an empty
    // ring returns it, so a rewind kept the LIVE session's last byte.
    out.push_back(rdrLatch_);
    // Appended 2026-09-29: a TDR byte parked behind a de-asserted CTS. Status
    // reads TDRE=0 while it waits, so a restore that kept the live value
    // told the guest a byte had gone out that never would (or re-sent one).
    out.push_back(tdrHeld_ ? 1 : 0);
    out.push_back(tdrHeldByte_);
}

void SuperSerialCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (data == nullptr || len < 14 ||
        std::memcmp(data, kSscSnapMagic, 4) != 0)
        return;   // foreign blob — a different card sat in this slot
    std::lock_guard<std::mutex> lk(bufferMtx);
    txIdleAcc_ = 0.0;   // not in the record: the idle-TDRE countdown restarts with the restored card
    size_t p = 4;
    cmdReg        = data[p++];
    ctlReg        = data[p++];
    // A snapshot is a FILE, so every restored field is untrusted input.
    // `statusErrors_` is the STICKY-ERROR half of the status register and
    // nothing else — the other bits (RDRF, TDRE, DCD, DSR, IRQ) are computed
    // at read time and then OR'd with this byte, so a blob carrying $FF here
    // pinned DCD and DSR high for the rest of the session: a carrier-aware
    // driver reads "NO CARRIER" with a live telnet peer attached, forever,
    // and no register write can clear it (only a read of RDR clears these,
    // and it clears only the three bits below). Keep the three that are
    // actually sticky. MAME `mos6551.cpp:278 @ mame0289`.
    statusErrors_ = static_cast<uint8_t>(
        data[p++] & (SR_PARITY_ERROR | SR_FRAMING_ERROR | SR_OVERRUN));
    dtrAsserted_  = data[p++] != 0;
    rxIrqEnable_  = data[p++] != 0;
    echoMode_     = data[p++] != 0;
    // 5-8 bits are all the control register can program; a corrupt 0-4
    // would mask every received byte (rxDataMask: 0 → $00).
    wordLength_   = static_cast<uint8_t>(data[p] >= 5 && data[p] <= 8 ? data[p] : 8); ++p;
    extraStop_    = data[p++] != 0;
    baudIndex_    = static_cast<uint8_t>(data[p++] & 0x0F);
    // Same class of guard: the IRQ mask has four defined sources, and a bit
    // outside them can never be cleared by `clearIrqSource` (the read paths
    // clear named bits, and `irqState_ != 0` is what drives SR_IRQ and the
    // slot's IRQ line) — a stuck spurious bit holds the CPU interrupt down.
    irqState_.store(static_cast<uint8_t>(
        data[p++] & (IRQ_DCD | IRQ_DSR | IRQ_RDRF | IRQ_TDRE)));
    irqLineDirty_.store(true);   // CPU thread re-drives the line
    if (len > p) rdrLatch_ = data[p++];   // absent in blobs before 2026-09-17
    if (len >= p + 2) {                    // absent in blobs before 2026-09-29
        tdrHeld_     = data[p++] != 0;
        tdrHeldByte_ = data[p++];
    } else {
        tdrHeld_ = false;                  // an older machine had nothing parked
    }

    // DERIVED from the restored cmdReg, like rxIrqEnable_ is serialised —
    // without it the transmit-interrupt gate keeps the LIVE session's value.
    txIrqEnable_ = kTxIrqEnableByCmd[(cmdReg >> 2) & 0x3] && dtrAsserted_;

    // `bytesPerSecond_` is DERIVED from baudIndex_ (and the frame: word
    // length, stop bits, cmdReg's parity enable), not serialized — the same
    // reason wordLength_/extraStop_ are restored explicitly above. Without
    // this it keeps whatever rate the LIVE session was last programmed to, so
    // a 300-baud snapshot restored into a 19 200-baud session kept draining
    // the TX ring 64x too fast (and vice versa). Only applyControlReg used to
    // compute it, and a snapshot load is not a register write. Reset the
    // pacing budget + drain clock with it, exactly as applyControlReg does:
    // a stale `lastDrainTime_` would credit the restored rate for all the
    // wall-clock time that elapsed before the load and dump a burst.
    bytesPerSecond_ = charsPerSecond(baudIndex_, wordLength_, extraStop_, (cmdReg & 0x20) != 0);
    sendBudget_     = 0.0;
    lastDrainTime_  = std::chrono::steady_clock::now();

    // Drive the restored IRQ line NOW, not at the next advanceCycles: that
    // runs after an instruction, and M6502::step samples the line before
    // executing one — so the first instruction after a rewind or session
    // load saw the LIVE card's IRQ, and could take an interrupt its own
    // timeline never raised (bug hunt 2026-11-17). A restore runs between
    // instructions with the state lock held, like the CPU thread's push.
    irqLineDirty_.store(false, std::memory_order_release);
    pushIrqLine();
}
