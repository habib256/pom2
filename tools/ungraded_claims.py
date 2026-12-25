#!/usr/bin/env python3
"""List the comment paragraphs of src/ that look like a hardware claim and carry
no evidence grade [A]..[F] (docs/conventions.md, "Evidence").

    tools/ungraded_claims.py            # counts, by what the paragraph names
    tools/ungraded_claims.py --list 1   # file:line and text of one class

A word search, not a judge: many paragraphs it finds describe POM2's own code and
need no letter. Compare two runs of the same script, never the count alone.
It is a report, not a guard. A letter goes in only after its source was opened.
"""
import collections
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent / "src"
SKIP = re.compile(r"third_party|stb_|miniaudio|imgui/|RomData|_data\.")
SOURCE = re.compile(
    r"\b(MAME|AppleWin|OpenEmulator|izapple2|Virtual \]\[|apple2js|Sather|Understanding the Apple|"
    r"[Dd]ata ?sheet|Technical Reference|Tech(nical)? Note|TIL ?\d|patent|manual|Tom ?Harte|TomCh|"
    r"Yellowstone|disassembl\w+|[Ss]chematic|BMOW|French Touch|DIX|WOZ spec\w*|Applesauce|Gayler|"
    r"Beneath Apple)\b|\b\w+\.(cpp|c|v|vhd|h):\d+")
HARDWARE = re.compile(
    r"real (hardware|card|machine|chip|drive|printer|Apple|//[ce]|II|silicon|6502|65C02)|silicon|"
    r"hardware|on the (chip|card|board)|the (chip|card|drive|ROM|firmware)\b|datasheet", re.I)
GRADE = re.compile(r"\[[A-F][],/ ]")
UPSTREAM = re.compile(r"\b([A-Za-z][\w/.\-]*\.(?:cpp|c|h|v|go|vhd|js|cc|asm|s|lst))\b")
REVISION = re.compile(r"@ ?`?(mame\d{4}|[0-9a-f]{7,12}|v?\d+\.\d)")
DOCUMENT = re.compile(
    r"Sather|Understanding the Apple|[Dd]ata ?sheet|Technical Reference|Tech(nical)? Note|\bTIL|"
    r"patent|[Mm]anual|[Ss]pecification|RFC ?\d|[Ss]chematic|Gayler")
EMULATOR = re.compile(r"MAME|AppleWin|OpenEmulator|izapple2|openMSX|meisei|apple2js|Virtual \]\[")
CLASSES = {
    1: "cites an upstream file and a revision", 2: "cites an upstream file, no revision",
    3: "names a document", 4: "names a ROM or firmware",
    5: "names an emulator only", 6: "names no source",
}


def paragraphs(text):
    """(line, paragraph) for each blank-line-separated part of each comment block."""
    para, start, in_block = [], 0, False
    for number, raw in enumerate(text.split("\n") + [""], 1):
        line, comment, own = raw.strip(), None, True
        if in_block:
            comment, in_block = line.split("*/")[0].lstrip("* "), "*/" not in line
        elif line.startswith("//"):
            comment = line.lstrip("/!<").strip()
        elif line.startswith("/*"):
            comment, in_block = line[2:].split("*/")[0].strip("* "), "*/" not in line
        else:
            found = re.search(r'(?<![:"])//\s?(.*)$', raw)
            if found and not raw[:found.start()].count('"') % 2:
                comment, own = found.group(1), False
        if para and (not comment or not own):
            yield start, " ".join(para)
            para = []
        if comment:
            if not para:
                start = number
            para.append(comment)


def classify(text, own_files):
    names = [n for n in UPSTREAM.findall(text) if n.split("/")[-1] not in own_files]
    if names:
        return 1 if REVISION.search(text) else 2
    if DOCUMENT.search(text):
        return 3
    if re.search(r"disassembl|ROM \$|firmware", text):
        return 4
    return 5 if EMULATOR.search(text) else 6


def main():
    files = sorted(p for p in ROOT.rglob("*") if p.suffix in (".h", ".cpp")
                   and not SKIP.search(p.as_posix()))
    own_files = {p.name for p in ROOT.rglob("*")}
    claims, found = 0, collections.defaultdict(list)
    for path in files:
        for line, text in paragraphs(path.read_text(encoding="utf-8", errors="replace")):
            if not (SOURCE.search(text) or HARDWARE.search(text)):
                continue
            claims += 1
            if not GRADE.search(text):
                where = f"{path.relative_to(ROOT.parent).as_posix()}:{line}"
                found[classify(text, own_files)].append((where, text))
    if len(sys.argv) == 3 and sys.argv[1] == "--list" and sys.argv[2] in "123456":
        for where, text in found[int(sys.argv[2])]:
            print(f"{where} {text[:160]}")
        return 0
    if len(sys.argv) != 1:
        print(__doc__)
        return 2
    print(f"{claims} paragraphs look like hardware claims, "
          f"{sum(map(len, found.values()))} carry no grade")
    for number, label in CLASSES.items():
        print(f"  {number}  {len(found[number]):5}  {label}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
