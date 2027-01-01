# 3D voxel view

How is the screen rebuilt as cubes, where does it tap the colour pipeline, and what are its GL traps?

Files: `src/Voxel3DRenderer.h/.cpp`, `src/Mat4.h` (camera maths), `src/ScreenEffects.cpp` (`renderVoxelScreen`), `src/voxelsettings/VoxelSettings_ImGui.cpp` (panel), `MainWindow::drawScreenImage` (wiring).

MicroM8's **"Voxel Cube"** view: the screen as an **upright 4:3 slab** of cubes,
orbited by a camera. Display ▸ Extras ▸ "3D voxel view" (persisted
`show_3d_voxel`).

## Model

- Each pixel is one cube of the **same** base thickness, extruded toward the
  viewer on +Z ("Voxel Depth"). Height is **NOT** luminance: a height field spears
  bright pixels into spikes and lays the screen on the floor.
- `colorShift` (MicroM8's per-colour "Z-axis 3D offset", luminance-weighted, **on
  by default**) pops brighter pixels forward for pin-art relief.
- Column → world X, row → world Y (row 0 = top), a true 4:3 plane (width 2.0 ×
  height 1.5), so voxels keep the Apple II pixel shape.
- `mono` greys the output ("Voxel Cube Mono") and keeps the relief.
  `perColorDepth` replaces the smooth luminance depth with a **palette snap**:
  the nearest of the 16 lo-res colours (`kVoxelPalette`, a verbatim copy of the
  private `Apple2Display::kLoResPalette`) gives its brightness, a blocky relief
  closer to MicroM8's per-index Z table. The search is a 16-iteration loop in the
  vertex shader (per instance, not per pixel).

## A view-geometry layer, NOT a `HiResMode`

It consumes the decoded **colour** framebuffer (any HiResMode or NTSC demod) and
**taps the pipeline *before* the CrtEffectStack**: `pom2::processScreen`
(`ScreenEffects.cpp`) returns the decoded colour texture apart from the glassed
one (`ScreenFrame::colour` = `screenTexture`, or the OE demod output, with its own
size). The cubes never inherit scanlines, shadow mask or barrel warp, because CRT
glass on a flat screen and CRT glass smeared over 50k cubes look nothing alike:
the view composes with every colour mode and is **independent of the CRT effects**.

Wired in `MainWindow::drawScreenImage` just before the final `ImGui::Image`: when
on, `pom2::renderVoxelScreen(*voxel3d_, voxelCam_, frame.colour, …)` replaces the
flat blit (the CRT pass still runs for the flat fallback, then is discarded).

## Traps

- **Resolution = native.** `MainWindow` sets `gridW/gridH` from the live
  `display->width()/height()`, one voxel per Apple II pixel: 280 or 560 × 192; a
  card's picture at its own size (720 × 216 Videoterm, up to 1440 × 1024
  UltraTerm, a VidHD's 1000 rows folded to 200). `voxelDepth` and `colorShift`
  are in **cell-height units**, not world, so the look is the same at 280 and 560.
- **Present flip.** `ImGui::Image` shows `colorTex_` with v=0 at the top but GL
  renders y-up, a vertical mirror as in the 2D NTSC passes. The vertex shader
  pre-flips `gl_Position.y`.
- **Moiré and aliasing.** A `cubeFill < 1` gap leaves a dark grid that beats
  against the pixels, and 50k hard cube edges alias. Hence contiguous cubes
  (`cubeFill = 1.0`) **and** supersampling (`superSample`, default 3): the FBO is
  `ss`× the on-screen size, a mip chain is built, and ImGui's
  `LINEAR_MIPMAP_LINEAR` minify box-averages it. No MSAA resolve needed.
- **Small GPUs.** A supersampled FBO + 100k instanced cubes is brutal on browser
  and mobile GPUs.

| Build | `ss` max | FBO max | Grid |
|---|---|---|---|
| `POM2_GL_ES` (browser, GLES Raspberry Pi) | 2 | 2048² (drops the factor until it fits) | browser only (`__EMSCRIPTEN__`): `MainWindow` caps at 280 × 200, halving 560-wide DHGR |
| Native | 4 | 8192² | native |

## Renderer

Follows the `NtscPostProcessor` pattern (lazy entry-point loader, FBO + GL-state
save/restore) plus a **depth** attachment the 2D passes lack. A unit cube is drawn
`gridW*gridH` times with `glDrawElementsInstanced`. The vertex shader derives the
cell from `gl_InstanceID` and **samples the framebuffer in the vertex stage** for
colour. The fragment shader shades per face through **screen-space derivatives**
(`cross(dFdx,dFdy)`), so no normal attribute is needed: it stays on the single
location-0 `aPos` the shared shader helper binds. Instancing, vertex texture fetch
and derivatives are core in WebGL2/GLES3; no geometry shader.

## Camera

`Mat4.h` (header-only, no glm): column-major Mat4 (perspective / lookAt /
multiply) + `OrbitCamera` (azimuth / elevation / distance → view-projection).
Pure CPU, so it is unit-tested: the matrix layout is the classic source of a
black or garbled 3D view.

- Left-drag orbits; **middle-drag strafes** (`OrbitCamera::pan` slides the target
  across the camera's right/up plane, scaled to world units per pixel so the grab
  tracks 1:1); wheel zooms.
- Defaults frame the slab nearly head-on: azimuth 0.32, elevation 0.20, distance
  2.8, fovY ~40°. Elevation is clamped to ±1.5 rad, off the lookAt poles.
- Wired in `drawScreenImage` right after the `ImGui::Image` (the drag and wheel
  refer to that item), mutating `voxelCam_`.

## Settings panel

`renderVoxelSettingsWindow` (Display ▸ Extras ▸ "3D voxel settings…"): live
`voxelDepth` / `colorShift` / `cubeFill` / `superSample` / `ambient`, `mono` /
`perColorDepth`, Reset view / Reset settings. The renderer is owned from
settings-load (its constructor is GL-free), so the panel and the `voxel_*` keys
bind to `voxel3d_` before the view is first enabled. Grid resolution is not a knob.

Orbiting a rewound frame already works: the view samples the live framebuffer,
which the rewind restore updates. A dedicated "freeze + orbit" tie-in (P5) is
**deferred**: documentation and polish, no new plumbing.

## Tests

`voxel3d_math` (camera); `voxel3d_targets` (GL: a render-target size the driver
refuses is refused, and the previous size reallocated). The rendering itself is
verified by running the app (no golden hash).
