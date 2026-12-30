// license:BSD-3-Clause
// copyright-holders:Olivier Galibert
// Adapted for POM2 from MAME src/devices/sound/votrax.{h,cpp} @ b6b3f419a7
// (2026-10-10, after mame0289: its closure delay, fc timing and noise levels).
// See THIRD-PARTY.md. The card supplies bus time and consumes mono PCM.
//
// The chip runs on its OWN clock, not on the slot bus. Votrax SC-01 data
// sheet, 1980 (page images):
// [B] p. 4, MCRC: "Select R-C values for 720 kHz to achieve standard phoneme
//     timing. Connect this input to MCX when using internal clock"; p. 6
//     Fig. 6 draws that with a potentiometer.
// [A] The Mockingboard Sound/Speech I is wired that way: photos of both
//     sides of the board (ReactiveMicro downloads, Mockingboard_Sound-
//     Speech_I/Pics) show pins 15 and 16 (MCX, MCRC) joined, going to C10
//     and the trimmer R14.
// [B] p. 3 Table 1, durations: all 64 phones within 7 ms here (the longest,
//     AH and AW, 244 ms for 250).
// [F] Where the trimmer of a given card stood. Settled by: a frequency
//     counter on pin 16. 720 kHz is the maker's nominal, the same on an
//     NTSC and a PAL machine. [D] MAME a2mockingboard.cpp:186 @ mame0289
//     gives the chip the bus clock, 1.42 times that.
#pragma once
#include "RomErrata.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <filesystem>

