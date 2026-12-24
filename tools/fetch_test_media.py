#!/usr/bin/env python3
# fetch_test_media.py — put the ROMs and third-party disk images the test
# suite needs back into the tree, from POM2's test-media archive on
# archive.org.
#
# The repository carries no copyrighted firmware and no third-party disk
# image (2026-10-29): roms/ keeps only the MAME floppy samples and the ImageWriter II recordings (printer_samples/), the disk
# folders keep the author's own GPL software and French Touch's DIX (the
# demos left disks_5.4/).
# Everything else ctest opens lives in one zip, listed file by file in
# tools/test_media.sha256 — a path the list does not name is never written,
# and a file whose SHA-256 differs from the list is refused.
#
# A file already in the tree is left alone: a developer's working copy may
# hold disks the emulator has written to. When it differs from the list, the
# reference goes BESIDE the tree instead, under test_media_reference/ (same
# relative path, git-ignored, denied to packages), and a test that needs the
# reference reads it there (tests/libretro_profiles.py's desktop scenario) —
# except the files on ALWAYS_RESTORE, put back after a copy of the owner's.
# --strict (CI) turns a mismatch into an error instead of a warning.
#
# A few dumps are not in that zip but in POM2's ROM archive, the one the
# desktop downloads (2026-12-23): tools/test_firmware.sha256 lists them, and
# they are fetched the same way from the address src/RomFetch.h names. With
# --zip, --url or --manifest only the archive asked for is read.
#
# Usage: tools/fetch_test_media.py [--strict] [--url URL] [--zip FILE]
#                                  [--cache FILE] [--manifest FILE] [--root DIR]
#   --zip FILE    use a local copy of the archive instead of downloading it
#   --cache FILE  use FILE as the archive when it is one; otherwise download
#                 and keep the download there for the next run (CI keeps it
#                 in an Actions cache keyed on the manifest's hash, so
#                 archive.org — which answers 500/502 for a minute now and
#                 then — is asked once per manifest, not once per job). A
#                 cached file that is not a zip is replaced, and so is a
#                 cached zip that fails the manifest (downloaded once more).
#                 The ROM archive is kept beside it, as pom2_firm.zip.
#                 Every file is SHA-256-checked whatever the zip's origin.
#   --self-test   offline check of the cache logic (ctest fetch_test_media)
#   $POM2_TEST_MEDIA_URL overrides the default URL, as --url does.

import argparse
import hashlib
import io
import os
import re
import sys
import time
import urllib.request
import zipfile
import zlib

# Item pom2_media_20261119_1827 since 2026-11-19 (the corrected ][+ dump,
# RELEASE-012); pom2_media_20261119 just before it (deater's demos and the
# repaired Service Disk), pom2_media_202611 before that, pom2_testmedia_20261029
# first (dark since 2026-10-31).
DEFAULT_URL = ("https://archive.org/download/pom2_media_20261119_1827/"
               "pom2_media.zip")

# Where the reference of a file whose working copy differs is put.
REFERENCE_DIR = "test_media_reference"

# The files the owner wants put back to the reference whenever they differ
# (2026-12-08: "restaure toujours la version d'origine de A2Desktop"). The
# working copy is never lost: it is renamed <stem>.modifie-<date><ext> first
# (with -2, -3... if that name is taken), unless an identical copy is already
# there. Every other differing file is kept, its reference put beside.
ALWAYS_RESTORE = {"disks_3.5/A2DeskTop-1.5-en_800k.2mg"}


