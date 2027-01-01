# Soft switches: $C0xx, IOUDIS, VBLINT, Apple keys

Which `$C0xx` accesses do what, which reads carry the floating bus, and how the
//c's IOUDIS and VBL interrupt behave.

Files: `src/Memory.{h,cpp}` (`Memory::softSwitchAccess`), `src/AppleKeyLatch.h`, `src/HostAltKeys.h`, `src/main.cpp`, `wasm/shell.html`

Address list: [memory map](../machine-reference.md#memory-map). What a reset
does to each switch: [reset](memory-reset-boot.md#what-a-reset-clears).

## Reads trigger, and return the floating bus

Read OR write triggers. `$C030-$C03F` (speaker), `$C050-$C057` (display modes)
and `$C040` (game-port STRB) do their side effect on a READ **and** return
`floatingBus()`. Returning 0 hangs vapor-lock loops →
[floating bus](memory-floating-bus.md#contract).

`$C061-$C067` are paddles + buttons on II/II+, NOT cassette aliases (only
`$C020`/`$C060` are).

## Open-Apple / Solid-Apple

OR'd into `$C061`/`$C062` bit 7 alongside the joystick buttons ([B] Apple IIe
Technical Reference Manual 1985, ch. 2 "Switch Inputs", Table 2-12, OCR text;
[D] MAME `apple2e.cpp:2157-2169` @ `b76d72b2`, 2148-2160 @ `mame0287` —
`docs/audits/parite-apple2e-2026-11-01.md`).

- Wired to host Left/Right Alt through `Memory::setOpenAppleKey` /
  `setSolidAppleKey`; two sources OR'd in `AppleKeyLatch.h`.
- The host source is decided by `HostAltKeys.h`: gated by
  `keyboard_alt_apple_keys`, never AltGr, not while the user types text
  (docs/dev/ui-text-editor.md § Text editor: page, tools, files, "The Alt
  keys too"). Settings and keys:
  [machine reference](../machine-reference.md#reset-architecture).
- The GLFW key callback routes them even when ImGui has focus.
- Browser: Emscripten's GLFW knows one Alt, the left. `wasm/shell.html` takes
  AltRight before it and calls `pom2_right_alt` (`main.cpp`): Solid-Apple, and
  AltGr on Windows. It is held in GLFW's own key table too, because ImGui reads
  the modifiers there.

## IOUDIS

`$C07E` SET / `$C07F` CLR; on a //c the whole `$C078-$C07F` range decodes by
parity (even sets, odd clears). Writes are effective only on //c-class
(`Memory::iicProfile_` non-null; MAME `:2621-2639 @ mame0289` gates
`m_isiic`).

**`true` on every reset**, a deliberate divergence: [D] MAME sets it only in
`machine_reset` (`apple2e.cpp:1234` @ `mame0289`), not in `reset_w`
(Ctrl-Reset). [B] Apple IIc Technical Reference 2nd ed. p. 50, as the code cites
it: reset turns IOUDis on, "the same for any type of reset". [B] The chip that
holds it, the GLU, forces it on at RESET* (fuse map 342-0243-A, //c Plus part
name; `resetSoftSwitches`).

### Reads: //c-class only, carrying the floating bus

| Read | Bit 7 on a //c (bits 0-6 = `floatingBus() & 0x7F`) |
|---|---|
| even `$C078-$C07E` | RDIOUDIS: 1 while IOUDIS is on |
| odd `$C079-$C07F` | RDDHIRES: !DHGR (1 while double hi-res is off) |
| even `$C070-$C076` | 1, driven by the GLU |
| odd `$C071-$C077` | The graphics line (`graphicsLine`), driven by the GLU |

- MAME `c000_iic_r` (`apple2e.cpp:2286-2288 @ mame0289`, cases
  `$78/$7A/$7C/$7E`) returns `(ioudis ? 0x80 : 0) | uFloatingBus7`.
- **A //e, unenhanced or enhanced, reads the bare floating bus at
  `$C078-$C07F`**: [A] by report, AppleWin GH#636. Apple's IIe Technical
  Reference (1985, Table 2-10 p. 29) lists IOUDIS and both reads for the //e;
  the measurements overrule it.
- With IOUDIS on, `$C058-$C05D` move DHIRES by A0 as `$C05E/$C05F` do
  (`setDhiresSwitch`): the GLU gets no A1/A2.
- `$C060` carries the floating-bus bits as its `$C068` mirror does (MAME
  `apple2e.cpp:2131-2138 @ mame0289`).

Polarity: [C] the //c ROM self-test, bank 1 `$C4EF-$C53E`, and `$F3CB` `LDA
$C079 / EOR #$80`. The IIc Technical Reference's Tables 2-6, 5-8 and 9-2 print
the inverse: an erratum (its own Table B-6 and the 1989 edition's RdDHiRes agree
with the ROM); pages and quotes in `iic_ioudis_dhgr_test.cpp`.

Pinned by `iic_ioudis_dhgr`, which also replays two photos of a real //c ([A] by
report, MAME PR #14388: SWITCHES, every read of `$C000-$C08F`; PDLTEST, the side
effects of `$C070-$C07F`). POM2 agrees with both: polarities, `$C040-$C043`, and
`$C05A` moving DHIRES.

## //c VBL interrupt ($C019)

**Acknowledge.** [B] Polling bit 7 of `$C019` preserves the pending VBL
interrupt. Any access, read or write, to `$C070-$C07F` acknowledges it ([B] IIc
Tech. Ref. 2nd ed. p. 73 and Table 9-2; TN9 names `$C070` and `$C07E`). Apple's
own handler acks with the `STA $C079` that turns IOUDIS off (ROM bank 1
`$C10B`). `vbl_ioudis_annunciator` reads each address with the interrupt pending
and checks that the next frame sets bit 7 again.
[Apple IIc Technical Note #9, Detecting VBL](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Computers/Apple%20II/Apple%20IIc/Documentation/Apple%20IIc%20Technical%20Notes.pdf).

**VBLINT is read as of the access cycle.** The latch is set in
`advanceCyclesVideo()`, after the instruction, together with the IRQ line. The
//c `$C019` read therefore also counts an edge that falls inside the current
instruction: `videoAccessCycle() + 1` (the one-cycle BEAMPOS lead, [A]
arekkusu42) against `vblFrameBase_ + 192·65`, while `vblWasActive` and the mask
is armed. The IRQ line itself rises at the instruction's end, where POM2's
instruction-granular core samples it (`M6502::step`, "still approximate IRQ
sampling").

Why: on the silicon an `LDA $C019` that straddles the edge reads the flag set
(the 6502 samples /IRQ on its penultimate cycle and still completes the read), N
survives the interrupt, and the `BPL` falls through. Without it, a handler that
acknowledges (`BIT $C070`) clears the flag before the next read and a poller
with the interrupt enabled never sees bit 7. French Touch's DIGIDREAM SID Voice
Edition (DIX `DD2/main.a`, "wait for start of VBL (IIc specific) and INT
occurs", `LDA VERTBLANK / BPL`) then freezes on the //c, the browser's default
machine; its loop's phase walks across the edge a cycle a frame (20280 mod 7 =
1). MAME's cycle-stepped m65c02 has the same observable order
(`apple2e.cpp` @ 5346a8ce :1397-1400). Pinned by `vbl_ioudis_annunciator` §5 and
the corpus title `dix-digidream-sid-iic`.

**The VBLINT edge is the //e's VBL edge plus 192 lines, to the cycle.** [A]
French Touch's `loader.a` (TIMERS_SYNC) syncs both machines with one loop of
20279 cycles, one short of a PAL frame, so each read lands one cycle earlier
until it falls just before the edge:

| | //e | //c |
|---|---|---|
| Reads | VBLBAR | VBLINT |
| Finds | the END of VBL ("IIe => START OF DISPLAY + 5") | the START of VBL ("IIc => END OF DISPLAY + 5") |
| Exiting read in POM2 | line 311 cycle 63 | line 191 cycle 63 |

The //e path then waits 192 lines, so both launch T1 on the same cycle. The read
one cycle before, at cycle 64, already sees the edge (the `$C019` one-cycle
lead). Pinned by `ft_loader_sync`, which runs the loop transcribed byte for
byte: a one-cycle shift of the //c edge fails it.

On the real DIX disk, a //c PAL with a Mockingboard 4c and a //e PAL land every
timer, both dejitter loops and Crazy Cycles II's page grid on the same cycles
(`grouik_sync_probe --iic`). OLDSKOOL's switches also land on the same cycles on
the //c's 65C02 and on the NMOS //e: on the 65C02 its `LSR abs,X` takes 6
cycles, and the 1-cycle reserved NOP `$03` after it (French Touch's "65C02 fix")
restores the NMOS 7.

## //c ACIAs never read as the floating bus

The //c's two 6551s (`$C098-$C09F` printer port, `$C0A8-$C0AF` modem port) are
soldered to the board. When no slot-1/2 SSC models one (a hand-built bench, a
card that failed to plug), `Memory::memReadSlow` answers as an idle 6551: status
`$50` on port 1 (TDRE|DSR, no IRQ), `$10` on port 2, every other register `$00`,
A0-A1 decode only.

Why: the //c ROM polls both status registers on every IRQ; a video byte with bit
7 set would read as a serial interrupt and swallow the mouse VBL. Pinned by
`iic_acia_idle`.
