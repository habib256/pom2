#!/usr/bin/env python3
# midi2ym.py — turn a piano piece in a Standard MIDI File into a YM tune for
# POM2's AY Keyboard (Tools ▸ Sound ▸ AY Keyboard, docs/dev/audio-aykeys.md § AY Keyboard window).
#
# Usage:
#   tools/midi2ym.py piece.mid                      → piece.ym beside it
#   tools/midi2ym.py piece.mid -o out.ym --clock mockingboard-pal
#   tools/midi2ym.py --info out.ym                  → what the file holds
#   tools/midi2ym.py --self-test                    → the ctest `midi2ym`
#
# Standard library only. The MIDI file is untrusted input: every read is
# bounds-checked and a malformed file stops with one line naming the fault.
#
# ── What it writes, and why that format ─────────────────────────────────
# YM5! — "LeOnArD!", the big-endian header, no digidrums, three
# NUL-terminated strings, 16 registers a frame INTERLEAVED (attribute bit
# 0), "End!" — UNCOMPRESSED. That is exactly the shape POM2's own capture
# writes (src/AyMusicExport.cpp `encodeYm5`), and src/aykeys/
# AyRegisterStream.cpp `readYm` reads YM5!/YM6! raw or after AyTuneLoader
# unpacked an LHA wrapper, so no packing is needed. YM6 would add nothing:
# the reader treats the two alike and this tool uses none of the YM6
# special effects. [B] The format's definition: ST-Sound (Leonard / Arnaud
# Carré, MIT), github.com/arnaud-carre/StSound @ a27c2933 Ymload.cpp, and
# Leonard's YM6 table, leonard.oxg.free.fr/ymformat.html — the header's
# clock at offset 22 and rate at 26 are honoured by the loader, which then
# RESCALES the periods from that clock to the target the window plays on.
#
# A YM drives ONE chip, so a piece plays on three tone channels at most
# (`--voices`); the AY Keyboard's second tune chip is reached only by a VGM.
#
# ── The clock ────────────────────────────────────────────────────────────
# [B] GI AY-3-8910 data sheet: f = clock / (16 × TP), TP the 12-bit tone
# period (R0-R5). The periods are computed for `--clock`, and the header
# says which: the loader passes them byte for byte when its target is that
# clock, and rescales them (rounding a second time) otherwise.
#   atari            2 000 000 Hz — [B] Leonard's YM6 table ("2000000 for
#                    ATARI-ST version"); ST-Sound Ym2149Ex.h `ATARI_CLOCK`.
#                    The YM convention, hence the default.
#   spectrum         1 773 400 Hz — [B] the same table ("1773400 for
#                    ZX-SPECTRUM").
#   cpc              1 000 000 Hz — [B] YMFORMAT.TXT's YM5 table ("1000000
#                    for AMSTRAD CPC"), as Ay_Emul's help quotes it.
#   mockingboard     1 022 727 Hz — the Apple II bus clock, NTSC
#   (or -ntsc)       (14.31818 MHz / 14), which clocks a Mockingboard's AYs;
#                    graded in src/CpuClock.h.
#   mockingboard-pal 1 015 625 Hz — the PAL Apple II bus clock (15 625 × 65),
#                    graded in src/CpuClock.h; POM2's default profile is PAL,
#                    so the AY Keyboard's Mockingboard target is this one
#                    there, and a file written for it plays unrescaled.
#   or any number of hertz.
#
# ── The piano ────────────────────────────────────────────────────────────
# Each note is a tone channel whose 4-bit volume is set every frame: the
# peak on the frame the key is struck (velocity → level), then an
# exponential decay — a fast "prompt" decay for the first 0.15 s, a slower
# one after, faster for high strings than low ones — and a damper release
# when the key AND the sustain pedal (CC64) are both up. A decay that is
# exponential in amplitude is linear in dB, so the model is written in dB
# and turned into a level through the AY's own logarithmic DAC table:
#   [A] Matthew Westcott's measurement of an AY-3-8912 in a ZX Spectrum 128
#   (comp.sys.sinclair, Dec 2001), the table POM2's synth plays through
#   (src/AyPsgSynth.h `kVolumeTable`) — level 1 is -39.6 dB, level 15 the
#   peak.
#   [F] The decay rates, the release, the velocity range: tuned by ear to
#   sound like a piano through three square waves, NOT measured on a piano.
#   Settled by: nothing in particular — they are taste; `--decay` and
#   `--release-ms` change them.
#
# ── Too many notes for three channels ────────────────────────────────────
# Each frame, the notes still sounding compete for the voices: the HIGHEST
# note held (melody) and the LOWEST (bass) first, then the others by
# loudness, a fresh attack first, a note that already has a voice keeps it
# when it can, and a note doubling a chosen one's pitch class (an octave)
# yields to one that adds a new pitch. A note that never gets a voice is
# DROPPED; one that loses its voice while held is CUT; neither comes back.
# Both are counted and printed. `--arpeggio` instead rotates the held inner
# notes through the inner voice(s), one step every `--arp-frames` frames.
# Channel 10 (General MIDI percussion) is skipped; pitch bend, program
# changes and the other controllers are ignored. Leading silence is cut,
# and the velocities are lifted so the loudest note reaches level 15 (a
# LilyPond "pp" piece would otherwise play at level 10; `--no-normalize`).

