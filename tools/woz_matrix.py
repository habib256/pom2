#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare a deterministic sample of WOZ boot disks. See tests/corpus/README.md."""
import argparse
import concurrent.futures
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from PIL import Image
from woz_report import TIMES, CORES, checked_record, supported
from libretro_frontend import Frontend, prepare_system
from libretro_bench import default_options
from woz_corpus import compatible_hardware, out_of_scope, is13Sector, judge

PROFILES = {
    # INFO mask, POM2, AppleWin, MAME
    "II+": (2, "iiplus", "Apple II Plus", "apple2p"),
    "IIc": (8, "iic", None, "apple2c"),
    "IIe": (16, "iie-enhanced", "Apple //e (enhanced)", "apple2ee"),
    "PAL": (16, "iie-enhanced", "Apple //e (enhanced)", "apple2eefr"),
}
LUA = """
local next_time = 1
local times = {30,60,120}
probe = emu.register_frame_done(function()
  local t = times[next_time]
  if not t or manager.machine.time.seconds < t then return end
  local space = manager.machine.devices[":maincpu"].spaces["program"]
  local f = assert(io.open(t..".bin","wb"))
  for a=0x400,0x7ff do f:write(string.char(space:read_u8(a))) end
  f:close()
  for _,s in pairs(manager.machine.screens) do s:snapshot(t..".png"); break end
  next_time = next_time+1
end)
"""


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def sample(root, count):
    entries = json.loads((root / "manifest.json").read_text())
    entries = sorted((e for e in entries if e.get("sha256")), key=lambda e: e["sha256"])
    used, titles, rows = set(), set(), []
    for name, (mask, *_) in PROFILES.items():
        n = 0
        for e in entries:
            sha = e.get("sha256")
            title = e["title"].removesuffix(" (woz-a-day collection)")
            if sha in used or title in titles:
                continue
            path = root / Path(e["file"]).name
            if not path.exists() or out_of_scope(path) or is13Sector(path):
                continue
            bits = compatible_hardware(path)
            if bits and not bits & mask:
                continue
            if digest(path) != sha:
                raise ValueError(f"changed disk {path}")
            used.add(sha)
            titles.add(title)
            rows.append(dict(file=path.name, title=title,
                             sha256=sha, profile=name))
            n += 1
            if n == count:
                break
        if n != count:
            raise ValueError(f"insufficient {name} disks")
    return rows


def mame(binary, disk, profile, work, roms):
    (work / "probe.lua").write_text(LUA)
    cmd = [binary, PROFILES[profile][3], "-rompath", roms, "-flop1", disk, "-nothrottle",
           "-seconds_to_run", "121", "-sound", "none", "-video", "none", "-skip_gameinfo",
           "-snapshot_directory", work, "-autoboot_script", work / "probe.lua",
           "-cfg_directory", work / "cfg", "-nvram_directory", work / "nv"]
    if profile != "IIc":
        for slot in (1, 2, 3, 4, 5, 7):
            cmd.extend([f"-sl{slot}", ""])
    env = dict(os.environ, SDL_VIDEODRIVER="dummy")
    subprocess.run(cmd, cwd=work, env=env, check=True, timeout=300, stdout=subprocess.DEVNULL)
    for t in TIMES:
        yield (work / f"{t}.bin").read_bytes(), Image.open(work / f"{t}.png").convert("RGB")


def retro(core, binary, disk, profile, work, roms):
    system = work / "system"
    prepare_system(system, roms)
    if core == "pom2":
        for name in ("apple2p.rom", "apple2_char.rom", "apple2c-16K.rom"):
            shutil.copyfile(roms / name, system / "pom2" / name)
        options = dict(default_options("pom2-original"), pom2_machine=PROFILES[profile][1],
                       pom2_video_standard="pal" if profile == "PAL" else "ntsc")
    else:
        options = dict(default_options("applewin"), applewin_machine=PROFILES[profile][2],
                       applewin_video_refresh_rate="50Hz" if profile == "PAL" else "60Hz")
    host = Frontend(binary, system, work, options)
    try:
        fps = host.load(disk)["fps"]
        get = host.core.retro_get_memory_data
        get.restype, get.argtypes = C.c_void_p, [C.c_uint]
        previous = 0
        for t in TIMES:
            target = round(fps*t)
            host.frame(target - previous)
            previous = target
            address = get(2)
            yield C.string_at(address+1024, 1024) if address else bytes(1024), host.image()
    finally:
        host.close()


