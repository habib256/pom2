# Joystick, paddles and the game port

What the game port reads with and without a controller, how a host pad becomes paddles and buttons, and the paddle timing constants.

Files: `src/PaddleInputs.h`, `src/JoystickInput.h`, `src/JoystickInput.cpp`, `src/joystickpanel/`, `src/MainWindow_Joystick.cpp`, `src/MainWindow_JoystickInput.cpp`

Host mouse buttons as fire buttons: [input-mouse-fire-buttons.md](input-mouse-fire-buttons.md). Keys that reach the game
port and the settings' defaults: [machine reference](../machine-reference.md).

## Game port wiring (`PaddleInputs.h`, the slow `$C06x` path)

| Case | Reads |
|---|---|
| `game_port_connected` off (default on) | every paddle 255 (the 558 never times out on an open pot); a ][ / ][+'s PB0/PB1 read pressed, their pull-downs are in the controller |
| ][+ Shift-key mods, `keyboard_shift_key_mod_ii` | SW2 = Shift; PADDL2/3 = Shift/Ctrl (Zardax, the "lewis" Monitor); SW0/1 = Shift/Ctrl (Format-II, Sandy's). Every wire active low (`a2kbd.h`) |
| `game_port_third_button` (default off) | 0 at rest, 1 pressed: Apple's documented wiring. Without it PB2 floats high |

- [B] The //e has 470 Ω pull-downs on the keyboard, shared with the Apple keys (Sather, *Understanding the Apple IIe*,
  pp. 7-7 and 7-10, page images).
- [D] MAME `apple2.cpp` flags_r L441-445 @ b2a182f0b7, "polls high if not connected, unlike IIe" (not yet in mame0289);
  `apple2e.cpp` L2162-2165 @ mame0289 `!is_device_connected()`. The three Shift wirings are MAME's.
- [B] Third button: IIe Technical Reference 1985 p. 190.
- The //e keeps its own SW2 setting.
- The third button travels in bit 6 of the last `sdkState` byte, clear in every older session or recording.

Pinned by `input_io_smoke`.

## Paddle RC timing

`PaddleInputs.h` (Memory keeps only the call): `$C064-$C067` read `0x80` while the stock cycles since the `$C070` strobe
are below `pulseCycles(value) = value × 11 + 2`.

| Constant | Origin |
|---|---|
| 11 | the Monitor's PREAD loop, one count per pass, ~10.78 µs (MAME's 10 800 ns to three figures) |
| +2 | Sather's `+ 100` Ω floor |
| 255 → 306 counts | the stop, where PREAD saturates: the end of a 150 kΩ pot (Sather: 3300 µs). A game with its own loop sees it; pinned by `input_io_smoke` |

- **Known gap**: on a //e that 100 Ω resistor sits between the capacitor and the transistor, so a paddle near zero can
  read 0 where a ][+ or a //c reads a small value ([B] Apple IIe Technical Note #6, text layer). POM2 gives every machine
  the same floor.
- Elapsed time is in STOCK cycles (`Memory::stockCyclesBetween`) because the 558 is an RC timer: an accelerator must not
  make the paddles read low.

## Host sources

`JoystickInput` polls all 16 GLFW slots each UI frame (hot-plug). Each paddle reads a **source** (`Binding::source`, keys
`joystick_source_pdl0..3`, codes `JoystickInput::Source`): none, stick 1/2 X/Y, L2/R2 or raw host axis 0..7. Default:
stick 1 → PADL(0/1), the Apple II joystick, and stick 2 → PADL(2/3).

- **Mapped pads** (GLFW / SDL DB, or the browser's `standard` layout): sticks and triggers come from the mapping. Browser
  L2/R2 are analog buttons 6/7 rescaled to −1..+1.
- **Unmapped pads**: `resolveRawSticks` takes the first four raw axes that do not rest low as the two sticks, and the
  first two that do as L2/R2. A pad's first sample (`seedRestingAxes`) is its rest position; an axis at < −0.75 then is a
  trigger.
- The panel's **Detect** picks the raw axis that moves furthest (> 0.5) from where it sat when the button was clicked.
- Inversion is per paddle; each pair goes through the same deadzone/square-gate transform.

## Stick to paddles (`stickToPaddles()`, pure static)

`paddleValue()` only reads the hardware and routes through it. Stages, in order:

1. **Invert.**
2. **Rescaled radial deadzone**: kill by magnitude (per-axis would notch the diagonals), then remap [dz..1] → [0..1]
   along the ray, so the reading is continuous across the engage threshold (a hard cutoff steps by ~12 counts).
3. **Axis-snap notch**: zero the small axis while it sits under `dz × |dominant|`, so 5 % cross-axis drift during a full
   single-axis push reads 128 instead of ~134. Diagonals have comparable components and are never notched.
4. **Square gate** (`applySquareGate`, default on, key `joystick_square_gate`, toggle in the Joystick panel): scale the
   vector along its own ray until its largest component hits the square edge, `s = mag / max(|x|,|y|)`. 45° → (1,1);
   pure-axis directions are untouched (`s = 1`).
5. `axisToPaddle01`: [-1..1] → 0..255, center 128.

**Why the square gate**: a modern stick rides in a *round* gate, so a full diagonal only reaches (~0.707, ~0.707), both
paddles top out near 217/255 at once and the four corners are unreachable. The original Apple II stick rode a *square*
gate, and some titles need its corners (full X **and** full Y = 255/255), for instance Wings of Fury's take-off.

Pinned by `joystick_square_gate`: gate, mapping and the full composition (deadzone-edge continuity, drift suppression,
gate-off, invert).

## In-game gamepad mapping (`JoystickInput::GamepadPlay`)

When the bound pad has a standard mapping (`play().valid`: GLFW/SDL on the desktop, the W3C `standard` layout in the
browser; one rule for both, `JoystickInput::playFromPad`, pinned by `joystick_navigation`), the analog stick stays the
paddles and the digital controls route as:

| Control | Apple II |
|---|---|
| Circle / Cross | PB0 / PB1 (`setPaddleButton`) |
| Square / Triangle | SPACE / RETURN, one `queueKey` per press |
| D-pad | arrow codes ←$08 →$15 ↑$0B ↓$0A, held as keys, so the machine's own encoder repeats them (`Keyboard.h` § Auto-repeat; a ][ / ][+ does not) |

Raw (unmapped) pads fall back to buttons 0/1/2 → PB0/1/2 only. All of it is suppressed while the kiosk menu is open, with
a swallow latch across the close (`Kiosk::suppressPad`; the menu: [cli-kiosk.md](cli-kiosk.md)).