def restore_reference(dst, data, today=None):
    """Puts `data` at `dst` after saving the differing working copy beside
    it. Returns the name the working copy went to (None: a twin existed)."""
    import datetime
    with open(dst, "rb") as f:
        mine = f.read()
    folder, name = os.path.split(dst)
    stem, ext = os.path.splitext(name)
    for other in sorted(os.listdir(folder)):
        if other.startswith(stem + ".modifie-") and other.endswith(ext):
            with open(os.path.join(folder, other), "rb") as f:
                if f.read() == mine:
                    write_atomic(dst, data)
                    return None
    day = today or datetime.date.today().isoformat()
    n, kept = 1, f"{stem}.modifie-{day}{ext}"
    while os.path.exists(os.path.join(folder, kept)):
        n += 1
        kept = f"{stem}.modifie-{day}-{n}{ext}"
    write_atomic(os.path.join(folder, kept), mine)
    write_atomic(dst, data)
    return kept


def read_manifest(path):
    entries = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            digest, rel = line.split("  ", 1)
            entries[rel] = digest.lower()
    return entries


def download(url):
    last = None
    # Six tries, 5 s more between each: ~2 minutes of patience. The outages
    # seen on 2026-11-01 lasted about a minute and the other jobs of the same
    # run downloaded fine seconds later — four tries (50 s) sat inside them.
    for attempt in range(1, 7):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "pom2-ci"})
            with urllib.request.urlopen(req, timeout=120) as r:
                return r.read()
        except Exception as e:  # network errors, HTTP 5xx from archive.org
            last = e
            print(f"fetch_test_media: attempt {attempt} failed: {e}",
                  file=sys.stderr)
            time.sleep(5 * attempt)
    raise SystemExit(f"fetch_test_media: cannot download {url}: {last}")


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def write_atomic(dst, data):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    tmp = dst + ".fetchtmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, dst)


def extract(blob, want, root):
    """Write every listed file the tree lacks. Returns (written, kept,
    problems); a problem that does not end in "(kept)" is the archive's.
    A tree copy that differs is kept, and the reference goes to
    REFERENCE_DIR/<rel> instead."""
    written = kept = 0
    problems = []
    try:
        z = zipfile.ZipFile(io.BytesIO(blob))
    except zipfile.BadZipFile as e:
        return 0, 0, [f"the archive is not a readable zip ({e})"]
    with z:
        members = {i.filename: i for i in z.infolist() if not i.is_dir()}
        for rel, digest in sorted(want.items()):
            dst = os.path.join(root, *rel.split("/"))
            if os.path.exists(dst):
                with open(dst, "rb") as f:
                    differs = sha256(f.read()) != digest
                kept += 1
                if differs and rel in ALWAYS_RESTORE and rel in members:
                    data = z.read(members[rel])
                    if sha256(data) == digest:
                        saved = restore_reference(dst, data)
                        print(f"fetch_test_media: {rel} put back to the reference"
                              + (f", the working copy saved as {saved}" if saved
                                 else " (the working copy was already saved)"))
                        kept -= 1
                        written += 1
                        continue
                if differs:
                    where = keep_reference(z, members, rel, digest, root)
                    problems.append(f"{rel}: the tree's copy differs from "
                                    f"the archive; {where} (kept)")
                continue
            if rel not in members:
                problems.append(f"{rel}: missing from the archive")
                continue
            try:
                data = z.read(members[rel])
            except (zipfile.BadZipFile, zlib.error, EOFError) as e:
                problems.append(f"{rel}: unreadable in the archive ({e})")
                continue
            if sha256(data) != digest:
                problems.append(f"{rel}: SHA-256 mismatch in the archive "
                                "(not written)")
                continue
            write_atomic(dst, data)
            written += 1
    return written, kept, problems


def keep_reference(z, members, rel, digest, root):
    """Puts the archive's copy of `rel` under REFERENCE_DIR, never over the
    tree's. Returns where it is, for the problem line."""
    ref = os.path.join(root, REFERENCE_DIR, *rel.split("/"))
    shown = f"{REFERENCE_DIR}/{rel}"
    if os.path.exists(ref):
        with open(ref, "rb") as f:
            if sha256(f.read()) == digest:
                return f"the reference is in {shown}"
    if rel not in members:
        return "the archive has no reference for it"
    try:
        data = z.read(members[rel])
    except (zipfile.BadZipFile, zlib.error, EOFError):
        return "the archive's reference is unreadable"
    if sha256(data) != digest:
        return "the archive's reference fails the list"
    write_atomic(ref, data)
    return f"the reference went to {shown}"