def worker(core, binary, source, profile, dest, roms):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work / "boot.woz"
        shutil.copyfile(source, disk)
        disk.chmod(0o444)
        args = (Path(binary), disk, profile, work, Path(roms))
        frames = mame(*args) if core == "mame" else retro(core, *args)
        result = []
        for t, (page, image) in zip(TIMES, frames, strict=True):
            verdict, detail = judge(page, image)
            image.save(Path(dest) / f"{t}.png")
            result.append(dict(time=t, verdict=verdict, detail=detail, size=image.size,
                               pixels=hashlib.sha256(image.tobytes()).hexdigest()))
        print(json.dumps(result))


def fingerprint(core, roms):
    # The binary alone does not capture firmware or changes to the classifier.
    h = hashlib.sha256()
    for name in ("woz_matrix.py", "woz_corpus.py", "libretro_frontend.py", "libretro_bench.py"):
        h.update(Path(__file__).with_name(name).read_bytes())
    if core == "mame":
        files = sorted(p for p in roms.rglob("*") if p.is_file())
    else:
        files = [roms / n for n in ("apple2e.rom", "apple2e_char.rom", "disk2.rom", "diskii_p6.rom",
                                     "apple2p.rom", "apple2_char.rom", "apple2c-16K.rom")]
    for path in files:
        h.update(str(path.relative_to(roms)).encode())
        h.update(digest(path).encode() if path.is_file() else b"absent")
    return h.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("corpus", "out", *CORES, "roms", "mame-roms"):
        parser.add_argument("--"+name, type=Path, required=name in ("corpus", "out"))
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--per-profile", type=int, default=50)
    parser.add_argument("--only", choices=CORES)
    args = parser.parse_args()
    if min(args.jobs, args.per_profile) < 1:
        parser.error("jobs and per-profile must be positive")
    cores = (args.only,) if args.only else CORES
    for core in cores:
        for name in (core, "mame_roms" if core == "mame" else "roms"):
            if not getattr(args, name):
                parser.error("--" + name.replace("_", "-") + " is required for " + core)
    rows = sample(args.corpus, args.per_profile)
    args.out.mkdir(exist_ok=True, parents=True)
    (args.out / "sample.json").write_text(json.dumps(rows, indent=2))
    builds = {c: digest(getattr(args, c)) for c in cores}

    configs = {c: fingerprint(c, args.mame_roms if c == "mame" else args.roms) for c in cores}

    def run(job):
        row, c = job
        dest = args.out / row["profile"] / row["sha256"] / c
        dest.mkdir(exist_ok=True, parents=True)
        record = dest / "result.json"
        prior = checked_record(dest)
        if prior and prior.get("build") == builds[c] and prior.get("config") == configs[c]:
            return
        # Invalidate first. A failed rerun must never leave a stale score.
        record.unlink(missing_ok=True)
        roms = args.mame_roms if c == "mame" else args.roms
        cmd = [sys.executable, __file__, "worker", c, getattr(args, c).resolve(),
               args.corpus / row["file"], row["profile"], dest, roms.resolve()]
        try:
            p = subprocess.run(cmd, capture_output=True, timeout=360)
            if p.returncode:
                raise RuntimeError(p.stderr.decode(errors="replace")[-450:])
            data = json.loads(p.stdout.splitlines()[-1])
            if digest(getattr(args, c)) != builds[c]:
                raise RuntimeError("emulator rebuilt during run")
            temp = record.with_suffix(".tmp")
            temp.write_text(json.dumps(dict(build=builds[c], config=configs[c], samples=data)))
            temp.replace(record)
        except Exception as exc:
            print("FAILED", c, row["file"], exc, flush=True)
            return False

    jobs = [(r, c) for r in rows for c in cores
            if supported(r["profile"], c)]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        failures = 0
        for i, ok in enumerate(pool.map(run, jobs), 1):
            failures += ok is False
            if i % 10 == 0:
                print(i, "/", len(jobs), flush=True)
        return bool(failures)


if __name__ == "__main__":
    if sys.argv[1:2] == ["worker"]:
        worker(*sys.argv[2:])
    else:
        sys.exit(main())
