#!/usr/bin/env python3
"""Refuse a ZIP whose member names a strict reader would reject.

[B] PKWARE APPNOTE 6.3.10 § 4.4.17.1: names are relative and every slash is a
forward slash. PowerShell 5.1's Compress-Archive wrote backslashes into the
Windows package up to v1.3.5: `unzip` warned about it.

    python tools/check_zip_paths.py package.zip...
"""
import sys
import zipfile


def problems(path):
    seen = set()
    with zipfile.ZipFile(path) as archive:
        for info in archive.infolist():
            # `filename` is normalised on Windows; `orig_filename` is as stored.
            name = info.orig_filename
            if "\\" in name:
                yield f"backslash in {name!r}"
            if name.startswith("/") or name[1:2] == ":" or ".." in name.split("/"):
                yield f"not a relative path: {name!r}"
            if "\0" in name:
                yield f"NUL in {name!r}"
            # Windows folders ignore case: `A` would overwrite `a`.
            if name.lower() in seen:
                yield f"twice in the archive: {name!r}"
            seen.add(name.lower())
        bad = archive.testzip()
        if bad:
            yield f"CRC error in {bad!r}"
    if not seen:
        yield "empty archive"


def main(paths):
    if not paths:
        print(__doc__, file=sys.stderr)
        return 2
    failed = 0
    for path in paths:
        found = list(problems(path))
        for line in found[:10]:
            print(f"{path}: {line}", file=sys.stderr)
        print(f"{path}: {len(found)} problem(s)" if found else f"{path}: OK")
        failed |= bool(found)
    return failed


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
