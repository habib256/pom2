# GROUiK's editing workflow, 1 January 2027

The [100 editing cases](../../tests/grouik_editing_test.cpp) are independent
of the [previous round](bug-hunt-2027-01-01-round6.md). They use synthetic
6502 instructions and HGR pages. The initial run used the existing working
tree with the Hex page stride extracted unchanged for testing.

| IDs | What the test checks | Failed before | Failed after |
|---|---|---:|---:|
| 001–016 | Mirror four solid hues twice across four widths | 8 | 0 |
| 017–028 | Opaque blue over orange, clipping, byte-level undo | 0 | 0 |
| 029–040 | White and blue fills up to a white border, including screen edges | 0 | 0 |
| 041–046 | Go to an operand, assemble STA, force decoding and scroll away and back | 0 | 0 |
| 047–070 | Navigate before redraw when a cached instruction grows or shrinks | 24 | 0 |
| 071–082 | Indexed operands, page-zero pointer wrap, indirect jumps and immediate data | 0 | 0 |
| 083–090 | Write destination notes for main, aux, language card and inverted A15 | 0 | 0 |
| 091–100 | Page either way through a one-row Hex view at the address-space boundary | 10 | 0 |

## What changed

The 42 failures reduce to three problems.

- A horizontal flip of a four-dot orange run could move both reflected dots
  from columns 0 and 2 to column 1. Even-width flips now restore hue parity
  within each reflected pair. An ordinary paste still replaces black dots
  and allows an odd displacement to change the hue.
- The listing repaired instruction lengths at draw time, after input had
  already chosen its next address. The wheel now checks the crossed lines
  first. An arrow uses a cached boundary only while it fits. The listing
  also uses the Hex viewer's wheel conversion and ignores jumps longer
  than 65,536 instructions per event.
- A one-row Hex page had a stride of zero. It now moves by a row. Larger
  views keep the one-row overlap.

The direct reassembly regression at $0BFF already passed for both STA $59
and STA $60. A separate ImGui test changes a NOP to STA in the frame that
receives a wheel event and exercises both page keys in a short dock.
The navigation suite also checks moving upward after a patch.

## Reproduction

```sh
cmake --build build --target test_grouik_editing
build/tests/test_grouik_editing
ctest --test-dir build -R '^grouik_editing$' --output-on-failure
```

All 100 passed on macOS, including a separate Clang build with AddressSanitizer,
UndefinedBehaviorSanitizer and float-cast-overflow checks. Fifteen targeted CTest
entries passed, including both GROUiK rounds, disassembly navigation, assembly,
the memory viewer policy and ImGui tests, three HGR editor and fill tests,
CMOS decoding, the beam view, page monitor, Paint display, host pacing and
disk turbo speed.
