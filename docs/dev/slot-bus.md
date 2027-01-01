# Slot bus, IRQ and NMI

Who answers a slot address, who may hold `$C800`, and how cards raise `/IRQ` and `/NMI`.

Files: `src/SlotBus.h`, `src/SlotBus.cpp`, `src/SlotPeripheral.h`, `src/Memory.cpp`, `src/M6502.h`, `src/M6502.cpp`

## Windows

`SlotBus` + `SlotPeripheral`, 8 slots. `advanceCycles()` forwards to every plugged card; Ctrl-Reset propagates
`onReset()`.

| Window | Use |
|---|---|
| `$C080-$C0FF` | device-select, 16 B per slot at `$C080+N*16`; slot 0 = LC hook, 1-7 = expansion |
| `$C100-$C7FF` | slot ROM, 256 B per slot 1-7 |
| `$C800-$CFFF` | shared expansion ROM, claimed by the **first** slot to touch `$CnXX` while the window is unowned, and only if its card `takesC800()` |

**An unclaimed read returns the floating bus, not `$FF`.** MAME `apple2e.cpp`: every upstream handler ends in
`read_floatingbus()` (`read_slot_rom` `:2921-2938`, `c080_r` `:2833-2870`, `c800_r` `:3088-3106`, all @ mame0289);
a real machine puts there whatever the video scanner just fetched. `Memory` installs the source at construction
(`SlotBus::setFloatingBusSource`) and `openBus()` uses it on the slow path only. A **standalone** `SlotBus` (a unit
test that installs no source) keeps `$FF`, which the harness note in docs/dev/storage-sony35-drive.md § Sony 3.5" mechanism (`Sony35Drive`, `SmartPortHub`) relies on.

## `$C800`: claim and release

- `$CFFF` deactivates the active slot, **after** that slot served the access: a read returns the owner's
  `releasingRead()` (its own `expansionRomRead` byte unless the card overrides it), a write reaches its
  `expansionRomWrite(0x7FF)` ([D] MAME `c800_r`/`c800_w` in `apple2.cpp` and `apple2e.cpp`). An unowned window
  reads the floating bus, as does the releasing read on some cards.
- A card may let go on more addresses than `$CFFF`, per its schematic (`SlotPeripheral::releasesC800At`), and RESET
  releases the window only where `releasesC800OnReset` says so (SSC, Liron, ThunderClock Plus). Addresses, releasing
  bytes and evidence, card by card: [slot-c800-release.md](slot-c800-release.md).
- **Only a card that can serve `$C800` claims it, with its ROM loaded.** `GrapplerCard` and `ClockCard` have a
  supported ROM-less mode (the factory's "PR#n still works" Grappler fallback; the synthetic or 256-byte
  ThunderClock ROM) that serves `$FF` for the whole window, so their `takesC800()` follows `romLoaded_` /
  `expansionRomLoaded_` (their MAME devices answer true unconditionally). Otherwise a `PR#1` latches the window to
  slot 1 and the Liron / SmartPort / SSC / CFFA firmware reads `$FF`. Pinned in `grappler_card_smoke` and
  `clock_card_smoke` (the latter through a `makeForTest(..., probeDump=false)` seam, since a developer's `roms/`
  may hold the EPROM).

**Two drivers at once.**

- [B] Apple II Reference Manual 1979 p. 84 describes separate card enables, cleared by `$CFFF`. Reads and writes to
  `$Cnxx` select only cards with `takesC800()`.
