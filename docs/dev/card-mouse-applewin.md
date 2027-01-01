# AppleMouse II card, AppleWin HLE (`mouseaw`)

How the mouse card that needs no MCU ROM answers the firmware: its commands, its deviations from AppleWin, and when its interrupt fires.

Files: `src/MouseCardAppleWin.h`, `src/MouseCardAppleWin.cpp`, `src/MC6821.h`, `src/MC6821.cpp`, `src/SlotCardFactory.cpp`

Derived from [D] AppleWin `source/MouseInterface.cpp` (CMouseInterface; revision at the head of `MouseCardAppleWin.h`).
Same SlotPeripheral, same `setHostMouse(rawX,rawY,button)` plumbing and **same slot EPROM** (`mouse_341-0270-c.bin`) as
the low-level card, but **no MCU program ROM** (`mouse_341-0269.bin`): the 68705P3 side is a C++ command-byte state
machine. Mutually exclusive with [`mouse`](card-mouse.md), which also explains the slot 4 rule.

## Protocol

From AppleWin's `OnCommand`/`OnWrite`; the opcode is the high nibble of the first command byte.

```
$00 MOUSE_SET     1 B   set mode (MOUSE_ON / INT_VBL / INT_BUTTON / INT_MOVEMENT)
$10 MOUSE_READ    6 B   reply Xlo, Xhi, Ylo, Yhi, status
$20 MOUSE_SERV    2 B   pending-IRQ source + CpuIrqDeassert
$30 MOUSE_CLEAR   1 B   position to 0; a pending interrupt stays (not AppleWin's rule)
$40 MOUSE_POS     5 B   set absolute position (X16, Y16)
$50 MOUSE_INIT    3 B   clamp 0..1023, position = 0, canned $FF reply
$60 MOUSE_CLAMP   5 B   set X or Y clamp window (cmd byte bit 0 = axis)
$70 MOUSE_HOME    1 B   re-home to (iMinX, iMinY), the top-left of the CLAMPING window
$90 MOUSE_TIME    1..4 B TIMEDATA: bit 0 = 50 Hz, else 60, at the next INIT
$F0 MCU memory    3 B (GETCLAMP)
```

**Deliberate deviations from AppleWin**: HOMEMOUSE, CLEARMOUSE, `$F0`, TIMEDATA's rate, the //c INITMOUSE skip, the
clamp window and the interrupt timing. HOMEMOUSE follows Apple's definition, not (0,0); the two agree only while the
clamp is still the power-on 0..1023.

PIA port B is a 2-line handshake (AppleWin `On6821_B`): BIT5 (PB5) = write strobe (firmware → "MCU"), BIT4 (PB4) = read
strobe. BIT6/BIT7 are driven back to the firmware for its poll loops. BIT1..BIT3 still select the slot-ROM bank
(`bank = (by6821B << 7) & 0x0700`).

## Movement flags

[C] MCU 341-0269 sets two movement flags **before** clamping. READMOUSE consumes the flag in `$5A`. The timer consumes
`$5B` and accumulates the enabled interrupt sources in `$5C` until SERVEMOUSE. So a move against a stop counts, as does
a return to the original point between two polls of the timer if both steps reached the MCU. The low-level card supplies
direction on each gate transition, including falling edges. ROM offsets and regression cases:
[bug-hunt-2026-12-20](../audits/bug-hunt-2026-12-20.md).

## Interrupt timing

`OnMouseEvent(true)` fires once per frame (`setVblCycles`: 17030 = 262 × 65 NTSC, 20280 = 312 × 65 PAL) **on the beam's
VBL edge** whenever the rate in force matches the standard.

- **On a PAL machine the default is TN Mouse #2's 60 Hz**, which runs on the card's own timer (machine time, cpuHz/60),
  not on the beam. A program that asks for 50 Hz with TIMEDATA (`$90|1`) gets the beam edge.
- The edge is scanline 192 of the frame `Memory` places with `cycleCounter % frameCycles`, read through
  `SlotBus::cycleCounterRef` (one load + two compares per `advanceCycles`; the division runs once a frame in
  `serviceVbl`). It must not count from the card's `onReset`: the interrupt would land on a random scanline that moves
  on every Ctrl-Reset. AppleWin raises it from its video VBL hook.
- Reset, plug, `setVblCycles` and a snapshot restore only mark it unphased: the next tick re-derives the edge from the
  clock, and a clock jump never fires a spurious VBL.
- The low-level `mouse` card differs by design: its VBL is the 68705's own timer, phased by the firmware's INITMOUSE
  VBLBAR calibration as on the real card.
- `pollHostInput` drains the atomic shadow each `advanceCycles`; motion and buttons are banked, and the IRQ is raised
  only at the card's tick (`onMouseEvent`, [C] 341-0269 `$67D-$6BF`).
- `CpuIrqAssert(IS_MOUSE)` → `assertIrq(true)`; `CpuIrqDeassert` (in MOUSE_SERV) → `assertIrq(false)`.

## On a //c-class profile

The //c default is the native [IOU mouse](input-iic-mouse.md). When `mouseaw` is constructed explicitly there,
`SlotCardFactory` enables `setIicHost`: the card substitutes for the on-board IOU firmware through the `$C400` ROM window.

The 341-0270-C INITMOUSE calibration at EPROM `$0226` waits for the IIe's live VBLBAR signal, but the //c's `$C019` is
latched VBLINT, so 816Paint and DeskTop would hang at `$C42B`. For that identified instruction sequence only, bank-2
reads expose `JMP $Cn35` over the first three bytes, skipping the wait and keeping the rest of INITMOUSE. The HLE MCU
uses `setVblCycles` and needs no beam calibration. The ROM array/file and the motherboard's VBLINT semantics are untouched.

## Tests

| Test | Pins |
|---|---|
| `mouse_card_applewin_smoke` | slot-ROM bank-select round trip, size/missing-file rejection, BIT5 strobe → `OnCommand` (MOUSE_INIT writes the canned $FF to PRA) |
| same, `test_vbl_irq_locked_to_beam` | first VBL IRQ on line 192 ±1 after a reset or restore at seven beam phases, NTSC and PAL, cross-checked against `$C019` |
| `iic_mouse_firmware` | the production factory and real firmware on IIe, //c ROM 0/255, //c+ and PAL, with mouse input and VBLINT pending across INITMOUSE |
