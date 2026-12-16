#!/usr/bin/env python3
# POM2 Apple II Emulator — ctest calibration_burst_decode.
# Copyright (C) 2026 VERHILLE Arnaud
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The quick test's host side round trip (tools/calibration/decode_burst.py +
# pom2_burst_predict, src/BurstPredict.h):
#   (a) for the JVC, the Philips and the NTSC model, the answers the model
#       implies encode to a code that decodes with ZERO disagreement;
#   (b) one answer altered is reported as a disagreement naming that screen;
#   (c) a bad check symbol is caught, and the failing group named;
#   (d) answers produced with one constant planted (--tune) make the default
#       model disagree, and --fit finds a set of constants that meets them;
#   (e) the tool's self-check: the pinned facts hold at the fitted constants,
#       and a default tuning predicts what none does;
#   (f) POM2_CALIB_CODE_JVC / POM2_CALIB_CODE_PHILIPS, when set (a code read
#       off a disk), decode with zero disagreement;
#   (g) given test_calibration_disk, the booted disk answered by keys with
#       the model's answers prints a code that decodes with zero
#       disagreement (not run, and said so, without the //e ROM).
#
#   calibration_burst_decode.py PATH/TO/pom2_burst_predict [PATH/TO/test_calibration_disk]

import os
import subprocess
import sys

sys.dont_write_bytecode = True   # no __pycache__ in the tree
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CALIB = os.path.join(ROOT, "tools", "calibration")
sys.path.insert(0, CALIB)
import decode_burst as db  # noqa: E402

PREDICT = sys.argv[1] if len(sys.argv) > 1 else db.default_predict()
SCRIPT = os.path.join(CALIB, "decode_burst.py")
failures = []


def check(cond, what):
    print(("  ok: " if cond else "  FAIL: ") + what)
    if not cond:
        failures.append(what)