- [A] On [@retro-mike's II+](../audits/sources-research-2026-12-28/supplement.md#two-cards-driving-c800), the SSC and
  Liron presented `20 8A` together in either order. `SlotBus` ANDs these cards' bytes on each read. [F] The rest of
  the window still needs a dump. `$CF00` releases just the SSC, `$CFFE` releases both.
- [A] (by report) The nine other pairs of SSC, Liron, Grappler+, Grappler and Videoterm show one card in either
  order, in that rank. [D] A pair with any other card retains the first claimant, as in MAME `apple2e.cpp:2928,
  :2967 @ mame0289`.
- The debugger can inspect a mixed byte without releasing either card and declines single-ROM patches there. The
  optional second slot in the MEX record preserves a conflict across snapshots.

Covered by `c800_release`, `slot_bus_smoke` and `iie_memory_smoke`.

## `/IRQ`

- `M6502::setIrqLine(sourceId, asserted)` is a wire-OR: a 32-bit contributor mask, slot N (1..7) = bit N, VBL = bit
  8, legacy `setIRQ(int)` = bit 31. Pinned: `irq_aggregator_smoke`.
- **Cards never poke `cpu->setIrqLine` directly.** Protected `SlotPeripheral::assertIrq(bool)` debounces against
  `irqAsserted_` (idempotent, only edges propagate) and fans out via `SlotBus::forwardSlotIrq(slot, asserted)` to
  the `IrqRouter` Memory installed (`Memory::setCpu(cpu)` plants a closure). `SlotBus::plug()/unplug()/clear()`
  auto-release a pending contribution. Pinned: `slot_peripheral_irq_smoke`.
- Mockingboard keeps `cpu_` for `getCycleCountNow()` lazy-sync only; Disk II keeps `cpu_` for sub-instruction LSS
  accuracy on Q6L reads. MouseCard and SSC have no `cpu_`.

## `/NMI` (pin 29)

- Every slot shares one `/NMI` line ([B] Apple II Reference Manual 1979, Table 33), wire-OR'd like `/IRQ`, but the
  6502 takes an NMI on its **falling edge** ([B] MCS6500 hardware manual), not on its level. So `SlotBus` keeps the
  mask of the slots pulling the line (`forwardSlotNmi`) and calls the `NmiRouter` (`M6502::setNMI()`, a single
  latch, installed by `Memory::setCpu`) only when the line goes from released to pulled.
- A second card joining a line already low, or a card re-asserting, is no edge; an NMI pending in the CPU when the
  line goes high still fires, as on the chip.
- Cards call protected `assertNmi(bool, cyclesAgo)` (idempotent, auto-released on unplug). A snapshot load calls
  `restoreNmiLevel(bool)`, which sets the level with no edge, because the saved machine already took it; an NMI
  still pending in the CPU travels in the snapshot's own `NMI` section.
- Users: the E-Z Color's jumper JP2 (pinned by `ezcolor_card` § 7). In MAME only the TimeMaster H.O. (DIP 3) and the
  Excel-9 raise it (`raise_slot_nmi` @ mame0289).

**Which instruction it interrupts is decided to the cycle.** `cyclesAgo` says how long before the end of the cycles
being published the line fell, and `M6502::setNMI` places the edge. Pinned `m6502_nmi_timing`.

| CPU | Edge | Taken |
|---|---|---|
| NMOS | in an instruction's last cycle | after one more instruction |
| NMOS | from there to the fourth cycle of a `BRK` or of an IRQ's entry | the sequence takes the NMI's vector (the `BRK`'s P is on the stack, B set, and its handler never runs) |
| NMOS | later in the sequence | after the handler's first instruction |
| 65C02 | during the sequence | the sequence finishes and the NMI's follows at once, with none of the first handler run, unless the edge falls in the sequence's last cycle |

- [A] NMOS: blargg's `cpu_interrupts_v2` tests 2 and 3, a real NES's results, reproduced clock by clock.
- [A] 65C02: gfoot's bus logs of a WDC part (6502.org forum, f=8 t=1797, 2023-12-06).
- Not modelled: on the NMOS part, a taken branch that stays in its page polls one cycle early, for IRQ and NMI
  ([A] HiassofT, 6502.org t=1634, 2010). A 65C02 does not: [A] hoglet, same thread, 2018-09-10, SY6502A against
  R65C02P2.

**No interrupt begins right after a 65C02's one-cycle NOP**, nor inside a string of them: IRQ and NMI wait for the
first longer instruction to end. [A] Jeff Laughton, on a Rockwell part (6502.org, "65C02 Opcodes" § 9); the //e's
NCR part was not measured [F]. `M6502::Unoff` notes the cycle it ends on and `step()` reads that only when an
interrupt waits; a snapshot taken just there says so (`NOP1`). Pinned `m6502_nmi_timing`. All of it is off the hot
path: nothing is tested unless an edge is latched.
