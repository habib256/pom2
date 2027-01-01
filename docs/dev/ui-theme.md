# Theme and UI scaling

What the colour ramp means, and how zoom and DPI are applied without compounding.

Files: `src/Pom2Theme.h`, `src/Pom2Theme.cpp`, `src/MainWindow_Appearance.cpp`

`Pom2Theme` owns the whole ImGui look: colour palette, widget geometry and the
scale chain.

## Colours

- **Opaque backgrounds are a requirement, not a taste**: every background in the
  palette is alpha 1.0. The stock dark theme's `WindowBg` at 0.94 is invisible
  over a black boot screen, but over a running HGR game the content behind bleeds
  through. The one temporary exception is the floating CRT panel during a slider
  drag (UI-014), which lowers its draw-list alpha, not the palette:
  [ui-crt-panel.md](ui-crt-panel.md).
- **The surface ramp's order carries meaning**: `kBg0` window → `kBg1` popup →
  `kBgBar` menu bar → `kBg2/3/4` raised (frames, buttons, tabs, in hover/active
  order). Popups sit *below* frames, otherwise a slider inside a menu has no
  visible track; frames match buttons, so "interactive surface" is one step.
- **Accents are phosphor colours** (amber default, P31 green, cold blue, slate),
  persisted as `ui_accent`. Accent is reserved for *state* (checked, selected,
  active, focused title bar); buttons stay neutral.
- `verticalRule()` and `indicatorDot()` live here so the toolbar and status bar
  share one visual language. A literal `"|"` inherits the text colour and baseline
  and reads as content.

## Scaling contract

- **`applyTheme(accent, uiScale, dpiScale)` rebuilds the style from a
  default-constructed `ImGuiStyle` every call.** `ScaleAllSizes()` is *cumulative*
  (it multiplies live values and folds the factor into `_MainScale`), so
  re-theming a live style compounds the padding. The call is idempotent, so every
  zoom path (the View ▸ Interface slider, applied when it is let go; Zoom in /
  out; the palette) can re-apply it freely.
- Geometry scales by `uiScale × dpiScale`; fonts go through
  `style.FontScaleMain` / `FontScaleDpi`, which ImGui 1.92's dynamic font system
  applies at draw time: **no atlas rebuild** on a scale change.
- **DPI source: `ImGui_ImplGlfw_GetContentScaleForWindow(window)`, not
  `glfwGetWindowContentScale`.** On macOS, Wayland and Android the framebuffer is
  already larger than the window and ImGui's `DisplayFramebufferScale` path
  handles it; in the browser the canvas's backing store stays in CSS pixels
  (`main.cpp`, no `GLFW_SCALE_TO_MONITOR`) and the compositor enlarges the whole
  canvas. The helper returns 1.0f on all of them; GLFW directly reports 2.0 on a
  2x macOS or Wayland screen and scales the UI twice.
- The helper also preserves the 0.0 that virtual/accessibility monitors report
  (imgui #7902); `MainWindow::setDpiScale` clamps it back to 1.
- Call it only *after* `ImGui_ImplGlfw_InitForOpenGL`: the Wayland branch reads
  backend data.

Floating windows keep absolute positions in `imgui.ini`, so a zoom change does not
rearrange them; docked windows follow the work area
([ui-docking.md](ui-docking.md)). A View ▸ Layout preset rebuilds the docking.