def decode_run(code, *extra):
    p = subprocess.run([sys.executable, "-B", SCRIPT, code, "--predict", PREDICT] + list(extra),
                       capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def tool(model, screens, answers, *extra):
    p = subprocess.run([PREDICT, "--monitor", model] + list(extra),
                       input=db.tool_input(screens, answers), capture_output=True, text=True)
    return p.returncode, p.stdout


screens = db.quick_screens()
ids = [s["id"] for s in screens]
print("calibration_burst_decode: %d quick screens, %d code bits" % (len(screens), db.code_bits(screens)))
check(db.code_bits(screens) <= db.DATA_BITS, "the quick test fits the code")

# (e) the tool's own check.
p = subprocess.run([PREDICT, "--self-check"], capture_output=True, text=True)
print("  " + p.stdout.strip().replace("\n", "\n  "))
check(p.returncode == 0, "pom2_burst_predict --self-check")

# The code itself: encode / decode round trip on every header field.
for hdr in ({}, {"standard": 1, "cpu": 0, "aux": 0, "enhanced": 0, "monitor": 3}):
    ans = [(i * 17) % (5 if s["fringe"] else 251) for i, s in enumerate(screens)]
    code = db.encode(ans, **hdr)
    d = db.decode(code.lower().replace("-", " "))
    check(len(code) == 35 and d["answers"] == ans and all(d[k] == v for k, v in hdr.items()),
          "encode/decode round trip %s (%s)" % (hdr or "defaults", code))
status, out = decode_run(db.encode([0] * len(screens), version=2))
check(status == 2 and "code format 2: made by an earlier version of the disk" in out,
      "(c) a code of format 2 is refused, saying why")

# (a) each model's own answers: zero disagreement.
model_codes = {}
for model, monitor, standard in (("jvc", 0, 0), ("philips", 1, 0), ("ntsc", 0, 1)):
    ans = db.model_answers(PREDICT, model, screens)
    code = db.encode(ans, standard=standard, monitor=monitor)
    model_codes[model] = (ans, code, monitor, standard)
    status, out = decode_run(code)
    check(status == 0 and ("model %s: 0 disagreements" % model) in out,
          "(a) %s: its own answers decode with zero disagreement (%s)" % (model, code))
    print("      " + " ".join("%s=%d" % (i, a) for i, a in zip(ids, ans)))

# (b) one answer altered: a disagreement naming that screen — WHERE, then
# WHAT alone (the same marker, another WHAT).
ans, code, monitor, standard = model_codes["jvc"]
altered = list(ans)
q = ids.index("B40")
check(ans[q] == 248, "B40: the JVC model says all in colour")
altered[q] = 240                              # grey below the band, where the model has colour
status, out = decode_run(db.encode(altered, monitor=monitor))
check(status == 1 and "model jvc: 1 disagreement" in out and "\n  B40  tester:" in out,
      "(b) an altered WHERE is the one disagreement, named B40")
altered = list(ans)
q = ids.index("F16")
check(ans[q] <= 239 and ans[q] & 3 == 0, "F16: the JVC model has a grey band (marker, grey)")
altered[q] = ans[q] | 1                       # the same line, wrong hues instead of grey
status, out = decode_run(db.encode(altered, monitor=monitor))
check(status == 1 and "model jvc: 1 disagreement" in out and "\n  F16  tester:" in out
      and "WHAT differs" in out, "(b) an altered WHAT alone is the one disagreement, named F16")
altered[q] = ans[q] | 3                       # WHAT not sure: not compared
status, out = decode_run(db.encode(altered, monitor=monitor))
check(status == 0, "(b) WHAT not sure is not compared")
q = ids.index("BT")
altered = list(ans)
altered[q] = 0 if ans[q] in (1, 2) else 2
status, out = decode_run(db.encode(altered, monitor=monitor))
check(status == 1 and "\n  BT   tester:" in out and "kTrapClockHpos" in out,
      "(b) a fringe answer altered names BT and the trap's constants")

# (c) a bad check symbol.
good = db.encode(ans, monitor=monitor)
groups = good.split("-")
c = groups[2][4]
groups[2] = groups[2][:4] + db.ALPHABET[(db.ALPHABET.index(c) + 1) % 32]
status, out = decode_run("-".join(groups))
check(status == 2 and "group 3 fails its check" in out, "(c) a bad check symbol: group 3 named")
data = list(good.replace("-", ""))
data[11] = db.ALPHABET[(db.ALPHABET.index(data[11]) + 5) % 32]   # a data symbol of group 3
status, out = decode_run("".join(data))
check(status == 2 and "group 3 fails its check" in out, "(c) a mistyped data symbol: group 3 named")
status, out = decode_run(good.replace("2", "O", 1) if "2" in good else "O" + good[1:])
check(status == 2, "(c) a symbol not in the alphabet is refused")

# (d) one constant planted: the default disagrees, the fit finds a set.
# kSatRampLines and kMinBurstLines: values that move quick answers beyond
# the reading tolerance and still keep the pinned facts (a plant that breaks
# a pinned fact cannot be found again, by design: BurstPredict.h).
for model, monitor, plant in (("jvc", 0, "kSatRampLines=2.5"), ("philips", 1, "kMinBurstLines=300")):
    planted = db.model_answers(PREDICT, model, screens, ("--tune", plant))
    status, out = decode_run(db.encode(planted, monitor=monitor))
    check(status == 1, "(d) %s answers planted with %s: the default model disagrees" % (model, plant))
    fstatus, fout = tool(model, screens, planted, "--fit")
    print("      " + fout.strip().replace("\n", "\n      "))
    check(fstatus == 0 and "consistent set" in fout and "\nchange " in fout,
          "(d) %s: --fit finds a consistent set" % model)
    status, out = decode_run(db.encode(planted, monitor=monitor), "--fit")
    check("consistent set" in out, "(d) %s: decode_burst.py --fit relays it" % model)

# (g) the disk itself: test_calibration_disk --quick-code MODEL boots the
# payload, answers every quick screen by keys with predictAnswer's answer and
# prints the code it shows; that code decodes with zero disagreement.
DISK_TEST = sys.argv[2] if len(sys.argv) > 2 else None
if DISK_TEST:
    for model in ("jvc", "philips"):
        p = subprocess.run([DISK_TEST, "--quick-code", model], capture_output=True, text=True,
                           cwd=ROOT, timeout=240)
        codes = [l.split()[1] for l in p.stdout.splitlines() if l.startswith("CODE ") and len(l.split()) == 2]
        if p.returncode == 77:
            print("  note: (g) %s: no //e ROM, the disk round trip did not run" % model)
            continue
        check(p.returncode == 0 and len(codes) == 1,
              "(g) %s: the booted disk prints one code (exit %d)" % (model, p.returncode))
        if p.returncode != 0 or len(codes) != 1:
            print("      " + (p.stdout + p.stderr).strip()[-600:].replace("\n", "\n      "))
            continue
        status, out = decode_run(codes[0], "--monitor", model)
        check(status == 0 and ("model %s: 0 disagreements" % model) in out,
              "(g) %s: the disk's code %s decodes with zero disagreement" % (model, codes[0]))
        if status != 0:
            print("      " + out.strip().replace("\n", "\n      "))

# (f) codes read off the booted disk by hand, when given.
for env, model in (("POM2_CALIB_CODE_JVC", "jvc"), ("POM2_CALIB_CODE_PHILIPS", "philips")):
    code = os.environ.get(env)
    if not code:
        continue
    status, out = decode_run(code, "--monitor", model)
    check(status == 0 and ("model %s: 0 disagreements" % model) in out,
          "(f) %s: the disk's code %s decodes with zero disagreement" % (env, code))

check(not os.path.exists(os.path.join(CALIB, "__pycache__")), "no __pycache__ in tools/calibration")
if failures:
    print("calibration_burst_decode FAILED: %d" % len(failures))
    sys.exit(1)
print("calibration_burst_decode OK")
