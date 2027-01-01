# Debugger: symbols, source maps, assembler, patching a named bank

Which symbol and listing files load, how are their oddities read, and how does a write reach a bank chosen by name?

Files: `src/DebuggerSymbols.h`, `src/DebuggerSourceMap.h`, `src/Cc65DebugInfo.h`, `src/AcmeReport.h`, `src/DebuggerPatch.h`, `src/debugger/Debugger_Assembler.cpp`, `src/ProgramLoad.h/.cpp`

Bank syntax and the assembler's user syntax: [../debugger-banks.md](../debugger-banks.md#assemble-instruction).

## Symbol files (`DebuggerSymbols::load`)

Accepted rows: `0800 NAME` (AppleWin), VICE/cc65 `al 000800 .NAME`, `NAME = $0800`, `NAME EQU 0800` (the leading zero makes it hex, below). Labels appear in
the listing and can be used in breakpoint entry. Symbols are case-sensitive; each file is a layer (16 at most), loading
one again replaces that layer, and the first enabled file wins a name.

- **Transactional**, bounded to 4 MiB and 65536 labels. LF, CRLF and CR each advance the line count once.
- **Equates take their assembler's syntax** (`equateValue`): `$`/`0x` hex, `%` binary, bare decimal (`ptr = 128` is
  `$0080`). Label-list rows keep their bare hex, and so does the address after a POM2 bank qualifier.
- **Leading-zero rule**: a bare all-digit equate of three or more digits with a LEADING ZERO (`BUF EQU 0300`) is read as
  hex. Assemblers do not zero-pad a decimal, so the padding marks files written for POM2's older rule; read as decimal it
  would load silently as `$012C`. `0`, `00` and `128` stay decimal; a padded value past 16 bits is a skipped constant.
  Counted (`legacyHexEquates`) and named in `loadSummary`.
- **Skipped**: an assignment whose value is no 16-bit address (an assembler's constant). **Skipped and counted**: a line
  that cannot be read, a label-list address beyond 16 bits included (`unreadableLines`); a label-list row repeating a name
  at another address, the first kept (`repeatedNames`). ld65 (V2.18, run here) writes a scoped label by its own name, so
  two `.proc`s with a `loop:` give `.loop` twice in an `-Ln` file. `loadSummary` puts the counts in the status line.
- **Refused**: a file with no usable symbol (even a constants-only file), or an assignment giving a name a second address.
- **ACME's list, checked against the tool** (ACME 0.97): it writes `<TAB>name<TAB>= $hex`, `+2`/`+3` after a name that
  forces its width, `!addr` in front of an address under `-Wtype-mismatch`, `; unused`, and dumps in its tree's order.
  Expressions are evaluated: `ptr + 1` never appears in its list, only in a hand-written file.
- **Several names at one cell**: rank 2 for an address by declaration (`!addr`, a label-list row, a bank-qualified
  equate), 1 for a plain equate, 0 for the exact `; unused` marker. A repeated name at the same address keeps its strongest declaration and first position. File order breaks ties.
  `merge` walks each physical cell's preferred name and then its ranked aliases. It skips names already bound
  elsewhere. Two spellings of a cell in one file count as one candidate for conflicts with earlier layers.
  `labels()` keeps the written addresses for profile export.

Pinned in `debugger` (`testSymbolFilesAsAssemblersWriteThem`, `tests/debugger_audit_cases.h`).

## Source correspondence

The Source panel imports bounded `.p2map` ranges and reads source outside `stateMutex`.
Source maps and symbol lists share the same LF, CRLF and CR line reader.
An empty or comment-only map leaves the previous map active. Every part of a
bank-qualified range must address memory in that bank.

**cc65 `.dbg`** (`Cc65DebugInfo.h`, header-only like the two importers it feeds) is converted first: per-byte ownership (C
line over assembler line over macro body, narrower span on a tie), run-length encoded because `DebuggerSourceMap` refuses
overlapping ranges. Labels go to `DebuggerSymbols` with ca65 scoping (`draw::loop`, `start@loop`); equates are dropped; a
name clash is skipped instead of failing the import. The parser accepts an initial UTF-8 BOM.
Records need a usable file reference and line type before competing for a byte. Only an omitted type defaults
to assembler. Check the segment base, offset and span size against the 64 KiB address space before adding them.
Each span must also fit its segment when a size is declared. Skip a label with a missing owner or a scope
or owner chain that continues after 64 steps, including cycles. The converted symbol list must fit the
importer's 4 MiB limit, including the scope prefixes repeated for each label.
Skip records with duplicate attributes, malformed references or incomplete span lists.
Labels need a nonempty name and a resolvable scope. A minimal dump with no scope
records may reference root scope 0.

**ACME report listing** (`acme -r`; `AcmeReport.h`, header-only) is recognised by its `; ******** Source:` banner, not by
an extension. Both detection and conversion strip an initial UTF-8 BOM.
Source banners can be indented. CR-only reports are accepted. A source path
containing a null byte cannot be represented in a map.

- [B] Format read from ACME's writer (`input.c` `report_srcchar` / `report_printline`, `output.c` `report_binary`;
  meonwax/acme mirror `99fae48b` = 0.96.4, svn trunk r517) and run on ACME 0.97: `%6d  %-4s %-19s` then the line's text.
  The address is the OUTPUT BUFFER's (`write_idx`), never the `!pseudopc` one; at most eight bytes are shown before
  `...`, with no continuation rows.