import argparse
import bisect
import math
import os
import re
import struct
import sys

# ─── Clocks ───────────────────────────────────────────────────────────────

CLOCKS = {
    "atari": 2000000,
    "spectrum": 1773400,
    "cpc": 1000000,
    "mockingboard": 1022727,
    "mockingboard-ntsc": 1022727,
    "mockingboard-pal": 1015625,
}

# [A] AY-3-8912 DAC, Westcott 2001, as src/AyPsgSynth.h holds it (0..1).
VOLUME_TABLE = (0.0, 0.0105, 0.0154, 0.0216, 0.0314, 0.0461, 0.0635, 0.1061,
                0.1319, 0.2164, 0.2974, 0.3909, 0.5128, 0.6371, 0.8186, 1.0)
VOLUME_DB = [None] + [20.0 * math.log10(v) for v in VOLUME_TABLE[1:]]

MAX_PERIOD = 4095          # [B] AY-3-8910 data sheet: 12-bit tone period
MIXER_TONES_ONLY = 0x38    # R7: tone A/B/C on (bits 0-2 = 0), noise off (bits 3-5 = 1)
R13_NOT_WRITTEN = 0xFF     # YM5/YM6: "R13 = $FF means not written this frame"
DRUM_CHANNEL = 9           # General MIDI channel 10

# [F] The piano model (see the header): tuned by ear.
VELOCITY_RANGE_DB = 18.0   # velocity 1 → -18 dB, 127 → the peak
PROMPT_SECONDS = 0.15      # the fast first decay lasts this long ...
PROMPT_FACTOR = 4.0        # ... at this many times the slow rate
AUDIBLE_DB = -24.0         # a held note quieter than this no longer anchors melody / bass

MAX_SECONDS = 3 * 3600     # refuse a conversion longer than this
GENERIC_TRACK_NAME = re.compile(r"^\s*(control track|track\s*\d*|untitled|sequence\s*\d*)?\s*$", re.I)


class ConvertError(ValueError):
    pass


def slow_decay_db_per_s(pitch, scale):
    """Aftersound decay, dB/s: 3 at A0 rising tenfold to 30 at C8."""
    return 3.0 * (10.0 ** ((pitch - 21) / 87.0)) * scale


def level_for_db(db):
    """The AY volume level (0-15) nearest `db` on the DAC's own curve."""
    if db is None or db < VOLUME_DB[1] - 1.5:
        return 0
    best, err = 1, abs(db - VOLUME_DB[1])
    for lv in range(2, 16):
        e = abs(db - VOLUME_DB[lv])
        if e < err:
            best, err = lv, e
    return best


def tone_period(clock, midi_note):
    """[B] AY-3-8910 data sheet: f = clock / (16 × TP); equal temperament, A4 = 440 Hz."""
    f = 440.0 * (2.0 ** ((midi_note - 69) / 12.0))
    return int(math.floor(clock / (16.0 * f) + 0.5))


# ─── MIDI reading ─────────────────────────────────────────────────────────

class Note(object):
    __slots__ = ("pitch", "vel", "on", "off", "ch",
                 "p", "period", "on_f", "rel_f", "peak_db", "slow", "db", "level",
                 "voice", "sounded", "dead", "arp")

    def __init__(self, pitch, vel, on, ch):
        self.pitch, self.vel, self.on, self.off, self.ch = pitch, vel, on, None, ch
        self.voice = None
        self.sounded = False
        self.dead = False
        self.arp = False


def _vlq(data, pos, end):
    value = 0
    for _ in range(4):
        if pos >= end:
            raise ConvertError("truncated MIDI: a variable-length number runs off the track")
        b = data[pos]
        pos += 1
        value = (value << 7) | (b & 0x7F)
        if not b & 0x80:
            return value, pos
    raise ConvertError("corrupt MIDI: a variable-length number longer than 4 bytes")


def _unwrap_rmid(data):
    """A RIFF RMID file carries the SMF in its 'data' chunk."""
    if len(data) >= 12 and data[:4] == b"RIFF" and data[8:12] == b"RMID":
        pos = 12
        while pos + 8 <= len(data):
            cid, size = data[pos:pos + 4], struct.unpack_from("<I", data, pos + 4)[0]
            if cid == b"data":
                return data[pos + 8:pos + 8 + size]
            pos += 8 + size + (size & 1)
        raise ConvertError("RIFF RMID without a 'data' chunk")
    return data


