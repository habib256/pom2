#!/usr/bin/env python3
# POM2 Apple II Emulator — calibration disk, quick-test code decoder.
# Copyright (C) 2026 VERHILLE Arnaud
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The //e calibration disk's QUICK TEST ends on a 35-character code: one
# answer per screen, read by eye on a real monitor (docs/calibration_disk.md).
# This script turns the code back into the answers, asks POM2's monitor
# models what THEY predict for the same screens (pom2_burst_predict,
# src/BurstPredict.h), and lists every disagreement with the constants of
# ColourBurst.h / BurstMonitor.h it bears on.
#
#   decode_burst.py CODE [--monitor jvc|philips|ntsc] [--predict PATH] [--fit]
#
# CODE: lower case accepted, spaces and dashes ignored. --monitor overrides the
# monitor the code names (the code's "other" / "not answered" runs both PAL
# models; an NTSC code runs the NTSC model). --predict: the tool (default
# build/pom2_burst_predict, beside this repository's root). --fit: also ask
# the tool for values of the constants that meet every answer.
#
# Exit status: 0 no disagreement, 1 disagreements, 2 bad code, 3 the tool
# could not be run.
#
# Code format version 3 (the quick-test spec): bits MSB first — version 3,
# standard 1 (0 PAL, 1 NTSC), cpu 1 (0 NMOS, 1 65C02), aux 1, enhanced 1,
# monitor 2, then each quick screen in order: a colour answer in 8 bits (WHERE
# and WHAT packed, below) or a fringe answer in 3; zero-padded to 120 bits = 24 symbols of 5 bits, in six
# groups of four, each followed by its check symbol
#     c = (v0 + 3 v1 + 5 v2 + 7 v3 + 9 grp + 1) mod 32.
# Python standard library only.

import os
import subprocess
import sys

sys.dont_write_bytecode = True   # importing patterns.py must leave no __pycache__
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import patterns  # noqa: E402  (after dont_write_bytecode, on purpose)

ALPHABET = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ"
VERSION = 3
GROUPS = 6
DATA_BITS = GROUPS * 4 * 5

MONITORS = {0: "JVC TM-1010PN", 1: "Philips CM8802", 2: "other", 3: "not answered"}

# The colour answer, one byte (BurstPredict.h): WHERE, then WHAT.
#   0..239 marker L*4 + WHAT (first normal line 96+L); 240+WHAT all below the
#   band; 244+WHAT the whole screen; 248 all colour; 249 WHERE not sure;
#   250 not answered.  WHAT: 0 grey, 1 wrong hues, 2 both, 3 not sure.
ANS_BELOW, ANS_WHOLE, ANS_ALL_COLOUR, ANS_NOT_SURE, ANS_SKIPPED = 240, 244, 248, 249, 250
WHAT_WORDS = {0: "grey", 1: "wrong hues", 2: "grey and wrong hues", 3: "not sure what"}
FRINGE_WORDS = {0: "no fringes", 1: "slight fringes", 2: "strong fringes",
                3: "not sure", 4: "not answered"}
USAGE = "usage: decode_burst.py CODE [--monitor jvc|philips|ntsc] [--predict PATH] [--fit]"
BAND_KEYS = ("n", "kept", "g", "t", "e", "entry_before", "k", "bottom", "fringe")


class CodeError(Exception):
    """A code that cannot be decoded; `group` is the failing group (1-6) or None."""

    def __init__(self, msg, group=None):
        super().__init__(msg)
        self.group = group


def quick_screens():
    """patterns.QUICK as dicts: id + the band's keys, in the code's order."""
    out = []
    for entry in patterns.QUICK:
        if isinstance(entry, dict):
            ident, band = entry["id"], entry
        else:
            ident, band = entry[0], entry[1]
        d = {"id": ident}
        for key in BAND_KEYS:
            d[key] = band[key]
        out.append(d)
    return out


def code_bits(screens):
    return 3 + 4 + 2 + sum(3 if s["fringe"] else 8 for s in screens)


