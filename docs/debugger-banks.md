# Bank-aware debugger

Open **Tools → Debugger**. The panel combines run controls, disassembly,
breakpoints (on the PC and on memory), an instruction assembler, symbols, source correspondence
and profiling. Addresses without a bank qualifier, such as `$0800`
or a legacy label, match every bank. To stop only in one physical bank, enter
`aux1:$0800` in the breakpoint field. Hexadecimal addresses remain
16-bit; bank indices are decimal. Register conditions work with either form.
Right-click an instruction to create a breakpoint in the displayed bank. Run To Cursor retains the bank selected with the instruction.

The listing (and a Memory Viewer's code view) is a walk through the bytes:
going down is exact, going up is a guess — 6502 instructions are one to three
bytes long and nothing says where the one before an address began. The guess
takes the longest run of ordinary instructions that ends exactly on the line,
and what is known wins over it: the PC, your PC breakpoints and, in the
Debugger, the instructions in its history and profile are instruction starts
no line may cover when the line is walked (a line you chose **Disassemble from
here** on is one too: it wins over all of them, over the PC only until those
lines are walked anew); your labels count as starts too,
more softly. A line already drawn is re-checked only for its length: a
breakpoint added inside it, or one removed from where it cut a line, shows
once those lines are walked anew (the listing taken to an address outside
them, or their bytes changed). A line that cannot be a whole
instruction is shown as its bytes, `.BYTE $A9`. The wheel, Page Up / Down
and the arrows move along the lines already drawn, so scrolling back returns
to the same lines; Shift+Up / Down moves the listing by one byte by hand.
Details and measured figures: [docs/dev/debugger-listing.md](dev/debugger-listing.md#walking-back-is-a-guess-what-is-known-wins).

| Qualifier | Physical memory |
|---|---|
| `*` | Any bank; default for unqualified addresses |
| `main` | Main RAM below `$C000` |
| `aux0` … `aux127` | Auxiliary/RamWorks RAM, including ALTZP zero page/stack |
| `lc1`, `lc2` | Main Language Card banks at `$D000–$DFFF` |
| `lc0` | Shared main Language Card RAM at `$E000–$FFFF` |
| `aux0lc1`, `aux0lc2`, `aux0lc0` | Auxiliary Language Card; replace `0` after `aux` with the RamWorks index |
| `aux0a15`, `aux0a15lc1`, `aux0a15lc2` | Not a bank: an aux access while a Premium SoftCard //e inverts A15 (`lc1`/`lc2`: the `$D000` bank). A breakpoint given this way is kept under the cell it reaches; one at an address no such access reaches is refused |
| `rom0`, `rom1` | Motherboard firmware; bank 1 exists on //c models with alternate firmware |
| `slot1` … `slot7` | Card slot/expansion window, or its active TransWarp firmware shadow |
| `io` | Soft switches, MIG windows and unclaimed expansion bus |
| `flat` | Flat test/foreign CPU bus |
| `ignored` | `$D000–$FFFF` write with Language Card writes disabled |

Only installed banks are reachable, and a qualifier names only what its bank holds: `main:$E000` (main RAM ends at `$BFFF`), `lc1:$0800` or `lc0:$D000` (the `$D000` page needs `lc1` or `lc2`) names no cell, so a breakpoint, BPMR/BPMW or range watch given that way is refused with a message, and a session holding one loads with that entry left out. Selecting `lc1` or `lc2` does not split
`$E000–$FFFF`: those bytes belong to the shared `lc0` bank, so a breakpoint,
a watch, a label or a source-map row written `lc2:$E000` (or `aux0lc1:$F000`)
is kept as `lc0:$E000` (`aux0lc0:$F000`), and a range `lc2:D000..FFFF`
covers bank 2 and the shared 8 KB. `80STORE`, PAGE2,
HIRES, RAMRD/RAMWRT and ALTZP all participate in address resolution.

A memory breakpoint on a read (BPMR) matches the read bank; one on a write
(BPMW) matches the write bank.
For example, with RAMRD off and RAMWRT on, `main:$0800` observes reads and
`aux0:$0800` observes writes. The stop banner reports the code bank and the
access bank separately. A memory breakpoint stops after the instruction's
access has taken place, and opcode fetches count as reads. Explicit stepping
also records the instruction's actual PC and code bank.

The profiler keeps distinct visits/cycles for each bank and PC. History
records the code bank before execution and registers after execution. An
instruction that changes ROMBANK or RamWorks selection stays attributed to
its original code bank. Reset, session load and rewind clear measurements
and pending stops while preserving the user's breakpoints (BP, BPMR, BPMW)
and the Watch list. With all
instrumentation disabled, the ordinary CPU and production memory fast paths
remain unchanged.

## Breakpoints and the Watch window

One list holds three kinds of breakpoint, named as AppleWin names them:
**BP** stops when the PC reaches an address, **BPMR** when an address is
read, **BPMW** when it is written (**BPMRW**: either). Create one bare:
pick the kind and enter a hexadecimal address or a loaded symbol, then
**Add**, or right-click a line of the listing
(its own address, or its operand's) or a byte of the Memory viewer.

Conditions are added afterwards: click the **When** cell of a row. All the
ticked ones must hold.

- **Register** (BP only): `A`, `X`, `Y`, `P`, `SP` or `PC` against a
  hexadecimal value with `==`, `!=`, `<`, `<=`, `>` or `>=`, unsigned. One
  predicate per address/bank.
- **Expression** (BP only, instead of Register): for example
  `A == $42 && [table + X] != 0`. Names are resolved when you apply it;
  brackets read the byte the CPU sees, without touching I/O.
  Imported names such as `draw::loop`, `draw@skip` and `2nd` work in
  conditions. Registers and complete numeric literals keep their usual meaning.
  The saved condition uses the addresses resolved when you applied it.
- **The byte read or written** (memory breakpoints only), same comparisons.
  An NMOS read-modify-write is judged on the value that stays.
- **The beam is within** a window of V (line in the frame) and H (cycle in
  the 65-cycle line), as the Debugger's Beam row numbers them. A BP is
  judged at the instruction's first cycle, a memory breakpoint at the cycle
  of the access. A minimum above its maximum wraps.
- **Let the first N passes go by.** The **Passes** column counts the passes
  that met the other conditions; applying an edit starts it over.

Each row of a memory breakpoint covers one address/bank and shows the byte
there now; a range typed as `aux0:2000..3FFF` arms one row per address. If an instruction makes several watched accesses,
the first one determines the stop banner, including the accessed value and
the beam position of the access. The live PC after the stop points to the
next instruction, while the banner identifies the instruction that performed
the access. Read breakpoints also see opcode fetches and soft-switch reads, not the bytes
a 6502 fetches and drops (the one after an `RTS`, `$50` in `LDA $50,X`);
arming one sends CPU reads through the slower watched path.

The **Watch** window (Tools menu, or "Watch $xxxx" in a right-click menu)
shows the values at a list of addresses, as a byte, a 16-bit word or in
binary, and never stops the machine. A value is highlighted when it changed
since the previous stop — or, while running, since the previous frame of the
interface. The list is kept between sessions.

## Going backwards

**Step Back** (Shift+F7) undoes one instruction and **Run Back**
(Ctrl+F7) returns to the previous point where a breakpoint would
have stopped — on the PC or on memory, with its conditions but not its
"ignore N" — or to the oldest point of the history when there is none.
It works for 0.8 s at most, then stops where it has got to and says so:
Run Back again goes on.
Both use the rewind, which is off by default: tick **Rec** beside the two
buttons (it is the Rewind panel's Record), then run.
They are greyed, and their tooltip says why, while the machine runs, when
the rewind is not recording, when there is no history before the current
point (about 30 s are kept; a reset starts it over), after a write a
rewind cannot undo (hard-disk, 3.5" or WOZ image, printed output), or when
an accelerator (Zip Chip, TransWarp, FASTChip, //c Plus) changed speed or
the machine was reset, or you changed a byte or the PC by hand: no way back
across any of them. The **Rec** box beside the two buttons shows whether
the rewind is recording, and switches it. They are also refused
while a paste is being typed, while a cassette plays, and while a card
holds something of the host's that is not in the machine's state (an open
Uthernet II connection, frames or bytes received and not yet read). Nothing
is replayed across a key, a mouse or joystick movement that arrived while
the machine ran, or a byte the program exchanged
with a serial peer, the network, a MIDI port or a FujiNet: the way back
closes there, and reopens once the machine has run on. Going back drops the rewind's
frames after that point. Before landing, POM2 checks that re-executing the
history really leads back to where the machine stood; when it does not
(a clock card read the host's time, for instance) it says so and leaves
the machine as it was. An interrupt entry is a step of its own going
back: from a handler's first instruction, Step Back returns to the
instruction that was interrupted.

## Run control

**Step** (F7 or Space) executes one instruction.
**Step Over** (F8 or Ctrl+Space) runs a JSR until
its outer RTS returns; other opcodes take a plain step. It decodes the current
CPU mapping without reading soft switches. Inline ProDOS/SmartPort arguments,
recursion and stack wrap are handled by following the return frame rather
than assuming the next instruction is at PC+3. **Step Out** follows the current
subroutine's return — or, inside an IRQ/NMI/BRK handler, its RTI; an
interrupt taken during the step opens a nested frame, so its RTI does not end
the step. These shortcuts act in the focused debugger. **Run To Cursor**
(F5 on the desktop, or Ctrl+Down) uses the selected instruction and bank.

**Break on BRK** (the Breakpoints tab, remembered between launches) stops
before any `BRK` (opcode `$00`) executes, in any bank, with the banner
"Stopped: BRK at $xxxx". **Run** or **Step** then executes it, as after a
breakpoint. Off, it costs nothing.

Pausing the machine (F3, the toolbar, **Machine ▸ Pause**) brings the
Debugger forward on the PC when its window is already open, so Space steps
at once; it never opens a closed one.

The note at the right of the selected line is `address:value`. On the PC
line of a store or read-modify-write it names the cell the instruction will
**write**: `aux0:0300:22` when RAMWRT sends the write to aux while RAMRD
reads main, `lc2:D000:4C` when `$C081` reads ROM and writes Language Card
RAM, `D000:4C no write` when the card is write-protected.

When the listing starts at the wrong byte (a **Go to** that lands on an
operand draws `.BYTE` lines), right-click the line where the instruction
starts and choose **Disassemble from here**. The window remembers it until POM2
closes, while the opcode there stays the same; a closed Memory Viewer reopened
by **New Memory Viewer** starts afresh.

The **Memory** row (**more**, or the pointer on the state row) names the bank
the CPU reads (**R**) and the one it writes (**W**): `RAM R main W aux0` is
RAMWRT on with RAMRD off, `$D000 R rom0 W --` a write-protected language
card. `$0400` and `$2000` appear only when 80STORE sends the display pages to
another bank than the rest of the RAM. `--` on the read side is a RamWorks
bank that is not installed.

A breakpoint stops before its instruction executes. Resuming with **Run**, the
toolbar or another run control lets that instruction execute once before the
same breakpoint can fire again. A memory breakpoint stops after the access
and does not suppress a breakpoint on the following instruction. **Stop**, or another
debugger stop, cancels pending Step Over, Step Out and Run To Cursor operations;
user breakpoints of every kind remain installed.

When a SoftCard Z80 owns the bus, a plain Step advances one Z80 instruction;
the displayed registers/disassembly and breakpoint/profiling hooks still
refer to the 6502. Once the card releases the bus, remaining slice time returns
to the common 6502 debugger path: stops, resuming a previous hit and detaching
an idle hook work there as on an ordinary slice. Step Over and Step Out track
6502 call frames, so they do not provide Z80 call stepping.

## Memory viewer

The memory viewer shows the current 64 KiB CPU read mapping, one physical
bank chosen in its bank list, or the banks its boxes combine. **Go to** takes a hexadecimal address, a symbol or
`bank:$address`, which selects that bank unless the banks shown already include
that cell. **Search** accepts
hex bytes such as `A9 FF 48`, or an ASCII string. ASCII matching also accepts
characters with their high bit set. Searches continue after the previous
match, or from the selected byte, and wrap round the 64 KiB; a match never spans
`$FFFF`.

**CPU** shows what the CPU reads now. The boxes beside it show what it would
read with the switches you tick, in Hex and in Code: **Main** or **Aux** for
`$0200-$BFFF`, **LC1** or **LC2** for the language card, and **ALTZP** for the
auxiliary page zero, stack and language card instead of the main ones. A second
click clears a box; the title names the mix (`Code aux0+lc1+altzp`), and every
line its own bank. The list has the others (RamWorks banks, ROM, slots);
80STORE has no box, the CPU view shows its effect. In
Code the banks chosen stand over the CPU view: where they have no byte, the
line shows, and names, what the CPU reads.

Click a byte and type two hex digits to change it (the CPU view only, never in
`$C000-$CFFF`); Escape cancels. A double-click follows the 16-bit address stored
there. Below `$C000`, the hex editor follows RAMWRT. If RAMRD differs, the
displayed byte can belong to another bank. From `$D000` up, edits target
visible Language Card RAM even when CPU writes are disabled. ROM stays
protected. **Undo** retains up to 256 edits. **Undo** and **Redo** refuse
a change if the target bank has switched. Restore the bank and retry.

## Bank-qualified symbols

Expand **Symbols**, enter a file path (or choose **Browse** where available)
and click **Load symbols**. Accepted rows include AppleWin address/name
pairs, VICE/cc65 labels and assembler assignments:

```text
0800 START
al 000810 .loop
worker EQU $0820
count = 128
```

In the AppleWin and VICE rows the address is bare hexadecimal. An
assignment (`=` or `EQU`) follows the assembler's own number syntax: `$0820`
or `0x0820` hexadecimal, `%1010` binary, a bare number decimal (`count = 128`
is `$0080`). One exception keeps files written for POM2's older rule, which
read every bare equate as hexadecimal: a bare number of three or more digits
that starts with a zero (`BUF EQU 0300`) is still hexadecimal (`$0300`, not
`$012C`), and the load summary counts these lines ("N zero-padded equates read
as hexadecimal"); `0` and `128` stay decimal. Addresses must fit in 16 bits even when padded with leading
zeroes. Symbol names are case-sensitive; `.loop` retains its leading
dot. Lines can end in LF, CRLF or CR. `;` and `#` start comments. ACME's `-l` symbol list loads as written:
the `!addr` it puts in front of an address under `-Wtype-mismatch`, the
`+2` / `+3` after a name forced to 16 or 24 bits (`wide+2 = $20` is `wide`)
and its `; unused` comments are understood. POM2 assignments can additionally
specify the bank (the address after the bank is hexadecimal):

```text
main_entry = main:$0800
aux_entry = aux1:$0800
shared_entry = $0900
```

Use `aux_entry` directly in a breakpoint or Watch field. Bank-specific labels
appear only in their bank; unqualified labels provide a fallback. Prefixing
a label explicitly, such as `aux2:shared_entry`, overrides its bank.

Each file (up to 16) is a layer of its own: loading one again replaces that
layer only, and the first enabled file wins a name. A line POM2 cannot read
— an expression such as `ptr2 = ptr + 1`, a Merlin `]LOOP` variable, a
malformed row — is skipped, and the status line counts it and names the
first; an assignment whose value is no 16-bit address (an assembler's
constant, such as ACME's `$fffffffe`, or `3.5`) is skipped and counted too.
A reload keeps the old table if an assignment gives a name a second
address or the file contains no usable symbol. This includes empty files
and files containing only comments or out-of-range constants. A label-list row (AppleWin, VICE/cc65) that repeats a name at another
address is skipped and counted instead, the first address kept: ld65's
`-Ln` file names a scoped label by its own name, so two `.proc`s with a
`loop:` each list `.loop` twice (use the cc65 `.dbg` file for `one::loop`).
Files are limited to 4 MiB and 65536 unique names; names contain at most
255 ASCII letters, digits or characters from `_.$@:`. A name repeated with
the same address/bank is accepted.

When several names share an address/bank, the listing shows the most
plausible: one declared an address (ACME's `!addr`, an AppleWin or VICE
row, a bank-qualified assignment) before a plain assignment, and a plain
assignment ACME marked `; unused` last; among equals, the first in the
file. Only the exact comment `; unused` lowers the rank, allowing spaces
and tabs around the word. The same order applies when two bank addresses
reach one physical cell. If an earlier file already uses the preferred
name elsewhere, the next available alias takes its place. Rest the pointer
on the name in the listing to see the others.

## Assemble instruction

Open the **Assemble** tab under the listing and stop the CPU. Enter a hexadecimal
**Address**, or choose **Use cursor / PC**, then enter one instruction.
The byte preview uses the current NMOS/CMOS instruction table. Mnemonics
and register suffixes are case-insensitive; `;` starts a comment.

Operands accept `$` hexadecimal, `%` binary or unprefixed decimal values.
For example, `LDA $10` selects zero-page addressing, while `LDA $0010`
forces absolute addressing. Branch operands are target addresses, not
relative displacements; `BNE $0800` must be within −128…127 bytes of the
following instruction. Symbols loaded in the **Symbols** tab, arithmetic
expressions, labels, directives and multiple-instruction source files are
not accepted here.

Choose **Assemble and advance** (or press Enter in the instruction field)
to patch the RAM the CPU reads, including main or auxiliary RAM under
RAMRD and visible Language Card RAM in either bank. The debugger leaves
the CPU's write-enable and bank switches unchanged. For RAM, the instruction
must fit below `$C000` or in visible RAM at `$D000-$FFFF`. The patch address
advances by the instruction length. The PC and current stop stay in place.
Patching clears rewind history.

**Target** chooses where the bytes go. **As mapped** (the default) is the
paragraph above. **main** and **aux** (below `$C000`; aux on a //e, the
RamWorks bank selected) and **LC bank 1** / **LC bank 2** (`$D000-$FFFF`)
write that physical RAM whatever is mapped: the Language Card bank that is
not selected, its RAM while ROM is read or while it is write-protected, aux
while RAMWRT is off. `$E000-$FFFF` is the card's one shared 8 KB whichever
bank is named. The listing shows the CPU's view, so a byte written into a
bank that is not mapped does not appear there until it is.

**Allow ROM writes** is off by default. Enable it to patch visible system
ROM or slot ROM while stopped. Slot cards must support side-effect-free
reads. I/O at `$C000-$C0FF` and the slot release address `$CFFF` stay
protected. The option only applies to the assembler.

The CPU sees the patched bytes in memory. The ROM files stay unchanged.
Uncheck the option to prevent further ROM edits. Choose **Restore all ROMs**
to discard all ROM edits and turn the option off. If a card has private
banks with identical original bytes at the same address, a patch can
appear in more than one bank. Restore the ROMs before switching such banks.

## Loading a program into a bank

`--load` and `POST /program/load` take the same bank qualifier:

```text
POM2 --load lc2:D000:part.bin       # Language Card bank 2, whatever is mapped
POM2 --load aux0:2000:part.bin      # aux RAM, whatever RAMWRT says
```

```json
{"path":"part.bin","addr":53248,"bank":"lc2"}
```

`main` and `auxN` cover `$0000-$BFFF`; `lc1` / `lc2` and `auxNlc1` /
`auxNlc2` start at `$D000` (a span going on past `$E000` lands in the shared
8 KB, which `lc0` / `auxNlc0` name alone). The bytes go into the physical
cells even when the card is write-protected, reads ROM or has the other bank
mapped. Refused, with nothing written: ROM, slot and I/O banks, a span outside
the bank, aux on a machine with no //e aux memory, and a RamWorks bank other
than the one selected. Without a bank, `--load D000:file` keeps its rule (the
Language Card must be mapped as readable RAM). A Windows drive (`C:\…`) and a
URL scheme are not banks. A banked load clears the rewind history, as the
Assemble tab's patch does.

## Profiling and history

In the **Profiler** tab, enable **Profile CPU steps**, **Keep last 256
steps**, or both. The profile table shows the twenty address/bank entries
with the largest accumulated cycle counts, with visits and symbols. History
is shown oldest first, with the instruction's original code bank/PC, next PC,
post-step registers and elapsed cycles.

Cycle totals include IRQ/NMI entries, charged to the handler's first
instruction; a visit is one instruction executed. Turning a measurement option off stops collection and keeps
its existing results; re-enabling continues collection. **Clear measurements**
empties both results without disabling collection or removing user stops.
Reset, rewind and session load also clear measurements; an instruction patch does not.
Profiling/history keep the debugger hook active even with no breakpoint set.

While **Profile CPU steps** is on, the panel also shows the **interrupt load
per frame**: the share of each video frame the 6502 spent inside IRQ or NMI
handlers, as last / mean / peak over the last 256 frames, with a histogram.
A Mockingboard player running from the 6522's timer IRQ shows up there as the
part of each frame the music takes. No cooperation from the program is
needed: a handler starts at the interrupt entry and ends when SP climbs back
to the level it had before the entry (its RTI, or a handler that drops its
frame and jumps). The frame is the video frame an instruction starts in, and
the share is over the CPU cycles that frame actually ran, so it stays right
under an accelerator. A handler already running when profiling starts counts
as main-loop time until its RTI; BRK is not counted as interrupt time.

## Source correspondence

The **Source** section loads a POM2 `.p2map` text file with LF, CRLF or CR
line endings. Each nonempty row is an
inclusive hexadecimal address range, a source path and a decimal line number
starting at 1. A single address is also accepted. Lines beginning with `#`
are comments. Use quoted paths for spaces and forward slashes in paths.

```text
# address range          source path           line
main:$0800-$0801         "src/main.s"           12
main:$0802-$0804         "src/main.s"           13
aux1:$0800-$0802         "src/banked worker.s"  42
*:$0900-$0905            "src/common.s"         8
```

Paths are relative to the map's directory, or absolute. The source panel
follows the PC, or the selected disassembly instruction when PC following is
disabled. It displays nearby source lines and can install a breakpoint at
the mapped range's start. **Reload source** refreshes an edited source file.
An exact-bank range takes precedence over a wildcard range. Ranges must not
overlap within the same bank. Maps and individual source files are limited
to 4 MiB; maps contain at most 65536 ranges, source paths at most 4096 bytes,
and line numbers range from 1 to 1000000. Bank qualifiers are case-sensitive
and numeric bank indices do not accept leading zeroes. A failed import keeps the last
valid map. File reads happen outside the emulator state lock.

### cc65 debug files

The Map file field also takes a **cc65 `.dbg`** file (recognised by its
extension or its first `version` record) — the one ld65 writes
with `--dbgfile` (`cl65 -g … -Wl --dbgfile,game.dbg`, or `ca65 -g` then
`ld65 --dbgfile game.dbg`). POM2 converts it to `.p2map` rows and loads those,
so every rule above still applies; the file itself may be up to 16 MiB.
Source paths are the ones ca65/cc65 recorded, resolved against the `.dbg`'s
directory, so link from the directory you assembled in (or pass absolute
paths). Only code assembled or compiled with `-g` has lines; the cc65
runtime libraries normally do not.

When several line records cover a byte, the C source line wins over the
assembler line cc65 generated for it, which wins over a macro body line;
macro-parameter expansions are ignored, and between two C lines the narrower
one wins. A record with an invalid line type or missing file entry cannot
hide a valid line at the same address. POM2 accepts a UTF-8 byte order mark
at the start of the debug file. Ranges are written for every bank (cc65's bank numbers come from
the linker config and name nothing POM2 knows). A span that would run past
`$FFFF` or beyond its declared segment is skipped.

The **Symbols** tab takes the same `.dbg` and imports its **labels**:
`start`, scoped labels the ca65 way (`draw::loop`), and cheap locals under
their owner (`start@loop`). Equates are left out — `COUNT = 5` would label
zero page — and a second label with a name already taken by another address
is skipped and counted. POM2 also skips labels with circular scope or owner
references and keeps the remaining labels.

### ACME report listings

The Map file field also takes the **report listing** of the ACME
cross-assembler. Assemble with `-r` for the report and `-l` for the labels,
from the directory that holds your sources:

```sh
acme -f plain -o main.bin -r main.rep -l main.lbl main.a
```

Load `main.lbl` in **Symbols** first (ACME's `NAME = $0800` lines; a
`!sl "file"` in the source writes the same file; a constant that is no
16-bit address — ACME writes a negative one as `$fffffffe`, a float as
`3.5` — is skipped, the labels around it load), then `main.rep` in
**Source**. The report is recognised by its content — its first line is the
`; ******** Source: main.a` banner — whatever its extension, and may be up to
16 MiB. An initial UTF-8 byte order mark is accepted. POM2 converts the
report to `.p2map` rows, so every rule above applies.
Source paths are the ones ACME names in its banners, relative to the
directory ACME ran in, and are resolved against the report's directory:
write the report next to the sources. When a source file is not found
there, the pane shows the text the report itself carries, with a note.

What the report gives, and what POM2 does with it:

- **One row per line read from a file**, with the address of its first byte
  and at most eight bytes: a line that emits more shows eight and `...`.
  POM2 gives that line its nine known bytes and the bytes up to the next
  listed address, unless a `*=` or a `!skip` sits in between (then only the
  nine).
- **Macros and loops are not expanded** (ACME 0.96 and 0.97 as released): a
  macro call's bytes belong to the call line, a `!for` or `!do` loop's to
  the `}` that closes it. ACME's development trunk lists macro bodies, under
  a `; ******** macro from FILE` banner and numbered in the file that
  defines the macro; POM2 follows those banners too.
- **`!source` / `!src`**: the included file's rows follow its own banner,
  and the parent's banner comes back after it.
- **`!pseudopc ADDRESS { … }`**: the report lists the address the bytes are
  stored at, not the one they run at. POM2 follows the block's braces and
  moves its rows to ADDRESS. ADDRESS may be a number, a label of the file
  loaded in Symbols (which is why the labels go first) or a `NAME = value`
  the report showed earlier, combined with `+ - * / & | << >> < >` and
  parentheses, with ACME's priorities (`<` and `>` apply after `+ - * /`
  and the shifts). Binary addresses accept either `%` or `0b`. A declaration
  such as `here+2 = $4567` defines `here` for later blocks, even without
  a label file. A directive can follow an opening brace directly. In
  `}:!word *`, the word belongs to the enclosing address space.
  The report also lists the lines a false `!if` skipped,
  so for a `NAME = value` the label file's value wins; without it, a name
  given two values is unknown. A block whose address cannot be worked out is left out of
  the map, and the status line counts its lines, rather than placing them
  where they are stored. Not followed: a `!pseudopc` inside a macro body,
  one inside a `!for` or `!do` loop (its bytes are listed on the loop's
  closing `}`, so they map where they are stored), a `!skip` before a block's first byte, the old block-less form, the
  `--fullstop` (`.pseudopc`) spelling.
- Two lines on one address (overlays assembled to run at the same place):
  the first keeps it. Addresses above `$FFFF` are skipped. Ranges are
  written for every bank, as for cc65.

The report's labels (`START lda #0`) are not imported from it: the label
file is the complete list. Format read from ACME's own report writer
(`input.c`, `output.c`: the github.com/meonwax/acme mirror at `99fae48b`,
0.96.4, and SourceForge svn trunk r517) and pinned in the `acme_report` test
against real ACME 0.97 output.

Variable inspection and stack locals are not implemented; expressions are
evaluated in breakpoint conditions only. The cc65 format is read from cc65's own writer (ld65 `dbgfile.c`,
`lineinfo.c`, `span.c`, `segments.c`, `dbgsyms.c` at `eebf54af`) and pinned
in the `debugger` test against real cc65 2.19 output.
The disassembly and memory viewer resolve the current CPU RAM/ROM mapping
without bus side effects. Soft-switch and //c+ MIG windows show the flat
mirror; card windows use side-effect-free card peeks where available and
otherwise show the mirror. Private RAM/ROM banks inside individual cards
and secondary shadow writes are not distinguished; their bus window is
identified by slot. Z80 instructions and other card CPU execution remain
outside the 6502 debugger's profiling/breakpoint hooks.

A breakpoint armed from a Memory Viewer that shows a physical bank ("Break
here", "Break when read / written") is armed in THAT bank; nothing is added
when a breakpoint already stands at the address for that bank or for every
bank, so an existing condition is never replaced.

With a Premium SoftCard //e inverting A15, a 6502 aux access reaches the
physical cell at its own physical address with A15 inverted: `$0123` is aux
`$8123`, `$4123` is `aux0lc1:$D123`, and under ALTZP `$D123` is aux `$4123`
(bank 1) or `$5123` (bank 2), `$E123` aux `$6123`. The listing, the stop
banner and the views name such an access `aux0a15` (`aux0a15lc1`/`lc2` at
`$D000-$DFFF`). Bank-qualified breakpoints, BPMR and BPMW are kept and matched
by the **physical cell**: `aux0:$4123` stops on a flipped access at `$D123`
in bank 1 as well as on a plain one at `$4123`, and `aux0lc1:$D123` does not
stop on that flipped `$D123`, which never touches the language card's RAM.
`aux0a15:$0123` typed in the breakpoint field is filed as `aux0:$8123`. The
breakpoint list and the session show the physical form only. An `aux0a15`
address no flipped access can have — `$C000-$CFFF`, or `$D000-$DFFF` without
`lc1`/`lc2` — names no cell and is refused, with a message, rather than kept
as a breakpoint that never fires; a session that holds one loads with that
entry left out. Go to
refuses such an address the same way. Run To Cursor stops on the cell its
line names, whichever address the CPU fetches it at, and a breakpoint or
Watch row clicked under the flip (`aux0:$8123`) puts the listing on the
address that reaches that cell now (`$0123`). Symbol labels and source-map
rows are matched by the cell too: a label written `aux0:$8123` names the
line fetched flipped at `$0123`, and one written `aux0a15:$0123` names that
cell when it is read plainly at `$8123`. A source-map row spelt `aux0a15` is
cut where the cells it reaches stop following each other (`$4000`, `$5000`,
`$6000`, `$8000`, `$C000`, `$D000`, `$E000`), each piece kept as the
physical range it reaches; two rows that name the same cells in two
spellings are refused as overlapping ranges. The Premium
SoftCard's own DRAM under the text page (reached flipped at `$8400-$87FF`) has
no bank of its own and is still named `aux0:$0400-$07FF`.

Implementation: `DebugAddress.h`, `MemoryCpuView.cpp`, `Debugger.*`,
`debugger/Debugger_Assembler.cpp`, `debugger/DebuggerCommands.cpp`, `DebuggerSymbols.h`, `DebuggerSourceMap.h`,
`InterruptLoad.h`, `debugger/Debugger_ImGui.*` and `memoryviewer/MemoryViewer_ImGui.*`.
Regression cases run in the `debugger` test, with the memory-routing matrix
in `memory_cpu_view`, `bus_fastpath` and `ramworks_smoke`.
