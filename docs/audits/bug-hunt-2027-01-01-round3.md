# Recording, settings, debugger and timing boundaries, 1 January 2027

The same 100 named checks ran before and after the changes on macOS. Fifty
failed initially. All passed after the fixes. Several failures reproduce
different consequences of a shared defect. Counts below describe test cases.

| Area | Case IDs | Failed before | Passed after |
|---|---|---:|---:|
| Recording codec and device fields | 001–040 | 31 | 40 |
| Settings and kiosk folder list | 041–060 | 10 | 20 |
| Breakpoint expressions | 061–080 | 4 | 20 |
| Pacing and beam position | 081–100 | 5 | 20 |

The [test source](../../tests/adversarial_boundaries_test.cpp) contains each
input and expected result. From the repository root with a configured test
build, run the executable to see every case ID and result.

```sh
cmake --build build --target test_adversarial_boundaries
./build/tests/test_adversarial_boundaries
```

## Reproduced failures

Locations refer to the corrected source under `src/`. Recording cases use
synthetic entries to test the codec separately from machine reconstruction.
The existing `input_recording` test also replays a real session.

| Failed cases | Location | Previous effect and correction |
|---|---|---|
| 001–003, 005–007, 009 | InputEvent.h:69 | Negative and overflowing keys and held tokens wrapped during replay. Invalid source and held flags changed keyboard behaviour. Check device widths and flags. |
| 011–014, 016–018 | InputEvent.h:72 | Invalid paddle and button indices were silently ignored. Levels wrapped and button values became booleans. Check the four axes, three buttons and their values. |
| 020–023 | InputEvent.h:74 | Invalid modifier values could become key presses. Accept only switch levels 0 and 1. |
| 024–026 | InputEvent.h:75 | A third jack or out-of-range contact byte survived decoding. Check jack and byte before dispatch. |
| 028–032 | InputEvent.h:76 | Invalid mouse coordinates wrapped into motion and button 2 became a press. Check both counters and the switch. |
| 034 | InputRecording.cpp:153 | An extra byte after the declared entries went unnoticed. Require exact consumption. |
| 035–036 | InputRecording.cpp:87 | Successful reads retained old errors and a truncated file exposed a partial session. Clear previous diagnostics and publish only a complete result. |
| 038–039 | InputRecording.cpp:49 | The writer accepted text and sessions beyond the reader's limits. Check field and total sizes before allocating output. Keep the take if encoding fails. |
| 046–047 | Settings.cpp:445,493 | A comma locale wrote a decimal the reader could lose. The smallest positive float also failed to round-trip. Use classic-locale streams and check the range before narrowing. |
| 049 | Settings.h:137 | Restoring an absent key lost the hold on its unresolved path. Restore presence and hold independently. |
| 050–051 | Settings.cpp:523 | A CR-only list joined paths and an initial BOM changed the first path. Accept CR, LF and CRLF and strip one file BOM. |
| 053, 055–058 | Settings.cpp:547 | NUL survived reading. Writing unrepresentable paths silently dropped or changed entries and replaced the old list. Reject the entire update before publishing it. |
| 062–063, 080 | DebugExpression.h:44 | A scoped label imported correctly but failed in conditions and saved predicates. Include colons in the name token and bind it to its address. |
| 065 | DebugExpression.h:57 | An imported name such as `2nd` was forced through numeric parsing. Resolve mixed names while keeping numeric literals unambiguous. |
| 081–082 | HostPacing.h:81 | Stock and fallback budgets bypassed a smaller caller ceiling. Cap both paths. |
| 083 | HostPacing.h:84 | A synthetic extreme frame ratio exceeded the integer range before clamping. Compare in floating point first. |
| 087–088 | HostPacing.h:116 | Two finite clocks could divide to infinity or zero. Use the existing x1 fallback for an unusable quotient. |

## Controls that passed throughout

The other 50 cases cover valid device boundaries, binary paste and cycle
limits, numeric syntax, ordinary path lists, CPU registers, memory peeks,
operator precedence, malformed expressions, pacing and beam boundaries.
The extreme clock and budget cases exercise helper contracts. They do not
establish that a normal machine profile produces those values.

The input codec's existing all-kinds fixture now supplies legal device
values and retains signed-field coverage on a raw paste. The settings
round-trip test also covers minimum, maximum and subnormal floats and a
literal BOM at the beginning of a path.