def _check(vals, grp):
    return (vals[0] + 3 * vals[1] + 5 * vals[2] + 7 * vals[3] + 9 * grp + 1) % 32


def encode(answers, standard=0, cpu=1, aux=1, enhanced=1, monitor=0, screens=None,
           version=VERSION):
    """The code for these answers (a list in the quick test's order).
    `version` is for tests that check an old code is refused."""
    screens = screens or quick_screens()
    if len(answers) != len(screens):
        raise ValueError("%d answers for %d screens" % (len(answers), len(screens)))
    fields = [(version, 3), (standard, 1), (cpu, 1), (aux, 1), (enhanced, 1), (monitor, 2)]
    for s, a in zip(screens, answers):
        fields.append((a, 3 if s["fringe"] else 8))
    value, nbits = 0, 0
    for v, w in fields:
        if not 0 <= v < (1 << w):
            raise ValueError("value %d does not fit %d bits" % (v, w))
        value = (value << w) | v
        nbits += w
    if nbits > DATA_BITS:
        raise ValueError("%d bits do not fit the code" % nbits)
    value <<= DATA_BITS - nbits
    syms = [(value >> (DATA_BITS - 5 * (i + 1))) & 31 for i in range(GROUPS * 4)]
    groups = []
    for g in range(GROUPS):
        vals = syms[4 * g:4 * g + 4]
        groups.append("".join(ALPHABET[v] for v in vals) + ALPHABET[_check(vals, g)])
    return "-".join(groups)


def decode(code, screens=None):
    """{standard, cpu, aux, enhanced, monitor, answers}; raises CodeError."""
    screens = screens or quick_screens()
    text = "".join(ch for ch in code.upper() if ch not in " -\t")
    if len(text) != GROUPS * 5:
        raise CodeError("a code has %d symbols, this one %d" % (GROUPS * 5, len(text)))
    bad = [ch for ch in text if ch not in ALPHABET]
    if bad:
        raise CodeError("'%s' is not a code symbol (no 0, 1, O or I)" % bad[0])
    syms = []
    for g in range(GROUPS):
        vals = [ALPHABET.index(ch) for ch in text[5 * g:5 * g + 4]]
        if ALPHABET.index(text[5 * g + 4]) != _check(vals, g):
            raise CodeError("group %d fails its check: retype it" % (g + 1), g + 1)
        syms.extend(vals)
    value = 0
    for v in syms:
        value = (value << 5) | v
    pos = [DATA_BITS]

    def take(w):
        pos[0] -= w
        return (value >> pos[0]) & ((1 << w) - 1)

    version = take(3)
    if version < VERSION:
        raise CodeError("code format %d: made by an earlier version of the disk — run the quick "
                        "test again with the current one (this decoder reads format %d)"
                        % (version, VERSION))
    if version != VERSION:
        raise CodeError("code format %d: made by a later version of the disk than this decoder "
                        "(format %d) — update POM2" % (version, VERSION))
    out = {"standard": take(1), "cpu": take(1), "aux": take(1), "enhanced": take(1),
           "monitor": take(2), "answers": []}
    for s in screens:
        a = take(3 if s["fringe"] else 8)
        top = 4 if s["fringe"] else ANS_SKIPPED
        if a > top:
            raise CodeError("screen %s: answer %d does not exist" % (s["id"], a))
        out["answers"].append(a)
    if value & ((1 << pos[0]) - 1):
        raise CodeError("the padding bits are not zero: not a code of this format")
    return out


def where_of(a):
    """WHERE of a packed colour answer: marker, below, whole, all, unsure, skipped."""
    if a <= 239:
        return "marker"
    if a < ANS_WHOLE:
        return "below"
    if a < ANS_ALL_COLOUR:
        return "whole"
    return {ANS_ALL_COLOUR: "all", ANS_NOT_SURE: "unsure"}.get(a, "skipped")


