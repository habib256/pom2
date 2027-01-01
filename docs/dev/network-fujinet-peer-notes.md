# Driving a real FujiNet peer: what bites

What goes wrong between the guest, POM2 and a real FujiNet, and how to tell which one is at fault.

Files: `src/SpOverSlipLink.cpp`, `src/FujiNetCard.cpp`, `src/FujiNet_ImGui.cpp` · [card-fujinet.md](card-fujinet.md) · [network-fujinet-link.md](network-fujinet-link.md)

Measured 2026-08-21 against the `fujinet-go-apple2-desktop` firmware (build not
recorded) serving a TNFS-hosted image, unless stated otherwise. POM2 bundles
FujiNet-PC v1.5.2 (`a42569f`), a different build.

## Diagnose first

- **`POM2_TRACE_FUJINET=1` traces every call.** Peer death is a WARNING with the
  session's lifetime and what it served:
  `peer LOST after 22 s — 40 call(s) served, 0 timeout(s)`. A peer that dies after
  two calls is a different bug from one that dies after ten thousand.
- **`FN ERROR` / `NO PEER`** are [POM2's messages](card-fujinet.md#fn-error-and-no-peer).
- **POM2 looks frozen during a network-backed call**: deliberate, see
  [time budgets](network-fujinet-link.md#time-budgets).
- **A host-side per-application firewall can look exactly like a relay bug.** With
  Little Snitch on a Mac, every outbound *UDP* datagram of the firmware process was
  dropped while TCP was allowed. TNFS tries TCP first and falls back to UDP: a 28 s
  stall, then "File System error", with POM2 nowhere in the path. Isolate it by
  browsing from the firmware's own web UI, which never touches the emulator.

## Using it

- **Attach the peer BEFORE booting from the card.** The //e autostart scans slot 7 at
  power-on; with no peer the card steps aside to slot 6, and a later `PR#7` without a
  peer only prints the error. Order that works: reset to the BASIC prompt, attach the
  FujiNet, *then* `PR#7`.
- **The web admin UI (127.0.0.1:64001) is the reliable way to mount media**, far more
  than the guest-side CONFIG program: `/browse/host/N` walks a TNFS host,
  `?action=newmount&slot=N&mode=r` fills a drive slot.
- **Slow TNFS.** That run exceeded a uniform 250 ms budget, with
  `fujinet_timeout_ms_slot<N>` = 3000 as the workaround; `transact` now gives remote
  calls at least 5 s, and a delayed-directory fake peer covers it. Revalidate the
  actual peer and image before claiming the boot is resolved end to end:
  [NETWORK-004](../backlog/network.md#network-004).
- **The go-desktop peer is a shared library, not a daemon.** The "FujiNet Go Apple II"
  bundle ships `libfujinet.dylib` and a runtime tree (`fnconfig.ini` + `SD/` +
  `data/`). Entry point `fujinet_desktop_start_runtime(root, config, sd, data, port)`
  (non-zero = started), and `fujinet_desktop_stop_runtime()`. Its `fnconfig.ini`
  carries `[BOIP] host=127.0.0.1 port=1985`, what the card listens on. (The bundled
  v1.5.2 runtime says `host=localhost` and an empty `port=`, which falls back to
  `CONFIG_DEFAULT_BOIP_PORT` 1985, `lib/config/fnConfig.h:42` @ a42569f.)
  **Do NOT poll `fujinet_desktop_copy_recent_log()` on a timer:** it killed the
  runtime a few seconds after every start, right after it answered the enumeration.

## Quirks of the peer POM2 works around

- **`CONTROL` needs the control list's 2-byte length prefix** (`SpOverSlipLink::control`).
  The peer skips exactly `11+2` bytes before reading the list. Without the prefix, a
  list shorter than two bytes runs its iterator past the packet, throws an uncaught
  `std::length_error` and **aborts the whole FujiNet process**; a longer list loses
  its first two bytes, and CONFIG shows empty host and drive slots while the web UI
  shows them populated. Pinned by `sp_over_slip_link`.
- **Malformed DIB name.** That build makes `"FUJINET_DISK_" + std::to_string(disk_num)`
  with `disk_num` a `char` holding an ASCII digit, so `FUJINET_DISK_0` calls itself
  `FUJINET_DISK_48`; NETCAT prints "FUJINET_DISK_0 NOT FOUND" and stops.
  `repairDibName` fixes the relayed status, narrowly enough to evaporate once upstream
  is fixed. [D] v1.5.2 a42569f `disk.cpp:170` and HEAD 3e27b25 `disk.cpp:104` (checked
  2026-12-03) build the name from the character itself and do not have the bug.
- **Its `N:` answers "connected" without connecting.** The Apple II gets
  `CONNECTED to N:HTTP://…` and no outbound socket opens (watched live on the peer's
  descriptors). Not the relay: the same firmware opens real TCP for TNFS on the same
  machine; its WiFi is a `DummyWiFiManager`. Hence the
  [built-in `N:`](network-fujinet-n-device.md). FujiNet-PC v1.5.2's `N:TCP` does open
  real sockets.

End-to-end check: NETCAT reported `NET DEV IS 11` and reached
`CONNECTED to N:HTTP://THEOLDNET.COM/`; the panel listed all 13 devices.

### The printer unit and CONTROL $00

On that build a `CONTROL` to the PRINTER unit aborts the peer, though the packet is
byte-identical in shape to those the neighbouring units answer. [F] The mechanism is
unknown: `Request::from_packet` does not depend on the unit, so it cannot fail for
one unit alone, and v1.5.2 a42569f answers CONTROL to its printer with `$21`
(`iwm_return_badcmd`). Settled by: the same reset against the bundled v1.5.2.

The guest-reset broadcast goes out on EVERY reset and boot, so an affected peer would
die each time, a moment later, with symptoms that do not point at a reset
("connection error", "FujiNet not found", a browser that loads and cannot fetch).
The broadcast skips the printer and a guest-issued reset to it is answered locally.
`isPrinter()` matches the DIB name, so a fixed firmware needs no change here.
