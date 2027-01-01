# GROUiK, placing sprites in Paint, 1 January 2027

[100 headless cases](../../tests/grouik_stamp.h) exercise the Paint side
of the Sprite Editor handoff and ordinary paste. The baseline moved the
toolbar's existing placement code into a callable method. The final run
also checks that ordinary copies stay single-use after a sprite.

| IDs | Scenario | Failed before | Failed after |
|---|---|---:|---:|
| 001–040 | Both HGR pages, five blends, four placements including a byte seam and the lower right corner, undo and redo | 0 | 0 |
| 041–056 | Repeat on both HGR pages, four grid steps, Enter and keypad Enter, Escape and undo | 0 | 0 |
| 057–080 | Repeat on both DHGR pages, four orientations, three horizontal positions, transparent holes, bottom clipping and two undos | 24 | 0 |
| 081–100 | Toolbar paste in HGR, GR, DHGR and DLGR with a normal, reversed, cancelled, previous-page or dragged selection | 12 | 0 |
| **Total** | **100 scenarios** | **36** | **0** |

## Findings

- Only HGR clips with a sprite palette exposed Repeat and stayed active
  after placement. DHGR sprites carry transparent colour zero instead.
  Both now expose Repeat and use the same decision for clicks and Enter.
  Bitwise blends and dot grids remain specific to HGR.
- The toolbar reused the last selection coordinates even after Escape
  or a page switch. It also left a selection drag active, blocking Enter.
  The toolbar and Ctrl+V now end the drag and use the active selection
  or the page origin.

## Reproduce

```sh
cmake --build build --target test_hgr_paint_editor
ctest --test-dir build -R '^grouik_stamp$' -V
```

The test feeds synthetic clips and ImGui keyboard events to the editor,
compares page bytes and checks undo history. It calls the toolbar action
directly and does not check the rendered control or a physical mouse.
