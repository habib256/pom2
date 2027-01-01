# Native //c IOU mouse (`iicmouse`)

How the //c and //c+ motherboard mouse is emulated: its switches, its sampling and its slot numbering.

Files: `src/IIcMouse.h`, `src/IIcMouse.cpp`, `src/MouseCoordinator.h`, `src/MouseCoordinator.cpp`

The //c family defaults to this motherboard IOU implementation. The original system ROM executes unchanged; no
AppleMouse II EPROM, 68705, PIA or ROM patch is involved.

**Port and owner differ.** The software entry table and screen holes are at port 4 on //c and port 7 on //c+. POM2
registers the IOU at scheduler slot 4 on both machines, for lifecycle and IRQ ownership; that internal owner supplies no
`$C400` ROM and no `$C0C0` device registers. So the //c+'s original `$C400` memory-expansion firmware stays visible and
its RGB adapter can keep slot 7. `MouseCoordinator` and `/mouse` route to the native circuit and report its actual
firmware port.

## Switches (forwarded by `Memory`)

| Address | Effect |
|---|---|
| `$C015/$C017` | read the X/Y latches, change nothing |
| `$C048-$C04F` | clear both latches and with them the shared mouse IRQ |
| `$C040/$C042/$C043` | read enable / edge selection |
| `$C063/$C066/$C067` (and their `$+8` aliases) | button and direction |
| `$C058/$C059`, `$C05C-$C05F` | affect the mouse only with IOUDIS clear |

[B] Apple drawing SK3518-00 sheet 2, preliminary, and Apple's listing of the //c ROM, for the latch reads and clears;
MAME releases the line at the read. The sources against, and the hardware test that would settle it (not measured), are
at the head of `iicMouseAccess` in `IIcMouse.cpp`. VBL keeps its independent mask, latch and CPU IRQ source.

## Sampling

Follows MAME `apple2e.cpp::update_iic_mouse` and `apple2_interrupt` (grades, lines and revision in `IIcMouse.cpp`): one
queued X0/Y0 transition per scanline (65 unaccelerated bus ticks), with opposite Y direction polarity, selectable
interrupt edges, and direction bits that read inverted on a falling edge (quadrature). A register/edge model (LLE/L1),
not a transistor-level one.

**Deliberate divergence from MAME**: an axis holds its next transition while its interrupt latch is pending, because a
fast host move otherwise makes edges the firmware never sees. Exceptions: see `IIcMouse::step()`.

The native ROM counts the selected edge once per complete two-transition period. Host input never writes guest cursor
coordinates. Memory's snapshot trailer includes the IOU latches, queued transitions, sampling phase and IRQ level; host
position/button stay live across a restore.

## Tests

`iic_mouse_lle` (16 KB //c, 32 KB //c, //c+ and PAL): original ROM bytes, input, IRQ acknowledgement, reset and snapshot
replay. 816Paint HGR also boots and draws on a test copy of A2DeskTop-GIST through this path. The AppleWin HLE card on
a //c is covered by `iic_mouse_firmware` ([card-mouse-applewin.md](card-mouse-applewin.md)).
