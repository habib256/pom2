#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarise the 30, 60 and 120 s observations from woz_matrix.py."""
import argparse
import hashlib
import html
import json
from pathlib import Path
import re
from PIL import Image

CORES = ("pom2", "applewin", "mame")
LABELS = ("POM2", "AppleWin", "MAME")
PROFILES = ("II+", "IIe", "IIc", "PAL")
TIMES = (30, 60, 120)
CODE = {"screen": "S", "blank": "B", "error": "E", "crash": "C", "noboot": "N"}
LEGEND = ("S = screen, B = blank, E = disk or boot error, C = monitor, N = boot banner, "
          "— = unsupported, ? = missing. Each triplet reads left to right at 30, 60 and 120 seconds.")


def supported(profile, core):
    return not (profile == "IIc" and core == "applewin")


def checked_record(dest):
    """Do not count lost or overwritten screenshots, even on a resumed run."""
    try:
        record = json.loads((dest / "result.json").read_text())
        if not record.get("build"):
            return None
        if [x["time"] for x in record["samples"]] != list(TIMES):
            return None
        for s in record["samples"]:
            with Image.open(dest / f"{s['time']}.png") as image:
                # Earlier captures have only the raw pixel digest.
                if "size" in s and s["size"] != list(image.size):
                    return None
                if hashlib.sha256(image.tobytes()).hexdigest() != s["pixels"] or s["verdict"] not in CODE:
                    return None
        return record
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        return None


def collect(out):
    rows = json.loads((out / "sample.json").read_text())
    if not rows:
        raise ValueError("empty WOZ sample")
    seen = set()
    for r in rows:
        key = (r["profile"], r["sha256"])
        if key in seen or key[0] not in PROFILES or not re.fullmatch("[0-9a-f]{64}", key[1]):
            raise ValueError(f"invalid or duplicate sample {key}")
        seen.add(key)
        for core in CORES:
            # A manifest can come from an older observations.json.
            r.pop(core+"_samples", None)
            r.pop(core+"_build", None)
            if not supported(key[0], core):
                r[core] = "—"
                continue
            record = checked_record(out / key[0] / key[1] / core)
            r[core] = "".join(CODE[s["verdict"]] for s in record["samples"]) if record else "?"
            if record:
                r[core+"_samples"] = record["samples"]
                r[core+"_build"] = record["build"]
    return sorted(rows, key=lambda x: (PROFILES.index(x["profile"]), x["title"].casefold()))


def rate(rows, core, index=-1):
    values = [r[core] for r in rows if r[core] != "—"]
    if not values:
        return "—"
    if "?" in values:
        return f"incomplete ({values.count('?')} missing)"
    good = sum(x[index] == "S" for x in values)
    return f"{good}/{len(values)} ({100*good/len(values):.1f}%)"


def clean(title):
    return html.escape(" ".join(title.split())).replace("|", "&#124;")


