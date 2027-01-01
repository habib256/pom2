# CRT Settings window

How the CRT Settings window is laid out, and the UI rules its controls follow. What each control acts on and where it is stored: [CRT settings per monitor](display-crt-settings.md).

Files: `src/crtsettings/CrtSettings_ImGui.cpp`, `src/MainWindow_CrtPanel.cpp`, `src/CrtPanelPolicy.h`, `src/UserLayouts.h`

`pom2::renderCrtSettingsWindow` draws it; `MainWindow::renderNtscSettingsWindow`
feeds and applies it. `crt_settings_ui_probe` draws it off screen per family of
display mode.

## Groups, top to bottom

- **Header**: "Display mode:" with the Display menu's name, then one sentence on
  how that mode makes colour (`crtpanel::familyText`: decoded from the signal
  (OpenEmulator or AppleWin), a colour table, monochrome, RGB), because that
  decides which controls exist below; the CRT effects switch; the Monitor II
  frame tick (acts with the glass off; greyed under the 3D view); the shader
  warning, only on the GPU OpenEmulator mode and only once its shader failed
  (`NtscPostProcessor::failed`).
- **Signal (all display modes)**: the monitor (a PAL //e: the PAL monitor combo
  and Cross-colour; any other machine: its one NTSC monitor, named, not chosen),
  PAL decoding (delay line), Crisp full-screen TEXT, MIXED text (a combo of
  three; while on its default, one line says what that default is for this mode).
  Each only where something reads it; none needs the glass. Absent on monochrome
  and RGB.
- **Picture (this display mode)**: Brightness, Contrast, Saturation, Hue,
  Sharpness (named "Colour sharpness", 0.50-1.00, on the OpenEmulator modes),
  Cable bandwidth.
- **Glass (this display mode)**: Scanlines, Shadow mask, Mask strength,
  Curvature, Vignette, Glow, Glow radius, Glow threshold, Persistence, Phosphor
  gamma, Luminance gain. With the CRT effects off, Picture and Glass grey out
  under one sentence, except Hue and Colour sharpness on the OpenEmulator modes,
  which are the decoder's.
- **Footer**: "Back to this display mode's preset" with the count of what it
  would reset, and one sentence on what is kept where: Picture and Glass per
  display mode, Signal shared.

## Rules

- A control that cannot act on the mode on screen is not drawn; one that could
  but does not now is greyed and says why on hover.
- **No look-preset row and no global "Reset to defaults"**: one click that
  overwrites the whole glass block makes the panel's state hard to reason about.
  Each display mode has its own built-in preset; a moved control is stored for
  that monitor alone; right-click puts that one control back.
- **Default barrel is `0.02`** (`NtscParams::barrel`, `NtscParams.h`): a hint of
  tube curvature; `0.05` is a visible warp.
- **Labels lead the controls** (`SliderFloat` puts them on the right, and clips
  the longest): `TextUnformatted(label)` + `SameLine(labelW)` +
  `SetNextItemWidth(-FLT_MIN)`, the combos included. `labelW` is *measured* from
  the widest label so it survives the UI zoom.
- Two decimals, not three: `0.055` on a perceptual knob is false precision.
- **The window fades while one of its sliders is mouse-dragged**, floating panels
  only: its vertices use 25% of their normal alpha, except the active label/slider
  row. Applied after drawing, so the background and title bar also fade without
  changing global style or popup opacity. The next frame rebuilds the draw list:
  release, collapse and close need no persistent fade state. Docked panels and
  slider temporary-text input are excluded.

## The window's name is its identity

It is named `CRT Settings` (`kCrtSettingsWindowName`); older files say "CRT
Settings (Composite NTSC)". A window's name is its key in `imgui.ini` and in kept
layouts, so every layout text is read through `layouts::renameLegacyWindows`
(`UserLayouts.h`): `imgui.ini` at start-up (`main.cpp`, loaded from memory on
every host) and a personal layout when it is applied. The renamed window keeps
its old place. Pinned by `user_layouts`.