def parse_midi(data):
    """Bytes → (notes, info). Notes carry seconds; info has names and counts."""
    data = _unwrap_rmid(bytes(data))
    if len(data) < 14 or data[:4] != b"MThd":
        raise ConvertError("not a Standard MIDI File (no MThd)")
    hlen = struct.unpack_from(">I", data, 4)[0]
    if hlen < 6 or 8 + hlen > len(data):
        raise ConvertError("corrupt MIDI header")
    fmt, ntracks, division = struct.unpack_from(">HHH", data, 8)
    if fmt not in (0, 1):
        raise ConvertError("MIDI format %d: only formats 0 and 1 are converted" % fmt)
    if division == 0:
        raise ConvertError("corrupt MIDI header: division 0")

    tracks = []
    pos = 8 + hlen
    while pos + 8 <= len(data) and len(tracks) < ntracks:
        cid = data[pos:pos + 4]
        size = struct.unpack_from(">I", data, pos + 4)[0]
        start, end = pos + 8, pos + 8 + size
        if end > len(data):
            if cid != b"MTrk":
                break
            end = len(data)            # a truncated last track: read what is there
        if cid == b"MTrk":
            tracks.append((start, end))
        pos = end
    if not tracks:
        raise ConvertError("the MIDI file holds no track")

    events = []        # (tick, order, seq, kind, a, b, c)
    tempos = []        # (tick, seq, usec per quarter)
    names = {"title": "", "copyright": ""}
    seq = 0
    for ti, (pos, end) in enumerate(tracks):
        tick = 0
        running = None
        while pos < end:
            delta, pos = _vlq(data, pos, end)
            tick += delta
            if pos >= end:
                raise ConvertError("truncated MIDI: an event with no status")
            status = data[pos]
            if status >= 0x80:
                pos += 1
            else:
                if running is None:
                    raise ConvertError("corrupt MIDI: running status with no status before it")
                status = running
            if status == 0xFF:
                running = None
                if pos >= end:
                    raise ConvertError("truncated MIDI meta event")
                mtype = data[pos]
                length, pos = _vlq(data, pos + 1, end)
                if pos + length > end:
                    raise ConvertError("truncated MIDI meta event")
                body = data[pos:pos + length]
                pos += length
                if mtype == 0x2F:
                    break
                if mtype == 0x51 and length == 3:
                    tempos.append((tick, seq, (body[0] << 16) | (body[1] << 8) | body[2]))
                    seq += 1
                elif mtype == 0x03 and ti == 0 and not names["title"]:
                    names["title"] = body.decode("latin-1").strip()
                elif mtype == 0x02 and not names["copyright"]:
                    names["copyright"] = body.decode("latin-1").strip()
                continue
            if status in (0xF0, 0xF7):
                running = None
                length, pos = _vlq(data, pos, end)
                if pos + length > end:
                    raise ConvertError("truncated MIDI system-exclusive event")
                pos += length
                continue
            if status >= 0xF0:
                raise ConvertError("corrupt MIDI: status $%02X inside a track" % status)
            running = status
            kind, ch = status & 0xF0, status & 0x0F
            nbytes = 1 if kind in (0xC0, 0xD0) else 2
            if pos + nbytes > end:
                raise ConvertError("truncated MIDI channel event")
            a = data[pos] & 0x7F
            b = data[pos + 1] & 0x7F if nbytes == 2 else 0
            pos += nbytes
            if kind == 0x90 and b > 0:
                events.append((tick, 2, seq, "on", ch, a, b))
            elif kind == 0x80 or kind == 0x90:
                events.append((tick, 0, seq, "off", ch, a, 0))
            elif kind == 0xB0:
                events.append((tick, 1, seq, "cc", ch, a, b))
            seq += 1

    # Ticks → seconds through the tempo map (or the SMPTE time base).
    if division & 0x8000:
        fps = -struct.unpack(">b", bytes([division >> 8]))[0]
        fps = 29.97 if fps == 29 else float(fps)
        per_frame = division & 0xFF
        if fps <= 0 or per_frame == 0:
            raise ConvertError("corrupt MIDI header: SMPTE division")
        def seconds(t):
            return t / (fps * per_frame)
    else:
        tpq = float(division)
        tempos.sort()
        segs = [(0, 0.0, 500000)]       # [B] SMF 1.0: 120 BPM until a Set Tempo says otherwise
        for t, _, usec in tempos:
            if usec == 0:
                continue
            t0, s0, u0 = segs[-1]
            s = s0 + (t - t0) * u0 / (tpq * 1e6)
            if t == t0:
                segs[-1] = (t0, s0, usec)
            else:
                segs.append((t, s, usec))
        ticks = [s[0] for s in segs]

        def seconds(t):
            i = bisect.bisect_right(ticks, t) - 1
            t0, s0, u0 = segs[i]
            return s0 + (t - t0) * u0 / (tpq * 1e6)

    events.sort()
    notes = []
    open_notes = {}          # (ch, pitch) → [Note, ...] in order struck
    pedal = [False] * 16
    sustained = [[] for _ in range(16)]
    drums = 0
    end_s = 0.0
    for tick, _, _, kind, ch, a, b in events:
        now = seconds(tick)
        end_s = max(end_s, now)
        if kind == "on":
            if ch == DRUM_CHANNEL:
                drums += 1
                continue
            n = Note(a, b, now, ch)
            notes.append(n)
            open_notes.setdefault((ch, a), []).append(n)
        elif kind == "off":
            stack = open_notes.get((ch, a))
            if stack:
                n = stack.pop(0)
                if pedal[ch]:
                    sustained[ch].append(n)
                else:
                    n.off = now
        elif kind == "cc":
            if a == 64:                      # sustain (damper) pedal
                down = b >= 64
                if pedal[ch] and not down:
                    for n in sustained[ch]:
                        n.off = now
                    sustained[ch] = []
                pedal[ch] = down
            elif a in (120, 123):            # all sound off / all notes off
                for (c, _), stack in open_notes.items():
                    if c == ch:
                        for n in stack:
                            n.off = now
                        del stack[:]
                if a == 120:
                    for n in sustained[ch]:
                        n.off = now
                    sustained[ch] = []
    for n in notes:
        if n.off is None:
            n.off = end_s
        n.off = max(n.off, n.on)
    notes.sort(key=lambda n: (n.on, n.pitch))
    info = {"title": names["title"], "copyright": names["copyright"], "drums": drums,
            "format": fmt, "tracks": len(tracks)}
    return notes, info


