# FujiNet link: SP-over-SLIP, transports, threads, helper

How POM2 talks to the FujiNet peer: layers, enumeration, time budgets, locks, the serial line and the bundled helper process.

Files: `src/SlipFramer.h`, `src/SpTransport.h`, `src/SpTcpTransport.cpp`, `src/SpSerialTransport.cpp`, `src/SpOverSlipLink.*`, `src/FujiNetTransport.h`, `src/FujiNetRuntime.*`, `src/ChildProcess.*` · Guest side and sources: [card-fujinet.md](card-fujinet.md)

| File | Concern |
|---|---|
| `SlipFramer.h` | SLIP encode/decode. No I/O, no threads, no protocol |
| `SpTransport.h` + `SpTcpTransport.cpp` / `SpSerialTransport.cpp` | Byte pipe. TCP: POM2 listens on `127.0.0.1:1985`, a FujiNet *desktop build* connects in. Serial: POM2 opens a serial device (below) |
| `SpOverSlipLink.*` | Session: sequence numbers, the bounded round trip, enumeration, the peer-watching worker |
| `FujiNetCard.*` | `SlotPeripheral`: slot ROM, the `$C0n2` trap, RAM/register marshalling |

## Time budgets

`transact()` blocks the CPU thread under `stateMutex`: the 6502 is parked in its
`JSR` for the whole round trip, as on the hardware. A completion register the ROM
polls would change the guest-visible protocol and break "any FujiNet software works
unmodified". **So a stalled call holds `stateMutex` for its whole budget**: neither
the UI nor the AI control server can take the lock and POM2 looks hung; invisible at
250 ms, very visible at 3000 ms over a real network.

| Call | Budget |
|---|---|
| Local call | **250 ms** default; panel 50-5000 ms, key `fujinet_timeout_ms_slot<N>` |
| Selected remote host/directory operations, block I/O of mounted images | at least **5 s**, subject to an explicit outer call-budget cap |
| The peer's own N: (with `fujinet_builtin_network` off) | **6 s** (its TCP connect runs up to 5), once per silence: a dead peer costs 6 s plus two local budgets, 6.5 s by default, then the link drops it and calls fail at once |
| Reset courtesy sweep | 400 ms in all |

