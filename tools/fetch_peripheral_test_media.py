"""Fetch hash-pinned guest test inputs into a private reference cache."""
import gzip
import io
import json
import os
from pathlib import Path
import sys
import zipfile

from fetch_test_media import download, sha256, write_atomic


def main():
    directory = Path(sys.argv[1]).resolve()
    directory.mkdir(parents=True, exist_ok=True)
    env = []
    manifest = Path(__file__).with_name("peripheral_test_media.json")
    for item in json.loads(manifest.read_text()):
        path = directory / item["file"]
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
        print(f"Verified {path.name}", flush=True)
        env.append(f"{item['env']}={path}\n")
    if os.environ.get("GITHUB_ENV"):
        with open(os.environ["GITHUB_ENV"], "a", encoding="utf-8") as output:
            output.writelines(env)


if __name__ == "__main__":
    main()
