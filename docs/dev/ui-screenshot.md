# Screenshots (F9)

What an F9 screenshot contains, how it is named and published, and its metadata.

Files: `src/ScreenshotExport.*`

- `screenshot_NNN.png` in `userDataDir()/screenshots`, published atomically under a new name. `ScreenshotExport` encodes
  native RGB pixels outside the machine and demod locks.
- **Numbering** scans PNG and legacy PPM names, regardless of case. If the destination is taken at publication, the
  export retries with the next number, using the same PNG bytes.
- **Metadata**: the `POM2` [PNG iTXt](https://www.w3.org/TR/2025/REC-png-3-20250624/#11iTXt) chunk holds UTF-8 JSON:

| Key | Value |
|---|---|
| `schema` | 1 |
| `software`, `video_standard`, `width`, `height`, `crt_enabled` | |
| `machine` | profile key |
| `monitor` | CrtPresets key |
| `crt` | all resolved CrtPresets fields, plus `pal_mode` and `text_sharp`; and `pal_monitor` / `pal_cross_colour`, written only where the PAL //e encoder's burst is decoded on a composite colour pipeline, absent otherwise |
| `capture_stage` | `"framebuffer_before_gl_effects"` |
| `gl_effects_applied` | `false` (with `capture_stage`: these are context settings, not baked-in effects) |

- No media path is recorded.
- An OE GPU capture schedules CPU demodulation before copying pixels.
- The headless and HTTP PPM capture contracts are separate from this format.
- Pinned by `screenshot_export` (pixels, UTF-8, CRCs, concurrent exports, numbering, failure paths).