Write and read share ONE deadline (`setWriteDeadlineMs`), taken *before*
`writeAll()`: otherwise a wedged peer holds `stateMutex` for the sum of the two.
Peer acquisition and enumeration live on the worker thread. Delayed-peer status:
[NETWORK-004](../backlog/network.md#network-004).

## Locks

- **Two peer-teardown entry points on purpose:** `peerLostLocked()` for callers
  already holding `callMtx_` (`transact()` itself), `handlePeerLost()` for everyone
  else. `std::mutex` is not recursive: taking it twice deadlocks the CPU thread with
  the 6502 parked mid-call.
- **Status readers have their own lock.** `isConnected()`, `describe()` and
  `lastError()` read `transport_` from the CPU worker (`$C0xx` path) and the UI while
  `stop()` destroys that transport: a use-after-free without a lock. They cannot take
  `callMtx_`, held for the whole round trip: the UI would park behind a silent peer
  to paint a status dot. `transportMtx_` (`SpOverSlipLink.h`) guards the pointer
  alone. Order: **`callMtx_` → `transportMtx_`, never the reverse.**

## Enumeration

The SmartPort daisy-chain sweep: INIT unit 1, 2, … The firmware answers the LAST
device's INIT with `$FF` (ENDOFCHAIN): that device exists and has its bus ID. It
sends nothing for an INIT past it ([C] fujinet-firmware `lib/bus/iwm/iwm.cpp`
`handle_init` :743-770 @ v1.5.2 `a42569f`, :880-896 @ HEAD `3e27b25`). So the `$FF`
unit is registered and the walk stops there (the AppleWin fork registers it too);
any other non-zero status stops it with nothing registered. Trap: reading `$FF` as
"one high" drops the last device, the MODEM.

Chain: DISK0-3 on v1.5.2 (`fuji.h:27-30` `MAX_SP_DEVICES` 4) or DISK0-7 on HEAD
(`iwmFuji.h:14`), then CPM, CLOCK, NETWORK, FUJINET, PRINTER, MODEM ([D] v1.5.2
`lib/device/iwm/fuji.cpp:1339-1354` + `src/main.cpp:428-432`, added with
`push_front`). Live run against the bundled FujiNet-PC v1.5.2 (2026-12-04): 10
devices, FUJINET_DISK_0..3, CPM, FN_CLOCK, NETWORK, THE_FUJI, PRINTER, MODEM; the
tenth INIT answered 255; the guest then booted CONFIG from unit 1 in 117 calls with
no timeout.

`kMaxUnits` is 32. 8 is not enough: the sweep would stop after the disks, and since
"how many devices?" is answered locally from that count, the guest never probes
further and every non-disk function is invisible. A short chain costs nothing.

## The TCP listener authenticates nobody

Recorded, not fixed: the first process to connect to `127.0.0.1:1985` *is* the
SmartPort device. The protocol (fujinet-pc's wire) has no handshake to add one to,
and inventing one would break unmodified FujiNet software. The exposure is stated at
the listener: loopback only, armed only while the card is plugged; the arming, the
logging and the INIT-grace drop are documented in place.

## The serial transport

**No FujiNet board answers on it.** SP-over-SLIP is compiled only into the PC build
([C] fujinet-firmware `lib/devrelay/README.md` @ HEAD 3e27b25, "ESP: globbed, but
`DEV_RELAY_SLIP` is never defined there"; `fujinet_pc.cmake` @ v1.5.2 a42569f). The
peer is FujiNet-PC built with `SLIP_PROTOCOL=COM`, which opens the first USB serial
port ITSELF as the device side (`lib/bus/iwm/connector_com.cpp`): it reaches POM2
only across a crossed serial link, and it drops any frame split across two reads
(`COMConnection.cpp` clears its buffer after each split), which 115 200 baud makes
likely.

Writes are bounded: `SerialPort::writeAll(p, n, timeoutMs, abort)` takes one deadline
for the whole call and a stop latch re-read every 25 ms slice, never a fresh poll per
stall (it runs on the CPU thread under `stateMutex`), on Windows too.
`SpSerialTransport` honours `setWriteDeadlineMs` like TCP.

## Helper process

POM2 can launch a FujiNet desktop build (`ChildProcess`, `FujiNetCard::startHelper`)
and terminates its whole **process group** on exit: killing only the direct child
leaves grandchildren holding the loopback port, and the *next* POM2 fails to bind
1985. `killGroup` sends SIGKILL to the group again and again until the leader is
dead and a few times after: a process forked while one sweep walked the group could
miss it (macOS 15: one teardown in two left a survivor when the shell was starting
its jobs at that moment, measured 2026-12-29). The leader is reaped LAST: its corpse
keeps the group id from being given to another process.

Desktop packages include SHA-256-pinned upstream FujiNet-PC Apple v1.5.2 binaries
where upstream publishes them (macOS arm64/x64, Windows x64, Linux x64). POM2 copies
the runtime to per-user data before starting it, preserving writable configuration
and SD storage. It does not touch the helper's `fnconfig.ini`: WiFi credentials live
there, and the firmware's Apple default for Bus-over-IP is already 127.0.0.1:1985.
Vendoring the firmware source was considered and rejected:
[fujinet_plan.md](../archive/fujinet_plan.md) § 8.

## Tests

`slip_framer`; `sp_over_slip_link` (its fake peer models the firmware: `$FF` last,
silence past it; CONTROL length prefix; delayed directory); `fujinet_link_seam`;
`fujinet_runtime`; `child_process` (`testForkDuringTheSweepIsKilled`); `serial_port`.
