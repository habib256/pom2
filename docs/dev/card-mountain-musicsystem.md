# Mountain Computer MusicSystem

How the two-card MusicSystem makes sound from the Apple's own memory, and what is still unknown about it.

Files: `src/MountainMusicSystem.h`, `src/MountainMusicSystem.cpp`, `src/MusicSystemAudio.h`, `src/MusicSystemAudio.cpp`, `src/SlotBusClock.h`

Two cards in consecutive slots, joined by a ribbon cable: catalog `mcms1` (slot S: volume, light pen,
interrupts, the sound) and `mcms2` (slot S+1: the oscillator registers and the DMA switch).
`MountainMusicSystem.h` grades every fact; the source is the MusicSystem Operating Manual, ch. IX.

- **Sound from the Apple's own memory.** Sixteen 8.8 pointers walk 256-byte waveform pages; one DMA fetch
  every 2 bus cycles, so a sample of each oscillator every 32. Fetches go through `Memory::peekCpuView`, which
  has no side effect. Even oscillators left, odd right.
- **The 6502 at half speed** while the DMA is on: `cpuSpeedMultiplier()` answers 0.5 and `requestSliceEnd()`
  applies it from the instruction that switched it. The card itself counts slot-bus cycles (`SlotBusClock`),
  so neither that nor an accelerator moves its pitch or its interrupt.
- **Interrupt**: 32 bus cycles low every 8192. Nothing acknowledges it, so its length matters: shorter than an
  instruction and ticks are lost, longer than a handler and one is taken twice.
- **State** is card 1's alone (session kind 47); card 2 (kind 48, empty) finds card 1 through the slot bus at
  each access. Either card alone is inert and the factory warns.
- **Audio**: one stereo frame per 32-cycle scan, stamped in bus cycles, box averaged to the host rate, then a
  13 kHz second-order low-pass.
- **Departures from MAME** (`a2mcms.cpp` @ `3b0cabaf`), on the manual's word: the sides (MAME swaps them),
  two references to start the DMA (MAME: one), the half-speed CPU (not in MAME), the pointer moved after the
  fetch.
- **[F] Open**: the filter's shape, the absolute level, the interrupt's length, and which stage of its counter
  (read as a CD4040) the factory jumper picks.
- **Not modelled**: the light pen, the interrupt rate jumper.

Pinned by `mountain_musicsystem`. `musicsystem_probe` boots a real disk and writes a WAV: MusicSystem 2.0's
Music Player finds the pair and plays its own songs, Für Elise in tune with the melody right and the bass left
as its screen says (2026-12-28). The alphaSyntauri software boots and starts the card, but its music keyboard
is another card, which POM2 does not have.
