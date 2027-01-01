# CRT settings per monitor

How each CRT knob is resolved, stored and shown, and which renderer reads it on which display mode.

Files: `src/CrtPresets.h`, `src/CrtPanelPolicy.h`, `src/crtsettings/CrtSettings_ImGui.cpp`, `src/MainWindow_CrtPanel.cpp`, `src/MainWindow_Screen.cpp`

Related: [glass pass](display-crt-glass.md), [composite shader](display-composite-oe.md).

## Layers (`CrtPresets.h`)

    value = the user's override for (this monitor, this field), if any
          ; else the monitor's built-in preset.

`CrtPresets.h` is the policy — pure, no GL, no settings file, tested by
`crt_presets`. A *monitor* is one `Apple2Display::HiResMode`; a *field* is one of
the seventeen glass knobs.

- **Why layers**: one set of values for every mode means tuning the green tube
  detunes the colour set, and a "look preset" that overwrites the whole block on
  one click loses the user's tuning.
- **Overrides are sparse**: moving the scanlines on the amber monitor stores
  `crt_amber_scanlines` and nothing else. A field put back to its preset
  (right-click on the control) leaves **no key**, so a preset that improves in a
  later release reaches every field the user never touched. An override equal to
  today's preset is still an override — the user's choice, it survives a change
  of the preset.
- **One invariant**: the parameters the processors run on
  (`ntscFx->getParams()`) are always `Overrides::resolve(current monitor)`.
  Nothing writes a look into them directly, or the next change of display mode
  would lose it. `MainWindow::syncCrtMonitor` runs at the top of
  `drawScreenImage`, so the look follows the mode whoever changed it (menu,
  palette, CLI, AI control server).
- **Keys**: `crt_<monitor>_<field>`, monitors `ntsc`, `medium`, `4bit`,
  `chatmauve`, `oe`, `oecpu`, `white`, `green`, `amber`, `applewin`. They are
  built at run time, so `tools/check_settings_keys.sh` does not see them; the
  flag `crt_per_monitor` is the literal it does see.
- **Global, not per monitor**: `ntsc_pal`, `ntsc_text_sharp` and
  `ntsc_mixed_text` describe the machine and its decoder rather than a look.
- **The presets are grade [F].** Every monitor is POM2's long-standing default;
  the three monochrome ones add a glow (0.30 green and amber, 0.20 white). No
  photograph and no measurement stands behind those numbers. Settled by:
  photographs of each monitor at a known exposure. Casso's own preset values were
  not taken — they are tuned for a different shader chain.
- **Carry-over from the old global keys**, once (`MainWindow::loadCrtSettings`,
  flag `crt_per_monitor`): each legacy `ntsc_*` value that differs from the
  default becomes an override on **every** monitor and the legacy key is erased;
  a value still at its default becomes nothing. An upgrading user sees one change
  they did not ask for: the glow on the monochrome monitors.
- **Browser**: the cap on the barrel (0.03) is applied to what is *shown*, never
  to what is stored; the browser's Curvature slider stops at 0.03 too, so it
  cannot be dragged to a value that snaps back.

## What acts where

The window is `crtsettings/CrtSettings_ImGui.cpp` (Display → CRT Settings). Which
control it draws, greys or leaves out on the mode on screen is `CrtPanelPolicy.h`
(pure, `crt_panel_policy`). **A control the window shows must change the picture;
one it hides must not.** Two tests measure the renderers against that table:

- `crt_panel_wiring` renders each knob the renderer reads at two values (the
  MIXED text choice at its three) on every display mode, on an NTSC and a PAL //e
  (174 cases);
- `crt_glass_knobs` (GL) does the same for the seventeen glass-pass knobs.

| Control (group) | Read by | Acts on | Kept |
|---|---|---|---|
| Monitor II frame (header) | `drawScreenImage` (`bezel`) | every mode, glass on or off; not under the 3D view | `monitor_artwork`, at quit |
| CRT effects (header) | `drawScreenImage` | every mode: the glass pass runs or not | `crt_effects_enabled`, at quit |
| Monitor, PAL //e (Signal) | `Apple2Display::setPalMonitor` → `computeBurstResponse` | a PAL //e through a composite colour mode, on beam-synchronised lines | `pal_monitor`, at once |
| Monitor, NTSC (Signal, a line of text) | — (one model) | every other machine through a composite colour mode | — |
| Cross-colour (Signal) | `setCrossColour` → `paintPendingBurst`, `renderCompositeOeCpu` | a PAL //e, composite colour modes, trap-out lines | `pal_cross_colour`, at once |
| PAL decoding (delay line) (Signal) | `NtscParams::palMode` → shader `uPalMode`, `OeDemodParams::palMode` | the two OpenEmulator modes | `ntsc_pal`, at quit |
| Crisp full-screen TEXT (Signal) | `textSharp` → `processScreen` (`ScreenEffects.cpp`), `render()` | the two OpenEmulator modes, a frame in TEXT only | `ntsc_text_sharp`, at quit |
| MIXED text (Signal, three choices) | `mixedText` → `mixedTextDots_`; the tables' `colourMixedBandFromTable` | every composite colour mode (OpenEmulator x2, AppleWin, the colour tables), not on a PAL //e; its default is each mode's own way, so "Coloured" moves only the tables and "Crisp" only the decoders | `ntsc_mixed_text`, at quit |
| Brightness, Contrast, Saturation, Cable bandwidth (Picture) | glass pass | every mode, glass on | `crt_<monitor>_*`, at quit |
| Hue, Sharpness (Picture) | OpenEmulator modes: the decoder (glass handed 0 / 0.5); else the glass pass | OE: always (Sharpness only above 0.5, "Colour sharpness"); others: glass on | `crt_<monitor>_*`, at quit |
| Scanlines … Luminance gain (Glass, 11 controls) | glass pass | every mode, glass on; Mask strength needs a mask, Glow radius/threshold a glow | `crt_<monitor>_*`, at quit |

- Hue is a quarter turn at ±0.5 (`hue·π`).
- Of the two OpenEmulator modes only the GPU one has a shader, so only it can
  carry the shader warning.
- Nothing outside the desktop window reads these values: the SDK
  (`Pom2Core::renderFrame`) sets the PAL delay line from the machine and leaves
  the rest at the decoder's defaults, and the libretro core has its own core
  options and slang shaders.
