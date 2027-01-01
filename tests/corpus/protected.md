# Real protected-disk corpus

Optional games, with commercial images kept outside the checkout and all
mounted media copied by the runner. The recorded checks are change detectors,
not certification of a complete game or hardware accuracy.

| Game | Archive source | Machine | Milestones |
|---|---|---|---|
| Captain Goodnight | [WOZ-a-day item](https://archive.org/details/wozaday_Captain_Goodnight_and_The_Islands_of_Fear) | unenhanced //e, NTSC | Title at 30 s, disk-turn prompt at 40 s, face B inserted without reboot, arrival at 60 s, running at 90 s |
| Prince of Persia | [WOZ-a-day item](https://archive.org/details/wozaday_Prince_of_Persia) | enhanced //e, NTSC | Title at 30 s, SPACE, first dungeon at 60 s, RIGHT then another 2 s |

The SHA-256s in `protected.manifest` match the images used in the
[October audit](../../docs/audits/protected-disks-2026-10-12.md).
Captain A is WOZ2 with half-track positions (49 populated TMAP entries);
Prince A is WOZ1 with 35 whole tracks. These are **bit-cell captures**, not
WOZ 2.1 FLUX chunks. They do not themselves exercise FLUX tracks, prove every
weak-bit case, or test Prince side B and later levels.

| Phantasie | [AppleWin #1278 attachment](https://github.com/AppleWin/AppleWin/issues/1278) (`Phantasie-Boot.woz`) | enhanced //e, NTSC | Title at 15 s, SPACE, game menu at 30 s |
| Prisoner 2 | [AppleWin #1005 attachment](https://github.com/AppleWin/AppleWin/issues/1005), bit timing patched to 33 | enhanced //e, NTSC | Title at 30 s, "RESIGNATION FILE" at 60 s, RETURN, the resignation code at 75 s |
| Mr. Do | [WOZ-a-day item](https://archive.org/details/wozaday_Mr_Do) (`00playable.woz`) | ][+ | Joystick calibration at 30 s |
| Lady Tut | [WOZ-a-day item](https://archive.org/details/wozaday_Lady_Tut) (`00playable2.woz` = side A; `00playable.woz` is Anti-M) | ][+ | Mockingboard question at 40 s, N, in the maze at 70 s |
| Cyclod | [WOZ-a-day item](https://archive.org/details/wozaday_Cyclod) (`00playable.woz`, WOZ 2.1 FLUX) | enhanced //e | Running at 45 s |
| Glutton | [WOZ-a-day item](https://archive.org/details/wozaday_Glutton) (`00playable.woz`) | ][+ | Title at 30 s, demo at 60 s |
| Wasteland | [AppleWin #733 attachment](https://github.com/AppleWin/AppleWin/issues/733) (`Wasteland_Boot1.woz`) | enhanced //e | Title at 40 s, after one reboot of its own |
| Legacy of the Ancients | [WOZ-a-day item](https://archive.org/details/wozaday_Legacy_of_the_Ancients) (`00playable.woz`) | enhanced //e | Title at 40 s, SPACE, RETURN, the game menu at 90 s |
| Balance of Power | [AppleWin #1022 attachment](https://github.com/AppleWin/AppleWin/issues/1022) (bit timing 32) | enhanced //e | Input question at 40 s, 2, "new or saved game" at 80 s |
| Accolade's Comics | [A2R capture](https://archive.org/details/A2CAN_0-E), side A, converted by POM2 | enhanced //e | Title at 40 s, SPACE, the play menu at 95 s past both checks, RETURN, the bedroom at 135 s |

Mr. Do, Lady Tut and Cyclod come from the [three-way round of 2026-11-23](../../docs/archive/protected-woz-three-way-2026-11-23.md):
Mr. Do boots since the bit-timing fix there, Lady Tut is the protection 4am
calls "ridiculously aggressive", and Cyclod is a FLUX image AppleWin cannot read.
Glutton boots since the platter's speed drifts (STORAGE-018).

The last four (2026-12-12) are titles AppleWin carries a workaround for: a bit
skipped at random on track 0 (GH#930) or from track 33 up (GH#1125), 7 bits added
at each track change (GH#1022). POM2 has none of these. Wasteland needs the drift:
it reboots for ever on a steady platter.

Phantasie is the boot disk a user attached to AppleWin #1278 (2024-02-16):
it boots in MAME and does not in AppleWin. POM2 reaches its title and, after
SPACE, the "START IN PELNOR / CONTINUE SAVED GAME" menu (2026-11-18).

**Prisoner 2** (added 2026-11-18, after STORAGE-016). Its WOZ ([AppleWin
#1005](https://github.com/AppleWin/AppleWin/issues/1005), Applesauce v1.55)
boots on the iron but fails in MAME, OpenEmulator, Virtual ][ and AppleWin:
a weak-bits check that wants nibble `$C9` at exactly Y=`$2A`. Setting the
INFO chunk's optimal bit timing from 32 to 33 makes it boot in AppleWin,
Virtual ][ and OpenEmulator. It does **not** in POM2, and the reason is known:
`DiskImage::lssCyclesPerCell()` is `optimalBitTiming / 4` in whole LSS cycles,
so 33 truncates to the same 8 cycles as 32 — the integer-cell limitation
recorded above that function, whose fix is the 5.25" timeline re-basing pass.
Since 2026-11-18 POM2 builds the cell grid in quarter LSS cycles, so the
patched image runs at 8.25 cycles a cell: the check reads `Y=$2A`, the
title, the "RESIGNATION FILE" screen and the resignation code follow. The
corpus title uses the patched image (SHA-256 `09ed6f06…`; recipe below);
the unpatched one still fails, as on every emulator.

Measured in POM2 (2026-11-18, `pom2_headless --until`, image sha256
`a43838dd…`): the re-sync routine `$57FE` returns on the `$EB` epilogue at
cycle 23 660 194; the 13-cycle loop at `$57B9` (`LDA $C08C,X / INY / BEQ /
CMP #$C9 / BNE`) sees `$C9` on its 41st read, `Y=$29` — the value AppleWin
reported — so the nibble latches 513-526 cycles after the loop starts, and
the check wants 526-539. POM2 and AppleWin count a bit cell as 4 CPU cycles;
MAME counts it as 4 µs of real time (4.09 cycles) and fails as well, which
puts POM2's arrival at 513-514 cycles: the protection needs the surface
2.3-4.8 % SLOWER than this capture says. A cell of 33 × 125 ns (+3.1 %)
lands in that window. Reading [E]: the duplicator wrote longer cells than
the bit-level capture at 32 recorded, and the image, not the emulators, is
what fails; a flux capture (A2R, or a WOZ FLUX chunk) would carry the time
itself. The POM2 defect is only that an INFO value of 33 is not honoured.

Bandits uses [the WOZ-a-day capture](https://archive.org/details/wozaday_Bandits):
WOZ2 INFO v3, a 160-byte FLUX chunk at offset 831488, and 19 mapped
quarter-track positions (6, 10, …, 78). Its title at 30 s and game at 50 s
(after SPACE) are checked on an unenhanced NTSC //e. A separate instruction
probe observed Disk II data-register reads at all 19 positions during boot;
see [the consolidation audit](../../docs/archive/core-consolidation-2026-11-09.md).
This adds one real-FLUX title, not a general claim about every FLUX capture.

**Border Zone r9** uses both original WOZ files. On face B, Applesauce
v1.1b2 declares a 3.5 µs cell even though all whole tracks contain about
49,959 cells, which fill a 200 ms turn at 4 µs. POM2 uses the latter
timing during playback for this geometry and creator. The corpus pins
the requested disk swap, chapter menu and inventory response on both
profiles.

## Fetch temporarily and replay

From the repository root; the download destination must be outside the tree.
No firmware is downloaded by this recipe; use the project's existing ROM setup.

```sh
media_dir=$(mktemp -d /tmp/pom2-protected.XXXXXX)
python3 - "$media_dir" <<'PY'
import io, pathlib, sys, urllib.parse, urllib.request, zipfile
root = pathlib.Path(sys.argv[1])
items = [
    ('captain', 'wozaday_Captain_Goodnight_and_The_Islands_of_Fear',
     'Captain Goodnight and the Islands of Fear (woz-a-day collection).zip'),
    ('prince', 'wozaday_Prince_of_Persia',
     'Prince of Persia (woz-a-day collection).zip'),
]
for prefix, item, archive in items:
    url = 'https://archive.org/download/' + item + '/' + urllib.parse.quote(archive)
    with urllib.request.urlopen(url, timeout=60) as response:
        data = response.read()
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        for side in ('A', 'B'):
            suffix = 'side ' + side + '.woz'
            names = [n for n in z.namelist() if n.endswith(suffix)]
            if len(names) != 1:
                raise RuntimeError('Expected exactly one ' + suffix)
            (root / (prefix + '-' + side.lower() + '.woz')).write_bytes(z.read(names[0]))
url = ('https://mirrors.apple2.org.za/ftp.apple.asimov.net/images/games/collections/woz-a-day/'
       + urllib.parse.quote('Border Zone r9 (woz-a-day collection).zip'))
with urllib.request.urlopen(url, timeout=60) as response:
    data = response.read()
with zipfile.ZipFile(io.BytesIO(data)) as z:
    for side in ('A', 'B'):
        name = f'Border Zone r9 (woz-a-day collection)/Border Zone r9 side {side}.woz'
        (root / f'border-zone-{side.lower()}.woz').write_bytes(z.read(name))
url = 'https://github.com/AppleWin/AppleWin/files/14305563/Phantasie-Boot.zip'
with urllib.request.urlopen(url, timeout=60) as response:
    data = response.read()
with zipfile.ZipFile(io.BytesIO(data)) as z:
    (root / 'phantasie.woz').write_bytes(z.read('Phantasie-Boot.woz'))
import struct, zlib
url = 'https://github.com/AppleWin/AppleWin/files/7645198/Prisoner.2.-.Disk.1.Side.A.zip'
with urllib.request.urlopen(url, timeout=60) as response:
    data = response.read()
with zipfile.ZipFile(io.BytesIO(data)) as z:
    woz = bytearray(z.read('Prisoner 2 - Disk 1, Side A.woz'))
woz[20 + 39] = 33                                  # INFO optimal_bit_timing 32 -> 33
woz[8:12] = struct.pack('<I', zlib.crc32(bytes(woz[12:])) & 0xFFFFFFFF)
(root / 'prisoner2a-t33.woz').write_bytes(bytes(woz))
url = 'https://archive.org/download/wozaday_Bandits/' + urllib.parse.quote('Bandits (woz-a-day collection).zip')
with urllib.request.urlopen(url, timeout=60) as response:
    data = response.read()
with zipfile.ZipFile(io.BytesIO(data)) as z:
    names = [n for n in z.namelist() if n.lower().endswith('.woz')]
    if len(names) != 1:
        raise RuntimeError('Expected exactly one Bandits WOZ')
    (root / 'bandits.woz').write_bytes(z.read(names[0]))
for name, item, member in (('mr-do.woz', 'wozaday_Mr_Do', '00playable.woz'),
                           ('lady-tut-a.woz', 'wozaday_Lady_Tut', '00playable2.woz'),
                           ('cyclod.woz', 'wozaday_Cyclod', '00playable.woz'),
                           ('glutton.woz', 'wozaday_Glutton', '00playable.woz')):
    url = 'https://archive.org/download/' + item + '/' + member
    with urllib.request.urlopen(url, timeout=60) as response:
        (root / name).write_bytes(response.read())
for name, number, archive, member in (
        ('wasteland-1.woz', 3912199, 'Wasteland.Woz.zip', 'Wasteland_Boot1.woz'),
        ('balance.woz', 9387077, 'Balance.of.Power.OptTiming0x20.-.Disk.1.Side.A.zip', '.woz')):
    url = f'https://github.com/AppleWin/AppleWin/files/{number}/{archive}'
    with urllib.request.urlopen(url, timeout=60) as response:
        data = response.read()
    with zipfile.ZipFile(io.BytesIO(data)) as z:
        names = [n for n in z.namelist() if n.endswith(member)]
        if len(names) != 1:
            raise RuntimeError('Expected exactly one ' + member)
        (root / name).write_bytes(z.read(names[0]))
url = 'https://archive.org/download/wozaday_Legacy_of_the_Ancients/00playable.woz'
with urllib.request.urlopen(url, timeout=60) as response:
    (root / 'legacy-1.woz').write_bytes(response.read())
url = ('https://archive.org/download/A2CAN_0-E/'
       + urllib.parse.quote("Accolade's Comics (Accolade)/Accolade's Comics - A.a2r"))
with urllib.request.urlopen(url, timeout=300) as response:      # 25 MB
    (root / 'comics-a.a2r').write_bytes(response.read())
print(root)
PY
cmake --build build-release-tests --target pom2_corpus --parallel 3
build-release-tests/pom2_corpus \
  --manifest tests/corpus/protected.manifest \
  --expected tests/corpus/protected.expected \
  --root "$media_dir" --frames "$media_dir/frames" \
  --report "$media_dir/report.md"
```

`comics-a.woz` is POM2's own conversion of the capture: run
`pom2_headless --disk "$media_dir/comics-a.a2r" --frames 10`, which prints the
path it wrote in the media cache, and copy that file. Its SHA-256 is the
converter's (A2rFlux.cpp): a change there makes the title skip, and means
converting, looking and blessing again. The capture itself is
`5e16ddd605ab84f80bdb1fec9ee8a8ddeec2734928e4cdea16eae79a1b72bb9d`.

The runner checks each selected image's SHA-256 before boot. Missing media,
wrong media or different firmware produce a reported skip; they are not a
passing compatibility result. Keep captures and downloads in the temporary
directory for inspection, then remove that directory when finished.

For a deliberate expectation update, first inspect every `--frames` image,
then use `--bless` with this **separate** expected file and repeat without it.
Never update the default corpus's expectations to accommodate these titles.
