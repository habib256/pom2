# VidHD bug hunt — 2026-12-06

The review followed VidHD colour writes through the slot bus, the raster
history, the compositor, and the Control Panel. It exercised transitions
that change the colour register while rendering depends on an earlier value,
and two-card monitor routing.

| Reproduced defect | Fix |
|---|---|
| A guest tint split followed by a store of `$F0` lost the upper tint in AppleWin TV and in the composite MIXED band. The decoder gate read the live register even though the tint painter read the frame's raster history. | `Apple2Display::frameHasCardTextTint` checks the painted frame. AppleWin's raw text mask uses the tint for each line. |
| The HDTV preference requested crisp MIXED text, but the NTSC colour decision in `computeBurstResponse` ignored it. | Apply the same card rule to the colour decision and the AppleWin band decoder. |
| A Control Panel border change erased the guest's text bands, and a background change erased the guest's border bands. | Restart the history of the edited register. |
| A backwards cycle change followed by a write to the other colour register left future stores in the beam history. | `VidHDCard::record` checks both histories for a backwards jump and rebases them together. |
| With UltraTerm as the primary source and VidHD as the alternate, `publishCardBorderRows` used VidHD's colour with the primary source's default border geometry. | Use the geometry of the card supplying the border, with primary-source priority. |

`vidhd_card` also exercises both eviction limits and verifies that the newest
discarded store becomes the base colour. The old vector moved every surviving
store on front eviction. The queue discards the front entry directly.

The new assertions produced nine failures against the pre-fix macOS core.
Nine rebuilt CTest cases passed with the fixes, including `vidhd_card`,
`session_cards`, `colour_burst_pipelines`, `oe_demod_gpu_cpu_parity`,
`display_golden_hash`, and `bench_identity`. Existing VidHD cases cover three
raster bands, the pause latch, the snapshot registers and phosphors, and the
SHR picture. Physical captures would settle the remaining questions about
sub-line colour changes and border dimensions.
