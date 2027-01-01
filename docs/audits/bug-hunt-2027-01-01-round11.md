# GROUiK, Beam Inspector, 1 January 2027

The [100 cases](../../tests/grouik_beam.h) compare picture markers with
the switches recorded by the emulator. Each standard has 50 cases.
The same cases ran before and after the change to `MemoryBeamView.cpp`.

| IDs, NTSC and PAL | Check | Failed before | Failed after |
|---|---|---:|---:|
| 001–020 and 051–070 | PAGE2, TEXT, MIXED and LORES at V158, then join at V159 at H23, 24, 25, 44 and 63 | 24 | 0 |
| 021–040 and 071–090 | First two and last two VBL lines, H0, 24, 25, 44 and 64, live and published captures | 16 | 0 |
| 041–050 and 091–100 | AN3 after a synthetic 80COL transition, with both column modes and five access cycles | 18 | 0 |
| **Total** | **100 scenarios** | **58** | **0** |

## What changed

The two picture queries could count the synthetic join between the current
and previous frames as a program switch. The left edge could mark the wrong
line and the top edge could mark an extra byte. The automatic choice of the
first split line also used that result.

The line query also accepted blanking rows, while the column query already
excluded them. In particular, real VBL events share the scanline sentinel
192. Their exact positions remain available through the event cycle.

Both queries now use one rule for visible switches. The compositor still
applies every state transition. The tests check individual byte states,
real accesses without a known PC, raw VBL positions and marker arrays.
They use emulator state and synthetic events without rendering the panel
or comparing with a physical Apple II.

## Reproduce

```sh
cmake --build build --target test_beam_view
ctest --test-dir build -R '^(grouik_beam|beam_view)$' -V
```
