# AI control server (`AiControlServer`): security, HTTP, threading

Who may talk to the HTTP control server, what it refuses, and which locks its handlers take. Routes and bodies: [ai-control-routes.md](ai-control-routes.md).

Files: `src/AiControlServer.h/.cpp`, `src/AiControlServer_Listener.h`, `src/AiControlServer_Printer.cpp`, `src/AiControlServer_Program.cpp`, `src/AiControlJson.h`.

An HTTP/1.1 listener on **loopback only** that lets an external process (`curl`, an MCP driver)
drive POM2 the way a human drives the UI. Inspired by `paleotronic/microm8-cln` (`remint/`,
`fastserv/`). Default port **6503**, deliberately one off the SSC's 6502.

- It binds 127.0.0.1 **and** `[::1]` on the same port: left free, the IPv6 loopback could be taken
  by any local process, which would then receive the token of a client dialling `localhost`. With
  no IPv6 the server runs on v4 alone; a `[::1]` port already taken is a logged warning.
- **Off by default.** Settings keys: `ai_control_enable`, `ai_control_port`, `ai_control_token`.
- `--ai-control` never persists itself: `MainWindow::aiControlFromCliOnly_` marks a listener the
  CLI started, `persistSession` skips `ai_control_enable` / `ai_control_port` for it, and a panel
  Start or Stop clears the mark. A boot flag is a per-run request.
- On Emscripten the listener is a stub (`start()` returns false):
  docs/dev/wasm-build.md § WebAssembly build.

## Authentication

An optional shared secret in the `X-POM2-Token` header. With an empty token, requests are accepted
unauthenticated: a loopback-only listener limits exposure to local processes.

- **The rebinding fence runs in both modes.** The loopback `Host` requirement
  (`hostHeaderIsLoopback`) is the **first** test in `checkAuth`, before the token branch: a token
  is a secret, not an origin proof.
- **Which token.** `ai_control_token`, overridden by `$POM2_AI_CONTROL_TOKEN` wherever the server
  starts: `AiControlServer::environmentToken`, read once by the `MainWindow` constructor, serves
  the flag (`MainWindow::startAiControlFromCli`), the panel's Start and the launch that re-arms
  `ai_control_enable`. With neither set it runs token-less on loopback behind the fence and **says
  so in the log**.
- **No CORS header is emitted anywhere**: a native client needs none, and
  `Access-Control-Allow-Origin: *` would make a cross-origin brute force readable.
- **Brute force.** The compare is constant-time (`checkAuth`). `kAuthFailureLimit = 5` failed token
  guesses inside `kAuthWindowMs = 5000` arm a 429 lockout for the rest of the window
  (`authBackoffArmed` / `noteAuthFailure`), so a human-typed secret cannot be ground down.
- **Only a native client's token guess counts toward the 429 brake**: a refusal that carried
  `X-POM2-Token`, from neither a browser page nor a rebound `Host`. A page cannot send that header
  without a CORS preflight the server never grants, so a page cannot lock the real agent out.
- **Generate** (panel): `generateToken()` draws 32 characters from a 31-symbol ambiguity-free
  alphabet (~160 bits) out of `std::random_device`. The panel warns below `kMinTokenLength = 16`.

### Which `Host` passes

- `localhost`, any case, with or without port: [B] RFC 6761 § 6.3 items 3-4 and 7: resolvers
  SHOULD answer localhost names with loopback and SHOULD NOT send them to DNS, and no registrar
  may allocate one.
- `localhost.` (trailing dot) is **refused**: Safari does not trust it and sends no Sec-Fetch-*
  there (below), so a page would reach the server looking like a native client. No client adds the
  dot itself: [B] RFC 9110 § 7.2, the Host field carries the host "from the target URI" (curl
  8.7.1, measured, sends `Host: localhost.:PORT` only for a URL written so). Revert point: the
  `localhost` line of `hostHeaderIsLoopback`.
- A missing `Host` is accepted on purpose: a browser always sends one.

### Recognising a browser (`requestFromBrowser`)

**Trap: "no `Origin`" does not mean "not a browser".** A cross-site no-cors GET or HEAD, such as
`<img src="http://127.0.0.1:6503/status">` on any open page, carries no `Origin` and the real
loopback `Host`. So the Fetch metadata headers (`Sec-Fetch-Site`, `Sec-Fetch-Mode`) are read too;
no native client sends them. Their absence proves nothing: [B] W3C Fetch Metadata § 3 sends them
only to a potentially trustworthy URL, and [D] WebKit main @532917d5 SecurityOrigin.cpp:635-638
does not trust `localhost.`, so Safari's `<img src="http://localhost.:6503/status">` carries
neither Origin nor Sec-Fetch-*.

### The guest is inside the perimeter

Every path from the emulated machine to the host's loopback is fenced by default, as part of this
listener's threat model. Rule and opt-in (`uthernet_allow_loopback`):
[conventions](../conventions.md).

