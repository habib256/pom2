#!/usr/bin/env python3
"""Refuse a ZIP whose member names a strict reader would reject.

[B] PKWARE APPNOTE 6.3.10 § 4.4.17.1: names are relative and every slash is a
forward slash. PowerShell 5.1's Compress-Archive wrote backslashes into the
Windows package up to v1.3.5: `unzip` warned about it.

    python tools/check_zip_paths.py package.zip...
    python tools/check_zip_paths.py --self-test
"""
import io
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
            parts = name.rstrip("/").split("/")
            if ":" in name or any(part in ("", ".", "..") for part in parts):
                yield f"not a relative path: {name!r}"
            if "\0" in name:
                yield f"NUL in {name!r}"
            # Windows folders ignore case: `A` would overwrite `a`.
            key = name.rstrip("/").lower()
            if key in seen:
                yield f"twice in the archive: {name!r}"
            seen.add(key)
        bad = archive.testzip()
        if bad:
            yield f"CRC error in {bad!r}"
    if not seen:
        yield "empty archive"


def self_test():
    def found(*names):
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w") as archive:
            for name in names:
                info = zipfile.ZipInfo("x")
                info.filename = info.orig_filename = name
                archive.writestr(info, b"data")
        data.seek(0)
        return list(problems(data))

    good = [("POM2.exe",), ("roms/", "roms/README.txt", "LICENSE")]
    bad = [(), ("a\\b",), ("/a",), ("../a",), ("a/../b",), ("C:/a",), ("x/a:b",), ("./a",),
           ("a//b",), ("a", "A"), ("a", "a/")]
    for names in good:
        assert not found(*names), f"refused: {names}"
    for names in bad:
        assert found(*names), f"accepted: {names}"
    print("check_zip_paths self-test OK")
    return 0


def main(paths):
    if paths == ["--self-test"]:
        return self_test()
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