def answer_words(screen, a):
    if screen["fringe"]:
        return FRINGE_WORDS.get(a, "?")
    if a <= 239:
        return "%s at the top of the bars, colour back from line %d" % (
            WHAT_WORDS[a & 3], 96 + (a >> 2))
    if a < ANS_WHOLE:
        return "%s below the band to the bottom of the bars (the strip above in colour)" % (
            WHAT_WORDS[a & 3])
    if a < ANS_ALL_COLOUR:
        return "%s on the whole screen, the strip above the band too" % WHAT_WORDS[a & 3]
    return {ANS_ALL_COLOUR: "all in colour", ANS_NOT_SURE: "not sure where",
            ANS_SKIPPED: "not answered"}.get(a, "?")


def screen_words(s):
    sched = "KEPT" if s["kept"] else "FULL"
    return "n %2d %s g %d t %d e %d entry %s bottom %d" % (
        s["n"], sched, s["g"], s["t"], s["e"],
        "before" if s["entry_before"] else "after ", s["bottom"])


# What a disagreement on a screen bears on: the constants (and rules) of
# ColourBurst.h / BurstMonitor.h, per model. A table, not a diagnosis: the fit
# (--fit) says whether moving these constants is enough.
RUNS = {
    "jvc": "PalDecoder::observe's hold rule (holdLines), the identification "
           "(kIdentLines, kIdentLow, kIdentHigh, kRecharge), the killer (kOn, kOff), "
           "the saturation recovery (kSatRampLines, kSatThreshold, kCutLines)",
    "philips": "PhilipsCm8802: the frame parity rule and kMinBurstLines (prepare), "
               "field counting (the whole-frame killer), kIdentLock / kIdentSlow",
    "ntsc": "NtscColourKiller (kPerCycle, kDecay, kOnLevel, kOffLevel)",
}
PARTIAL = {
    "jvc": "ColourBurst.h kBurstTextLag (which states the gate keeps), "
           "kVSwitchTauStates (the R-Y swing of a short burst), the A.C.C. "
           "(kAccDetectStates, kAccPeakLines, kAccLoopLines)",
    "philips": "ColourBurst.h kBurstTextLag; PhilipsCm8802's rule that any "
               "burst state counts as a burst",
    "ntsc": "ColourBurst.h kBurstTextLag; NtscColourKiller::kGateFirst (the gated states)",
}
FRINGE = ("ColourBurst.h kTrapClockHpos, kGrLagStates (the trap's GR as sync saw it); "
          "BurstMonitor.h kTrapOutStripeContrast, kCrossColourGain")
KEPT = ("ColourBurst.h kBurstFirstHpos, kBurstTextLag (a burst kept whole by "
        "TEXT off before the gate)")


def bears_on(screen, model):
    ident = screen["id"]
    if ident == "REF":
        return "the monitor's set-up (colour, tint, saturation controls), not a constant"
    if screen["fringe"]:
        return FRINGE
    if ident in ("B15", "B16"):
        return PARTIAL[model]
    if not screen["kept"]:
        extra = ""
        if screen["bottom"] == 192:
            extra = "; and whether lines ABOVE the band are affected (a per-line killer " \
                    "vs a frame's: Philips field counting)"
        return RUNS[model] + extra
    return KEPT


def default_predict():
    root = os.path.dirname(os.path.dirname(HERE))
    exe = "pom2_burst_predict.exe" if os.name == "nt" else "pom2_burst_predict"
    return os.path.join(root, "build", exe)


def tool_input(screens, answers=None):
    lines = []
    for i, s in enumerate(screens):
        tok = ["id=%s" % s["id"]] + ["%s=%d" % (k, int(s[k])) for k in BAND_KEYS]
        if answers is not None:
            tok.append("human=%d" % answers[i])
        lines.append(" ".join(tok))
    return "\n".join(lines) + "\n"


def run_tool(predict, model, screens, answers=None, extra=()):
    """(exit status, stdout) of pom2_burst_predict for these screens."""
    p = subprocess.run([predict, "--monitor", model] + list(extra),
                       input=tool_input(screens, answers), capture_output=True, text=True)
    if p.returncode not in (0, 1):
        raise RuntimeError("%s: exit %d: %s" % (predict, p.returncode, p.stderr.strip()))
    return p.returncode, p.stdout


