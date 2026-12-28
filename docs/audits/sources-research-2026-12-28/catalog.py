#!/usr/bin/env python3
"""Build a self-contained offline search page from the verified POM2 library."""

import csv
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
from urllib.parse import urlsplit

HERE = Path(__file__).resolve().parent
CACHE = HERE.parents[2] / ".cache" / "pom2-evidence"
POST = re.compile(r"^post-(\d+) \| #(\d+) \| (.*?) \| ", re.M)
PAGE = re.compile(r"^---- [^|]+\.pdf \| PDF (\d+) \| (?:PDF text|Tesseract OCR) ----$", re.M)


def compact(text):
    return " ".join(text.split())


def parts(path):
    if path.suffix in (".txt", ".log", ".md", ".h", ".asm", ".c"):
        text = path.read_text(encoding="utf-8")
        posts = list(POST.finditer(text))
        if not posts:
            yield ["Texte", "", compact(text)]
        for i, match in enumerate(posts):
            ident, number, name = match.groups()
            end = posts[i + 1].start() if i + 1 < len(posts) else len(text)
            fragment = "" if number == "1" else "#comment-" + ident
            yield [f"#{number} · {name}", fragment, compact(text[match.start():end])]
    if path.suffix == ".pdf":
        extract = CACHE / "text" / (path.stem + ".txt")
        if not extract.exists() and shutil.which("pdftotext"):
            result = subprocess.run(["pdftotext", "-layout", str(path), "-"],
                                    capture_output=True, encoding="utf-8")
            if result.returncode:
                print(f"{path.name} – text extraction failed")
            else:
                pages = result.stdout.split("\f")
                text = "\n".join(f"---- {path.name} | PDF {i} | PDF text ----\n{p.strip()}\n"
                                 for i, p in enumerate(pages, 1) if p.strip())
                if text:
                    extract.parent.mkdir(exist_ok=True)
                    extract.write_text(text, encoding="utf-8")
        if extract.exists():
            fields = PAGE.split(extract.read_text(encoding="utf-8"))
            # Some scans have both a sparse text layer and a separate OCR
            # transcript. Keep both searchable under one link per PDF page.
            by_page = {}
            for number, body in zip(fields[1::2], fields[2::2]):
                if body.strip():
                    by_page.setdefault(int(number), []).append(compact(body))
            for number, texts in sorted(by_page.items()):
                yield [f"p. {number}", f"#page={number}", " ".join(dict.fromkeys(texts))]


def main():
    with (HERE / "sources.tsv").open(encoding="utf-8", newline="") as stream:
        rows = list(csv.DictReader(stream, delimiter="\t"))
    docs = []
    topics = {}
    counts = dict(pdf=0, posts=0, pages=0)
    for row in rows:
        topic, name, title, url = (row[k] for k in ("topic", "file", "title", "url"))
        path = CACHE / name
        if path.name != name or not url.startswith("https://"):
            raise SystemExit(f"Invalid entry for {name}")
        digest = hashlib.sha256()
        with path.open("rb") as source:
            for chunk in iter(lambda: source.read(1024 * 1024), b""):
                digest.update(chunk)
        if digest.hexdigest() != row["sha256"]:
            raise SystemExit(f"Unexpected hash for {name}. Run fetch.py first.")
        sections = list(parts(path))
        docs.append([topic, name, title, url, sections])
        counts["posts"] += sum(label.startswith("#") for label, _, _ in sections)
        link = "–"
        if path.suffix == ".pdf":
            counts["pdf"] += 1
            counts["pages"] += len(sections)
            if sections:
                link = f"[{len(sections)} p.](text/{path.stem}.txt)"
        title = title.replace("|", "·").replace("][", "II")
        topics.setdefault(topic, []).append(
            f"| [{title}]({name}) | {link} | [{urlsplit(url).hostname}]({url}) |")
    counts_text = (f"{len(docs)} fichiers · {counts['pdf']} PDF · {counts['pages']} pages "
                   f"indexées · {counts['posts']} messages Applefritter")
    template = (HERE / "search-template.html").read_text(encoding="utf-8")
    # Keep external text inside the JSON element even when it contains HTML.
    payload = json.dumps(docs, ensure_ascii=False, separators=(",", ":"))
    payload = payload.replace("<", "\\u003c").replace(">", "\\u003e").replace("&", "\\u0026")
    html = template.replace("@@COUNTS@@", counts_text).replace("@@LIBRARY@@", payload)
    (CACHE / "index.html").write_text(html, encoding="utf-8")
    relative = "../../docs/audits/" + HERE.name
    lines = ["# POM2 hardware library · 28 December 2026", "",
             f"[Search locally](index.html) · [Research notes]({relative}/README.md) · "
             f"[Hardware decisions]({relative}/decisions.md) · [Second pass]({relative}/supplement.md) · [SHA-256 and URLs]({relative}/sources.tsv)",
             "", "Page counts show indexed pages only. Check scans for transcription errors. "
             "Follow the source links for the original thread and further attachments.", ""]
    for topic, entries in topics.items():
        lines.extend(["## " + topic, "", "| Local copy | Search text | Publisher or archive |",
                      "|---|---|---|", *entries, ""])
    (CACHE / "README.md").write_text("\n".join(lines), encoding="utf-8")
    print(counts_text)


if __name__ == "__main__":
    main()