# ─── Rendering ────────────────────────────────────────────────────────────

def render(notes, clock, rate=50, voices=3, transpose=0, decay=1.0, release_ms=300.0,
           arpeggio=False, arp_frames=1, trim=True, normalize=True):
    """Notes → (frames, stats); a frame is a list of 16 register values."""
    if not 1 <= voices <= 3:
        raise ConvertError("--voices must be 1, 2 or 3 (a YM drives one AY)")
    stats = {"notes": len(notes), "dropped": 0, "cut": 0, "retriggered": 0,
             "folded": 0, "max_wanted": 0}
    if not notes:
        raise ConvertError("the MIDI file holds no note to play")
    t0 = notes[0].on if trim else 0.0
    release_db_s = 40.0 / max(release_ms / 1000.0, 0.001)   # 40 dB in release_ms
    for n in notes:
        p = n.pitch + transpose
        period = tone_period(clock, p)
        while period > MAX_PERIOD:           # below the chip's range: up an octave
            p += 12
            period = tone_period(clock, p)
            stats["folded"] += 1
        n.p, n.period = p, max(1, period)
        n.on_f = int(math.floor((n.on - t0) * rate + 0.5))
        n.rel_f = max(n.on_f + 1, int(math.floor((n.off - t0) * rate + 0.5)))
        n.peak_db = -VELOCITY_RANGE_DB * (1.0 - n.vel / 127.0)
        n.slow = slow_decay_db_per_s(p, decay)
    if normalize:                            # the loudest note of the piece at level 15
        lift = -max(n.peak_db for n in notes)
        for n in notes:
            n.peak_db += lift
    if (notes[-1].on - t0) > MAX_SECONDS:
        raise ConvertError("longer than %d s: refused" % MAX_SECONDS)

    def note_db(n, f):
        dt = (f - n.on_f) / float(rate)
        d = n.peak_db - PROMPT_FACTOR * n.slow * min(dt, PROMPT_SECONDS) \
            - n.slow * max(0.0, dt - PROMPT_SECONDS)
        if f >= n.rel_f:
            d -= release_db_s * (f - n.rel_f) / float(rate)
        return d

    frames = []
    alive = []
    voice_note = [None] * voices
    voice_period = [0] * voices
    voice_pitch = [None] * voices
    idx = 0
    f = 0
    max_frames = int(MAX_SECONDS * rate) + 1
    while True:
        # Onsets. A string struck again silences its previous note.
        while idx < len(notes) and notes[idx].on_f <= f:
            n = notes[idx]
            idx += 1
            for m in alive:
                if m.p == n.p and not m.dead:
                    m.dead = True
                    stats["retriggered"] += 1
                    if m.voice is not None:
                        voice_note[m.voice] = None
                        m.voice = None
            alive = [m for m in alive if not m.dead]
            alive.append(n)
        # Levels; a note that faded to 0 is over.
        for n in alive:
            n.db = note_db(n, f)
            n.level = level_for_db(n.db)
        for n in alive:
            if n.level == 0:
                n.dead = True
                if n.voice is not None:
                    voice_note[n.voice] = None
                    n.voice = None
                if not n.sounded:
                    stats["dropped"] += 1
        alive = [n for n in alive if not n.dead]
        if not alive and idx >= len(notes):
            frames.append(_frame(voice_period, [0] * voices))      # end on silence
            break
        stats["max_wanted"] = max(stats["max_wanted"], len(alive))

        # Choose who sounds.
        chosen = []
        held = [n for n in alive if f < n.rel_f]
        anchor = [n for n in held if n.db > AUDIBLE_DB] or held or alive
        if alive:
            mel = max(anchor, key=lambda n: (n.p, n.on_f))
            chosen.append(mel)
            if voices >= 2:
                bass = min(anchor, key=lambda n: (n.p, -n.on_f))
                if bass is not mel:
                    chosen.append(bass)
        rest = [n for n in alive if n not in chosen]
        room = voices - len(chosen)
        inner_held = sorted((n for n in rest if f < n.rel_f), key=lambda n: n.p)
        rotate = arpeggio and room > 0 and len(inner_held) > room
        if rotate:
            step = f // max(1, arp_frames)
            for i in range(room):
                chosen.append(inner_held[(step + i) % len(inner_held)])
            for n in inner_held:
                n.arp = True
        else:
            while room > 0 and rest:
                pcs = set(c.p % 12 for c in chosen)
                def score(n):
                    s = 10.0 ** (n.db / 20.0)
                    if f - n.on_f < 2:
                        s += 0.6
                    if n.voice is not None:
                        s += 0.2
                    if f < n.rel_f:
                        s += 0.3
                    if n.p % 12 in pcs:
                        s -= 0.5
                    return (s, n.on_f, n.p)
                best = max(rest, key=score)
                chosen.append(best)
                rest.remove(best)
                room -= 1
        # The rest: rotated arpeggio notes wait; any other note is gone.
        for n in alive:
            if n in chosen:
                continue
            if rotate and n.arp and f < n.rel_f:
                if n.voice is not None:
                    voice_note[n.voice] = None
                    n.voice = None
                continue
            n.dead = True
            if n.voice is not None:
                voice_note[n.voice] = None
                n.voice = None
            if not n.sounded:
                stats["dropped"] += 1
            elif f < n.rel_f and not n.arp:
                stats["cut"] += 1
        alive = [n for n in alive if not n.dead]

        # Voices: a note keeps its voice; a new one prefers the voice that
        # last played its pitch (a re-struck string), then any free one.
        for v in range(voices):
            if voice_note[v] is not None and voice_note[v] not in chosen:
                voice_note[v].voice = None
                voice_note[v] = None
        for n in chosen:
            if n.voice is None:
                free = [v for v in range(voices) if voice_note[v] is None]
                free.sort(key=lambda v: (voice_pitch[v] != n.p, v))
                v = free[0]
                voice_note[v], n.voice = n, v
        levels = [0] * voices
        for v in range(voices):
            n = voice_note[v]
            if n is not None:
                voice_period[v] = n.period
                voice_pitch[v] = n.p
                levels[v] = n.level
                n.sounded = True
        frames.append(_frame(voice_period, levels))
        f += 1
        if f > max_frames:
            raise ConvertError("longer than %d s: refused" % MAX_SECONDS)
    return frames, stats


