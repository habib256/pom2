# Logging

What reaches the console, at which level, and why every message is sanitised.

Files: `src/Logger.h`

One `fprintf` to stderr under a mutex.

- **Every message is sanitised first** (`pom2::sanitizeLogText`). What is
  concatenated in is routinely not ours (a disk path out of `state.cfg`, a host
  filename, a `tnfs://` path), and a POSIX filename is any byte but `/` and NUL: a
  raw newline or escape sequence could forge a log line or rewrite the terminal.
  Printable ASCII and every byte ≥ 0x80 (UTF-8) pass unchanged; C0 controls and DEL
  become visible `\n` / `\r` / `\t` / `\xNN`; a line is capped at 8 KiB with a
  marker. Central because there are hundreds of call sites and no POM2 message
  legitimately carries a newline. Pinned by `log_escape_sanitize`.
- **Console level**: Info and above by default: the version, the machine, the
  media, anything wrong. The plumbing (which card ROM was found where, audio buffer
  sizes, the start-up resets) is Debug. `POM2_LOG=debug` shows it, `warn` / `error`
  narrow it (`Logger::setConsoleLevel`).
- **The same Info line repeated within one second is printed once**: start-up
  builds the default machine and then the saved profile, which would announce each
  mounted disk several times. One second, so an event that really repeats (a save, a
  mount) is still reported each time.
- **Neither applies to a sink** (`setSink`): a libretro frontend has its own level
  filter and gets every line.
- **A line a script waits for stays at Info**: `tools/wasm_links_smoke.mjs` reads
  the console (`booted disk:`, `--mount`).
