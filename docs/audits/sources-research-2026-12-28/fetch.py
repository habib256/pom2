#!/usr/bin/env python3
"""Verify local POM2 research copies, optionally fetching missing files with Scrapling."""

import argparse
import csv
import hashlib
from pathlib import Path
import time
from urllib.parse import urlsplit

HERE = Path(__file__).resolve().parent
CACHE = HERE.parents[2] / ".cache" / "pom2-evidence"


def page_text(page):
    """Keep comment identifiers and authors, omit live sidebars and user status."""
    posts = page.css(".forum-post")
    if not posts:
        return page.get_all_text(separator="\n", strip=True)
    parts = [page.css("title::text").get()]
    for post in posts:
        fields = [post.attrib["id"]]
        for field in (".forum-post-number", ".author-name", ".forum-posted-on"):
            fields.extend(elem.get_all_text(strip=True) for elem in post.css(field))
        parts.append(" | ".join(fields))
        for elem in post.css(".forum-post-title, .forum-post-content"):
            parts.append(elem.get_all_text(separator="\n", strip=True))
    return "\n\n".join(parts)


def retrieve(url, as_text):
    from scrapling.fetchers import Fetcher

    response = Fetcher.get(
        url, timeout=300, retries=1, stealthy_headers=False, impersonate=None,
        headers={"User-Agent": "POM2-Documentation/1.0 (Apple II hardware research)"},
    )
    if response.status != 200:
        raise ValueError(f"HTTP {response.status}")
    if as_text:
        return page_text(response).encode("utf-8")
    return response.body


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fetch", action="store_true", help="download missing copies only")
    parser.add_argument("files", nargs="*", help="manifest filenames (default all)")
    args = parser.parse_args()
    with (HERE / "sources.tsv").open(encoding="utf-8", newline="") as stream:
        sources = {r["file"]: r for r in csv.DictReader(stream, delimiter="\t")}
    names = list(dict.fromkeys(args.files)) or list(sources)
    unknown = set(names) - sources.keys()
    if unknown:
        parser.error(f"unknown file(s): {', '.join(sorted(unknown))}")

    next_request = {}
    verified = 0
    for name in names:
        source = sources[name]
        url = source["url"]
        host = urlsplit(url).hostname
        if not host or not url.startswith("https://") or Path(name).name != name:
            parser.error(f"invalid manifest entry: {name}")
        path = CACHE / name
        try:
            missing = not path.exists()
            if missing:
                if not args.fetch:
                    print(f"{name}: missing")
                    continue
                time.sleep(max(0, next_request.get(host, 0) - time.monotonic()))
                try:
                    data = retrieve(url, path.suffix == ".txt")
                finally:
                    delay = 10 if host == "www.applefritter.com" else 2
                    next_request[host] = time.monotonic() + delay
            else:
                data = path.read_bytes()
            digest = hashlib.sha256(data).hexdigest()
            if digest != source["sha256"]:
                print(f"{name}: different SHA-256 {digest}, left untouched")
                continue
            if missing:
                CACHE.mkdir(parents=True, exist_ok=True)
                with path.open("xb") as target:
                    target.write(data)
            verified += 1
        except ModuleNotFoundError as exc:
            parser.error(f"{exc}. See README.md for the Scrapling command.")
        except Exception as exc:
            print(f"{name}: {exc}")
    print(f"{verified}/{len(names)} verified in {CACHE}")
    return int(verified != len(names))


if __name__ == "__main__":
    raise SystemExit(main())