namespace pom2 {
class Sc01a {
    using u8 = uint8_t;
    using u16 = uint16_t;
    using u32 = uint32_t;
    using u64 = uint64_t;
    u64 words[64]{};
    bool loaded = false;
    template<class... Bits>
    static u8 bitswap(u64 value, Bits... bits) {
        u8 result = 0;
        for (int bit : {bits...}) result = u8((result << 1) | ((value >> bit) & 1));
        return result;
    }
    static constexpr double m_sclock = 720000.0 / 18, m_cclock = m_sclock / 2;
    static constexpr double s_glottal_wave[9] = {0,-4./7,1,6./7,5./7,4./7,3./7,2./7,1./7};
    std::array<float,16384> samples{};
    unsigned head = 0, count = 0;
    double fraction = 0;
    int sampleDelay = 18;
    u32 clockPhase = 0;     // advanceBus: the division's remainder
    bool pending = false;
    void commit() {
        m_phone = input & 63;          // P0-P5 only: I1/I2 are not latched
        phone_commit();
    }
public:
    /// The noise shaping filter's gain at `hz`, for the test that pins it.
    double noiseShaperGain(double hz) {
        double a[3], b[3];
        noiseShaper(a, b);
        const std::complex<double> z = std::polar(1.0, -2 * 3.14159265358979323846 * hz / m_sclock);
        return std::abs((a[0] + a[1] * z + a[2] * z * z) / (b[0] + b[1] * z + b[2] * z * z));
    }
    static constexpr u32 kClockHz = 720000;
    uint8_t input = 63;
    int remaining = 0;      // chip clocks
    bool ready() const { return loaded; }
    static constexpr std::size_t kRomBytes = 512;
    bool load(const std::filesystem::path& path) {
        uint8_t bytes[kRomBytes];
        std::ifstream f(path,std::ios::binary);
        if (!f.read(reinterpret_cast<char*>(bytes),kRomBytes) || f.peek()!=EOF) return false;
        return loadBytes(bytes, kRomBytes);
    }
    // The same dump from memory (a session carries it: SessionSnapshot.cpp),
    // under the same size and CRC gate as the file.
    bool loadBytes(const uint8_t* bytes, std::size_t n) {
        if (!bytes || n != kRomBytes || romCrc32(bytes,kRomBytes)!=0xfc416227u) return false;
        for (int i=0; i<64; ++i) {
            words[i] = 0;
            for (int j=0; j<8; ++j) words[i] |= u64(bytes[8*i+j]) << (8*j);
        }
        loaded = true;
        reset();
        return true;
    }
    // The dump back, byte for byte, when one is loaded.
    bool romBytes(std::array<uint8_t, kRomBytes>& out) const {
        if (!loaded) return false;
        for (int i=0; i<64; ++i)
            for (int j=0; j<8; ++j) out[std::size_t(8*i+j)] = u8(words[i] >> (8*j));
        return true;
    }
    void reset() {
        remaining = 0;
        pending = false;
        head = count = 0;
        sampleDelay = 18;
        fraction = 0;
        clockPhase = 0;
        input = 63;
        if (!loaded) return;
	m_phone = 63;
	m_inflection = 0;

	m_sample_count = 0;

	// Initialize the m_rom* values
	phone_commit();

	// Clear the interpolation sram
	m_cur_fa = m_cur_fc = m_cur_va = 0;
	m_cur_f1 = m_cur_f2 = m_cur_f2q = m_cur_f3 = 0;

	// Initialize the m_filt* values and the filter coefficients
	filters_commit(true);

	// Clear the rest of the internal digital state
	m_pitch = 0;
	m_closure = 0;
	m_update_counter = 0;
	m_cur_closure = true;
	m_noise = 0;
	m_cur_noise = false;

	// Clear the analog level histories
	memset(m_voice_1, 0, sizeof(m_voice_1));
	memset(m_voice_2, 0, sizeof(m_voice_2));
	memset(m_voice_3, 0, sizeof(m_voice_3));

	memset(m_noise_1, 0, sizeof(m_noise_1));
	memset(m_noise_2, 0, sizeof(m_noise_2));
	memset(m_noise_3, 0, sizeof(m_noise_3));
	memset(m_noise_4, 0, sizeof(m_noise_4));

	memset(m_vn_1, 0, sizeof(m_vn_1));
	memset(m_vn_2, 0, sizeof(m_vn_2));
	memset(m_vn_3, 0, sizeof(m_vn_3));
	memset(m_vn_4, 0, sizeof(m_vn_4));
	memset(m_vn_5, 0, sizeof(m_vn_5));
	memset(m_vn_6, 0, sizeof(m_vn_6));

    }
    // I1/I2, port B's top two bits, level-sensitive. [B] Votrax SC-01 data
    // sheet (1980) p. 4: "Instantaneously sets pitch level of voiced
    // phonemes"; US 4,433,210: the strobe latches the six phoneme bits, the
    // inflection bits go to the pitch counter's load inputs. [D] MAME
    // a2mockingboard.cpp @ mame0289 takes them at the strobe.
    void inflection(u8 data) { m_inflection = data >> 6; }
    void write(u8 data) {
        input = data;
        inflection(data);
        if (!pending) remaining = 72;
        pending = true;
    }
    bool advancingCommit() const { return pending; }
    // The remainder is machine state: a restore without it could end the
    // phone a bus tick off the timeline it restored.
    u32 busPhase() const { return clockPhase; }
    void restore(u8 data, int ticks, bool waiting, u32 phase = 0) {
        reset();
        clockPhase = phase < (1u << 24) ? phase : 0;
        input = data;
        remaining = ticks;
        pending = waiting;
        // A record with a phone waiting and no countdown left: advance() never
        // commits it and write() never re-arms, so the driver waiting on CB1
        // hung until a reset. 72 master-clock periods (four chip samples), as
        // a fresh strobe gets: [D] MAME votrax.cpp:130-136 @ b6b3f419a7. Not the
        // data sheet's 72 ([B] p. 4 Table 3, page image; 64 in another 1980
        // printing): how long STB stays low BEFORE its rising edge. 72 is one scan of
        // the chip's eight parameter slots ([D] Galibert's vsim @ 47ef7e2f): the 64
        // looks like the misprint.
        if (pending && remaining == 0) remaining = 72;
        inflection(data);              // the card then gives the live pins
        if (loaded && ticks && !pending) commit();
    }
    // `busTicks` phase-0 ticks of a bus at `busHz`, in chip clocks.
    bool advanceBus(int busTicks, double busHz) {
        const u64 hz = busHz >= 1.0 ? u64(busHz + 0.5) : 1;
        const u64 t = u64(busTicks) * kClockHz + clockPhase;
        clockPhase = u32(t % hz);
        return advance(int(std::min<u64>(t / hz, 0x7FFFFFFF)));
    }
    // [D] MAME phone_tick. An overlapping strobe replaces the pending phone.
    bool advance(int clocks) {
        bool edge = false;
        while (clocks > 0) {
            const int n = std::min(sampleDelay, remaining ? std::min(remaining,clocks) : clocks);
            clocks -= n;
            sampleDelay -= n;
            if (remaining && !(remaining -= n)) {
                if (pending) {
                    pending = false;
                    if (loaded) commit();
                    remaining = loaded ? 576*(4*m_rom_duration+1)+2 : 1;
                } else edge = true;
            }
            if (!sampleDelay) {
                sampleDelay = 18;
                if (!loaded) continue;
                if (++m_sample_count & 1) chip_update();
                samples[head] = float(analog_calc());
                head = (head + 1) % samples.size();
                if (count < samples.size()) ++count;
            }
        }
        return edge;
    }
    // One chip sample per 18 chip clocks (advance). `clocksPerSample` is the
    // chip clocks one host sample spans, the speed menu's k included
    // (HostPacing.h): at x2 the samples go twice as fast, pitch and tempo
    // (host_pacing_law).
    // `leadClocks`: what the ring may hold beyond this buffer, in chip clocks at
    // the current pacing (the PSG cursor's own lead: the CPU worker makes k
    // frames in one burst). What the host could not play in time beyond that
    // is dropped (HostPacing.h): after MAX, the disk turbo or a late callback
    // the ring kept its whole length as a lag for good, the voice a quarter
    // second behind its own music. A fixed 40 ms dropped real samples from
    // x3 up (bug hunt 2026-12-20, both halves).
    void mix(float* out, int frames, double clocksPerSample, double leadClocks) {
        const double keep = (frames * clocksPerSample + leadClocks) / 18.0;
        if (leadClocks > 0.0 && double(count) > keep) count = unsigned(keep);
        for (int i=0; i<frames && count; ++i) {
            out[i] = samples[(head + samples.size() - count) % samples.size()];
            fraction += clocksPerSample / 18.0;
            unsigned consumed = unsigned(fraction);
            fraction -= consumed;
            count -= std::min(consumed,count);
        }
    }
private:
	u32 m_sample_count;                             // Sample counter, to cadence chip updates

	// Inputs
	u8 m_inflection;                                // 2-bit inflection value
	u8 m_phone;                                     // 6-bit phone value

	// Outputs

