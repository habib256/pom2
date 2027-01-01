# GROUiK, a page-sized character in Paint, 1 January 2027

[100 headless editor cases](../../tests/grouik_type.h) use both bundled DejaVu
faces, five marks (period, comma, j, W and g), two starting modes and five
routes to page 2. Each case checks the size and pen against a fresh fit on
the destination, builds an expected page directly from the glyph raster,
then compares the full page after Stamp, Undo and Redo.

| Route | Cases | Failed before | Failed after |
|---|---:|---:|---:|
| Same mode | 20 | 0 | 0 |
| Via GR and back | 20 | 10 | 0 |
| Via DLGR and back | 20 | 20 | 0 |
| HGR or DHGR to the other and back | 20 | 20 | 0 |
| HGR to DHGR or DHGR to HGR | 20 | 20 | 0 |
| Total | 100 | 70 | 0 |

One placement defect explains the failures. Scaling and clamping a fitted
pen as an ordinary caret loses signed offsets and leaves the old font
size on a different width. GR shares HGR's logical width, so only DHGR
starts failed on the GR detour. The editor now keeps the pending fit
through low resolution and recomputes it for the destination without
taking keyboard focus. These tests use the editor directly and do not
simulate clicks or compare screenshots.

Run from the repository root with the bundled fonts present.

```sh
cmake --build build --target test_hgr_paint_editor
ctest --test-dir build -R '^grouik_type$' --output-on-failure
build/tests/test_hgr_paint_editor --type
```
