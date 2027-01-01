# Paint editor: DHGR / DLGR model and image import

How the 16-colour pages are stored and indexed, and which conversion model each image import uses.

Files: `src/hgrpaint/HgrPaintModel.*`, `src/hgrpaint/HgrConvert.*`, `src/hgrpaint/DhgrNtsc8Palette.*`,
`src/hgrpaint/Cam16.*`, `src/hgrpaint/ImportCommon.h`

POM2-only additions to the portable module.

## Page model

- **DHGR is the aligned block model**: 140×192 16-colour pixels, each 4 dots of the 560-dot line; dot d lives in
  byte-column d/7 (even = AUX plane, odd = MAIN) at bit d%7. A page is one 16 KB pair buffer `[aux 8 KB][main 8 KB]`
  (= A2FC file order, `.a2fc` load / save via `loadDhgrImage` / `saveDhgrImage`).
- **Nibble to colour**: `colour = rotl4(nibble, 1)`, derived from MAME's square-filter decode (every dot of an aligned
  group reduces to that rotation) and pinned by `dhgr_paint_model` against the real `renderDhgr` in ColorComp4Bit AND
  ColorNTSC, plus a lo-res palette cross-pin.
- **DLGR**: 80×48 blocks over the aux + main text pages, painted in a 560-dot logical space. The aux nibble displays
  rotl4'd, so the model stores rotr4 (pinned against `renderLoResDouble`).
- `switchPage(mode 0-3, page2)` is the mode selector; `Session::mode` matches.
- Undo entries carry a 17-bit address (bit 16 = aux plane). Palette shift is 280-HGR-only; selection works on every page;
  text on HGR and DHGR.
- DHGR fringing overlay: rendered dots against the block colour.

## Trap: one gate for "is this an HGR page", `sixteenMode()`

`switchPage` sizes the shadow per mode: DHGR the 16 KB pair, **DLGR the 2 KB pair**, everything else (HGR *and* GR) the 8 KB
scratch. The HGR byte interleave (`hgrByteOffset`) runs to `$1FF7`, so DLGR is the one page whose buffer it overruns: GR
is excluded from the interleave sites for meaning, DLGR for memory safety. Anything indexing the shadow through the
interleave must gate on `!sixteenMode()`, the single member enumerating the 16-colour pages, never on a list of modes.
Three sites do: the palette-shift paint, the palette-seam overlay and the `POM1HGR` save tag. Ungated on DLGR they read and
write out of bounds, and `emitShadowEdit` / the save tag poke the live machine across text page 2, user RAM and HGR page 1.

**Unpinned**: the three are private members reachable only through `render()`, and the headless `hgr_paint_editor`
(`HgrPaintEditorTestAccess`) does not exercise them yet: `docs/backlog/architecture-tooling.md` § ARCH-008.

## Image import models (combo in the import preview)

| Model | Function | Result |
|---|---|---|
| **560 dots (lookahead, default)** | `imageToDhgrPage560` | ii-pix's "4-pixel colour" model; ~180 ms per photo, fine for the live-slider preview |
| **140 px blocks (Dazzle Draw)** | `imageToDhgrPage` | aligned block quantiser (GR at DHGR resolution), ~4 ms: clean 4-dot blocks easy to retouch, but half the resolution and fringing at colour seams |
| **560 mono** | `imageToDhgrMonoPage` | one free 1-bit pixel per dot, for a mono canvas or monitor |
| **NTSC 8-px chroma** | `imageToDhgrPage560Ntsc` | the 86-colour trailing-8-dot ii-pix palette (`DhgrNtsc8Palette.cpp`, BSD-2-Clause); causal model, so no refinement; composite target only, the preview is drawn by a composite pipeline |
| **DLGR** | `imageToDlgrPage` | the GR quantiser at 80×48 |

ii-pix dropped 140px conversion in v1.1 as fundamentally wrong for DHGR. The importers composite alpha over black
(`ImportCommon.h`). There is no `HgrRle` module in the tree (A2FC's `.RLE` pages are decoded by A2FC itself).

**How the 560-dot model searches.** Every dot is chosen by per-byte-column analysis-by-synthesis: 128 candidate patterns
per 7-dot column, searched by a branch-and-bound DFS (`DhgrColSearcher`, warm-started from the previous row), with the
in-candidate linear-RGB error walk scored in CAM16-UCS via the local Jacobian, then 1-2 cross-column ICM refinement passes
with ±2-column dirty tracking. It is the HGR converter's architecture, simplified: no palette bit, no bit-doubling, no
half-dot carry; the right context is candidate-independent. The resampler runs with `pixelAspect = 0.5` so fit / letterbox
stays correct at 560 dots.

**The target is the canvas.** Candidates render through the module's own copy of **POM2's exact ColorNTSC DHGR decode**
(`kDhgrNtscLut` = `Apple2VideoDecode.h` LUT row 0 + `rotl4b(absX+1)`), so the optimisation target is bit-identical to what
the canvas shows. Pinned by `dhgr_convert`: decode parity against `renderDhgr` on random planes, exact solid fields with
dither off, tone conservation dithered, monotone refinement.

## LUT provenance

- POM1's GraphicsCard NTSC LUT is MAME's **medium-color row 1**, while POM2's ColorNTSC decodes **row 0** (mixing them
  gives a ~22 % importer / canvas divergence). POM2's copy of the HGR scorer carries row 0, pinned byte-identical to
  `renderHiRes` in `dhgr_convert`; POM1 parity for that array is deliberately dropped.
- The 16-colour quantisers' `kPalette` RGB values equal `Apple2Display::kLoResPalette`, cross-pinned in
  `dhgr_paint_model`.
