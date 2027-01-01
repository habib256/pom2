# 4play: four digital joysticks (`FourPlayCard`)

What the 4play card answers on the bus, and who writes its bytes.

Files: `src/FourPlayCard.h/.cpp`. Port of MAME `src/devices/bus/a2bus/4play.cpp`.

One byte per player at `$C0nX`, no timing and no calibration, where the Apple II's analogue game
port carries two paddles and needs an RC discharge timed (`$C064-$C067`). **Modern homebrew, not
period hardware** (Lukazi, 2016; MAME's header links the blog): the software that uses it is the
current Apple II scene.

The whole device is one read decode, with no write side, no ROM and no state. A0 and A1 pick
player 1-4; A2 and A3 do not reach the card, so `$C0n4`-`$C0nF` repeat the four players ([B]
Lukazi's RevB schematic, 74LS138 IC5; MAME answers `$FF` there and AppleWin the floating bus).

| bit | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|---|---|---|---|---|---|---|---|
| | B1 | B2 | *always 1* | B3 | right | left | down | up |

[B] Lukazi's RevB page: "Trigger1 : Trigger2 : Not Used (always high) : Trigger3 : Right : Left :
Down : Up"; [D] `4play.cpp:41-50 @ mame0289`.

**Trap**: everything is active HIGH **except bit 5** (`IP_ACTIVE_LOW IPT_UNKNOWN`), which reads
back set. An untouched stick is `$20`, not `$00`; a test that assumed zero would pass against a
card that never updates.

**Threading follows `PaddleInputs`**: the four bytes are `std::atomic`; the UI thread writes them
from `pollJoystickAndPushToMemory`, the CPU worker reads them in `deviceSelectRead`, and neither
takes `stateMutex`. Host pads 1-4 map to players 1-4 in order, a 0.5 gate turning each analogue
stick into directions. The pad bound to the analogue game port keeps that job too.

**Deliberately not in the snapshot.** Joystick position is host input, like the game-port paddles:
a rewind must not put somebody's thumb back where it was. `onReset()` is an explicit no-op for the
same reason.

Pinned by `fourplay_card`: the bit layout with the active-low bit, four independent players,
out-of-range players ignored rather than smearing into a neighbour, offsets 4-15 repeating the four players, and the
whole again through a real `SlotBus` at `$C0C0-$C0CF`.
