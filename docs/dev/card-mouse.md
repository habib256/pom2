# AppleMouse II card, low-level (`mouse`)

How the card that runs Apple's own two ROMs is emulated, why it belongs in slot 4, and how the host pointer drives it.

Files: `src/MouseCard.h`, `src/MouseCard.cpp`, `src/M68705P3.h`, `src/M68705P3.cpp`, `src/MC6821.h`, `src/MC6821.cpp`, `src/MouseSync.h`, `src/MouseCoordinator.h`, `src/MouseCoordinator.cpp`

Port of MAME `bus/a2bus/mouse.cpp` @ mame0289 (wiring sources at the head of `MouseCard.h`). The variant that needs
no MCU ROM is [card-mouse-applewin.md](card-mouse-applewin.md); the //c's on-board mouse is
[input-iic-mouse.md](input-iic-mouse.md). `mouse` is the preferred variant for fidelity (it runs Apple's ROMs
verbatim); `mouseaw` exists because the MCU ROM is not always available.

## Parts

| Part | Role |
|---|---|
| **M68705P3** MCU | Apple 341-0269, 2 KB program ROM. Paced at **½ the slot-bus clock** (never an accelerator's) by a fractional accumulator: the card's 2 MHz clock input is divided by 4 inside the 68705, so it retires 510 900 machine cycles a second |
| **MC6821** PIA | Bus side, `$C0n0-$C0n3` |
| **8516 EPROM** | 2 KB slot ROM, Apple 341-0270-c, banked into `$Cn00-$CnFF` by PIA port B bits 1-3: `bank = (PortB & 0x0E) << 7` |

Pacing check: `mouse_card_smoke` measures the VBL-mode interrupt with the real ROMs (59.8 Hz). An MCU run at 2× the bus
clock gives 240 Hz.

**ROM gating.** BOTH ROMs are required: `roms/mouse_341-0270-c.bin` and `roms/mouse_341-0269.bin`. The Slot Config UI
greys the entry when one is missing; `SlotCardFactory` refuses with a "ROMs missing" status.

## PIA ↔ MCU bridge

```
PIA PortA  ↔ MCU PortA            (bidir, pull-ups)
PIA PB4-7  ↔ MCU PC0-3
PIA PB1-3  → EPROM A8-10          (bank select)
MCU PB6    → slot IRQ (active low; cached, transitions only)
MCU PB7    ← mouse button (active low)
MCU PB0=X dir, PB1=X gate, PB2=Y dir, PB3=Y gate (quadrature)
```

POM2 labels the X pair lower-bit-first (X0=PB0=dir, X1=PB1=gate); Apple's schematic 050-0101-A and MAME's `mouse.cpp`
use the opposite digits (X1=0x01=dir, X0=0x02=gate). Same bits, same behaviour: only the label differs. The Y labels
match both. `updateAxis` is line-for-line MAME's `update_axis<>`.

**Not modelled** (firmware-invisible): the PAL16R4 chip-select sequencer U2A (its fuse map is known, `MouseCard.h` §
`beamOnSyncLine`); motion clamping (the MCU does it). PIA port B bit 0, the PAL's sync latch, reads 0 on line 191 only
(`beamOnSyncLine`): that is what INITMOUSE waits for on a ][ / ][+ before it starts the MCU's 60 Hz timer.

## The MCU timer comes from the EPROM's MOR byte

Not from a constant. A 68705 latches its Mask Option Register at `$0784` on start (`m68705.cpp:465-476 @ mame0289`
`device_start`, `:765-768 @ mame0289` `get_mask_options`). With `MOR_TOPT` (`$40`) set:

- MAME takes the **TIMER_MOR** path: the prescaler divisor is `MOR & MOR_PS`, and a TCR write can no longer reprogram
  the source or the divisor (`tcr_w`, `m68705.cpp:994-1015 @ mame0289`, only forces TIE).
- `tcr_r` returns with `TCR_PSC` **set** in MAME (`m68705.h:86 @ mame0289`). The sheet says all six low bits read 1
  ([B] MC68705P3 manual, Oct. 1984, p. 5-6), and POM2 does that.
- PSC "has no effect on the prescaler" ([B] the same manual, p. 5-7, page image), where MAME still clears it. POM2
  follows the sheet; invisible on the mouse card, whose divisor is 1. Pinned by `m68705_decode_smoke`.

The Apple mouse dump's MOR is `$40`: TOPT set, PS = 0, so the prescaler divides by **one**, not the TIMER_PGM path at
÷128 (the firmware only ever touches TCR bits 6 and 7). `configureTimerFromMor()` (`M68705P3.cpp`) reads the byte, and
`run()` returns `cycles - icount` so the 11-cycle interrupt vector charge is billed. `m68705_decode_smoke` measures the
period between two `$07F8` vectors and pins the two answers apart (256 vs 32768 MCU cycles).

## MC6821 handshake lines

- CB2 must be in output mode for a port-B write strobe (Motorola MC6821, control-register table, p. 10).
- In CB1-restore mode an active CB1 edge raises CB2 once the previous IRQB1 flag is clear; a port-B read clears that flag.
- On the A side, a second port-A read while CA2 is low leaves the strobe low.

`mc6821_smoke` checks the line both before and after the read, and a write with CB2 configured as an input.

## Host input

`MainWindow::onMouseMove/onMouseButton` → `MouseCoordinator::routeHost` → `EmulationController::routeHostMouseLocked`
(under the state lock; a recording keeps it) → the card's `setHostMouse(rawX, rawY, button)` (clipped to the screen
rect). `setHostMouse` banks the wrap-corrected delta of each host update; POM2 emits **at most one quadrature edge per
axis per MCU port-B read** (MAME's `m_last`/`m_count`).

**The absolute cursor sync waits for its push to be drained.** The UI's closed loop projects the host pointer onto the
firmware clamp window and pushes `target − iX`; the card applies it on the CPU thread, once per host generation
(`pollHostInput`). A correction computed while a push is still in flight would stack on it and overshoot. So the card's
`DebugSnapshot` carries `hostDrained` (`hostGen == lastHostGen_`), the coordinator copies it, and
`pom2::mousesync::absoluteDelta` (`MouseSync.h`, GLFW-free) answers Push / Skip / NotApplicable, Skip while a push is in
flight: a proper sample-and-hold. Pinned by `mouse_sync_policy`.

## Put it in slot 4, not slot 3

On a //e with `SLOTC3ROM` off (the reset default) the motherboard owns `$C300-$C3FF` and slot 3's I/O SELECT never
asserts, so a card there has no `$Cs00` page at all. `Memory.cpp` models this exactly and `iie_memory_smoke` pins it.
Real hardware is identical: Apple sold the mouse for slot 4.

- **Software that scans** looks for the Apple signature (`$Cn05=$38`, `$Cn07=$18`, `$Cn0B=$01`, `$Cn0C=$20`). Measured
  with the same card and ROM, slot 3 reads `00 00 00 00` and slot 4 reads `38 18 01 20`. In slot 3 A2DeskTop,
  MousePaint and MultiScribe find the 80-column firmware there, decide there is no mouse and run keyboard-only.
- **French mouse software often does not scan at all.** Extasie reads the entry-point table at `$C412+` and calls the
  firmware by self-modified `JSR $C4xx` ([C] DET `$7636-$763F`): slot 4 or nothing. That is why slot 4 is the
  fresh-install default and Slot Config warns on any other (reproduction: `tests/extasie_mouse_probe.cpp`).
- **The same window kills anything else that needs it**: a Mockingboard addresses its VIAs through `$Cs00`
  (`MockingboardCard::slotRomRead`) and goes silent in slot 3; a card that only uses its `$C0nX` soft switches is
  unaffected. Slot Config flags it inline on the row, seeded from the live config so an existing setup is marked as soon
  as the panel opens.

## Tests

| Test | Pins |
|---|---|
| `mouse_card_smoke` | the card with the real ROMs, VBL-mode interrupt rate |
| `mouse_card_quadrature_smoke` | quadrature |
| `mouse_card_axis_parity` | boots **real firmware** (both ROMs) on a full M6502+Memory, drives ProDOS `InitMouse/SetMouse/ReadMouse` from a stub, asserts identical host ramps move X and Y equally (a +800 px ramp: X==Y==800) |
| `m68705_decode_smoke` | MOR timer path, TCR bits, PSC |
| `mc6821_smoke` | CB2 and CA2 handshake lines |
| `mouse_sync_policy` | Push / Skip / NotApplicable |
