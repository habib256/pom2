# SPDX-License-Identifier: GPL-3.0-or-later
"""Small, disk-free checks for the three-emulator report."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from woz_report import TIMES, checked_record, collect, compare, gallery, markdown, rate
from woz_matrix import sample
from woz_corpus import out_of_scope, compatible_hardware


class TestReport(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        rows = [{"title": "<demo> | game", "profile": "IIc", "sha256": "a"*64},
                {"title": "Game", "profile": "II+", "sha256": "b"*64}]
        (self.root/"sample.json").write_text(json.dumps(rows))
        for r in rows:
            for core in ("mame", "pom2", "applewin"):
                if core == "applewin" and r["profile"] == "IIc":
                    continue
                dest = self.root/r["profile"]/r["sha256"]/core
                dest.mkdir(parents=True)
                samples = []
                for t in TIMES:
                    image = Image.new("RGB", (4, 4), (t, t, t))
                    image.save(dest/f"{t}.png")
                    samples.append(dict(time=t, verdict="blank" if t == 30 else "screen",
                                        pixels=hashlib.sha256(image.tobytes()).hexdigest()))
                (dest/"result.json").write_text(json.dumps(dict(samples=samples, build="demo")))

    def test_denominators_and_order(self):
        rows = collect(self.root)
        self.assertEqual(rows[1]["applewin"], "—")
        self.assertEqual(rate(rows, "applewin"), "1/1 (100.0%)")
        self.assertEqual(rate(rows, "pom2", 0), "0/2 (0.0%)")
        self.assertEqual(rate(rows, "pom2"), "2/2 (100.0%)")
        self.assertIn("BSS", markdown(rows))
        self.assertIn("&lt;demo&gt; &#124; game", markdown(rows))
        self.assertNotIn("<demo>", gallery(rows))

    def test_damaged_sample_is_incomplete(self):
        dest = self.root/"IIc"/("a"*64)/"pom2"
        self.assertIsNotNone(checked_record(dest))
        Image.new("RGB", (4, 4)).save(dest/"60.png")
        self.assertIsNone(checked_record(dest))
        self.assertIn("incomplete", rate(collect(self.root), "pom2"))
        (dest/"result.json").write_text("truncated")
        self.assertIsNone(checked_record(dest))

    def test_screen_regression(self):
        before, after = collect(self.root), collect(self.root)
        self.assertEqual(compare(list(reversed(after)), before), (0, []))
        after[0]["pom2_samples"][1]["pixels"] = "changed"
        count, notes = compare(after, before)
        self.assertEqual((count, len(notes)), (0, 1))
        after[0]["pom2_samples"][1]["verdict"] = "blank"
        self.assertEqual(compare(after, before)[0], 1)
        self.assertEqual(compare(after[1:], before)[0], 1)

    def test_single_emulator(self):
        rows = collect(self.root)
        prior = [{k: r[k] for k in ("title", "profile", "sha256", "pom2_samples")} for r in rows]
        self.assertEqual(compare(rows, prior, ("pom2",)), (0, []))
        self.assertGreater(compare(rows, prior)[0], 0)
        rows[0].pop("pom2_samples")
        self.assertGreater(compare(rows, prior, ("pom2",))[0], 0)

    def disk(self, mask=0, meta=b""):
        path = self.root / "probe.woz"
        body = bytearray(80)
        body[:4], body[12:16], body[16], body[20], body[21] = b"WOZ2", b"INFO", 60, 2, 1
        body[60:62] = mask.to_bytes(2, "little")
        if meta:
            body.extend(b"META" + len(meta).to_bytes(4, "little") + meta)
        path.write_bytes(body)
        return path

    def test_truncated_info(self):
        path = self.disk()
        path.write_bytes(path.read_bytes()[:21])
        self.assertTrue(out_of_scope(path))

    def test_gs_only_meta(self):
        self.assertTrue(out_of_scope(self.disk(meta=b"requires_machine\t2gs\n")))

    def test_reserved_bits(self):
        self.assertEqual(compatible_hardware(self.disk(0x8000, b"requires_machine\t2+\n")), 2)

    def test_cut_meta(self):
        path = self.disk(meta=b"requires_machine\t2gs|2e")
        path.write_bytes(path.read_bytes()[:-3])
        self.assertEqual(compatible_hardware(path), 0)

    def test_unique_display_titles(self):
        manifest = []
        for i, mask in enumerate((2, 8, 16, 16)):
            path = self.disk(mask, f"title\t{i}".encode()).rename(self.root / f"{i}.woz")
            title = ["Demo", "Demo (woz-a-day collection)", "Third", "Fourth"][i]
            manifest.append(dict(title=title, file=path.name, sha256=hashlib.sha256(path.read_bytes()).hexdigest()))
        (self.root/"manifest.json").write_text(json.dumps(manifest))
        with self.assertRaises(ValueError):
            sample(self.root, 1)

    def test_missing_hash_is_skipped(self):
        path = self.root / "manifest.json"
        disk = self.disk(2)
        entries = [dict(title="Ready", file=disk.name, sha256=hashlib.sha256(disk.read_bytes()).hexdigest())]
        entries.append(dict(title="pending", file="pending.woz", sha256=None))
        path.write_text(json.dumps(entries))
        with self.assertRaisesRegex(ValueError, "insufficient IIc"):
            sample(self.root, 1)

    def test_empty_manifest(self):
        (self.root/"sample.json").write_text("[]")
        with self.assertRaises(ValueError):
            collect(self.root)

    def test_stale_manifest_results(self):
        path = self.root / "sample.json"
        path.write_text(json.dumps(collect(self.root)))
        (self.root/"IIc"/("a"*64)/"pom2"/"result.json").unlink()
        row = collect(self.root)[1]
        self.assertNotIn("pom2_samples", row)
        self.assertNotIn("pom2_build", row)

    def test_duplicate_baseline(self):
        rows = collect(self.root)
        with self.assertRaises(ValueError):
            compare(rows, rows + rows[:1])

    def test_changed_capture_shape(self):
        dest = self.root/"IIc"/("a"*64)/"pom2"
        file = dest/"result.json"
        record = json.loads(file.read_text())
        for s in record["samples"]:
            s["size"] = [4, 4]
        file.write_text(json.dumps(record))
        Image.new("RGB", (8, 2), (30, 30, 30)).save(dest/"30.png")
        self.assertIsNone(checked_record(dest))

    def test_selection(self):
        manifest = []
        for n, mask in enumerate([2, 8, 16, 16, 32, 2]):
            data = bytearray(80)
            data[:4] = b"WOZ2"
            data[12:16] = b"INFO"
            data[20], data[21], data[60] = 2, 1, mask
            data[58] = 2 if n == 5 else 1
            data[76] = n
            name = f"disk{n}.woz"
            (self.root/name).write_bytes(data)
            manifest.append(dict(title=name, file=name, sha256=hashlib.sha256(data).hexdigest()))
        (self.root/"manifest.json").write_text(json.dumps(manifest))
        first = sample(self.root, 1)
        self.assertEqual({e["file"] for e in first}, {f"disk{i}.woz" for i in range(4)})
        (self.root/"manifest.json").write_text(json.dumps(manifest[::-1]))
        self.assertEqual(first, sample(self.root, 1))
        (self.root/"disk0.woz").write_bytes(b"changed")
        with self.assertRaises(ValueError):
            sample(self.root, 1)


if __name__ == "__main__":
    unittest.main()
