# Two-finger pinch zoom

Where each host's pinch gesture arrives, how it becomes one event, and which view takes it.

Files: `src/PinchZoom.h`, `src/PinchZoom_ImGui.cpp`, `src/PinchZoomHost.cpp`, `src/PinchZoomHost_mac.mm`, `wasm/pinch_zoom.js`, `src/main.cpp`

A pinch on a touchpad or touch screen zooms the view under the fingers, about the
fingers, as the wheel zooms about the pointer. GLFW forwards no pinch on any
platform, so each host is tapped where its gesture arrives, and all feed ONE
portable event (a natural-log scale delta, and the focal point in window
coordinates when the source knows it) into `pom2::pinch::router()`.

**Main thread only**: GLFW callbacks, AppKit monitors, the Win32 window procedure
and Emscripten's DOM callbacks all run there, so nothing is locked.

## Sources

| Host | Source | File |
|---|---|---|
| macOS trackpad | `NSEventTypeMagnify` via a local `NSEvent` monitor (GLFW's content view drops it); `NSEventTypeSmartMagnify` (two-finger double tap) = back to fit. A two-finger scroll is a different event type and never passes through the monitor | `PinchZoomHost_mac.mm` |
| Windows precision touchpad | `WM_MOUSEWHEEL` with `MK_CONTROL`, read off the message by a window procedure chained in front of GLFW's and ImGui's — whether the driver also injects a Ctrl key press is not relied on — and swallowed | `PinchZoomHost.cpp` |
| Windows touch screen | `WM_GESTURE` / `GID_ZOOM` (GLFW registers no touch window, so the default gestures arrive; `SetGestureConfig` asks for `GC_ZOOM` all the same); ratio of finger distances, centre via `ScreenToClient` | `PinchZoomHost.cpp` |
| Browser, Chrome / Firefox / Edge trackpad | `wheel` with `ctrlKey`, diverted in `main.cpp`'s wheel callback (`domCtrlWheelToLog`: the browser's own `exp(-dy/100)`, one event capped at 25 px) | `main.cpp`, `wasm/pinch_zoom.js` (cancels the page zoom) |
| Browser, Safari | `gesturestart/change/end`, cumulative `scale` | `wasm/pinch_zoom.js` → `pom2_pinch_zoom` |
| Browser, tablet / phone | two `targetTouches` on the canvas; their moves are kept from Emscripten's GLFW so the first finger is not also a mouse drag, and the left button GLFW pressed for that finger is released off every widget as the second lands (`pom2_pinch_touch_begin` → `Router::cancelPress`: `ClearActiveID`, then the pointer moved off and the release queued, which ImGui processes in that order), so lifting the fingers clicks nothing | `wasm/pinch_zoom.js` → `pom2_pinch_zoom` |
| Any host | ImGui's Ctrl + wheel (**Cmd + wheel on macOS**, where ImGui swaps the two), converted after `NewFrame` and cleared from `io.MouseWheel`. ImGui never scrolls with its Ctrl down, so it zooms without scrolling | `PinchZoom_ImGui.cpp` |

- On a browser touch screen, lifting a finger or cancelling a contact while two
  fingers remain makes their current distance the reference; zoom resumes when
  they move closer or farther apart.
- **Linux has no native source**: X11 carries no pinch and GLFW does not expose
  Wayland's `pointer-gestures`. A touchpad driver that synthesises Ctrl+wheel (some
  libinput + XWayland setups, several desktop settings) reaches the shared
  Ctrl+wheel path; a touch screen does not zoom.

## Policy (`PinchZoom.h`, GLFW- and ImGui-free)

- Every event of a frame sums into one gesture; the last focal point wins (the
  pointer when none was given); a gesture no view took is dropped at the next
  frame.
- One event and one frame are clamped to ×4; NaN and infinities are refused.
- One Ctrl+wheel notch is ×1.25, the step of the heatmap's own wheel.
  `LadderAccumulator` turns the continuous gesture into rungs of a discrete zoom
  (a rung per ×1.25, remainder carried, reset on reversal).
- The sign is the platform's (fingers apart zoom in); **`pinch_zoom_inverted`**
  (View ▸ Interface ▸ Zoom ▸ Reverse the pinch direction; default off) flips it.

## Target

`pinchZoomNewFrame()` resolves the window under the focal point with ImGui's own
`FindHoveredWindowEx` (front to back, child windows included; nothing behind an
open modal) and records it with its parents. A view calls
`pinchZoomTake(min, max, g)` once a frame from inside the window it draws in: it
gets the gesture only if that window is on the chain AND its rect contains the
point, and only the first such caller does. A rect alone would hand the gesture to
a panel hidden behind a floating window.

| View | Effect |
|---|---|
| Memory heatmap | `zoomAt` about the fingers; not over its minimap |
| HGR/DHGR Paint editor | its 1×-16× ladder, through `IHgrPaintHost::takePinch` (a virtual POM1's host leaves at its default) |
| Sprite editor | cell size, same virtual |
| Beam Inspector | leaves Fit, scrolls to keep the point |
| ImageWriter paper | Fit width → 25 %-200 % ladder |
| 3D voxel view | a dolly |
| Apple II Screen, Card Monitor, keyboard panel | none: they size themselves to their panel |

## Tests

- `pinch_zoom_policy`: everything below the platform hooks.
- `heatmap_ui_probe` (`EXCLUDE_FROM_ALL`, built by `probes`, run by no ctest or CI
  job) pushes pinches into the router: the heatmap zooms about them, ignores one
  aimed at its toolbar, takes a Ctrl+wheel once (×1.25, not the map's own wheel
  step on top), and a pinch begun over a press does not end as a click (fails
  without `cancelPress`).
- **Not run on their hardware**: the Windows window procedure (compiled with MinGW
  `-Wall -Wextra -Werror`) and the browser script (`main.cpp` and the exports
  compiled with emcc).
- Known limit: a brush dot the first finger's PRESS already painted stays; only the
  release is cancelled.