| Path out | Fence |
|---|---|
| Uthernet II host sockets | `checkDestination` (docs/dev/card-uthernet2.md § Uthernet II (W5100): the chip and the card) |
| libslirp | `SlirpOptions::allowHostLoopback` (docs/dev/network-backends.md § Ethernet backends and the libslirp fence) |
| Built-in NAT | `nat::routeDestination`: the gateway is loopback only under `uthernet_allow_loopback` |
| FujiNet `N:` | `destinationAllowed` (docs/dev/card-fujinet.md § FujiNet card: the guest side) |
| FujiNet peer's MODEM unit | `FujiNetCard` |
| SSC Hayes dial | `HayesDialFence` |

## HTTP rules (`readRequest`, `handleClient`)

| Request | Answer |
|---|---|
| A GET or POST the endpoint does not implement (UI-003: `/status`, `/screen.ppm` are GET-only) | 405 with `Allow`: its methods plus OPTIONS ([B] RFC 9110 § 15.5.6) |
| Any other method, any path | 405 with the server's set (GET, POST, OPTIONS) |
| OPTIONS, any path | 204 |
| Preamble over 64 KiB, or body over 1 MiB | refused; each refusal says why |
| Any `Transfer-Encoding`, or a body with no length | 411 ([B] RFC 9112 § 6.3 last paragraph, RFC 9110 § 15.5.12): read as empty, a chunked `/reset {"kind":"soft"}` would run a HARD reset |
| `Content-Length` not all digits; two `Content-Length` or two `Host` lines; whitespace before a colon; an obs-fold line | 400 ([B] RFC 9112 §§ 6.3, 3.2, 5.1, 5.2) |

Header values lose leading and trailing optional whitespace ([B] RFC 9112 § 5).

**Graceful close**: FIN, then read until the peer's FIN, at most 200 ms (`finishSendingAndDrain`).
The SSC telnet listener's worker thread does the same, and so does the FujiNet SP-over-SLIP
listener, for a refused second peer and for a peer its worker drops. That worker detaches a dropped peer under the locks and drains it with none held
(`SpTransport::retirePeer` / `finishRetired`), so no guest call waits for it, including a peer
that only ever times out on INIT. A drop on the CPU thread stays abrupt.

**JSON.** The parser is hand-rolled (`jsonParseValueAt`, shared with the printer routes): a flat
request reader, not a document parser, on the "minimum external deps" policy. It decodes `\uXXXX`
(including surrogate pairs, with lone halves replaced by U+FFFD). Escape control
bytes with JSON escapes such as `\n` or `\u000a`. Unterminated strings, raw control
bytes and unknown escapes yield no text. Nested object fields cannot supply a
top-level option. Send flags as literal `true` or `false`. Query names and values
decode percent escapes after splitting on `&` and `=`. A literal `+` stays a plus.

## File paths (`safeCwdRelativePath`)

Paths are canonicalised (a final-component symlink is refused) and must land in one of:

| Place | Access |
|---|---|
| The working directory, unless it is `$HOME` or above it (a Finder launch runs from `/`, a desktop AppImage from `$HOME`) | read, write |
| The per-user data directory (`pom2::userDataDir()`) | read, write |
| The executable's directory and, beside it, only the asset folders `Resources`, `share/POM2`, `bundled_disks`, `disks_5.4`, `disks_3.5`, `hdv`; not the binary's whole parent, which is `/usr` on an FHS install | read only: `/disk`, `/snapshot/load`, `/session/load`, `/program/load`, `/debug/symbol`, and the disks and debugger files a session records |

A disk mounted from the last follows the normal media write policy.

## Threads and locks

One worker thread, one client at a time. Each request takes `EmulationController`'s state lock for
exactly the slice that touches CPU/Memory/slot state, as the UI thread does. `/keyboard` needs no
state lock: `Memory`'s own paste-queue mutex covers it.

Rules of the media handlers (`handleDiskInsert`, `handleDiskEject`):

- **No error reply is sent with `stateMutex` held.** A socket write has a 4 s `SO_SNDTIMEO`, so a
  client that does not read would freeze the machine and the window. Every `sendJsonError` is
  composed outside the lock scope.
- **A swap invalidates the rewind ring**, as the host-side mounts do
  (`invalidateRewindForMediaChange`): `ctrl_->rewind().clear()` under a second lock scope right
  after the swap's (`lockState()` is not recursive).
- **The card is re-checked for identity, not null.** The mount reads the file unlocked, and a
  profile switch or a Slot Config change may rebuild the slot meanwhile: both handlers re-resolve
  the card and compare pointer *and* slot before committing.

## Tests

| Test | Pins |
|---|---|
| `ai_control_server_smoke` | `testAuth`, `testAuthHardening`, methods and OPTIONS, `POST /mem`, JSON escapes, `/eject` |
| `ai_control_mem_bank` | `/mem` bank names |
| `ai_control_rebind` | re-binding the port after served connections (portable subset: the Windows job runs it) |
