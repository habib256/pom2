# Super Serial Card: telnet, keyboard bridge, sessions, Hayes modem

What happens between the card's 6551 and the host: TCP listener, telnet options, typed characters, saved sessions and the AT modem?

Files: `src/SuperSerialTransport.h`, `src/SuperSerialTcpTransport.h/.cpp`, `src/SuperSerialKeyboard.h`, `src/HayesModem.h`, `src/OwnListenerPorts.h`, `src/SessionCardsNet.cpp`, `src/SuperSerialCard.cpp`

The card itself: [card-super-serial.md](card-super-serial.md).

## TCP listener and telnet

- Listener on `127.0.0.1:port` (default 6502), one client, 4 KB rings, `TCP_NODELAY` on. The socket side sits behind
  `SuperSerialTransport`, injected at plug time (`ssc_transport_seam`, `ssc_tcp_transport`).
- It starts only when `ssc_listening_slotN` is true (the legacy global `ssc_listening` still seeds the primary card).
  Port and state are persisted.
- LF→CR on RX is symmetric; raw-mode toggle, default OFF.
- `processTelnetRx` handles IAC (WILL/WONT/DO/DONT + 2-byte + `$FF $FF` literal) and **replies**: a client whose DO/WILL
  gets no reply stays in **line mode**.
- **BINARY** is recorded per direction (`telnetBinaryRx_` / `telnetBinaryTx_`). Once agreed, RX skips
  `normalizeLineEndings` (RFC 854's NVT translation would corrupt XMODEM / ADTPro) and the TX drain stops escaping (IAC
  IAC still doubled, RFC 856). `testTelnetBinaryHonoured`.
- **BINARY turns back off**: `answerTelnetOption` updates both flags *before* its "never answer a refusal we already
  agree with" guard, so a later `DONT` / `WONT BINARY` clears it. A refusal that changes state is answered (`WONT` /
  `DONT`, RFC 1143 § 7), a cold one stays silent. `ssc_acia_smoke`.

**Tied modem lines** (`setModemLinesTied(true)`): a null-modem / USB-serial cable with DCD and DSR strapped. The status
pins read active whatever the peer does, and a connect/disconnect raises no DCD/DSR interrupt. Used by A2 File Cmd's
VDrive bench (`pom2_playtest --ssc PORT`, in pom2adventure, plugs the card raw and tied); without it the bench's "host
gone" case kills ProDOS with `RESTART SYSTEM - $01`. `ssc_acia_smoke`.

## The keyboard bridge is a terminal, not a clipboard