def archive_problems(problems):
    return [p for p in problems if not p.endswith("(kept)")]


def store_cache(path, blob):
    # Kept for the next run; atomic, so a killed job never leaves a
    # half-written file under the cache's name.
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    tmp = path + ".fetchtmp"
    with open(tmp, "wb") as f:
        f.write(blob)
    os.replace(tmp, path)


def fetch(args, want, fetcher=download):
    blob = None
    from_cache = False
    if args.zip:
        with open(args.zip, "rb") as f:
            blob = f.read()
    elif args.cache and os.path.exists(args.cache):
        with open(args.cache, "rb") as f:
            blob = f.read()
        if zipfile.is_zipfile(io.BytesIO(blob)):
            print(f"fetch_test_media: using the cached archive {args.cache}")
            from_cache = True
        else:
            print(f"fetch_test_media: {args.cache} is not a zip — "
                  "downloading again", file=sys.stderr)
            blob = None
    if blob is None:
        print(f"fetch_test_media: downloading {args.url}")
        blob = fetcher(args.url)
        if args.cache:
            store_cache(args.cache, blob)

    written, kept, problems = extract(blob, want, args.root)
    # A cached zip is trusted no further than a download (PKG-4, bug hunt
    # 2026-11-01): one that fails the manifest — a truncated-but-valid zip,
    # a member that will not inflate — used to be restored by every later
    # job, all failing alike, while the log said "using the cached archive".
    # Download once more and replace it. A file the archive really lacks
    # fails again after the download, as it should.
    if from_cache and archive_problems(problems):
        print(f"fetch_test_media: the cached archive fails the manifest "
              f"({archive_problems(problems)[0]}) — downloading again",
              file=sys.stderr)
        blob = fetcher(args.url)
        store_cache(args.cache, blob)
        more, kept, problems = extract(blob, want, args.root)
        written += more
    return written, kept, problems


def firmware_url(root):
    """The ROM archive's address, from the one place that names it."""
    with open(os.path.join(root, "src", "RomFetch.h"), encoding="utf-8") as f:
        m = re.search(r'kPom2RomArchiveUrl\s*=\s*"([^"]+)"', f.read())
    if not m:
        raise SystemExit("fetch_test_media: src/RomFetch.h names no kPom2RomArchiveUrl")
    return m.group(1)


def sources(args, here):
    """(arguments, manifest) of each archive to read, the test media first."""
    out = [(args, args.manifest or os.path.join(here, "test_media.sha256"))]
    if args.zip or args.manifest or args.url != DEFAULT_URL:
        return out
    firm = argparse.Namespace(**vars(args))
    firm.url = firmware_url(os.path.dirname(here))
    if args.cache:
        firm.cache = os.path.join(os.path.dirname(os.path.abspath(args.cache)), "pom2_firm.zip")
    return out + [(firm, os.path.join(here, "test_firmware.sha256"))]