def _frame(periods, levels):
    regs = [0] * 16
    for v in range(len(periods)):
        regs[2 * v] = periods[v] & 0xFF
        regs[2 * v + 1] = (periods[v] >> 8) & 0x0F
        regs[8 + v] = levels[v] & 0x0F
    regs[7] = MIXER_TONES_ONLY
    regs[13] = R13_NOT_WRITTEN
    return regs


# ─── YM5 writing and reading ──────────────────────────────────────────────

def _ym_string(s):
    raw = (s or "").encode("latin-1", "replace").replace(b"\0", b" ")
    return raw + b"\0"


def write_ym5(frames, clock, rate, title="", author="", comment=""):
    """The shape src/AyMusicExport.cpp encodeYm5 writes: YM5!, interleaved, raw."""
    if not frames:
        raise ConvertError("no frame to write")
    if not 1 <= rate <= 0xFFFF or not 1 <= clock <= 0xFFFFFFFF:
        raise ConvertError("rate or clock out of the YM5 header's range")
    out = bytearray(b"YM5!LeOnArD!")
    out += struct.pack(">IIHIHIH", len(frames), 1, 0, int(clock), int(rate), 0, 0)
    out += _ym_string(title) + _ym_string(author) + _ym_string(comment)
    for r in range(16):
        out += bytes(fr[r] & 0xFF for fr in frames)
    out += b"End!"
    return bytes(out)