- A `...` row owns its nine known bytes plus, at a lower rank, the run on to the next listed address unless a `*=` /
  `!skip` intervenes. For example, `!fill 9,0 : !skip 7` leaves seven addresses
  unmapped. A leading origin in `*=$2100 : !fill 16,0` still allows the range
  to extend to the next listed address. ACME prints only the first address
  on a line. When a jump follows a colon, POM2 conservatively stops at the
  nine known bytes even if several statements share the line.
- `!pseudopc` blocks are followed by their braces and relocated by the block address minus the buffer address of their
  first byte; the address is evaluated with literals, earlier `NAME = value` rows and the labels loaded in Symbols. A
  block it cannot evaluate is left out and counted, not placed at its storage address.
- ACME 0.97 writes the runtime PC as two little-endian bytes for `!word *`. The tests use these bytes to check
  binary `0b` addresses, width suffixes on assignments and brace placement. A leading `}` before a statement
  restores the enclosing PC. A trailing `}` after a statement leaves its bytes in the inner block.
- Banners keep a context stack (`Source:` naming an open file is a return to it; trunk's `macro from` / `back` / `done`,
  where `back` after a loop inside a nested macro is ambiguous and resolved toward the outer one).
- The report's line texts are the Source pane's fallback when a file is not on disk.

Pinned by `acme_report` (real ACME 0.97 output, trunk-shaped banners, truncations and hostile run-ons).

## Assembler

- `Debugger_Assembler.cpp` patches one numeric instruction while stopped, into the cell the CPU fetches (`patchAssembler`,
  `DebuggerPatch.h`: RAM below `$C000`, visible Language Card RAM from `$D000`, a ROM or slot-ROM page only with *Allow
  ROM writes* ticked), or into the physical bank chosen as *Target* (`writePhysicalRam`). It does not resolve debugger
  symbols or advance the PC.
- `assemble6502` uses `Opcode6502` for the active NMOS/CMOS table, chooses zero-page/absolute forms from operand width and
  computes branch displacements from target addresses.
- The stopped state and the instruction set are rechecked at commit time; a mapped write also checks the bank of each
  byte against the captured view.
- The patch clears rewind history and calls `noteChangedByHand`, **not** `noteTimeJump`, which wipes the stop.

## A bank chosen by name (`DebuggerPatch.h`)

`loadableBank`, `physicalRamCell`, `writePhysicalRam`: `main`, `auxN`, `lcN`, `auxNlcN` resolve to the RAM arrays
themselves (`mainRamData`, `lcPhysical`, `auxPhysical`, the Premium SoftCard's own cells included), never through the bus:
no soft switch, no watch hit, and neither write protection nor the mapped bank can stop it.

- Only the RamWorks bank the CPU has selected is writable (the others live in the backing store).
- `$E000-$FFFF` is the card's shared 8 KB whatever bank is named.
- Users: the Assemble tab's **Target** (*As mapped* is the default), and `--load bank:addr:file` /
  `POST /program/load` `"bank"` through `ProgramImage::bank` (`readProgramImage` checks the span against the bank,
  `storeProgramImage` writes all or nothing). Both clear the rewind ring and call `noteChangedByHand`. A plain
  `--load D000:` keeps its read-back rule.
- The CLI takes a bank only when `DebugBank::parse` knows the word before the first colon, so a Windows drive letter and a
  URL scheme stay paths.

Pinned by `cli_runner` (`testLoadIntoANamedBank`) and `ai_control_server_smoke`.
