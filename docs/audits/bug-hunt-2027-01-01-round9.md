# GROUiK, branch predictions and breakpoint input, 1 January 2027

These [100 executable cases](../../tests/grouik_listing_test.cpp) complement
[round 8](bug-hunt-2027-01-01-round8.md). They exercise the listing note
and the Add field before any debugger command changes the machine.
For the baseline, the existing note and field logic were moved into
headless helpers. The test executable prints each case and its result.

| IDs | Scenario | Failed before | Failed after |
|---|---|---:|---:|
| 001–016 | Eight conditional branches, flag clear and set, unrelated flags inverted | 0 | 0 |
| 017–048 | BBR and BBS on all eight zero-page bits, clear and set | 0 | 0 |
| 049–052 | BRA with offsets −128, −1, 0 and +127 | 0 | 0 |
| 053–076 | Numeric PC and range end colliding with three symbol spellings across four bank choices | 24 | 0 |
| 077–100 | Different and matching end banks, plus ranges in PC mode | 16 | 0 |
| **Total** | **100 scenarios** | **40** | **0** |

The branch cases assemble instructions near the address-space boundary,
compare the navigation target to the requested destination and check
prediction text both at the PC and away from it. They use synthetic
memory snapshots. They do not execute guest code or inspect rendered pixels.

## Four input defects

- A numeric PC could acquire a same-spelled label pointing elsewhere.
  Resolution now reports which name actually selected the location.
- The end of a range looked up names before explicit hexadecimal literals.
  Both endpoints now follow the same numeric precedence as Go To.
- A banked end label could silently select a byte in another bank.
  The parser compares physical cells before accepting the end.
- Entering a range in BP mode silently added a stop at its start.
  The panel now asks for a memory breakpoint mode and keeps the entry.

## Reproduce

From a configured build, run the following commands.

```sh
cmake --build build --target test_grouik_listing
ctest --test-dir build -R '^grouik_listing$' -V
```
