# Pointer capture ("mouse grab")

When the host pointer is captured for the emulated mouse, every way in and out, and what changes meanwhile.

Files: `src/MouseGrab.h`, `src/MainWindow_MouseInput.cpp`, `src/keyboard/KeyRouting.h`, `src/MainWindow_StatusBar.cpp`

Every mouse POM2 models (the MAME and AppleWin cards, the //c IOU mouse) is a **relative** quadrature device. Uncaptured,
the host pointer hits the edge of the screen widget long before the guest cursor reaches the edge of its firmware clamp
window: every further delta is dropped and the guest cursor can end up unable to reach a menu bar. `GLFW_CURSOR_DISABLED`
hides the OS cursor and unbounds the reported position, so deltas keep flowing.
`glfwSetInputMode(GLFW_RAW_MOUSE_MOTION)` goes with it on native (the desktop's acceleration curve is tuned for a
screen-sized target; the browser's pointer lock already delivers raw `movementX/Y`).

## In

`Ctrl+Alt+G`, a **middle click**, View ▸ Capture mouse, or `view.mousegrab` in the palette.

**A left click never captures**: the guest cursor is not under the host pointer, so a capturing click would have to be
swallowed; an ordinary click would vanish and change what every later click meant. `mouse_click_to_grab` keys in an
existing `state.cfg` are never read.

`shouldToggleGrab` refuses to *capture* without a card, and under the 3D voxel view, where middle-drag pans the camera.
It never refuses to *release*: an escape hatch any state can block is not one.

## Out

- `Ctrl+Alt+G`: a global chord in `keyboard/KeyRouting.h`, routed past the ImGui capture gate, and tested in `onKey`
  above the Ctrl-letter path that would inject $07.
- **Middle click.**
- Window focus loss (`glfw_window_focus_callback`).
- **Leaving kiosk for the windowed GUI** (`setKioskModeRuntime`, first thing in the else branch): a captured pointer
  costs nothing in kiosk, but in the GUI it costs the user their menus and panels. Doing it before the monitor change also keeps a `GLFW_CURSOR_DISABLED`
  pointer out of the full-screen → windowed transition the OS re-warps it across.
- The card going away: `render()` releases when `mouseCoordinator_->capture().plugged()` is false, outside kiosk, which
  covers slot config, profile switch and snapshot restore at once.

**Entering** kiosk leaves the grab alone: a full-screen game wants the mouse.

## While captured

- **Nothing is drawn on the emulated screen.** Capture is reachable only by the gestures that leave it, Alt+Enter,
  View ▸ Capture mouse and the palette, so whoever is captured knows the way out. The indicator is the status bar's
  `GRAB` chip, with the way out spelled out beside it for 30 s (`mouseGrabHintUntil_`).
- `ImGuiConfigFlags_NoMouse` is set: io.MousePos tracks the virtual cursor and would hover panels the user cannot see.
  The GLFW backend skips its own cursor-shape updates under `GLFW_CURSOR_DISABLED` (`ImGui_ImplGlfw_UpdateMouseCursor`),
  so the two never fight over the input mode.
- The AppleWin **absolute closed-loop sync is off** (a virtual position projects onto nothing): capture is always the
  relative path.
- Both edges reset `mouseInited` and the sub-pixel accumulators; leaving clears a held button so the guest cannot be
  stranded with one down.

A grab is host-side only, like kiosk: the machine never sees it, so nothing about it is snapshotted. The policy is
GLFW-free, so `mouse_grab_policy` pins it with no windowing stack; `MainWindow_MouseInput.cpp` static_asserts its
mirrored GLFW tokens against the real header.
