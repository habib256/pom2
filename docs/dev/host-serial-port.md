# Host serial ports (`SerialPort`)

How POM2 opens a real serial device on the host, and the traps of doing it. The emulated 6551 is another thing: `SuperSerialCard` bridges to TCP and opens no host device.

Files: `src/SerialPort.h/.cpp`; test `tests/serial_port_test.cpp`.

One compat pair covering POSIX `termios` and Win32 `DCB` (to serial what `SocketCompat.h` is to
sockets), with no knowledge of the protocol on the other end. First user: the FujiNet USB
transport. `POM2_HAS_SERIAL` is 0 under Emscripten only.

**Exclusive open.** POSIX: `open()` then `ioctl(TIOCEXCL)` (best effort: root, and a driver that
refuses the ioctl, bypass it); a second open fails with EBUSY, reported as "in use by another
program". Windows: `CreateFileA` with share mode 0; a second open fails with the system's message.

## Three silent traps it removes

1. **The ESP32 auto-reset circuit.** The board's USB bridge drives **EN (reset)** and **IO0 (boot
   select)** from DTR and RTS (how `esptool` enters the ROM bootloader with no button press): EN is
   held low, the chip in reset, while RTS is asserted and DTR is not ([D] esptool v4.8.1 `esptool/reset.py:98-99`). The host's driver raises both lines at the
   open ([C] Linux v6.12 `drivers/tty/tty_port.c:524-527`; [C] IOSerialFamily-93.200.2
   `IOSerialBSDClient.cpp:2400-2408`; [C] Windows-driver-samples `bc620750`
   `serial/serial/pnp.c:1362-1363`). Left there, **the user's FujiNet reboots, or strands in the
   bootloader, every time POM2 opens the port**, and the symptom ("my FujiNet
   restarts when I launch the emulator") points nowhere near the emulator.
   - `open()` brings both down **without passing through "DTR off, RTS on"**: on POSIX both in one
     `TIOCMBIC`; on Windows RTS in a `SetCommState` of its own before the DCB that lowers DTR,
     because the reference driver applies a DCB's DTR setting before its RTS one
     (`modmflow.c:240-246`, then `:354-361`).
   - It clears **`HUPCL`**, so that *closing* the port (quitting POM2) does not drop DTR and reset
     the board.
   - [F] Whether a USB bridge's driver changes both lines in one transfer is per driver; settled by
     a scope on EN while POM2 opens a FujiNet's port.
2. **Raw mode is not optional.** SLIP frames carry `$11`/`$13`, which `IXON` eats, and `$0D`/`$0A`,
   which `ICRNL`/`ONLCR` rewrite. `cfmakeraw` plus an explicit re-clear of those flags; on Win32,
   `fBinary` with every flow-control field disabled.
3. **macOS: `/dev/cu.*`, never `/dev/tty.*`.** The `tty.` twin blocks on carrier detect, which a
   USB CDC device never raises, so the open never returns. `enumerate()` only reports `cu.*`.

Also: Win32 needs the `\\.\` prefix or `COM10` and above resolve to nothing. On Linux a user
outside the `dialout` group gets a bare `EACCES`; `lastError()` spells out the fix.

## Enumeration

| Host | Source |
|---|---|
| Linux | `/dev/serial/by-id/*` preferred: those names survive a replug, `ttyACM0` does not |
| macOS | `cu.usbmodem*` / `cu.usbserial*` |
| Windows | `HKLM\HARDWARE\DEVICEMAP\SERIALCOMM`; a value's data is read to its first NUL (`comNameFromRegData`), a value too long for the buffers is skipped and the scan goes on |

The cable list (`enumerateCables`) adds, on Linux, the `ttyS*` whose `/sys/class/tty/ttySn/type` is
non-zero (`sysfsSerialPortPresent`; 0 is `PORT_UNKNOWN`, [C] Linux v6.12
`drivers/tty/serial/serial_core.c:2910-2917`, `include/uapi/linux/serial.h:51`). **Never open a
`/dev/ttyS*` to find out**: an open raises DTR and RTS on a real port. So the list cannot say
"(in use)".

## Tests

`serial_port_test.cpp` uses a **pty pair** (`posix_openpt`/`grantpt`/`unlockpt` gives a real slave
device node). It pins the *termios* half of trap 1 (HUPCL clear, CLOCAL set), the binary round
trip, and the sysfs and registry rules. Limit: a Linux pty has no modem-control lines (`TIOCMGET`
fails on both ends), so DTR/RTS levels are asserted only when the device has them. The ORDER in
which `open()` lowers the lines is pinned on every OS by a scan of `src/SerialPort.cpp` (one
`TIOCMBIC`; RTS's `SetCommState` and `CLRRTS` before DTR's). The line-state half is on the manual
checklist in [fujinet_plan.md](../archive/fujinet_plan.md).
