# Memory viewer and disassembler

How the memory viewer reads and edits the machine without side effects.

Files: `src/memoryviewer/MemoryViewer_ImGui.*`, `src/memoryviewer/MemoryViewerPolicy.*`, `src/Disassembler6502.*`

- Up to eight windows, each hex (banks, text) or a code view.
- **Reads**: once per frame, under the caller's state lock, it copies what the CPU would fetch
  (`Memory::snapshotCpuView`: the banked view, not the flat `Memory::data()` mirror), so the viewer never triggers a
  soft-switch side effect.
- **Edits** go through `Memory::memWrite` (ROM protection applies), via `DebugCoordinator`, after the read lock is
  released.
- A saved source must round-trip with the same bank index and segment.
  Failed source parsing leaves the caller's bank unchanged. Invalid wheel
  deltas are ignored so the next trackpad movement still works.
- Page Up and Page Down keep one row in common when possible. A one-row
  hex view moves by one row, including when a horizontal scrollbar is visible.
- Per-byte change flash by frame-counter delta.
- Search: hex sequences and ASCII (raw and high-bit-set).
- `Disassembler6502` is stateless: `(mem*, pc) → mnemonic + length`.
