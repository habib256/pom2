# Speaker SFX editor

What does the beeper editor of the Tools menu hold, and how is a sound previewed without the machine?

Files: `src/sfxbeep/` (shared verbatim with POM1), `src/Pom2SfxHost.h/.cpp`, `src/SfxPreviewAudio.h`

- 70 built-in cues, a pitch / duration curve, and an assembler export of the table a program plays through `$C030`.
- It holds one sound and has no undo, so a click in the bank asks before it replaces one that was changed and not exported
  (`chooseBankCue`, pinned by `sfx_editor_ui`).
- POM2's host previews it with its OWN audio source (`SfxPreviewAudio.h`: pulses to a square wave at the active profile's CPU
  clock), so it sounds with the machine stopped (`playsWhileCpuStopped`) and costs no CPU time. Pinned by `sfx_preview`, pitch
  included.
