# Printer card (parallel, synthetic)

How `PrinterCard` captures what the guest prints: slot ROM, data-port offsets, Pascal entries, where it may be plugged.

Files: `src/PrinterCard.h/.cpp`, `src/PascalPrinterRom.h`

A host-side spool: every byte printed through `PR#n` is kept for the UI to save as `.txt`, and the ImageWriter turns
it into paper and PDF (docs/dev/printer-imagewriter.md § ImageWriter printer: where it sits and who feeds it). No PROM dump needed.

## Slot ROM (s = slot, slotHi = $C0+s)

```
$Cn00  4C 20 ss   JMP $Cn20            (skip the Pascal sig region)
$Cn05  38         Pascal 1.1 sig 1     (SEC)
$Cn07  18         Pascal 1.1 sig 2     (CLC)
$Cn0B  01         Pascal firmware rev
$Cn0C  10         Pascal device class = printer (class 1)
$Cn0D  40 43 48 4E  PINIT/PREAD/PWRITE/PSTATUS offsets ($Cn40-$Cn5F)
$Cn20  48         PHA                  ; the first character, from COUT
$Cn21  A9 lo      LDA #<cout           ; a label, not a fixed $31
$Cn23  85 36      STA CSWL
$Cn25  A9 ss      LDA #slotHi
$Cn27  85 37      STA CSWH
$Cn29  68         PLA
$Cn2A  4C lo ss   JMP cout             ; print it: an RTS here would drop the
                                       ; 'H' of PRINT "HELLO"
$Cn31  8D 91 c0   STA $C0(8+s)1        ; data port write
$Cn34  60         RTS
```

Pascal 1.1 entries (`PascalPrinterRom.h`, shared with the Grappler+ stub): PINIT returns X=0, PREAD answers X=3
(illegal: a printer has no input), PWRITE stores A to the data port, PSTATUS says "output ready, no input". The
signature may only be published over real entry code: over NOP fill a Pascal caller's PINIT runs off the page.

## Device select, `$C0(8+s)x`

| Access | Effect |
|---|---|
| write offset 1 | data: what the trampoline above writes, so the `PR#n` + COUT path of BASIC, DOS and the Monitor |
| write offset 0 | data: the latch of the real Apple Parallel Printer Interface, where software that drives the card DIRECTLY writes |
| write offset 2 | ignored, **deliberately**: the strobe carries a copy of the byte, and taking it would double every character |
| write elsewhere | ignored |
| read, any offset | `$FF`, always ready |

Bytes are enqueued verbatim; `spoolText()` strips the high bit. Offset 0 is load-bearing: The Print Shop's "Apple
Parallel Interface" driver never reads our ROM. It writes the character to offset 0, a copy to offset 2 as the
strobe, and polls offset 4 for ready. Without offset 0 its whole `ESC G` page is lost while offset 4 answers
"ready", and it reports the job printed.

## Where it goes

Free-slot pick on II / II+ / //e, from the Slot Configuration panel. **Not a //c or //c+ built-in**: those profiles
have a real serial `ssc` at slot 1 ("printer port") and slot 2 ("modem port"), as the hardware and MAME's `apple2c`
do (`SystemProfile.cpp`, `cfgAppleIIc` / `cfgAppleIIcPlus`).

## Tests

- `printer_card_smoke`: ROM fingerprint, Pascal entries, data-port spool, CPU-driven `PR#1` + 3 COUT-style writes, and
  `testDirectDriveParallelStream`, which replays the traced Print Shop accesses and requires exactly one spooled byte
  per character.
- `grappler_card_smoke`: the shared Pascal entries on the Grappler+ stub.

## The other parallel cards

[card-grappler.md](card-grappler.md) for the Grappler+. The Grappler (1981, catalog `grappler1`,
`GrapplerClassicCard`) and the Apple Parallel Interface (`pic`, `AppleParallelCard`) both drive a
`CentronicsPrinter`: [printer-detection §§ 8-9](../printer-detection.md#8-grappler-1981). Reading and setting a slot's
printer side from the CLI / HTTP / library (`PrinterPortControl`), the per-slot bus-access log
(`SlotBus::enableAccessLog`) and stream to PNG (`PrinterRender`):
[§ 12](../printer-detection.md#12-pom2s-controls-cli-http-library). Pinned by `parallel_cards`, `printer_detection`
and `printer_coordinator`.