def markdown(rows):
    lines = ["# WOZ boot observations", "",
             f"{len(rows)} titles, one machine profile per disk. Each emulator boots a private read-only copy.",
             "The main score is the fraction displaying a screen at the final checkpoint. A screen can be a "
             "menu, prompt or loader. This check cannot prove that a program is playable.", "",
             "| Profile at 120 s | POM2 | AppleWin | MAME |", "|---|---:|---:|---:|"]
    for p in PROFILES:
        group = [r for r in rows if r["profile"] == p]
        if group:
            lines.append(f"| {p} | " + " | ".join(rate(group,c) for c in CORES) + " |")
    shared = [r for r in rows if all(r[c] != "—" for c in CORES)]
    lines += ["| All supported | " + " | ".join(rate(rows,c) for c in CORES) + " |",
              "", "## Common titles across all three emulators", "",
              "| Nominal seconds | POM2 | AppleWin | MAME |", "|---:|---:|---:|---:|"]
    for i, t in enumerate(TIMES):
        lines.append(f"| {t} | " + " | ".join(rate(shared,c,i) for c in CORES) + " |")
    lines += ["", "## Method and limits", "",
              "Disks come from the local woz-a-day manifest. The sample takes the first distinct eligible "
              "SHA-256 values for each machine, in II+, IIc, enhanced IIe, PAL order. "
              "The 13-sector, 3.5-inch and IIgs-only cases are excluded. PAL uses the enhanced IIe "
              "sample criteria and 50 Hz timing. It does not imply the disk requires PAL.", "",
              "AppleWin has no IIc profile in this build. MAME uses apple2p, apple2c, apple2ee and "
              "apple2eefr. The IIc driver has a fixed Disk II controller and Mockingboard. "
              "The French keyboard ROM is marked BAD_DUMP. AppleWin's frontend reports 60 FPS even "
              "with its PAL guest clock. The checkpoints are nominal and pictures may differ in timing and palette.", "",
              "The classifier checks the text page for errors and monitor registers on monochrome screens, "
              "then checks for black or boot-banner-only frames. Review all exceptions against the captures. "
              "A missing result makes that score incomplete.", "", LEGEND, "", "## Review at 120 seconds", ""]
    review = [r for r in rows if any(r[c] != "—" and not r[c].endswith("S") for c in CORES)]
    for r in review:
        lines.append(f"- {clean(r['title'])} ({r['profile']}) — " +
                     ", ".join(f"{label} {r[c]}" for label,c in zip(LABELS,CORES)))
    if not review:
        lines.append("All supported combinations showed a screen.")
    lines += ["", "## Observations by title", "", "| Profile | Title | POM2 | AppleWin | MAME | Disk SHA-256 |",
              "|---|---|---|---|---|---|"]
    for r in rows:
        lines.append(f"| {r['profile']} | {clean(r['title'])} | {r['pom2']} | {r['applewin']} | "
                     f"{r['mame']} | `{r['sha256']}` |")
    lines += ["", "## Executable SHA-256", ""]
    for c,label in zip(CORES,LABELS):
        for build in sorted({r[c+"_build"] for r in rows if c+"_build" in r}):
            lines.append(f"- {label} `{build}`")
    return "\n".join(lines)+"\n"


