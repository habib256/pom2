# Headless capture and the boot smoke (`pom2_headless`)

How `pom2_headless` runs a bounded, deterministic capture, what its exit 3 means, and what its interactive mode defaults to.

Files: `src/pom2_headless.cpp`

`--help` is the full option and exit-code list.

## Boot smoke

`pom2_headless --frames 300 --screenshot out.ppm` runs N frames inline through
`tickFrame()` (no worker thread, no sleeps, deterministic), renders one
`Apple2Display` frame and fails with exit 3 if every pixel matches the top-left one
(not checked in a scripted run: `--until`, `--cycles`, a loaded program, the test
port).

- It resolves ROMs through `pom2::findResource`, so running it from a package's
  `usr/` exercises the package's *own* asset resolution. That is why every release
  job runs it against the packaged binary: `POM2 --help` passes just as happily with
  an empty `roms/`. The release smoke passes `--rom` from the checkout, since the
  package has no ROM to boot.
- The frame is drawn with the machine's character generator, found the way a profile
  switch finds it (`loadProfileCharRom`: a //e's 4 KB set, an unenhanced //e's, a
  ][+'s), and with POM2's built-in font only when none is found; stderr names which.
- With no disk it does not plug the Disk II: an empty drive parks the II+ autostart
  in the boot PROM forever and photographs the uninitialised text page.
- The P6 PPM is written before the flat-colour check, so an exit-3 capture can still
  be inspected. That check establishes only a nonuniform image, not a successful
  guest OS boot.

## Capture or interactive

- A positive `--frames N` or any `--screenshot path` enables capture (so do options
  such as `--screen-text` and `--until`). A screenshot with no positive frame count
  runs 300 frames (3600 with a stop address, a loaded program or the test port); `--frames 0` alone retains interactive mode. Capture skips the SSC
  TCP listener and the setup paste.
- Interactive mode requires a disk (with no `disk2.rom` the card boots POM2's own
  PROM), starts the SSC listener on port 6502 and queues `PR#2\rIN#2\r` after six
  emulated seconds; `--port`, `--paste-after`, `--setup` or `--no-setup` change that.
- The legacy disk probe is `disks_5.4/dos33_master.dsk`; packages require an explicit
  `--disk` to select a curated image.
- `--rom` changes the firmware file without applying a desktop profile or enabling
  IIe memory mode. `--iie` does the latter. The CPU follows the dump: NMOS on a ][, a
  ][+ and an unenhanced //e.

Pinned by `headless_boot_capture`, `headless_iie_char_rom`, `headless_ii_char_rom`.
