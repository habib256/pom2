"""Fetch the hash-pinned disks and ROMs of the guest tests.

No argument: into the tree (roms/, disks_5.4/, disks_3.5/, all git-ignored),
where the tests look by themselves. A file already there is never replaced.
With a directory (CI): into it, and the POM2_* variables go to $GITHUB_ENV."""
import gzip
import io
import json
import os
from pathlib import Path
import sys
import zipfile

from fetch_test_media import download, sha256, write_atomic


def main():
    directory = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else None
    root = Path(__file__).resolve().parents[1]
    if directory:
        directory.mkdir(parents=True, exist_ok=True)
    differs = []
    env = []
    manifest = Path(__file__).with_name("peripheral_test_media.json")
    for item in json.loads(manifest.read_text()):
        path = directory / item["file"] if directory else root / item["path"]
        if not directory and path.exists() and sha256(path.read_bytes()) != item["sha256"]:
            differs.append(item["path"])
            print(f"Kept {item['path']}: it differs from the test fixture", flush=True)
            continue
        if not path.exists() or sha256(path.read_bytes()) != item["sha256"]:
            data = download(item["url"])
            if item.get("gzip"):
                data = gzip.decompress(data)
            if "member" in item:
                with zipfile.ZipFile(io.BytesIO(data)) as archive:
                    data = archive.read(item["member"])
            if sha256(data) != item["sha256"]:
                raise ValueError(f"{path.name}: upstream file differs from the test fixture")
            write_atomic(str(path), data)
        print(f"Verified {path.name if directory else item['path']}", flush=True)
        env.append(f"{item['env']}={path}\n")
    if differs:
        raise SystemExit(f"{len(differs)} file(s) kept; the tests that read them will fail")
    if directory and os.environ.get("GITHUB_ENV"):
        with open(os.environ["GITHUB_ENV"], "a", encoding="utf-8") as output:
            output.writelines(env)


if __name__ == "__main__":
    main()
