# Mouse buttons as paddle buttons

When a click of the host mouse presses PB0-PB2, and why it sometimes must not (issue #26).

Files: `src/MousePaddleButtons.h`, `src/MainWindow_JoystickInput.cpp`

For a desk with no game controller. The policy is GLFW-free and pinned by `mouse_paddle_buttons`;
`MainWindow::pollJoystickAndPushToMemory` only gathers the facts and ORs the result into the frame's one
`setPaddleButton` write per button. The browser build takes the same path: ImGui's mouse state and the screen hover are
the same there, and nothing here calls a GLFW entry point.

| Setting | Values | Default |
|---|---|---|
| `mouse_paddle_buttons` | `off` / `auto` / `on` | **auto** (an unknown value reads as auto, so a hand-edit typo cannot take the feature away) |
| `mouse_paddle_button_pb0..2` | `none` / `left` / `right` / `middle` | left / right / none |

UI: Machine ▸ Mouse buttons = fire buttons, and the same controls in the Joystick panel, with the live verdict
(`inactiveReason`).

## The game-port side, not `AppleKeyLatch`

PB0/PB1 are the Apple keys' wire on a //e, but the mouse stands in for a *controller's* fire button. Through
`setPaddleButton` it reaches a ][ / ][+ (which has no Apple keys, so `button0(iiPlus)` ignores that side), obeys
`game_port_connected`, and can carry PB2, which has no Apple key. The frame's single write is the OR of pad + keyboard
joystick + mouse, so no source can release another: the property `AppleKeyLatch.h` exists for holds by construction.

## When it is active

`on`, or `auto` with no bound pad *present* (`binding().hostIdx` and its `DeviceState::present`), or with "Mouse drives
paddles 0/1" on, where the mouse is the paddle (INPUT-003; `auto` keeps its buttons). Never while:

- the pointer is captured: the clicks are the Mouse Card's ([input-mouse-capture.md](input-mouse-capture.md));
- the **guest has switched a mouse on** (the AppleWin HLE card's mode register, else the MODE screen hole `$07F8+slot`
  bit 0, `MouseCoordinator::capture`);
- the kiosk menu or SNES MAX owns the port.

**Why the guest-mouse rule matters on a //e**: a mouse program reads Open-Apple+click as a modified click, so pressing
PB0 on every click would modify every click. A paddle game never turns the mouse on, so it gets the buttons with the
default map's Mouse Card still in slot 4: a Mouse Card merely plugged is not a reason to step aside.

**Trap**: the MODE hole is ordinary text RAM. A program that fills `$07F8+slot` with an odd byte without using a mouse
switches the feature off in `auto` and `on` alike, which is the safe direction; the AppleWin card, the default, reads
its own register.

## Where a press begins

A press counts only if the pointer was on the Apple II screen at the press edge, by ImGui's z-order-aware hover (never a
rect test, `MouseGrab.h`): a click on a panel, on a menu drawn over the screen, or a drag from a panel onto the screen is
not fire. It then stays down until released, even off the screen (under "Mouse drives paddles" the pointer runs past the
edge to hold the knob at its stop). If the feature turns off mid-press the press is dropped and needs a new one.

**Trap**: `renderFrame` clears `screenHovered_` before the game-port poll and `renderScreenWindow` sets it after, so a
poll of `screenHovered_` always reads false. The poll reads `screenHoveredLastFrame_`, saved just before the clear.

## Middle button

It is the capture toggle whenever a Mouse Card is plugged, and it pans the 3D voxel view. Those jobs win: a middle
mapping is inert there (the menu says so) rather than firing PB-n and capturing on the same click. Without a Mouse Card
it works as mapped. The defaults leave PB2 unmapped: it is the //e Shift-key mod's wire and a pad's third button, with
`button_[2]`'s grounding convention (`PaddleInputs.h`).
