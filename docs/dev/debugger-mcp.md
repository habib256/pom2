# MCP debugger workflow

How does an MCP or DAP client load a program, set breakpoints, step and read the machine through the control server?

Files: `src/AiControlServer.cpp`, `tools/vscode-pom2/`, `tests/pom2_dap_test.py`

Same loopback host, token and file roots as the HTTP API (docs/dev/ai-control-server.md § AI control server (`AiControlServer`): security, HTTP, threading). The
[DAP adapter](../../tools/vscode-pom2/README.md) shares these verbs.

## Workflow

Start the desktop application with `--ai-control=6503`. `POST /mcp` returns JSON over Streamable HTTP; the worker handles
one request at a time. It supports
[2026-07-28 request metadata](https://modelcontextprotocol.io/specification/2026-07-28/basic/transports/streamable-http),
`server/discover`, and the earlier `initialize` handshake. `tools/list` gives the schemas. The text content of each
successful tool call contains the corresponding JSON response.

1. Compile on the host. For cc65, emit a linker debug file with `--dbgfile`.
2. Call `pause` and `program_load` with `path`, numeric `addr` and `run` and `stopped: true`. For a boot disk, use `disk`
   and `reset` with `kind: "cold"`.
3. Call `symbol` with the symbol file's `path` and a `symbol` name. Pass the returned `addr` and `bank` to `breakpoint` or
   `run_until`. `remove: true` removes a breakpoint. Bank syntax: [debugger banks](../debugger-banks.md).
4. Use `continue`, `step`, `step_over`, `registers`, `memory` and `screen`. Execution waits default to 2000 ms and cap at
   30000 ms; a timeout parks the machine. To let the machine keep running, use `continue` with `timeout_ms: 0`, then
   `wait_text` with `text`. Screen waits leave the mode alone.

A legacy MCP call after initialization:

```json
{"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"run_until","arguments":{"addr":2049,"bank":"main","timeout_ms":5000}}}
```

## Verbs

The debugger verbs also accept a JSON body at `POST /debug/<verb>`.

| Verb | Notes |
|---|---|
| `GET /cpu` (register reads) | `pc_bank` = CPU fetch bank; `debug_hit` = latched debugger hit flag; `break_hit` distinguishes breakpoints, watches and Break on BRK from transient stepping stops |
| `breakpoint` | accepts a condition string; the HTTP flag `exclusive` refuses to replace an existing breakpoint |
| `watch` | `addr`, inclusive `last`, optional `bank` and `access` (read, write, both or none) |
| `step_out`, `step_back`, `run_back` | execution |
| `POST /debug/track_stack` (MCP `track_stack`, boolean `enabled`) | starts or stops recording callers; DAP starts it on launch or attach and switches it off at disconnect |
| `GET /debug/stack` (MCP `stack`) | the current PC and callers observed since the last `track_stack` |

**Call-stack recording.** The JSR handler reports an actual push to the active debugger, which records the fetch bank at
retirement. Stack pops retire corresponding entries with 8-bit wrap. Interrupt entry changes stack depth without inventing
a call. A time jump resets the observed chain.

## Tests

- `python3 tests/pom2_dap_test.py`: stdio disconnect, bank mapping and source lines.
- `ai_control_server_smoke` starts the built-in Disk II PROM, runs a generated 6502 speech demo and waits for its screen
  marker. Set `POM2_TEST_SC01A` to an absolute path to the SC-01A ROM to exercise the real duration table in that test and
  the PCM check in `mockingboard_smoke`.
