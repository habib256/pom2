# GROUiK's development workflow, 1 January 2027

The [100 named cases](../../tests/grouik_workflow_test.cpp) ran on macOS
before and after correction. The initial run used the existing working tree
with the polling code moved unchanged into its own translation unit.
Several cases expose the same defect.

| IDs | Area | Failed before | Failed after |
|---|---|---:|---:|
| 001–025 | Rebuild, guest copy and two drives | 16 | 0 |
| 026–050 | Laptop layouts and Previous layout | 18 | 0 |
| 051–075 | Memory viewer, bank identities and trackpad | 14 | 0 |
| 076–100 | ACME listings and relocated code | 5 | 0 |

## Findings

- Removing or truncating a pending image left its stability count intact.
  A reappearing file with the same pending timestamp and size could restart
  immediately, even while locked. Both delays now start over. The counter
  saturates while offers are suspended. A rebuild that never changes the
  mounted file's observed date or size is still invisible.
- A stray bracket could pass for an arrangement. Saving a damaged snapshot
  could also replace the last usable layout. Listing, reading and saving now
  check the same format, including the dock tree. C1 control characters in
  layout names become spaces.
- Banks with fields that disappear during serialization passed validation.
  Parsing a disallowed source could also change the output on failure.
  Invalid wheel events could poison later scrolling or overflow the integer
  conversion. Row arithmetic now uses 64 bits even on Windows.
- ACME 0.97 Zem reproduced the gap after `!fill 9,0 : !skip 7`. The source
  map previously attributed the seven skipped addresses to the fill.
  A separate `acme_report` test checks debugger lookups on both sides and
  verifies that a leading origin still allows a long fill to extend.

## Reproduction

```sh
cmake --build build --target test_grouik_workflow
build/tests/test_grouik_workflow
ctest --test-dir build -R '^grouik_workflow$' --output-on-failure
```

All 100 also passed with Clang AddressSanitizer, UndefinedBehaviorSanitizer
and float-cast-overflow checks. The targeted CTest run passed 11 of 11,
including the workflow, rebuilt disk, layouts, two viewer tests, ACME,
configuration profiles, disk turbo, raster offsets, Mockingboard 4c bus
and French Touch loader synchronization.

## Separate DIX replay

The [probe](../../tests/grouik_sync_probe.cpp) ran Crazy Cycles II on private
copies of `DIX-fix.po` with the enhanced //e PAL and //c PAL profiles.
The last precise-loop read of $C019 landed at cycle 63 on lines 311 and
191 respectively. Both reached the floating-bus pattern on line 191 at
cycles 27, 45 and 63. A match on line 188 on the //e is now reported as a
candidate. The timer labels use the [current prologue](../dev/display-beam-columns.md).

The probe used to project a callback on every pass through the T2 loop,
including passes that branch around the call. It now checks for the JSR
fetch 19 cycles later and drops menu samples before measuring the part.
Both profiles gave the same callback histogram in French Touch coordinates.
Of 2,944 calls, 2,940 landed at cycle 49, one at 39, two at 57 and one at 61.
The old probe expected cycle 0. This difference remains open pending a
hardware trace of this build and part. No emulator timing was changed.

To repeat, build `grouik_sync_probe` and run it with `--choice 7 --disk PATH`
on a scratch copy of the image. Repeat with `--iic` and a fresh copy.
