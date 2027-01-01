# DAN ][ Controller

What POM2's DAN ][ reproduces of the 8255, the ATmega firmware and the EPROM, command by command.

Files: `src/Dan2Card.h`, `src/Dan2Card.cpp`

ThorstenBr's [Apple2Card](https://github.com/ThorstenBr/Apple2Card): an 8255 PPI at
`$C0n0-$C0n3` (mirrored over `$C0n4-$C0nF`) and an ATmega328P that serves two SD cards as
ProDOS block devices. Catalog `dan2`; any slot. POM2 models the disk-only profile.

Sources: [B] the [Intersil 82C55A datasheet, FN2969 rev. 11](https://www.renesas.com/en/document/dst/82c55a-datasheet);
[C] the firmware's [ATmega command handlers](https://github.com/ThorstenBr/Apple2Card/blob/28e95956/Apple2Arduino/Apple2Arduino.ino),
[volume backend](https://github.com/ThorstenBr/Apple2Card/blob/28e95956/Apple2Arduino/dan2volumes.cpp)
and [6502 EPROM listing](https://github.com/ThorstenBr/Apple2Card/blob/28e95956/eprom/eprom.asm).

| Check | Evidence and result in POM2 |
|---|---|
| Port setup | [B] Figs. 4 and 14 decode `$FA` as port A mode 2, port B mode 0, PC2..0 outputs. [C] Both EPROM entry points program this word. |
| ROM page | [B] Mode Selection and fig. 5: output latches clear on mode selection, a bit set/reset word changes one bit. [C] The EPROM uses PC0 to switch pages. Reprogramming the mode restores page 0; so does a RESET: [B] the card's schematic rev 1.1.1 pulls the EPROM's A8 down (R2). |
| Status port | [B] Fig. 16 (p. 14, page image read), the mode 2 status word: /OBF on PC7, INTE1 on PC6, IBF on PC5, INTE2 on PC4, INTRA on PC3. POM2 returns /OBF, IBF, the two INTE flags (set and reset by the PC6 / PC4 bit set/reset words) and the low three output bits; INTRA is INTE1 AND PC7, OR INTE2 AND PC5 ([B] p. 12, figs. 12 and 13; no DAN ][ firmware sets an INTE). `$C0n3` reads the control word back, `$9B` after a RESET ([B] p. 4). [C] The EPROM polls the handshake flags before transferring data. |
| Reply timing | [C] `write_dataport` waits for IBF to clear **before** strobing each byte; the last byte may still be pending when the handler returns. POM2 queues complete replies. [F] The result of repeated writes with /OBF active would need a capture on a card driven out of protocol. |
| STATUS and FORMAT | [C] `do_format` calls `do_status`. Both report `$27` if opening the selected volume fails. |
| READ and SAFEREAD | [C] `vol_read_block` returns `$28` when the volume cannot open and `$27` on a failed block read. Firmware built with a boot menu can substitute a boot block on SAFEREAD failure; POM2 omits that menu. |
| WRITE | [C] `do_write` sends the STATUS result before accepting the 512 data bytes. An empty bay returns `$27` immediately. POM2 also checks image bounds and host write protection before accepting data. |
| Volume commands | [C] `do_set_volume` returns status alone for 4/8 and adds 512 zero bytes for 6/7. `do_get_volume` returns the EEPROM (5) or active (9) pair followed by 510 zeros. POM2 reports volume 1 for each mounted-image bay. |
| VERSION | [C] `do_version` consumes no unit, buffer or block. After `$AC $0B` it sends status and 512 bytes. POM2 reports 3.4.2, ATmega328P, raw/FAT flags and zero padding, following the firmware field layout. |
| EPROM identity | [C] The local 512-byte image matches [the upstream binary](https://github.com/ThorstenBr/Apple2Card/blob/28e95956/eprom/bin/eprom.bin), SHA-256 `c64413319243ecab3e2a93a9f5e93702d372b32dd265fa13d45c38298a3a2130`. Its status entry reports `$FFFF` blocks and its descriptor at `$CnFE` is `$B7`. |

- **The page.** `roms/dan2_eprom.bin` (512 bytes, the project's own, zlib) is the reference and
  is what Slot Config loads. Without it, or with setting `dan2_firmware` = `pom2` (Abstraction
  Levels toggle), POM2's page: `E0 20 A0 00 E0 03 A2 3C`, a SAFEREAD of block 0 to `$0800` →
  `JMP $0801` with X = `$n0` or on to `SLOOP`, the driver at `$CnFF` (`$CnFE` = `$B7`, as the
  EPROM). No boot menu.
- **Media.** The card holds a never-plugged `ProDOSHardDiskCard` for its two backings and forwards
  the bays to it, so the generic `media_slotN_bayM` keys, the Drive Rack and the block autosave all
  apply.
- **Test.** `dan2_card`: protocol, snapshot, and ProDOS 2.4.3 on a //e through both pages with the
  same driver results.