	// "Unpacked" current rom values
	u8 m_rom_duration;                              // Duration in 5KHz units (main/144) of one tick, 16 ticks per phone, 7 bits
	u8 m_rom_vd, m_rom_cld;                         // Duration in ticks of the "voice" and "closure" delays, 4 bits
	u8 m_rom_fa, m_rom_fc, m_rom_va;                // Analog parameters, noise volume, noise freq cutoff and voice volume, 4 bits each
	u8 m_rom_f1, m_rom_f2, m_rom_f2q, m_rom_f3;     // Analog parameters, formant frequencies and Q, 4 bits each
	bool m_rom_closure;                             // Closure bit, true = silence at cld
	bool m_rom_pause;                               // Pause bit

	// Current interpolated values (8 bits each)
	u8 m_cur_fa, m_cur_fc, m_cur_va;
	u8 m_cur_f1, m_cur_f2, m_cur_f2q, m_cur_f3;

	// Current committed values
	u8 m_filt_fa, m_filt_fc, m_filt_va;             // Analog parameters, noise volume, noise freq cutoff and voice volume, 4 bits each
	u8 m_filt_f1, m_filt_f2, m_filt_f2q, m_filt_f3; // Analog parameters, formant frequencies/Q on 4 bits except f2 on 5 bits

	// Internal counters
	u16 m_phonetick;                                // 9-bits phone tick duration counter
	u8  m_ticks;                                    // 5-bits tick counter
	u8  m_pitch;                                    // 7-bits pitch counter
	u8  m_closure;                                  // 5-bits glottal closure counter
	u8  m_update_counter;                           // 6-bits counter for the 625Hz (main/1152) and 208Hz (main/3456) update timing generators

	// Internal state
	bool m_cur_closure;                             // Current internal closure state
	u16 m_noise;                                    // 15-bit noise shift register
	bool m_cur_noise;                               // Current noise output

	// Filter coefficients and level histories
	double m_voice_1[4];
	double m_voice_2[4];
	double m_voice_3[4];

	double m_noise_1[3];
	double m_noise_2[3];
	double m_noise_3[2];
	double m_noise_4[2];

	double m_vn_1[4];
	double m_vn_2[4];
	double m_vn_3[4];
	double m_vn_4[4];
	double m_vn_5[2];
	double m_vn_6[2];

	double m_f1_a[4],  m_f1_b[4];                   // F1 filtering
	double m_f2v_a[4], m_f2v_b[4];                  // F2 voice filtering
	double m_f2n_a[2], m_f2n_b[2];                  // F2 noise filtering
	double m_f3_a[4],  m_f3_b[4];                   // F3 filtering
	double m_f4_a[4],  m_f4_b[4];                   // F4 filtering
	double m_fx_a[1],  m_fx_b[2];                   // Final filtering
	double m_fn_a[3],  m_fn_b[3];                   // Noise shaping
	void noiseShaper(double *a, double *b) { build_noise_shaper_filter(a, b, 15500, 14854, 8450, 9523, 14083); }

	// Compute a total capacitor value based on which bits are currently active
	static double bits_to_caps(u32 value, std::initializer_list<double> caps_values) {
		double total = 0;
		for(double d : caps_values) {
			if(value & 1)
				total += d;
			value >>= 1;
		}
		return total;
	}

	// Shift a history of values by one and insert the new value at the front
	template<u32 N> static void shift_hist(double val, double (&hist_array)[N]) {
		for(u32 i=N-1; i>0; i--)
			hist_array[i] = hist_array[i-1];
		hist_array[0] = val;
	}

	// Apply a filter and compute the result. 'a' is applied to x (inputs) and 'b' to y (outputs)
	template<u32 Nx, u32 Ny, u32 Na, u32 Nb> static double apply_filter(const double (&x)[Nx], const double (&y)[Ny], const double (&a)[Na], const double (&b)[Nb]) {
		double total = 0;
		for(u32 i=0; i<Na; i++)
			total += x[i] * a[i];
		for(u32 i=1; i<Nb; i++)
			total -= y[i-1] * b[i];
		return total / b[0];
	}

	void build_standard_filter(double *a, double *b,
							   double c1t, // Unswitched cap, input, top
							   double c1b, // Switched cap, input, bottom
							   double c2t, // Unswitched cap, over first amp-op, top
							   double c2b, // Switched cap, over first amp-op, bottom
							   double c3,  // Cap between the two op-amps
							   double c4); // Cap over second op-amp

	void build_noise_shaper_filter(double *a, double *b,
								   double c1,  // Cap over first amp-op
								   double c2t, // Unswitched cap between amp-ops, input, top
								   double c2b, // Switched cap between amp-ops, input, bottom
								   double c3,  // Cap over second amp-op
								   double c4); // Switched cap after second amp-op

	void build_lowpass_filter(double *a, double *b,
							  double c1t,  // Unswitched cap, over amp-op, top
							  double c1b); // Switched cap, over amp-op, bottom

	void build_injection_filter(double *a, double *b,
								double c1b, // Switched cap, input, bottom
								double c2t, // Unswitched cap, over first amp-op, top
								double c2b, // Switched cap, over first amp-op, bottom
								double c3,  // Cap between the two op-amps
								double c4); // Cap over second op-amp