def gallery(rows):
    esc = html.escape
    blocks = ['''<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>POM2 · WOZ comparisons</title>
<style>
*{box-sizing:border-box}body{background:#101820;color:#eef6fa;font:16px system-ui;margin:auto;max-width:1220px;padding:1rem}
header{position:sticky;top:0;background:#101820;z-index:1;padding:.55rem 0;border-bottom:1px solid #476372}
h1{font-size:1.55rem;margin:0}h2{font-size:1.25rem}small,output{color:#93cdd6}
button,input,select{background:#213443;color:inherit;padding:.45rem;border:1px solid #516572;border-radius:.4rem;font:inherit;margin:.25rem .25rem .25rem 0}
.grid{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:.75rem}
img{width:100%;height:auto;aspect-ratio:4/3;object-fit:contain;image-rendering:pixelated;background:black}
article{border-bottom:1px solid #476372;padding-bottom:1rem}a{color:#88dec8}
@media(max-width:600px){.grid{grid-template-columns:1fr}header{position:static}}
</style><header><h1>POM2 · WOZ boot comparisons</h1>
<input type="search" placeholder="Find title" aria-label="Find title">
<select aria-label="Profile" id="profile"><option value="">All profiles</option>''']
    blocks += [f'<option>{p}</option>' for p in PROFILES]
    blocks += ['''</select><select id="when" aria-label="Time"><option>30</option><option>60</option>
<option selected>120</option></select> s
<label><input type="checkbox">Review exceptions</label> <output></output></header>''',
               f'<p>{LEGEND} A screen may show a loader or a disk prompt. Playability is untested.</p><p>Screen at 120 s · ' +
               " · ".join(f"{label} {rate(rows,c)}" for label,c in zip(LABELS,CORES))+"</p>"]
    for r in rows:
        review = any(r[c] not in ("—","SSS") for c in CORES)
        blocks.append(f'<article data-profile="{r["profile"]}" data-review="{int(review)}">'
                      f'<h2>{esc(r["title"])} <small>{r["profile"]}</small></h2><div class="grid">')
        for c,label in zip(CORES,LABELS):
            blocks.append(f'<div>{label} · {r[c]}')
            if len(r[c]) == 3:
                base = f'{r["profile"]}/{r["sha256"]}/{c}/'
                blocks.append(f'<a data-base="{base}" href="{base}120.png"><img loading="lazy" '
                              f'alt="{label} · {esc(r["title"])}" src="{base}120.png"></a>')
            blocks.append('</div>')
        blocks.append('</div></article>')
    blocks.append('''<script>
const q=document.querySelector('input'),p=document.querySelector('#profile'),
t=document.querySelector('#when'),exceptions=document.querySelector('[type=checkbox]');
function update(){
 let n=0;
 for(const row of document.querySelectorAll('article')){
  row.hidden=!!((p.value && row.dataset.profile!==p.value) ||
    !row.querySelector('h2').textContent.toLowerCase().includes(q.value.toLowerCase()) ||
    (exceptions.checked && row.dataset.review==='0'));
  if(row.hidden)continue;
  n++;
  for(const a of row.querySelectorAll('a')){
    const next=a.dataset.base+t.value+'.png';
    if(a.getAttribute('href')!==next){a.href=next;a.firstChild.src=next;}
  }
 }
 document.querySelector('output').textContent=n+' titles';
}
document.addEventListener('input',update);update();
</script></html>''')
    return "\n".join(blocks)


def compare(rows, old_rows, cores=CORES):
    """Match the disk and machine, even if the order in the manifest changed."""
    index = {(r["sha256"], r["profile"]): r for r in old_rows}
    if len(index) != len(old_rows):
        raise ValueError("duplicate disk/profile in WOZ baseline")
    differences = []
    regressions = 0
    for row in rows:
        prior = index.pop((row["sha256"], row["profile"]), {})
        for core in cores:
            if row[core] == "—":
                continue
            before = prior.get(core+"_samples", [])
            after = row.get(core+"_samples", [])
            if any([s["time"] for s in group] != list(TIMES) for group in (before, after)):
                regressions += 1
                differences.append(f"{row['title']} {core} missing checkpoints")
                continue
            for a, b in zip(before, after):
                if a["pixels"] != b["pixels"] or a["verdict"] != b["verdict"]:
                    differences.append(f"{row['title']} {core} {b['time']} s "
                                       f"{a['verdict']} -> {b['verdict']} (review)")
                    regressions += a["verdict"] == "screen" and b["verdict"] != "screen"
    for r in index.values():
        differences.append(f"{r['title']} {r['profile']} missing disk")
        regressions += 1
    return regressions, differences


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("--baseline", type=Path, help="Prior observations.json from the same sample")
    parser.add_argument("--only", choices=CORES, help="Limit validation and baseline checks to this emulator")
    args = parser.parse_args()
    cores = (args.only,) if args.only else CORES
    baseline = json.loads(args.baseline.read_text()) if args.baseline else None
    rows = collect(args.out)
    (args.out/"observations.json").write_text(json.dumps(rows, indent=2))
    (args.out/"report.md").write_text(markdown(rows))
    (args.out/"index.html").write_text(gallery(rows))
    bad = sum(r[c] == "?" for r in rows for c in cores)
    print(f"{len(rows)} titles, {bad} missing or invalid observations")
    if baseline is not None:
        count, lines = compare(rows, baseline, cores)
        for line in lines:
            print(line)
        print(f"{count} lost screens or missing comparisons, {len(lines)} changes to review")
        bad += count
    return int(bool(bad))


if __name__ == "__main__":
    raise SystemExit(main())