def read_ym(data):
    """A YM5!/YM6! (unpacked), by the rules of src/aykeys/AyRegisterStream.cpp readYm."""
    if len(data) < 4 or data[:4] not in (b"YM5!", b"YM6!"):
        raise ConvertError("not a YM5/YM6 file (LHA-packed files are not read here)")
    if len(data) < 34 or data[4:12] != b"LeOnArD!":
        raise ConvertError('not a valid YM5/YM6 (no "LeOnArD!")')
    frames, attrib, drums, clock, rate, loop, extra = struct.unpack_from(">IIHIHIH", data, 12)
    off = 34 + extra
    for _ in range(drums):
        if off + 4 > len(data):
            raise ConvertError("truncated YM: digidrum table")
        off += 4 + struct.unpack_from(">I", data, off)[0]
        if off > len(data):
            raise ConvertError("truncated YM: digidrum data")
    strings = []
    for _ in range(3):
        z = data.find(b"\0", off)
        if z < 0:
            raise ConvertError("truncated YM: song strings")
        strings.append(data[off:z].decode("latin-1"))
        off = z + 1
    if clock == 0 or rate == 0:
        raise ConvertError("corrupt YM: clock or frame rate 0")
    if frames == 0:
        raise ConvertError("the YM holds no frame")
    if frames * 16 > len(data) - off:
        raise ConvertError("truncated YM: %d frames declared, %d present"
                           % (frames, (len(data) - off) // 16))
    inter = bool(attrib & 1)
    regs = []
    for f in range(frames):
        if inter:
            regs.append([data[off + r * frames + f] for r in range(16)])
        else:
            regs.append(list(data[off + f * 16:off + f * 16 + 16]))
    return {"format": data[:4].decode(), "frames": frames, "interleaved": inter,
            "clock": clock, "rate": rate, "loop": loop, "title": strings[0],
            "author": strings[1], "comment": strings[2], "regs": regs}


# ─── Command line ─────────────────────────────────────────────────────────

def parse_clock(text):
    key = text.strip().lower()
    if key in CLOCKS:
        return CLOCKS[key]
    try:
        hz = int(float(key))
    except ValueError:
        raise argparse.ArgumentTypeError(
            "unknown clock %r (one of %s, or hertz)" % (text, ", ".join(sorted(CLOCKS))))
    if not 100000 <= hz <= 10000000:
        raise argparse.ArgumentTypeError("clock %d Hz is out of range" % hz)
    return hz


def convert(midi_bytes, args, source_name=""):
    notes, info = parse_midi(midi_bytes)
    frames, stats = render(notes, args.clock, rate=args.rate, voices=args.voices,
                           transpose=args.transpose, decay=args.decay,
                           release_ms=args.release_ms, arpeggio=args.arpeggio,
                           arp_frames=args.arp_frames, normalize=not args.no_normalize)
    name = info["title"]
    if GENERIC_TRACK_NAME.match(name):       # "control track", "Track 0": a sequencer's, not a title
        name = ""
    title = args.title if args.title is not None else (
        name or os.path.splitext(os.path.basename(source_name))[0])
    author = args.author if args.author is not None else info["copyright"]
    comment = "midi2ym from %s" % (os.path.basename(source_name) or "MIDI")
    ym = write_ym5(frames, args.clock, args.rate, title, author, comment)
    stats["drums"] = info["drums"]
    return ym, stats


def describe(ym):
    y = read_ym(ym)
    secs = y["frames"] / float(y["rate"])
    return ("%s, %d frames at %d Hz (%d:%05.2f), clock %d Hz, %s; title %r, author %r"
            % (y["format"], y["frames"], y["rate"], int(secs // 60), secs % 60, y["clock"],
               "interleaved" if y["interleaved"] else "not interleaved", y["title"], y["author"]))


def build_parser():
    ap = argparse.ArgumentParser(
        description="Convert a piano MIDI file to a YM5 tune for POM2's AY Keyboard.")
    ap.add_argument("midi", nargs="?", help="the Standard MIDI File (format 0 or 1)")
    ap.add_argument("-o", "--output", help="the YM to write (default: the MIDI's name, .ym)")
    ap.add_argument("--clock", type=parse_clock, default=CLOCKS["atari"],
                    help="AY clock the periods are computed for: atari (default, 2 MHz), "
                         "spectrum, cpc, mockingboard / mockingboard-ntsc, mockingboard-pal, "
                         "or hertz")
    ap.add_argument("--rate", type=int, default=50, help="frames per second (default 50; 60 for NTSC)")
    ap.add_argument("--transpose", type=int, default=0, help="semitones (default 0)")
    ap.add_argument("--voices", type=int, default=3, help="tone channels used, 1-3 (default 3)")
    ap.add_argument("--title", help="title string (default: the MIDI's track name, else the file name)")
    ap.add_argument("--author", help="author string (default: the MIDI's copyright text)")
    ap.add_argument("--decay", type=float, default=1.0,
                    help="decay speed factor (default 1.0; 0.5 rings twice as long)")
    ap.add_argument("--release-ms", type=float, default=300.0,
                    help="damper release, ms to fall 40 dB (default 300)")
    ap.add_argument("--no-normalize", action="store_true",
                    help="keep the velocities as written (default: the loudest note at full level)")
    ap.add_argument("--arpeggio", action="store_true",
                    help="rotate the held inner notes that do not fit instead of dropping them")
    ap.add_argument("--arp-frames", type=int, default=1, help="frames per arpeggio step (default 1)")
    ap.add_argument("--info", metavar="YM", help="describe an (unpacked) YM5/YM6 file and exit")
    ap.add_argument("--self-test", action="store_true", help="run the built-in checks and exit")
    return ap


def main(argv=None):
    ap = build_parser()
    args = ap.parse_args(argv)
    if args.self_test:
        return self_test()
    if args.info:
        try:
            with open(args.info, "rb") as fh:
                print(describe(fh.read()))
        except (ConvertError, OSError) as e:
            print("midi2ym: %s: %s" % (args.info, e), file=sys.stderr)
            return 1
        return 0
    if not args.midi:
        ap.error("a MIDI file is required")
    if not 1 <= args.rate <= 1000:
        ap.error("--rate must be 1-1000")
    if args.arp_frames < 1:
        ap.error("--arp-frames must be at least 1")
    if not (args.decay > 0 and args.release_ms > 0):
        ap.error("--decay and --release-ms must be positive")
    out = args.output or os.path.splitext(args.midi)[0] + ".ym"
    if os.path.abspath(out) == os.path.abspath(args.midi):
        ap.error("the output would overwrite the MIDI file")
    try:
        with open(args.midi, "rb") as fh:
            midi = fh.read()
        ym, stats = convert(midi, args, args.midi)
        read_ym(ym)                       # what the loader will check, checked first
        with open(out, "wb") as fh:
            fh.write(ym)
    except (ConvertError, OSError) as e:
        print("midi2ym: %s: %s" % (args.midi, e), file=sys.stderr)
        return 1
    print("%s: %s" % (out, describe(ym)))
    print("  %d notes, %d dropped (never sounded), %d cut while held, %d re-struck, "
          "%d folded up an octave, %d drum hits skipped; up to %d notes wanted at once"
          % (stats["notes"], stats["dropped"], stats["cut"], stats["retriggered"],
             stats["folded"], stats["drums"], stats["max_wanted"]))
    return 0


# ─── Self-test ────────────────────────────────────────────────────────────

def _smf(tracks, division=480, fmt=1):
    out = bytearray(b"MThd" + struct.pack(">IHHH", 6, fmt, len(tracks), division))
    for body in tracks:
        out += b"MTrk" + struct.pack(">I", len(body)) + body
    return bytes(out)


def _ev(delta, *data):
    v = [delta & 0x7F]
    delta >>= 7
    while delta:
        v.insert(0, 0x80 | (delta & 0x7F))
        delta >>= 7
    return bytes(v) + bytes(data)


def self_test():
    failures = []

    def check(cond, what):
        if not cond:
            failures.append(what)

    class A(object):
        clock, rate, voices, transpose = CLOCKS["atari"], 50, 3, 0
        decay, release_ms, arpeggio, arp_frames = 1.0, 300.0, False, 1
        title, author, no_normalize = None, None, False

    # 1. One A4, a quarter note at 120 BPM (0.5 s = 25 frames at 50 Hz),
    #    then held by the pedal for another second. Running status, a
    #    note-off spelled as velocity 0, a tempo track (format 1).
    tempo = _ev(0, 0xFF, 0x51, 3, 0x07, 0xA1, 0x20) + _ev(0, 0xFF, 0x03, 4) + b"Test" \
        + _ev(0, 0xFF, 0x2F, 0)
    t1 = _ev(0, 0x90, 69, 127) + _ev(480, 69, 0) + _ev(0, 0xFF, 0x2F, 0)
    ym, st = convert(_smf([tempo, t1]), A, "a4.mid")
    y = read_ym(ym)
    check(ym[:12] == b"YM5!LeOnArD!", "header signature")
    check(y["interleaved"] and y["clock"] == 2000000 and y["rate"] == 50, "header fields")
    check(y["title"] == "Test", "title from the track name")
    check(len(ym) == 34 + sum(len(s) + 1 for s in (y["title"], y["author"], y["comment"]))
          + 16 * y["frames"] + 4, "file size = header + strings + 16 x frames + End!")
    check(ym.endswith(b"End!"), "End! trailer")
    r0 = y["regs"][0]
    # [B] f = clock / (16 TP): 2 000 000 / (16 x 440) = 284.09 → 284 = $11C.
    check(r0[0] == 0x1C and r0[1] == 0x01, "A4 period 284 at 2 MHz, got %d" % (r0[0] | r0[1] << 8))
    check(r0[8] == 15 and r0[9] == 0 and r0[10] == 0, "velocity 127 → level 15 on channel A only")
    check(r0[7] == 0x38 and r0[13] == 0xFF, "mixer tones only, R13 not written")
    check(y["regs"][24][8] > 0, "still sounding while held")
    # Released at frame 25: 300 ms to fall 40 dB, so silent well before
    # frame 25 + 15 + a few; the last frame is silence.
    check(26 <= y["frames"] <= 42, "release length, %d frames" % y["frames"])
    check(y["regs"][-1][8:11] == [0, 0, 0], "ends on silence")
    vols = [fr[8] for fr in y["regs"]]
    check(all(vols[i] >= vols[i + 1] for i in range(len(vols) - 1)), "the decay never rises")

    # 2. The same note under the sustain pedal: still sounding after its
    #    key-off, until the pedal comes up a second later.
    t2 = _ev(0, 0xB0, 64, 127) + _ev(0, 0x90, 69, 127) + _ev(480, 0x80, 69, 64) \
        + _ev(960, 0xB0, 64, 0) + _ev(0, 0xFF, 0x2F, 0)
    y2 = read_ym(convert(_smf([tempo, t2]), A, "pedal.mid")[0])
    check(y2["regs"][60][8] > 0, "sustain pedal holds the note past its key-off")
    check(y2["frames"] > 75, "pedal release at 1.5 s, %d frames" % y2["frames"])

    # 3. Five notes struck at once (C3 E3 G3 C4 E4) on three voices: the
    #    top (E4) and the bottom (C3) kept, and G3 — the one pitch class the
    #    other two do not already sound. Two dropped.
    chord = b"".join(_ev(0, 0x90, p, 100) if i == 0 else _ev(0, p, 100)
                     for i, p in enumerate((48, 52, 55, 60, 64)))
    chord += _ev(960, 0x80, 48, 0) + b"".join(_ev(0, p, 0) for p in (52, 55, 60, 64)) \
        + _ev(0, 0xFF, 0x2F, 0)
    ym3, st3 = convert(_smf([chord], fmt=0), A, "chord.mid")
    y3 = read_ym(ym3)
    f0 = y3["regs"][0]
    got = sorted(f0[2 * v] | f0[2 * v + 1] << 8 for v in range(3))
    want = sorted(tone_period(2000000, p) for p in (48, 55, 64))
    check(got == want, "chord voicing %s, want %s" % (got, want))
    check(st3["dropped"] == 2 and st3["max_wanted"] == 5, "two dropped: %r" % (st3,))

    # 4. Mockingboard clock, 60 Hz: A4 = 1 022 727 / 7040 = 145.27 → 145.
    class B(A):
        clock, rate = CLOCKS["mockingboard"], 60
    y4 = read_ym(convert(_smf([tempo, t1]), B, "a4.mid")[0])
    check(y4["regs"][0][0] == 145 and y4["regs"][0][1] == 0, "A4 period 145 at 1.0227 MHz")
    check(y4["clock"] == 1022727 and y4["rate"] == 60, "Mockingboard header")

    # 5. A0 is below the chip's range at 2 MHz (4545 > 4095): up an octave.
    low = _ev(0, 0x90, 21, 90) + _ev(240, 21, 0) + _ev(0, 0xFF, 0x2F, 0)
    ym5, st5 = convert(_smf([low], fmt=0), A, "low.mid")
    p5 = read_ym(ym5)["regs"][0]
    check(st5["folded"] == 1 and (p5[0] | p5[1] << 8) == tone_period(2000000, 33), "A0 folded to A1")

    # 6. Arpeggio: the same chord keeps its inner notes cycling, none dropped.
    class C(A):
        arpeggio = True
    st6 = convert(_smf([chord], fmt=0), C, "chord.mid")[1]
    check(st6["dropped"] == 0, "arpeggio drops nothing: %r" % (st6,))

    # 7. Velocity: a lone mezzo-piano note is lifted to the full level,
    #    unless asked not to; a generic track name gives way to the file name.
    soft = _ev(0, 0xFF, 0x03, 13) + b"control track" + _ev(0, 0x90, 69, 64) + _ev(240, 69, 0) \
        + _ev(0, 0xFF, 0x2F, 0)
    y7 = read_ym(convert(_smf([soft], fmt=0), A, "soft.mid")[0])
    check(y7["regs"][0][8] == 15 and y7["title"] == "soft", "normalised level 15, title 'soft'")
    class D(A):
        no_normalize = True
    y7b = read_ym(convert(_smf([soft], fmt=0), D, "soft.mid")[0])
    check(0 < y7b["regs"][0][8] < 15, "velocity 64 below the peak when not normalised")

    # 8. Refusals: a truncated YM, a damaged MIDI, a drum-only file.
    for bad, what in ((ym[:-30], "truncated YM"), (b"YM5!LeOnArX!" + bytes(40), "no LeOnArD!")):
        try:
            read_ym(bad)
            failures.append(what + " accepted")
        except ConvertError:
            pass
    for bad, what in ((b"MThd" + bytes(10), "division 0"),
                      (_smf([b"\x00\x90\x45"], fmt=0), "truncated event"),
                      (_smf([_ev(0, 0x99, 36, 100) + _ev(0, 0xFF, 0x2F, 0)], fmt=0), "drums only")):
        try:
            convert(bad, A, "bad.mid")
            failures.append(what + " accepted")
        except ConvertError:
            pass

    if failures:
        for f in failures:
            print("midi2ym self-test FAILED: " + f, file=sys.stderr)
        return 1
    print("midi2ym self-test: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
