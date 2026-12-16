# POM2 Apple II debugger

This local extension connects VS Code to an existing POM2 process.
It needs Python 3.10+ (`python3`, or `python` on Windows) and no pip packages.
Copy this directory into your VS Code extensions folder as
`pom2.pom2-debug-0.1.0`, then reload the window. To try it from the POM2
checkout in an isolated extension host, use
`code --extensionDevelopmentPath="$PWD/tools/vscode-pom2" /path/to/project`.

1. Start POM2 with `--ai-control=6503 --stop` in the project directory.
   Keep the program inside the server's allowed folder. If the server
   uses a token, set `POM2_TOKEN` in the editor's environment.
2. Assemble with `ca65 -g demo.s -o demo.o` and link with
   `ld65 -C demo.cfg -o demo.bin --dbgfile demo.dbg demo.o`.
   Use your linker configuration to place a raw binary at $2000.
3. Save this as `.vscode/launch.json` in the project, set a breakpoint
   on an instruction in the assembly source and press F5.

```json
{
  "version": "0.2.0",
  "configurations": [{
    "name": "POM2",
    "type": "pom2",
    "request": "launch",
    "program": "${workspaceFolder}/demo.bin",
    "address": 8192,
    "symbols": "${workspaceFolder}/demo.dbg",
    "sourceRoot": "${workspaceFolder}",
    "endpoint": "http://127.0.0.1:6503",
    "stopOnEntry": true
  }]
}
```

Set `preLaunchTask` to an existing build task to rebuild on F5.
`entry` defaults to `address`. Launch loads the program and sets PC while
stopped. Attach needs only `symbols` and pauses the current machine.
Relative source names resolve against `sourceRoot` or the map directory.
A cc65 file defaults to any bank. Use `bank` to restrict the mapping to
one bank or a POM2 .p2map with explicit rows for multiple banks. A launch
with a `bank` other than `*` also loads the program into that bank's RAM
(`main`, `auxN`, `lcN` or `auxNlcN`, as `POST /program/load` takes it).

```text
main:$080D-$080F "main.s" 9
aux0:$080D-$080E "aux.s" 4
```

The debugger shows the current CPU frame, PC bank, registers and CPU
memory. When you launch or attach, POM2 starts recording executed JSR
instructions. Each caller retains the bank and address of its call site,
even if the program switches banks or overwrites the opcode. Unmapped
callers appear as addresses. Only the current frame has live registers.

The list starts empty on attach. A reset, rewind, manual PC or SP edit
or wholesale stack switch clears it. Calls made before recording began
cannot be reconstructed from arbitrary stack data. Disconnect stops
recording. The server exposes one shared recording per emulator.

The VS Code extension API was tested in Cursor. The headless tests
exercise source mapping across main and auxiliary banks. Step Into and Step Over stop on a new mapped line, an unmapped
instruction, a debugger stop or after 256 instructions. Step Out runs to
the return. Step Back and Reverse Continue need recorded Rewind history.
The server may stop a lengthy operation at its timeout. Disconnect removes
the adapter's breakpoints and leaves POM2 open.

Conditions can use registers, decimal or hexadecimal constants and
side-effect-free memory reads, e.g. `X == 3 && [$2000 + Y] != 0`.
Use POM2's own condition editor for symbolic operands.
Run `python3 tests/pom2_dap_test.py` from the repository root to test the
adapter without opening a window.
