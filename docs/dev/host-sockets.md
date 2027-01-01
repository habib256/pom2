# Host sockets (POSIX / Winsock)

Which helper must socket code use so that it is right on both POSIX and Winsock, and which silent trap does each remove?

Files: `src/SocketCompat.h`, `src/SocketUtil.h`, `src/Pom2Build.h` (`POM2_HAS_SOCKETS`)

`SocketCompat.h` is the ONE place that answers "POSIX or Winsock?". `SocketUtil.h` is built on it: the accept/SIGPIPE
idioms, bounded resolve/connect, the graceful close `finishSendingAndDrain`. `POM2_HAS_SOCKETS` is 0 for **Emscripten
only**; Windows is a full host-socket target.

| Consumer | For |
|---|---|
| `W5100Device`, `W5100HostSockets`, `W5100NameResolver` | Uthernet II TCP/UDP/DNS |
| `SuperSerialTcpTransport` | SSC telnet bridge |
| `AiControlServer` | HTTP control API |
| `SpTcpTransport`, `FujiNetNetDevice`, `TnfsClient` | FujiNet: SP-over-SLIP TCP pipe, network device, TNFS |
| `NatHostSockets` | built-in NAT |
| `adtpro/AdtUdpLink` | ADTPro over UDP |
| `HostAddresses` | this computer's LAN addresses |

## Seven Winsock traps

They are **silent**: code that compiles clean can still be wrong. Each is removed by a helper, not by remembering.

| # | Trap | Helper |
|---|---|---|
| 1 | `SOCKET` is **unsigned**; failure is `INVALID_SOCKET`, not -1, so `fd >= 0` is always true and `fd = -1` marks a socket *valid* | `socket_t`, `kInvalidSocket`, `isValidSocket()` |
| 2 | Errors bypass `errno` (`WSAGetLastError`, `WSAEWOULDBLOCK`, no `strerror`) | `lastSocketError()`, `errWouldBlock/InProgress/Interrupted()`, `socketErrorText()` |
| 3 | `close()` closes a CRT fd, not a socket; no `fcntl(O_NONBLOCK)` | `closeHostSocket()`, `setNonBlocking()`, `shutdownBoth()` |
| 4 | The stack needs `WSAStartup` before the first call | `ensureSocketStack()` |
| 5 | A member `closeSocket()` shadows a namespace-scope one: class scope wins, `socket_t`→`size_t` converts silently, infinite recursion (`W5100Device` has a chip-level `closeSocket(size_t)`, the CLOSE command; `uthernet2_w5100_smoke` catches it as a segfault) | the helper is named `closeHostSocket`, deliberately |
| 6 | `SO_REUSEADDR` on Winsock lets another local process hijack a listener | `setListenerBindPolicy()` |
| 7 | Winsock reports datagram-scoped errors (`WSAEMSGSIZE`, ICMP-derived `WSAECONNRESET`) on unconnected UDP | `errDatagramDiscard()`, `disableUdpConnReset()` |

## Other Windows-only details

- **Readiness waits use `select()` on Windows, not `WSAPoll()`.** `W5100Device::poll()` waits for WRITE on a socket with a
  non-blocking connect in flight and must learn about a *refused* connection too; on Winsock the documented channel for
  that is `select()`'s `exceptfds`. Otherwise a guest polls `SN_SR` forever on a refused connection. `waitSocket()` folds
  the exception set into "ready", so the caller does what it does on POSIX: wake, then ask `getsockopt(SO_ERROR)` which
  happened (`connectResult()`).
- `SO_RCVTIMEO` takes a `DWORD` of milliseconds, **not** a `timeval` (accepted, then read as garbage).
- There is no `SIGPIPE`: `disableSigpipe`/`sendNoSignal` are no-ops.
- `inet_ntoa` is avoided entirely (static buffer, two threads logging at once splice each other's addresses; MSVC
  deprecates it): use `peerAddressText()`.

## Verification

Cross-compile: `x86_64-w64-mingw32-g++ -fsyntax-only` over every `src/*.cpp`, which also proves the include order is safe
in the big consumers. `SocketCompat.h` turns the one remaining ordering hazard (a TU that pulled `windows.h` in first, so
winsock v1 is already loaded) into a single `#error` instead of fifty redefinition errors.