- `SuperSerialKeyboard.h` feeds telnet bytes to `Keyboard::pasteKeyStream` / `Memory::pasteKeyStream`, **never to
  `Memory::pasteText`** (a clipboard policy that drops control bytes). Same FIFO, cap, 7-bit mask and ][/][+ case-fold,
  no control filter: Ctrl-C, `$08`, ESC, `$04`, Ctrl-X reach the guest.
- The CR/LF collapse state is a member cleared by `reset()`, so a CR LF split across two `recv()` chunks collapses too.
- `onTransportConnected` clears the 4 KB RX ring (a real 6551 has a one-byte RDR); the TX ring is the guest's and stays.
- **A key read from the card is not typed as well.** With Apple's EPROM, `IN#2` takes a character "from ACIA or
  keyboard" ([B] SSC manual p. 55, Table A-9, page image), so giving each byte to both yields `PPRRIINNTT`. The
  keyboard's copy waits `kTypedDelayCycles` and is dropped when the guest reads the byte from the card first; one already
  typed is taken back. What the keyboard typed before the program turned DTR on is dropped from the ring then, or `IN#2`
  would run every earlier line again. Only the card's own characters are taken back, never the user's paste.

Pinned by `ssc_keyboard_bridge`, with the negative control that the clipboard paste keeps its filter.

## Sessions are saved with the link up

A listener, a telnet peer or a VSDrive host does not refuse the save. The serial record (kind 7) is the card as the
guest finds it **with its cable pulled** (`SuperSerialCard::appendSessionState`):

- A connected peer contributes the IRQ sources a hang-up raises, `connectionEdgeSourcesLocked(false)`, the one rule
  shared with `onConnectionEdge`, so the cable, tied lines and printer tap decide. Any earlier unacknowledged sample
  comes first. After that DCD/DSR read from the cable with no peer
  ([printer-detection.md](../printer-detection.md) § 5).
- A byte waiting in the RDR is kept (`01` + the byte; [B] W65C51N datasheet, introduction: "one byte of data
  buffering"); what the host ring held behind it was still on the wire, and the transmit ring had already gone out.
- **Lock**: registers, the RDR byte and the edge state are read in one hold of `bufferMtx`, the mutex the transport
  worker delivers under.
- After a load the restored card has its keyboard bridge and an idle TCP transport, and the desktop starts the listener
  or VSDrive host its settings name, **with the lock released**. An in-place load keeps the live transport. A load that
  replaces the machine joins an outgoing listener first, unlocked (`stopOutgoingHostWorkers`).

Pinned by `session_cards_net`.

## Hayes modem

The modem cable's AT layer (`HayesModem.h`, run by `SuperSerialTcpTransport`'s `runModem`).

**The guard runs on the machine's time.** `+++` is recognised by a pause in what the GUEST sends, so the guard is a
host-side peripheral the guest can see ([conventions](../conventions.md), host pacing). Timed on the host's clock, MAX
would never recognise the escape, and slow motion or a pause would take one from a burst.

- `SuperSerialCard::lineSeconds()` counts the cycles `advanceCycles` hands it at the machine clock: an accelerator's
  included, never the speed menu's pacing. It stands still in a pause, is host-side and monotonic (no snapshot, session
  or rewind moves it).
- Every byte the guest writes is stamped with it in the TX ring (`txStamp_`, parallel to `txBuf`, changed only through
  `pushTxLocked`/`popTxLocked`/`clearTxLocked`). `drainTransportTx` hands the stamps out with the bytes: NaN for a telnet
  answer the guest never wrote, which goes to the line outside the guard. The trailing guard also waits for the oldest
  byte still in the ring (`nextTxStamp`).
- The three characters are held, not passed through, while the trailing guard runs ([B] U.S. Patent 4,549,302, claims
  4-5; the grade and what would settle it are in `HayesModem.h`). One or two followed by a guard with no third have
  failed as an escape and go to the line then (`tick`).

**Commands** ([B] Hayes 44-012 Technical Reference, 1993): S0-S12 are accepted (`Sr=n`, `Sr?`); S2 (escape character,
above 127 disables) and S12 (guard, fiftieths; 0 = no timing) act; `&F`, `&C0/&C1` (DCD on from the start, `&C0`, so
`PR#n` can dial), `&D0/&D2`, `Q0/Q1` and `O1` too. Q1 silences every result code, a remote's hang-up included.

**The guest dials, so the loopback fence applies.** A destination that resolves to this host's loopback (127/8, 0/8) on
one of POM2's own listener ports is refused with NO CARRIER unless `uthernet_allow_loopback` (`HayesDialFence`,
`hayesMayDial`). Any other host:port the user typed is dialled.

- The list is the one `OwnListenerPorts.h` builds for the Uthernet II's LISTEN fence too, plus the AI server's live port.
- List and opt-in are read when the modem starts (the AI server's live port at each dial); the SSC and FujiNet ports in
  it are the settings', as of the last quit.
- A Hayes card's port is the BBS it dials, not a listener, so the quit (`persistSerialAndClockSettings`) writes its
  `ssc_listening*` as false and leaves `ssc_port*` alone. Written as a listener, the next launch would open a telnet
  listener on the BBS's port and the fence would refuse that BBS on loopback (`session_machine`).

Pinned by `ssc_keyboard_bridge` (guard, registers, fence, Q1) and `session_cards_net` (the stamps leave with the bytes
on a load).
