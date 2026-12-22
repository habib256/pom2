// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtAudioCodec — bytes to and from the Apple II's cassette signal, for the
// ADTPro Server's cassette ("audio") transport. Pure: no file, no device, no
// thread, no clock. Three layers, each usable alone:
//
//   bytes  <->  half-cycles (seconds between two edges)  <->  PCM samples
//
// The middle form is the common one: a real Apple II is reached through
// samples (a WAV, the host's sound card), the Apple II inside POM2 through
// half-cycles counted in machine cycles (AdtCassetteLine.h) — the same
// encoder and the same decoder serve both.
//
// THE FORMAT is the Monitor's own tape format, which the ADTPro audio client
// writes and reads with the Monitor's routines ([C] audproto.asm:688-705
// @ v_2_1_0 = 31227fe4, unchanged at 3580637b: `aud_send` is the ROM's WRITE
// $FECD byte for byte with A=2, "Only train for a little while"; its
// `aud_receive`, :760-779, waits out the ROM's HEADR with A=2 as a delay —
// see kPacketLeaderCycles):
//   [C] Apple II Autostart Monitor ROM, read from the dump: HEADR $FCC9,
//       WRBIT $FCD6, RDBYTE $FCEC, RDBIT $FCFD, WRITE $FECD, READ $FEFD.
//   [B] The same routines' comments in Apple's listing (Apple II Reference
//       Manual, 1979, Monitor ROM listing p. 165 for HEADR/WRBIT and p. 169
//       for READ, page images): HEADR "WRITE A*256 'LONG 1' HALF CYCLES
//       (650 USEC EACH)", then a "'SHORT 0' (400 USEC)" — the whole short
//       cycle; WRBIT "WRITE TWO HALF CYCLES OF 250 USEC ('0') OR 500 USEC
//       ('0')" — the second "('0')" is a typo of the listing for ('1')
//       (ADTPro's copy, audproto.asm:715-717 @ v_2_1_0, carries it too);
//       bytes MSB first; after the data one checksum byte. In cycles ([C],
//       the dump): 652, 195+250, 253+250, 503+500 — Woz counted one cycle
//       as one usec.
//   [C] The checksum is $FF XOR every data byte (checksum() below). The same
//       manual's prose (p. 47, page image) calls it "the partial sum of all
//       values in the range": loose — the ROM XORs, and POM2 follows the ROM.
//   [B] The sync bit's two half-cycles are 200 then 250 usec: Gayler, The
//       Apple II Circuit Description, Fig. 7-7 p. 94 (page image), "one-half
//       cycle of 200 microseconds followed by one-half cycle of 250
//       microseconds" (the times "within 2% of measured values"). [C] The
//       dump gives 195 then 250 cycles: HEADR ends with LDY #$21 / JSR ZERDLY
//       (ADTPro's delay table, audproto.asm @ 3580637b: "$21=165us", plus
//       the fixed overhead), then the common '0' half-cycle.
//   [D] ADTPro 2.1.0 `transport/audio/BytesToWav.java` @ 3580637b — the
//       server's encoder: 770 Hz leader, ONE 2200 Hz period as the sync bit,
//       2000 Hz '0', 1000 Hz '1', the same checksum, one 200 Hz period and
//       silence after. POM2 writes the ROM's 200+250 usec sync instead of
//       ADTPro's 227+227: both are "short" to the ROM's reader and to the
//       client's; the ROM's is what the reader was written against.
//       [C] The ROM's RD2 ($FF0A: LDY #$24, RDBIT 13 cycles a sample, the
//       first 36 cycles after the last edge) takes a half under ~497
//       cycles (~487 usec) as the sync; the client's (audproto.asm:768
//       `ldy #$10`, RDBIT_NO_TIMEOUT :817-828: 20 cycles a sample, no page
//       crossing at $22C5-$22D3 in the 2.1.0 adtproaud.raw, the first 44
//       cycles after the edge) one under ~354 cycles (~347 usec).
//   [D] ADTPro 2.1.0 `transport/audio/CaptureThread.java` @ 3580637b — the
//       server's decoder (sample counts between edges at 44.1 kHz). POM2's
//       is its own: it measures time, follows the leader's speed, and
//       decides a bit on the SUM of its two half-cycles as the ROM does.