def model_answers(predict, model, screens=None, extra=()):
    """The answers the model implies (a list in the quick order)."""
    screens = screens or quick_screens()
    _, out = run_tool(predict, model, screens, None, extra)
    got = {}
    for line in out.splitlines():
        if line.startswith("#"):
            continue
        f = line.split("\t")
        got[f[0]] = int(f[1])
    return [got[s["id"]] for s in screens]


def models_for(decoded, override):
    if override:
        return [override]
    if decoded["standard"] == 1:
        return ["ntsc"]
    return {0: ["jvc"], 1: ["philips"]}.get(decoded["monitor"], ["jvc", "philips"])


def main(argv):
    args = list(argv)
    monitor, predict, fit, code = None, default_predict(), False, None
    while args:
        a = args.pop(0)
        if a == "--monitor" and args:
            monitor = args.pop(0)
            if monitor not in ("jvc", "philips", "ntsc"):
                print("--monitor: jvc, philips or ntsc", file=sys.stderr)
                return 2
        elif a == "--predict" and args:
            predict = args.pop(0)
        elif a == "--fit":
            fit = True
        elif a in ("-h", "--help"):
            print(USAGE)
            return 0
        elif code is None:
            code = a
        else:
            code += a          # a code typed with spaces, unquoted
    if code is None:
        print(USAGE, file=sys.stderr)
        return 2
    screens = quick_screens()
    try:
        d = decode(code, screens)
    except CodeError as e:
        print("bad code: %s" % e)
        return 2

    print("code format %d: %s, %s, aux %s, %s, monitor %s" % (
        VERSION, "NTSC" if d["standard"] else "PAL", "65C02" if d["cpu"] else "NMOS",
        "yes" if d["aux"] else "no", "enhanced" if d["enhanced"] else "unenhanced",
        MONITORS[d["monitor"]]))
    for q, (s, a) in enumerate(zip(screens, d["answers"]), 1):
        kind = "fringes" if s["fringe"] else "colour "
        print("%2d %-4s %s  %s %3d  %s" % (q, s["id"], screen_words(s), kind, a, answer_words(s, a)))

    if not os.path.exists(predict):
        print("cannot compare: %s not found (build it: cmake --build build --target "
              "pom2_burst_predict, or give --predict)" % predict)
        return 3
    disagreements = 0
    for model in models_for(d, monitor):
        try:
            status, out = run_tool(predict, model, screens, d["answers"])
        except (OSError, RuntimeError) as e:
            print("cannot compare: %s" % e)
            return 3
        rows = [line.split("\t") for line in out.splitlines() if not line.startswith("#")]
        notes = [line for line in out.splitlines() if line.startswith("#")]
        wrong = [r for r in rows if len(r) >= 4 and r[3] == "DISAGREE"]
        print()
        print("model %s: %d disagreement%s" % (model, len(wrong), "" if len(wrong) == 1 else "s"))
        for n in notes:
            print("  " + n)
        by_id = {s["id"]: s for s in screens}
        for r in wrong:
            s = by_id[r[0]]
            print("  %-4s tester: %s" % (r[0], answer_words(s, int(r[2]))))
            print("       model:  %s" % answer_words(s, int(r[1])))
            print("       bears on: %s" % bears_on(s, model))
            h, m = int(r[2]), int(r[1])
            if not s["fringe"] and where_of(h) == where_of(m) and where_of(h) in ("marker", "below", "whole"):
                print("       (WHAT differs: wrong hues = the decoder's PAL switch out of step, "
                      "the identification; grey = the killer or a recharge)")
        disagreements += len(wrong)
        if fit and wrong:
            p = subprocess.run([predict, "--monitor", model, "--fit"],
                               input=tool_input(screens, d["answers"]),
                               capture_output=True, text=True)
            for line in p.stdout.splitlines():
                print("  " + line)
    return 1 if disagreements else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
