# Backlog — WebAssembly

[Planning index](../../TODO.md) · [Scope decisions](../decisions/project-scope.md)

Reorganised 2026-10-05. Priorities are inherited from the original TODO;
older reports are **To verify**, not confirmed defects on current main.
Before implementation, reproduce the described behavior on current main and
record the result. If already resolved, remove the active entry and link its
resolution in the changelog. Frozen work requires a named software need or
an explicit request before scheduling.

<a id="historical-findings"></a>

## Task index

| Task | Priority | State | Subject |
|---|---|---|---|
| [WASM-002](#wasm-002) | 🧊 | Frozen | Mobile touch input |
| [WASM-003](#wasm-003) | 🧊 | Frozen | Audio worklet tuning |

<a id="wasm-001"></a>

## WASM-001 — Local disk selection and drop mounting (implemented)

**State:** Done 2026-10-20 → [browser import](../USER-GUIDE.md#browser-disk-import). Canvas drops use filename-based paths, without the selector's 64 MiB bound or same-name isolation.

<a id="wasm-002"></a>

## WASM-002 — Mobile touch input

**Priority:** 🧊 · **State:** Frozen.

**Scheduling condition:** a named software requirement or an explicit request; define acceptance tests before implementation.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2124). Original dates and estimates are retained below.

- 🧊 **Mobile touch input** — GLFW3 under Emscripten does not map
  touch → mouse off-canvas. JS wrapper `touchstart/move/end` →
  `Module._inject_mouse_*`.

<a id="wasm-003"></a>

## WASM-003 — Audio worklet tuning

**Priority:** 🧊 · **State:** Frozen.

**Scheduling condition:** a named software requirement or an explicit request; define acceptance tests before implementation.

**Evidence:** [original report](../archive/todo-2026-10-05.md#source-2127). Original dates and estimates are retained below.

- 🧊 **Audio worklet tuning** — miniaudio Web Audio works but
  latency ~150 ms is audible on speaker click. Explore a custom
  `AudioWorkletNode` or shrink the buffer.
- 2026-11-01: the buffer is now a ladder (`AudioBufferPolicy.h`): the
  browser starts at 2048 frames, a phone at 4096, and three late callbacks
  in ten seconds double it, up to 8192 — so a slow Android stops crackling
  at the price of latency, and the Audio panel shows which rung it is on.
  The worklet remains the only way to take the callback off the main
  thread; it needs `-sAUDIO_WORKLET` + pthreads, hence cross-origin
  isolation, which GitHub Pages serves only through a service-worker shim.

<a id="wasm-004"></a>

## WASM-004 — Shareable links: per-drive URL parameters and a copy-link button

**State:** Done 2026-11-19, pinned `wasm_setup_link` and `tools/wasm_links_smoke.mjs`.

<a id="wasm-005"></a>

## WASM-005 — Embed mode (?embed=1 + postMessage events)

**State:** Done 2026-11-19, pinned by `tools/wasm_links_smoke.mjs`. **Not tested:** the `pause` / `running` events.