#ifndef POM2_ADT_AUDIO_CODEC_H
#define POM2_ADT_AUDIO_CODEC_H

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace pom2 {
namespace adtaudio {

// ── the signal ([B]/[C] above), in seconds ──────────────────────────────
inline constexpr double kLeaderHalf = 650e-6;
inline constexpr double kSyncFirst  = 200e-6;
inline constexpr double kSyncSecond = 250e-6;
inline constexpr double kZeroHalf   = 250e-6;
inline constexpr double kOneHalf    = 500e-6;

/// Leader lengths, in whole 770 Hz cycles.
/// POM2 sends 400 (0.52 s; owner's choice, 2026-12-10) where ADTPro's server
/// sends 300 ([D] BytesToWav.encode(file, length) @ 3580637b; 28 samples a
/// half at 44.1 kHz, 0.381 s) — 0.13 s more a packet buys a margin that no
/// longer depends on where the client's buffer sits:
/// [C] audproto.asm:763-766 @ v_2_1_0: the client hears two edges, then
/// waits out the ROM's HEADR ($FCC9-$FCD3) with A=2 and X = >AUD_BUFFER
/// ($22 in the 2.1.0 adtproaud.raw, AUD_BUFFER = $22EA), and the carry
/// RDBIT's CPY #$80 left on a free-running Y: carry set, 34 + 512 long
/// half-cycles of 652 cycles (0.348 s NTSC, 0.351 s PAL); carry clear, 34
/// short ones of 402 then 256 long (0.18 s). With 300 cycles only ~37 ms
/// (~57 half-cycles) were left in the worst case when the sync search
/// started — ADTPro's own server leaves ~28 ms — and the wait grows with X:
/// 300 held only while >AUD_BUFFER stays at or below about $58. With 400,
/// ~0.17 s is left at X = $22 and the leader outlasts the wait for any X.
/// [F] how much is enough on a real line (the first edges after silence, AC
/// coupling): settled by a real Apple II receiving packets with the carry
/// set.
inline constexpr int kPacketLeaderCycles = 400;
/// [D] AudioTransport.pushBigBuffer @ 3580637b: 7000 for a bootstrap file
/// (9.1 s; the Monitor's READ waits out 21 or 22 header units of 256 long
/// half-cycles, by the same carry, ~3.5-3.7 s, first — [C] $FF00 LDA #$16
/// / JSR HEADR; [B] the 1979 listing, OCR: "DELAY 3.5 SECONDS").
inline constexpr int kBootstrapLeaderCycles = 7000;
/// What follows the checksum so that its last edge exists on a line that is
/// AC-coupled: one long half-cycle, then the line is let go.
/// [F] POM2's: 2.5 ms, the half-period of the 200 Hz cycle ADTPro appends
/// ([D] BytesToWav.encode). [C] audproto.asm:783-784, 800-813 @ v_2_1_0:
/// the client reads bytes until RDBIT's TIMEY runs out (255 samples of 27
/// cycles, ~6.7 ms with no edge across a bit's two halves); a tail shorter
/// than that is read as a stray half-bit past the checksum, harmless since
/// RECVWIDE parses by the envelope length. Neither the client nor the
/// Monitor's READ (which stops at the checksum) needs the tail. Settled by:
/// a real Apple II reading a packet on an AC-coupled line.
inline constexpr double kTailHalf = 2500e-6;

/// The Monitor's checksum: $FF XOR every byte ([C] $FF05 STA CHKSUM with
/// A=$FF from HEADR, $FF1B EOR CHKSUM).
uint8_t checksum(const uint8_t* bytes, std::size_t count);

/// One transmission — leader, sync bit, the bytes, their checksum, the tail —
/// as the time from each edge to the next. The first entry starts at the
/// first edge of the leader.
std::vector<double> encodeHalfCycles(const uint8_t* bytes, std::size_t count,
                                     int leaderCycles = kPacketLeaderCycles);

/// Half-cycles as tape durations in machine cycles (CassetteDevice's unit),
/// the rounding error carried so the stream does not drift.
std::vector<uint32_t> toMachineCycles(const std::vector<double>& halves, double clockHz);

/// Half-cycles as a square wave at `rate`, appended to `out`: `lead` seconds
/// of silence, the signal at +/-`amplitude` (edges placed to the fraction of
/// a sample, the level decided per sample), a short fade, `trail` of silence.
void renderSamples(const std::vector<double>& halves, uint32_t rate, float amplitude,
                   std::vector<float>& out, double lead = 0.05, double trail = 0.2);

// ── decoding ─────────────────────────────────────────────────────────────

/// What one transmission held.
struct Packet {
    std::vector<uint8_t> bytes;       ///< without the checksum byte
    bool                 checksumOk = false;
    /// How many of `bytes` `drain` already handed over while they arrived.
    std::size_t          streamed = 0;
};

/// Half-cycles in, packets out. Tolerant of what a cassette line does: speed
/// (a leader half-cycle is one within 25 % of 650 usec; their running mean
/// gives the scale, clamped to 0.8-1.25), a duty cycle pushed off 50 % by a DC
/// offset (a bit is the SUM of its two half-cycles, as at [C] $FCEE-$FCF7
/// where one count runs across both), either polarity (only the time between
/// edges is read).
class HalfCycleDecoder
{
public:
    /// One half-cycle: the time between two successive edges.
    void push(double seconds);
    /// The line went quiet (no edge for kQuiet): a packet in hand is complete.
    void silence();
    /// A decoded packet, oldest first; false when none is ready.
    bool take(Packet& out);
    /// The bytes of the transmission IN HAND that are known to be data, as
    /// they arrive: every byte but the last one decoded, which may be the
    /// checksum. A request is thus whole in its reader's hands when its
    /// checksum byte has gone by — not when the line is next looked at: the
    /// Apple does not listen after a transmission that expects no answer
    /// (its last ACK of a transfer). Optional: a caller that only uses
    /// `take` gets every byte there (`Packet::streamed` is then 0).
    void drain(std::vector<uint8_t>& out);
    /// A packet is being received (sync seen, the tone still running).
    bool receiving() const { return state_ == State::Data || state_ == State::SyncSecond; }
    /// Leader half-cycles seen since the line was last idle (the window's
    /// "carrier" light).
    int  leaderSeen() const { return leader_; }
    void reset();

    /// No edge for this long ends a packet (SampleSlicer). [F] POM2's: 3 ms,
    /// six times a '1' half-cycle (500 usec, the longest data half-cycle) and
    /// longer than the 2.5 ms tail (kTailHalf); the client's own
    /// end-of-packet window is ~6.7 ms (kTailHalf). Within a packet, a
    /// half-cycle over three '1' halves already ends it (push). Settled by:
    /// a real line's noise.
    static constexpr double kQuiet = 3e-3;
    /// Leader half-cycles before a short one is taken for the sync bit.
    /// [F] POM2's: 32 (21 ms). It reads the APPLE's packets: [C] audproto.asm
    /// :688-690 @ v_2_1_0, `aud_send` is HEADR with A=2 and X = the high byte
    /// of the packet's end (every caller's `ldax UTILPTR` / `stax A2L`, e.g.
    /// :45-47; $22 for a one-byte packet, AUD_BUFFER = $22EA), so X + 512
    /// long half-cycles (carry set) or X short (~393 usec, which reset this
    /// count) then 256 long (carry clear): at least 256 (0.17 s), safe
    /// either way. ADTPro's decoder takes
    /// the first short pair after ANY 770 Hz half-cycle ([D] CaptureThread
    /// `isTraining`). Settled by: false starts counted on a real line.
    static constexpr int kMinLeader = 32;

private:
    enum class State { Idle, Leader, SyncSecond, Data };
    void finish();

    State   state_ = State::Idle;
    int     leader_ = 0;
    double  leaderSum_ = 0.0;          // of the last kMinLeader half-cycles' worth
    double  scale_ = 1.0;              // measured leader half-cycle / kLeaderHalf
    bool    havePrev_ = false;
    double  prev_ = 0.0;               // the first half-cycle of the bit in hand
    int     bits_ = 0;
    uint8_t shift_ = 0;
    std::vector<uint8_t> bytes_;
    std::size_t          streamed_ = 0;   // of bytes_, handed over by drain
    std::deque<Packet>   ready_;
};

/// PCM samples in, half-cycles out (into a HalfCycleDecoder): DC removed,
/// an envelope followed, edges taken with hysteresis proportional to the
/// envelope and timed at the zero crossing between two samples.
class SampleSlicer
{
public:
    explicit SampleSlicer(uint32_t rate);
    void push(const float* mono, std::size_t count, HalfCycleDecoder& into);
    /// The signal's envelope after DC removal, 0..1 of full scale: the level
    /// meter. Decays in about 50 ms.
    float level() const { return static_cast<float>(envelope_); }
    uint32_t rate() const { return rate_; }

    /// The edge threshold, as a share of the envelope. [F] POM2's: 0.3.
    /// ADTPro's is fixed, 3/128 of full scale ([D] CaptureThread
    /// `transitionHysteresis`). Settled by: captures of a real Apple II.
    static constexpr double kHysteresis = 0.3;
    /// Below this envelope nothing is an edge: the noise floor. [F] POM2's:
    /// 0.01 of full scale (-40 dB). Settled by: the same captures. What the
    /// Apple sends is small: [B] Gayler, The Apple II Circuit Description
    /// p. 94 (page image), R18 and R19 attenuate the output "to about 0.8%,
    /// or 32 mV peak-peak open circuit"; [B] Apple II Reference Manual
    /// (1979) p. 103 (page image), "The output voltage is 25mv into a 100 Ohm
    /// impedance load" — so the host's input gain, not this floor, decides.
    static constexpr double kFloor = 0.01;

private:
    uint32_t rate_;
    double   hpA_;                     // one-pole high-pass coefficient
    double   decay_;                   // envelope decay per sample
    double   x1_ = 0.0, y1_ = 0.0;     // high-pass memory
    double   envelope_ = 0.0;
    int      sign_ = 0;                // the comparator: -1, 0 (unknown), +1
    double   now_ = 0.0;               // samples since the start
    double   lastEdge_ = -1.0;         // sample time of the last edge taken
    double   lastZero_ = -1.0;         // the last zero crossing, interpolated
    bool     quietSent_ = true;
};

// ── WAV files (16-bit PCM mono out; 8/16/24/32-bit PCM or float in) ──────

/// A whole mono 16-bit PCM WAV file image for `samples`.
std::vector<uint8_t> wavFile(const std::vector<float>& samples, uint32_t rate);
/// The samples of a WAV file image, the strongest channel kept (an average
/// cancels a phase-inverted pair). False with
/// `error` for anything that is not uncompressed PCM or IEEE float.
bool parseWav(const std::vector<uint8_t>& file, std::vector<float>& samples, uint32_t& rate,
              const char*& error);

} // namespace adtaudio
} // namespace pom2

#endif // POM2_ADT_AUDIO_CODEC_H