	static void interpolate(u8 &reg, u8 target);    // Do one interpolation step
	void chip_update();                             // Global update called at 20KHz (main/36)
	void filters_commit(bool force);                // Commit the currently computed interpolation values to the filters
	void phone_commit();                            // Commit the current phone id
	double analog_calc();                  // Compute one more sample
};

inline void Sc01a::phone_commit()
{
	// Only these two counters are reset on phone change, the rest is
	// free-running.
	m_phonetick = 0;
	m_ticks = 0;

	// In the real chip, the rom is re-read all the time.  Since it's
	// internal and immutable, no point in not caching it though.
	for(int i=0; i<64; i++) {
		u64 val = words[i];
		if(m_phone == ((val >> 56) & 0x3f)) {
			m_rom_f1  = bitswap(val,  0,  7, 14, 21);
			m_rom_va  = bitswap(val,  1,  8, 15, 22);
			m_rom_f2  = bitswap(val,  2,  9, 16, 23);
			m_rom_fc  = bitswap(val,  3, 10, 17, 24);
			m_rom_f2q = bitswap(val,  4, 11, 18, 25);
			m_rom_f3  = bitswap(val,  5, 12, 19, 26);
			m_rom_fa  = bitswap(val,  6, 13, 20, 27);

			// These two values have their bit orders inverted
			// compared to everything else due to a bug in the
			// prototype (miswiring of the comparator with the ticks
			// count) they compensated in the rom.

			m_rom_cld = bitswap(val, 34, 32, 30, 28);
			m_rom_vd  = bitswap(val, 35, 33, 31, 29);

			m_rom_closure  = bitswap(val, 36);
			m_rom_duration = bitswap(~val, 37, 38, 39, 40, 41, 42, 43);

			// Hard-wired on the die, not an actual part of the rom.
			m_rom_pause = (m_phone == 0x03) || (m_phone == 0x3e);


			// That does not happen in the sc01(a) rom, but let's
			// cover our behind.
			if(m_rom_vd == 0)
				m_cur_closure = m_rom_closure;

			return;
		}
	}
}

inline void Sc01a::interpolate(u8 &reg, u8 target)
{
	// One step of interpolation, adds one eight of the distance
	// between the current value and the target.
	reg = reg - (reg >> 3) + (target << 1);
}

inline void Sc01a::chip_update()
{
	// Phone tick counter update.  Stopped when ticks reach 16.
	// Technically the counter keeps updating, but the comparator is
	// disabled.
	if(m_ticks != 0x10) {
		m_phonetick++;
		// Comparator is with duration << 2, but there's a one-tick
		// delay in the path.
		if(m_phonetick == ((m_rom_duration << 2) | 1)) {
			m_phonetick = 0;
			m_ticks++;
			// The closure latches on the same delay that gates the
			// noise amplitude (m_rom_vd here).  [D] Galibert's die-derived
			// simulation (github.com/galibert/vsim @ 47ef7e2f, clv_detect)
			// reads the same ROM bits.  [A, by report] T. Geczy's line-in
			// recordings of an SC-01-A (votraxsc01-speech, closure-study.md)
			// fit within 1-15 ms.  [B] US 4,433,210 gives the
			// closure and the fricative amplitude one shared delay and
			// the vocal amplitude a delay of its own; latching on
			// m_rom_cld, the field that gates the voice amplitude, kept
			// a stop's closure on well into the next phone, after its
			// noise had decayed, so P, T and K lost their release burst.
			if(m_ticks == m_rom_vd)
				m_cur_closure = m_rom_closure;
		}
	}

	// The two update timing counters.  One divides by 16, the other
	// by 48, and they're phased so that the 208Hz counter ticks
	// exactly between two 625Hz ticks.
	m_update_counter++;
	if(m_update_counter == 0x30)
		m_update_counter = 0;

	bool tick_625 = !(m_update_counter & 0xf);
	bool tick_208 = m_update_counter == 0x28;

	// Formant update.  The die, as Galibert read it, updates va here
	// and not fc; not followed.
	// The formants are frozen on a pause phone unless both voice and
	// noise volumes are zero.
	if(tick_208 && (!m_rom_pause || !(m_filt_fa || m_filt_va))) {
		// interpolate(m_cur_va,  m_rom_va);
		// fc moves with fa, below
		interpolate(m_cur_f1,  m_rom_f1);
		interpolate(m_cur_f2,  m_rom_f2);
		interpolate(m_cur_f2q, m_rom_f2q);
		interpolate(m_cur_f3,  m_rom_f3);
	}

	// Non-formant update. The die updates fc here and not va; fc is
	// followed, va is not.
	if(tick_625) {
		if(m_ticks >= m_rom_vd) {
			interpolate(m_cur_fa, m_rom_fa);
			// [F] Which update moves fc and va.  [B] US 4,433,210: fc steps
			// and freezes with the formants, va has its own delay.  [D]
			// Galibert's die-derived vsim @ 47ef7e2f: fc on this fast update,
			// va on the slow one with no delay.  Taken here: fc from the
			// die, va from the patent, as MAME @ b6b3f419a7 chose by ear
			// and by recordings.  Settled by: a P and a voiced onset from a
			// line recording wider than 6 kHz.
			// fc routes the noise, so it moves with the noise amplitude:
			// fast and on the same delay.  On the slow formant update a
			// stop's fc was still drifting toward its own value when the
			// stop released, so its noise took the wrong path.
			interpolate(m_cur_fc, m_rom_fc);
		}
		if(m_ticks >= m_rom_cld) {
			// interpolate(m_cur_fc, m_rom_fc);
			interpolate(m_cur_va, m_rom_va);
		}
	}

	// Closure counter, reset every other tick in theory when not
	// active (on the extra rom cycle).
	//
	// The closure level is immediately used in the analog path,
	// there's no pitch synchronization.

	if(!m_cur_closure && (m_filt_fa || m_filt_va))
		m_closure = 0;
	else if(m_closure != 7 << 2)
		m_closure ++;

	// Pitch counter.  Equality comparison, so it's possible to make
	// it miss by manipulating the inflection inputs, but it'll wrap.
	// There's a delay, hence the +2.

	// Intrinsically pre-divides by two, so we added one bit on the 7

	m_pitch = (m_pitch + 1) & 0xff;
	if(m_pitch == (0xe0 ^ (m_inflection << 5) ^ (m_filt_f1 << 1)) + 2)
		m_pitch = 0;

	// Filters are updated in index 1 of the pitch wave, which does
	// indeed mean four times in a row.
	if((m_pitch & 0xf9) == 0x08)
		filters_commit(false);

	// Noise shift register.  15 bits, with a nxor on the last two
	// bits for the loop.
	bool inp = (1||m_filt_fa) && m_cur_noise && (m_noise != 0x7fff);
	m_noise = ((m_noise << 1) & 0x7ffe) | inp;
	m_cur_noise = !(((m_noise >> 14) ^ (m_noise >> 13)) & 1);

}

inline void Sc01a::filters_commit(bool force)
{
	m_filt_fa = m_cur_fa >> 4;
	m_filt_fc = m_cur_fc >> 4;
	m_filt_va = m_cur_va >> 4;

	if(force || m_filt_f1 != m_cur_f1 >> 4) {
		m_filt_f1 = m_cur_f1 >> 4;

		build_standard_filter(m_f1_a, m_f1_b,
							  11247,
							  11797,
							  949,
							  52067,
							  2280 + bits_to_caps(m_filt_f1, { 2546, 4973, 9861, 19724 }),
							  166272);
	}

	if(force || m_filt_f2 != m_cur_f2 >> 3 || m_filt_f2q != m_cur_f2q >> 4) {
		m_filt_f2 = m_cur_f2 >> 3;
		m_filt_f2q = m_cur_f2q >> 4;

		build_standard_filter(m_f2v_a, m_f2v_b,
							  24840,
							  29154,
							  829 + bits_to_caps(m_filt_f2q, { 1390, 2965, 5875, 11297 }),
							  38180,
							  2352 + bits_to_caps(m_filt_f2, { 833, 1663, 3164, 6327, 12654 }),
							  34270);

		build_injection_filter(m_f2n_a, m_f2n_b,
							   29154,
							   829 + bits_to_caps(m_filt_f2q, { 1390, 2965, 5875, 11297 }),
							   38180,
							   2352 + bits_to_caps(m_filt_f2, { 833, 1663, 3164, 6327, 12654 }),
							   34270);
	}

	if(force || m_filt_f3 != m_cur_f3 >> 4) {
		m_filt_f3 = m_cur_f3 >> 4;
		build_standard_filter(m_f3_a, m_f3_b,
							  0,
							  17594,
							  868,
							  18828,
							  8480 + bits_to_caps(m_filt_f3, { 2226, 4485, 9056, 18111 }),
							  50019);
	}

	if(force) {
		build_standard_filter(m_f4_a, m_f4_b,
							  0,
							  28810,
							  1165,
							  21457,
							  8558,
							  7289);

		build_lowpass_filter(m_fx_a, m_fx_b,
							 1122,
							 23131);

		noiseShaper(m_fn_a, m_fn_b);
	}

}

inline double Sc01a::analog_calc()
{
	// Voice-only path.
	// 1. Pick up the pitch wave

	double v = m_pitch >= (9 << 3) ? 0 : s_glottal_wave[m_pitch >> 3];

	// 2. Multiply by the initial amplifier.  It's linear on the die,
	// even if it's not in the patent ([D] MAME votrax.cpp:621-622 @ b6b3f419a7).
	v = v * m_filt_va / 15.0;
	shift_hist(v, m_voice_1);

	// 3. Apply the f1 filter
	v = apply_filter(m_voice_1, m_voice_2, m_f1_a, m_f1_b);
	shift_hist(v, m_voice_2);

	// 4. Apply the f2 filter, voice half
	v = apply_filter(m_voice_2, m_voice_3, m_f2v_a, m_f2v_b);
	shift_hist(v, m_voice_3);

	// Noise-only path
	// 5. Pick up the noise pitch.  [D] MAME gates every phone's noise with
	// the pitch counter; [B] US 4,433,210 gates it only while the voice
	// amplitude is not zero.  Settled by: a held S from a real chip, with
	// or without a line near 170 Hz.  Amplitude is linear.  Base
	// intensity checked against line-in SC-01-A recordings: with the
	// second insertion below corrected, half the previous level.
	// The shaper has its real gain since 2026-12-30: 0.5 keeps a held S at the
	// level 5e3 gave it through MAME's flat one. [F] The level itself.
	double n = 0.5 * ((m_pitch & 0x40 ? m_cur_noise : false) ? 1 : -1);
	n = n * m_filt_fa / 15.0;
	shift_hist(n, m_noise_1);

	// 6. Apply the noise shaper
	n = apply_filter(m_noise_1, m_noise_2, m_fn_a, m_fn_b);
	shift_hist(n, m_noise_2);

	// 7. Scale with the f2 noise input
	double n2 = n * m_filt_fc / 15.0;
	shift_hist(n2, m_noise_3);

	// 8. Apply the f2 filter, noise half,
	n2 = apply_filter(m_noise_3, m_noise_4, m_f2n_a, m_f2n_b);
	shift_hist(n2, m_noise_4);

	// Mixed path
	// 9. Add the f2 voice and f2 noise outputs
	double vn = v + n2;
	shift_hist(vn, m_vn_1);

	// 10. Apply the f3 filter
	vn = apply_filter(m_vn_1, m_vn_2, m_f3_a, m_f3_b);
	shift_hist(vn, m_vn_2);

	// 11. Second noise insertion, complementary to the f2 injection
	// (step 7): fc=15 phones (P, SH, CH) send their noise through f2
	// only, fc=0 phones (S, Z, T) through here.  The previous
	// (5 + (15^fc))/20 put a quarter of every phone's noise here, which
	// made a P's release as loud and bright as a T's.
	vn += n * (15^m_filt_fc)/15.0;
	shift_hist(vn, m_vn_3);

	// 12. Apply the f4 filter
	vn = apply_filter(m_vn_3, m_vn_4, m_f4_a, m_f4_b);
	shift_hist(vn, m_vn_4);

	// 13. Apply the glottal closure amplitude, also linear
	vn = vn * (7 ^ (m_closure >> 2)) / 7.0;
	shift_hist(vn, m_vn_5);

	// 13. Apply the final fixed filter
	vn = apply_filter(m_vn_5, m_vn_6, m_fx_a, m_fx_b);
	shift_hist(vn, m_vn_6);

	return vn*0.35;
}

/*
  Playing with analog filters, or where all the magic filter formulas are coming from.

  First you start with an analog circuit, for instance this one:

  |                     +--[R2]--+
  |                     |        |
  |                     +--|C2|--+<V1     +--|C3|--+
  |                     |        |        |        |
  |  Vi   +--[R1]--+    |  |\    |        |  |\    |
  |  -----+        +----+--+-\   |        +--+-\   |
  |       +--|C1|--+       |  >--+--[Rx]--+  |  >--+----- Vo
  |                |     0-++/             0-++/   |
  |                |       |/    +--[R0]--+  |/    |
  |                |             |        |        |
  |                |             |    /|  |        |
  |                |             |   /-+--+--[R0]--+
  |                +--[R4]-------+--<  |
  |                            V2^   \++-0
  |                                   \|

  It happens to be what most of the filters in the sc01a look like.

  You need to determine the transfer function H(s) of the circuit, which is
  defined as the ratio Vo/Vi.  To do that, you use some properties:

  - The intensity through an element is equal to the voltage
    difference through the element divided by the impedance

  - The impedance of a resistance is equal to its resistance

  - The impedance of a capacitor is 1/(s*C) where C is its capacitance

  - The impedance of elements in series is the sum of their impedances

  - The impedance of elements in parallel is the inverse of the sum of
    their inverses

  - The sum of all intensities flowing into a node is 0 (there's no
    charge accumulation in a wire)

  - An operational amplifier in looped mode is an interesting beast:
    the intensity at its two inputs is always 0, and the voltage is
    forced identical between the inputs.  In our case, since the '+'
    inputs are all tied to ground, that means that the '-' inputs are at
    voltage 0, intensity 0.

  From here we can build some equations.  Noting:
  X1 = 1/(1/R1 + s*C1)
  X2 = 1/(1/R2 + s*C2)
  X3 = 1/(s*C3)

  Then computing the intensity flow at each '-' input we have:
  Vi/X1 + V2/R4 + V1/X2 = 0
  V2/R0 + Vo/R0 = 0
  V1/Rx + Vo/X3 = 0

  Wrangling the equations, one eventually gets:
  |                            1 + s * C1*R1
  | Vo/Vi = H(s) = (R4/R1) * -------------------------------------------
  |                            1 + s * C3*Rx*R4/R2 + s^2 * C2*C3*Rx*R4

  To check the mathematics between the 's' stuff, check "Laplace
  transform".  In short, it's a nice way of manipulating derivatives
  and integrals without having to manipulate derivatives and
  integrals.

  With that transfer function, we first can compute what happens to
  every frequency in the input signal.  You just compute H(2i*pi*f)
  where f is the frequency, which will give you a complex number
  representing the amplitude and phase effect.  To get the usual dB
  curves, compute 20*log10(abs(v))).

  Now, once you have an analog transfer function, you can build a
  digital filter from it using what is called the bilinear transform.

  In our case, we have an analog filter with the transfer function:
  |                 1 + k[0]*s
  |        H(s) = -------------------------
  |                 1 + k[1]*s + k[2]*s^2

  We can always reintroduce the global multiplier later, and it's 1 in
  most of our cases anyway.

  The we pose:
  |                    z-1
  |        s(z) = zc * ---
  |                    z+1

  where zc = 2*pi*fr/tan(pi*fr/fs)
  with fs = sampling frequency
  and fr = most interesting frequency

  Then we rewrite H in function of negative integer powers of z.

  Noting m0 = zc*k[0], m1 = zc*k[1], m2=zc*zc*k[2],

  a little equation wrangling then gives:

  |                 (1+m0)    + (3+m0)   *z^-1 + (3-m0)   *z^-2 +    (1-m0)*z^-3
  |        H(z) = ----------------------------------------------------------------
  |                 (1+m1+m2) + (3+m1-m2)*z^-1 + (3-m1-m2)*z^-2 + (1-m1+m2)*z^-3

  That beast in the digital transfer function, of which you can
  extract response curves by posing z = exp(2*i*pi*f/fs).

  Note that the bilinear transform is an approximation, and H(z(f)) =
  H(s(f)) only at frequency fr.  And the shape of the filter will be
  better respected around fr.  If you look at the curves of the
  filters we're interested in, the frequency:
  fr = sqrt(abs(k[0]*k[1]-k[2]))/(2*pi*k[2])

  which is a (good) approximation of the filter peak position is a
  good choice.

  Note that terminology wise, the "standard" bilinear transform is
  with fr = fs/2, and using a different fr is called "pre-warping".

  So now we have a digital transfer function of the generic form:

  |                 a[0] + a[1]*z^-1 + a[2]*z^-2 + a[3]*z^-3
  |        H(z) = --------------------------------------------
  |                 b[0] + b[1]*z^-1 + b[2]*z^-2 + b[3]*z^-3

  The magic then is that the powers of z represent time in samples.
  Noting x the input stream and y the output stream, you have:
  H(z) = y(z)/x(z)

  or in other words:
  y*b[0]*z^0 + y*b[1]*z^-1 + y*b[2]*z^-2 + y*b[3]*z^-3 = x*a[0]*z^0 + x*a[1]*z^-1 + x*a[2]*z^-2 + x*a[3]*z^-3

  i.e.

  y*z^0 = (x*a[0]*z^0 + x*a[1]*z^-1 + x*a[2]*z^-2 + x*a[3]*z^-3 - y*b[1]*z^-1 - y*b[2]*z^-2 - y*b[3]*z^-3) / b[0]

  and powers of z being time in samples,

  y[0] = (x[0]*a[0] + x[-1]*a[1] + x[-2]*a[2] + x[-3]*a[3] - y[-1]*b[1] - y[-2]*b[2] - y[-3]*b[3]) / b[0]

  So you have a filter you can apply.  Note that this is why you want
  negative powers of z.  Positive powers would mean looking into the
  future (which is possible in some cases, in particular with x, and
  has some very interesting properties, but is not very useful in
  analog circuit simulation).

  Note that if you have multiple inputs, all this stuff is linear.
  Or, in other words, you just have to split it in multiple circuits
  with only one input connected each time and sum the results.  It
  will be correct.

  Also, since we're in practice in a dynamic system, for an amplifying
  filter (i.e. where things like r4/r1 is not 1), it's better to
  proceed in two steps:

  - amplify the input by the current value of the coefficient, and
    historize it
  - apply the now non-amplifying filter to the historized amplified
    input

  That way reduces the probability of the output bouncing all over the
  place.

  Except, we're not done yet.  Doing resistors precisely in an IC is
  very hard and/or expensive (you may have heard of "laser cut
  resistors" in DACs of the time).  Doing capacitors is easier, and
  their value is proportional to their surface.  So there are no
  resistors on the sc01 die (which is a lie, there are three, but not
  in the filter path.  They are used to scale the voltage in the pitch
  wave and to generate +5V from the +9V), but a magic thing called a
  switched capacitor.  Lookup patent 4,433,210 for details.  Using
  high frequency switching a capacitor can be turned into a resistor
  of value 1/(C*f) where f is the switching frequency (20Khz,
  main/36).  And the circuit is such that the absolute value of the
  capacitors is irrelevant, only their ratio is useful, which factors
  out the intrinsic capacity-per-surface-area of the IC which may be
  hard to keep stable from one die to another.  As a result all the
  capacitor values we use are actually surfaces in square micrometers.

  For the curious, it looks like the actual capacitance was around 25
  femtofarad per square micrometer.

*/

inline void Sc01a::build_standard_filter(double *a, double *b,
											   double c1t, // Unswitched cap, input, top
											   double c1b, // Switched cap, input, bottom
											   double c2t, // Unswitched cap, over first amp-op, top
											   double c2b, // Switched cap, over first amp-op, bottom
											   double c3,  // Cap between the two op-amps
											   double c4)  // Cap over second op-amp
{
	constexpr double PI = 3.14159265358979323846;

	// First compute the three coefficients of H(s).  One can note
	// that there is as many capacitor values on both sides of the
	// division, which confirms that the capacity-per-surface-area
	// is not needed.
	double k0 = c1t / (m_cclock * c1b);
	double k1 = c4 * c2t / (m_cclock * c1b * c3);
	double k2 = c4 * c2b / (m_cclock * m_cclock * c1b * c3);

	// Estimate the filter cutoff frequency
	double fpeak = sqrt(fabs(k0*k1 - k2))/(2*PI*k2);

	// Turn that into a warp multiplier
	double zc = 2*PI*fpeak/tan(PI*fpeak / m_sclock);

	// Finally compute the result of the z-transform
	double m0 = zc*k0;
	double m1 = zc*k1;
	double m2 = zc*zc*k2;

	a[0] = 1+m0;
	a[1] = 3+m0;
	a[2] = 3-m0;
	a[3] = 1-m0;
	b[0] = 1+m1+m2;
	b[1] = 3+m1-m2;
	b[2] = 3-m1-m2;
	b[3] = 1-m1+m2;
}

/*
  Second filter type used once at the end, much simpler:

  |           +--[R1]--+
  |           |        |
  |           +--|C1|--+
  |           |        |
  |  Vi       |  |\    |
  |  ---[R0]--+--+-\   |
  |              |  >--+------ Vo
  |            0-++/
  |              |/


  Vi/R0 = Vo / (1/(1/R1 + s.C1)) = Vo (1/R1 + s.C1)
  H(s) = Vo/Vi = (R1/R0) * (1 / (1 + s.R1.C1))
*/

inline void Sc01a::build_lowpass_filter(double *a, double *b,
											  double c1t, // Unswitched cap, over amp-op, top
											  double c1b) // Switched cap, over amp-op, bottom
{
	constexpr double PI = 3.14159265358979323846;

	// The caps values puts the cutoff at around 150Hz, put that's no good.
	// Recordings shows we want it around 4K, so fuzz it.

	// Compute the only coefficient we care about
	double k = c1b / (m_cclock * c1t) * (150.0/4000.0);

	// Compute the filter cutoff frequency
	double fpeak = 1/(2*PI*k);

	// Turn that into a warp multiplier
	double zc = 2*PI*fpeak/tan(PI*fpeak / m_sclock);

	// Finally compute the result of the z-transform
	double m = zc*k;

	a[0] = 1;
	b[0] = 1+m;
	b[1] = 1-m;
}

/*
  Used to shape the white noise

         +-------------------------------------------------------------------+
         |                                                                   |
         +--|C1|--+---------|C3|----------+--|C4|--+                         |
         |        |      +        +       |        |                         |
   Vi    |  |\    |     (1)      (1)      |        |       +        +        |
   -|R0|-+--+-\   |      |        |       |  |\    |      (1)      (1)       |
            |  >--+--(2)-+--|C2|--+---(2)-+--+-\   |       |        |        |
          0-++/          |                   |  >--+--(2)--+--|C5|--+---(2)--+
            |/          Vo                 0-++/
                                             |/
   Equivalent:

         +------------------|R5|-------------------+
         |                                         |
         +--|C1|--+---------|C3|----------+--|C4|--+
         |        |                       |        |
   Vi    |  |\    |                       |        |
   -|R0|-+--+-\   |                       |  |\    |
            |  >--+---------|R2|----------+--+-\   |
          0-++/   |                          |  >--+
            |/   Vo                        0-++/
                                             |/

  We assume r0 = r2
*/

inline void Sc01a::build_noise_shaper_filter(double *a, double *b,
												   double c1,  // Cap over first amp-op
												   double c2t, // Unswitched cap between amp-ops, input, top
												   double c2b, // Switched cap between amp-ops, input, bottom
												   double c3,  // Cap over second amp-op
												   double c4)  // Switched cap after second amp-op
{
	constexpr double PI = 3.14159265358979323846;

	// H(s) = k0*s / (k1 + kd*s + k2*s^2): the equivalent circuit above, with
	// R = 1/(cclock*C) for a switched C and every term times cclock*c2t*c2b.
	// AMONT FAUX: [D] MAME votrax.cpp puts k1 on s and 1 in its place, so its
	// noise goes through flat, 89 dB down, and 1e4 made up for the loss. [B] US
	// 4,433,210: "a high pass noise shaping filter before injection into the
	// vocal tract". Peak at 2858 Hz, -8.3 dB. Pinned by `mockingboard_smoke`.
	double k0 = c2t*c3*c2b/c4;
	double k1 = c2t*(m_cclock * c2b);
	double kd = c2t*c2t;
	double k2 = c1*c2t*c3/(m_cclock * c4);

	// The peak, where the warp of the z-transform is taken
	double fpeak = sqrt(k1/k2)/(2*PI);

	// Turn that into a warp multiplier
	double zc = 2*PI*fpeak/tan(PI*fpeak / m_sclock);

	// Finally compute the result of the z-transform
	double m0 = zc*k0;
	double m1 = zc*kd;
	double m2 = zc*zc*k2;

	a[0] = m0;
	a[1] = 0;
	a[2] = -m0;
	b[0] = k1+m1+m2;
	b[1] = 2*k1-2*m2;
	b[2] = k1-m1+m2;
}

/*
  Noise injection in f2

  |                     +--[R2]--+        +--[R1]-------- Vi
  |                     |        |        |
  |                     +--|C2|--+<V1     +--|C3|--+
  |                     |        |        |        |
  |                     |  |\    |        |  |\    |
  |                +----+--+-\   |        +--+-\   |
  |                |       |  >--+--[Rx]--+  |  >--+----- Vo
  |                |     0-++/             0-++/   |
  |                |       |/    +--[R0]--+  |/    |
  |                |             |        |        |
  |                |             |    /|  |        |
  |                |             |   /-+--+--[R0]--+
  |                +--[R4]-------+--<  |
  |                            V2^   \++-0
  |                                   \|

  We drop r0/r1 out of the equation (it factorizes), and we rescale so
  that H(infinity)=1.
*/

inline void Sc01a::build_injection_filter(double *a, double *b,
												double c1b, // Switched cap, input, bottom
												double c2t, // Unswitched cap, over first amp-op, top
												double c2b, // Switched cap, over first amp-op, bottom
												double c3,  // Cap between the two op-amps
												double /*c4*/)  // Cap over second op-amp
{
	// First compute the three coefficients of H(s) = (k0 + k2*s)/(k1 + k2*s)
	double k0 = m_cclock * c2t;
	double k1 = m_cclock * (c1b * c3 / c2t + c2t);
	double k2 = c2b;

	// Don't pre-warp
	double zc = 2*m_sclock;

	// Finally compute the result of the z-transform
	double m = zc*k2;

	a[0] = k0 + m;
	a[1] = k0 - m;
	b[0] = k1 + m;
	b[1] = k1 - m;
}

} // namespace pom2
