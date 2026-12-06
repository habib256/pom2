# Cassette record audit — 2026-12-06

The SDK can inspect a tape before the machine reads it. Libretro uses that
inspection to select a machine and decide whether to type `LOAD` and `RUN`.

| Fixture | Before | Expected |
|---|---|---|
| A pulse train containing `42 BD` followed by the start of another byte | The decoder reported a valid checksum because `BD` is the checksum of `42`. | The decoded prefix remains available with a failed checksum. |
| A valid two- or three-byte BASIC header followed by a program with a bad checksum | The header alone selected Integer BASIC or Applesoft startup. The libretro test observed `]LOAD` on screen for the damaged Applesoft tape. | The tape remains mounted for manual loading. Libretro reports the failed program checksum. |

`cassette_records` checks both header shapes and the incomplete byte.
`pom2_libretro_formats` checks that the valid Applesoft tape still loads and
runs through the emulated ROM, and that libretro leaves the damaged tape at
the prompt.
