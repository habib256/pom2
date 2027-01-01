# GROUiK, Paint history and breakpoints, 1 January 2027

The [Paint cases](../../tests/grouik_paint_history.h) and
[debugger cases](../../tests/grouik_stops.h) add 100 scenarios to the
[previous round](bug-hunt-2027-01-01-round7.md). The baseline uses the
working tree before each component's fixes. The range checks follow the
documented replacement rule for access modes.

| IDs | Scenario | Failed before | Failed after |
|---|---|---:|---:|
| 001–040 | DHGR and DLGR, both pages and directions, four conflicts and one history switch per group | 32 | 0 |
| 041–048 | HGR and GR history after editing another page and mode | 0 | 0 |
| 049–072 | Replace R with W or W with R across six ranges, enabled and disabled | 12 | 0 |
| 073–080 | Reject invalid masks, reversed bounds and ranges crossing a bank limit atomically | 4 | 0 |
| 081–092 | Relocate disabled PC, read, write and combined stops across three bank choices | 0 | 0 |
| 093–096 | Find the same label through language card and inverted A15 aliases | 4 | 0 |
| 097–100 | Retain $C054 and remove an unnamed RAM stop when applying new symbols | 0 | 0 |
| **Total** | **100 scenarios** | **52** | **0** |

## Four causes

- Paint truncated the auxiliary flag when grouping repeated edits after a
  conflict. The second press now compares and restores each plane separately.
- Adding a memory range left disabled stops inactive. The command now enables
  them after validation, preserving conditions and pass counts.
- Invalid access integers could wrap to a valid byte, including zero, which
  clears a watch. The commands check the integer before conversion.
- Symbol tracking stored physical addresses but could query or observe an
  alias as a separate key. All three operations now use the same cell.

## Reproduce

Run from the repository root with a configured test build.

```sh
cmake --build build --target test_hgr_paint_editor test_debugger_edits
ctest --test-dir build -R '^grouik_(paint_history|stops)$' -V
```

These headless checks simulate RAM refreshes in the editor and apply synthetic
symbol tables in memory. They do not drive desktop keyboard events or rebuild
a disk image.
