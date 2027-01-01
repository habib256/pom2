# GROUiK, reading and editing banked memory, 1 January 2027

[100 cases](../../tests/grouik_banks.h) use the debugger's memory row,
the Hex editor's write command and the Memory Viewer's source selection.
For the baseline the existing write callback was extracted unchanged into
a command callable without drawing a window.

| IDs | Scenario | Failed before | Failed after |
|---|---|---:|---:|
| 001–064 | Every combination of RAMRD, RAMWRT, ALTZP, 80STORE, PAGE2 and HIRES at twelve addresses | 0 | 0 |
| 065–084 | Writes to absent RamWorks bank 127 on a four-bank machine, ten addresses with RAMRD on and off | 20 | 0 |
| 085–100 | Main and three auxiliary LC0 names at $D000, $DFFF, $E000 and $FFFF | 8 | 0 |
| **Total** | **100 scenarios** | **28** | **0** |

## Findings

- The viewer checked for an auxiliary bank when the memory mapper
  actually returned `Ignored`. A discarded write could look successful
  and create an undo record. The command now rejects that target and
  returns the bank only on success.
- The source selector converted LC0 to LC1 or LC2 even in the private
  $D000 region. It now checks that the original address names a cell
  before choosing a viewer bank.

An additional [debugger regression](../../tests/debugger_edits_test.cpp)
outside the 100 cases reproduced a partial instruction issue. With RAMRD
on an absent bank, a two-byte CPU-view patch beginning at $01FF was
accepted despite its second byte having no backing RAM. Assembly now
rejects the entire patch before modifying the stack. The test also checks
that Hex can still write main RAM at $0200 with RAMWRT off.

## Reproduce

```sh
cmake --build build --target test_debugger_edits
ctest --test-dir build -R '^(grouik_banks|debugger_edits)$' -V
```

These checks inspect emulated memory and bank identities directly.
They do not render the debugger or exercise physical hardware.