def self_test():
    """Offline: a poisoned cache is replaced, a good one is not re-fetched."""
    import tempfile
    import types
    good = io.BytesIO()
    with zipfile.ZipFile(good, "w") as z:
        z.writestr("a/x.bin", b"payload")
    bad = io.BytesIO()
    with zipfile.ZipFile(bad, "w") as z:
        z.writestr("a/y.bin", b"other")          # x.bin missing
    want = {"a/x.bin": sha256(b"payload")}
    calls = []

    def fetcher(url):
        calls.append(url)
        return good.getvalue()

    for cached, expect_calls in ((bad.getvalue(), 1), (good.getvalue(), 0)):
        with tempfile.TemporaryDirectory() as d:
            cache = os.path.join(d, "cache.zip")
            with open(cache, "wb") as f:
                f.write(cached)
            calls.clear()
            args = types.SimpleNamespace(zip=None, cache=cache, url="u",
                                         root=os.path.join(d, "tree"))
            written, _, problems = fetch(args, want, fetcher)
            assert len(calls) == expect_calls, calls
            assert written == 1 and not problems, problems
            with open(cache, "rb") as f:
                assert f.read() == good.getvalue(), "cache not replaced"
    # A working copy that differs is never touched; the reference goes beside.
    with tempfile.TemporaryDirectory() as d:
        tree = os.path.join(d, "tree")
        os.makedirs(os.path.join(tree, "a"))
        with open(os.path.join(tree, "a", "x.bin"), "wb") as f:
            f.write(b"the owner's own")
        args = types.SimpleNamespace(zip=None, cache=None, url="u", root=tree)
        written, kept, problems = fetch(args, want, lambda url: good.getvalue())
        assert written == 0 and kept == 1, (written, kept)
        assert not archive_problems(problems), problems
        with open(os.path.join(tree, "a", "x.bin"), "rb") as f:
            assert f.read() == b"the owner's own", "working copy overwritten"
        with open(os.path.join(tree, REFERENCE_DIR, "a", "x.bin"), "rb") as f:
            assert f.read() == b"payload", "reference not kept beside"
    # A file on the always-restore list goes back to the reference, the
    # working copy saved beside it once, never twice.
    with tempfile.TemporaryDirectory() as d:
        dst = os.path.join(d, "disk.2mg")
        for mine, expect in ((b"mine", "disk.modifie-2026-12-08.2mg"),
                             (b"mine", None),
                             (b"other", "disk.modifie-2026-12-08-2.2mg")):
            with open(dst, "wb") as f:
                f.write(mine)
            saved = restore_reference(dst, b"payload", today="2026-12-08")
            assert saved == expect, (saved, expect)
            with open(dst, "rb") as f:
                assert f.read() == b"payload", "reference not restored"
        assert sorted(os.listdir(d)) == ["disk.2mg", "disk.modifie-2026-12-08-2.2mg",
                                         "disk.modifie-2026-12-08.2mg"], os.listdir(d)
    # The ROM archive: read by default, beside the cache, from RomFetch.h's
    # address, and not when one archive was asked for by name.
    here = os.path.dirname(os.path.abspath(__file__))
    base = dict(zip=None, manifest=None, url=DEFAULT_URL, cache=os.path.join(here, "c", "m.zip"))
    both = sources(argparse.Namespace(**base), here)
    assert len(both) == 2 and both[1][0].url.endswith("/pom2_firm.zip"), both
    assert both[1][0].cache == os.path.join(here, "c", "pom2_firm.zip"), both
    assert both[0][0].cache == base["cache"] and both[0][0].url == DEFAULT_URL, both
    assert not set(read_manifest(both[0][1])) & set(read_manifest(both[1][1])), "listed twice"
    assert read_manifest(both[1][1]), "an empty firmware list"
    for one in (dict(zip="x"), dict(manifest="x"), dict(url="x")):
        assert len(sources(argparse.Namespace(**{**base, **one}), here)) == 1, one
    print("fetch_test_media: self-test OK")
    return 0


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default=os.environ.get("POM2_TEST_MEDIA_URL",
                                                    DEFAULT_URL))
    ap.add_argument("--zip")
    ap.add_argument("--cache")
    ap.add_argument("--manifest")
    ap.add_argument("--root", default=os.path.dirname(here))
    ap.add_argument("--strict", action="store_true")
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()
    if args.self_test:
        return self_test()

    failed = False
    for source, manifest in sources(args, here):
        want = read_manifest(manifest)
        written, kept, problems = fetch(source, want)
        print(f"fetch_test_media: {written} written, {kept} already present, "
              f"{len(problems)} problem(s), {len(want)} listed in "
              f"{os.path.basename(manifest)}")
        for p in problems:
            print(f"  {p}", file=sys.stderr)
        failed |= bool(problems and (args.strict or archive_problems(problems)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
