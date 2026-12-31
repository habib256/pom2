#!/usr/bin/env python3
"""Package a built POM2 core for installation into a RetroArch directory."""
import argparse
import hashlib
from pathlib import Path
import posixpath
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
REPOSITORY = "habib256/pom2"
# Every member gets this date: two runs over the same files give the same
# bytes. Nothing reads the members' dates (RetroArch's core updater and
# check_libretro_package.py read names and contents); 1980-01-01 is the
# earliest a ZIP can hold.
FIXED_DATE = (1980, 1, 1, 0, 0, 0)
SCHEME = re.compile(r"^[A-Za-z][A-Za-z0-9+.-]*:")


def link_target_spans(text):
    """(start, end, is_image) of every inline `](target)` target in `text`."""
    for match in re.finditer(r"\]\(", text):
        start = match.end()
        end = start
        while end < len(text) and text[end] not in ") \t\n":
            end += 1
        # The `[` that opens this `]`, nested brackets counted: an image
        # when a `!` precedes it.
        depth, at = 0, match.start()
        while at >= 0:
            if text[at] == "]":
                depth += 1
            elif text[at] == "[":
                depth -= 1
                if depth == 0:
                    break
            at -= 1
        yield start, end, at > 0 and text[at - 1] == "!"


def absolute_links(text, revision, folder):
    """`text` with every relative inline link and image made absolute.

    A target is relative to `folder` (the README's own, `libretro/`): a link
    goes to its page on GitHub at `revision`, an image to the raw file (a
    blob page is HTML around the picture, and the image breaks). A target
    that leaves the repository or names no file is refused, and so is any
    form this rewrite does not read: a reference definition or an HTML
    href/src/srcset holding a relative value.
    """
    for line in text.splitlines():
        if re.match(r"^ {0,3}\[[^\]^][^\]]*\]:\s*(?!<?(?:[A-Za-z][A-Za-z0-9+.-]*:|#))\S", line):
            sys.exit(f"package_libretro: a relative reference definition is not rewritten: {line.strip()}")
        for value in re.findall(r"(?:^|[\s<])(?:href|src|srcset|poster)\s*=\s*[\"']?([^\"'\s>]+)", line, re.I):
            if not SCHEME.match(value) and not value.startswith("#"):
                sys.exit(f"package_libretro: a relative HTML value is not rewritten: {value}")
    out, last = [], 0
    for start, end, image in link_target_spans(text):
        target = text[start:end]
        if not target or target.startswith("#") or SCHEME.match(target):
            continue
        path, hashmark, fragment = target.partition("#")
        resolved = posixpath.normpath(posixpath.join(folder, path))
        # On the revision the link names: tracked, not only present here.
        tracked = subprocess.run(["git", "ls-files", "--error-unmatch", "--", resolved], cwd=ROOT,
                                 capture_output=True).returncode == 0
        if resolved == "." or resolved == ".." or resolved.startswith("../") or not tracked:
            sys.exit(f"package_libretro: the link ({target}) in {folder}/README.md names no tracked file")
        if image:
            url = f"https://raw.githubusercontent.com/{REPOSITORY}/{revision}/{resolved}"
        else:
            url = f"https://github.com/{REPOSITORY}/blob/{revision}/{resolved}{hashmark}{fragment}"
        out.append(text[last:start])
        out.append(url)
        last = end
    out.append(text[last:])
    return "".join(out)


def require(tool):
    if shutil.which(tool) is None:
        sys.exit(f"package_libretro: `{tool}` is not on PATH; it is needed to package the core")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("module", type=Path)
    parser.add_argument("output", type=Path, help="destination ZIP, named for its platform")
    args = parser.parse_args()
    module = args.module
    if module.name not in ("pom2_libretro.dll", "pom2_libretro.so", "pom2_libretro.dylib",
                           "pom2_libretro_android.so"):
        parser.error("expected a POM2 libretro module")
    require("git")
    require("cmake")
    revision = subprocess.run(["git", "rev-parse", "HEAD"], cwd=ROOT,
                              capture_output=True, text=True).stdout.strip() or "main"
    # No documentation beyond the core's README, which links to the rest
    # online (owner, 2026-12-05: the compatibility audit no longer ships).
    # LICENSE and THIRD-PARTY.md are not documentation: they are the notices
    # the licences of POM2 and of what it carries require in every copy.
    # THIRD-PARTY.md has relative links, so it is the copy
    # packaging/package_docs.cmake writes, links absolute on this revision —
    # the same rewrite the desktop packagers take.
    # The folder goes whatever happens: a failed cmake or a missing file
    # used to leave it behind in the temporary directory.
    with tempfile.TemporaryDirectory(prefix="pom2_libretro_notices_") as tmp:
        notices = Path(tmp)
        subprocess.run(["cmake", f"-DPOM2_DOC_REF={revision}", f"-DPOM2_DOC_OUT={notices}",
                        "-P", str(ROOT / "packaging/package_docs.cmake")], check=True)
        files = {f"cores/{module.name}": module, "info/pom2_libretro.info": module.parent / "pom2_libretro.info",
                 "doc/pom2/README.md": ROOT / "libretro/README.md", "doc/pom2/LICENSE": ROOT / "LICENSE",
                 "doc/pom2/THIRD-PARTY.md": notices / "THIRD-PARTY.md",
                 "doc/pom2/libretro.h": ROOT / "src/third_party/libretro/libretro.h"}
        # MAME's floppy samples (CC0 1.0) for the "Disk drive sounds" option: the
        # only firmware-folder files a package may carry, as no ROM may ship.
        for sample in sorted((ROOT / "roms/floppy_samples").iterdir()):
            if sample.suffix in (".wav", ".txt"):
                files[f"system/pom2/floppy_samples/{sample.name}"] = sample
        # The desktop's CRT glass pass as slang presets, laid out as RetroArch's
        # Shaders directory: shaders_slang/pom2/ and the core preset RetroArch
        # loads by itself for POM2, presets/POM2/POM2.slangp.
        shaders = ROOT / "libretro/shaders"
        for shader in sorted(p for p in shaders.rglob("*") if p.is_file()):
            files[f"shaders/{shader.relative_to(shaders).as_posix()}"] = shader
        # Batocera is Linux; its script declares the core and its shader sets.
        if module.suffix == ".so" and "android" not in module.name:
            files["batocera/boot-custom.sh"] = ROOT / "libretro/batocera/boot-custom.sh"
        args.output.parent.mkdir(exist_ok=True, parents=True)
        checksums = []
        def member(name):
            info = zipfile.ZipInfo(name, date_time=FIXED_DATE)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16   # rw-r--r--, whatever the umask
            return info

        with zipfile.ZipFile(args.output, "w", zipfile.ZIP_DEFLATED) as archive:
            for name, source in files.items():
                data = source.read_bytes()
                if name == "doc/pom2/README.md":
                    # Its relative links (the compatibility audit among them)
                    # go to the repository at this revision, its images to
                    # the raw files.
                    data = absolute_links(data.decode(), revision, "libretro").encode()
                checksums.append(f"{hashlib.sha256(data).hexdigest()}  {name}\n")
                archive.writestr(member(name), data)
            archive.writestr(member("doc/pom2/SHA256SUMS"), "".join(checksums))
    print(hashlib.sha256(args.output.read_bytes()).hexdigest(), args.output)


if __name__ == "__main__":
    main()
