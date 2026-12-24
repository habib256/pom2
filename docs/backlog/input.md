# Backlog — Input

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
| [INPUT-008](#input-008) | 🟢 | Ready | //e and //c keyboard encoder ROMs as the reference for the key map |


Every other entry below is implemented (the last on 2026-11-06) and kept only
so incoming links still resolve.

<a id="input-007"></a>

## INPUT-007 — Sirius Joyport, Atari mode

**State:** Atari mode done 2026-11-06, played in Wavy Navy and Bandits → [hardware report](../hardware/sirius-joyport.md). **Open:** the centre selector's physical polarity, provisional in the UI; no physical controller tried.

<a id="input-006"></a>

## INPUT-006 — Paddle velocity and absolute axes

**State:** Done 2026-11-06, pinned `joystick_paddle_modes`. **Limit:** no physical controller tried.

<a id="input-005"></a>

## INPUT-005 — Two host controllers

**State:** Done 2026-11-06, pinned `joystick_two_players`. **Limit:** no physical controller tried.

<a id="input-004"></a>

## INPUT-004 — Keyboard joystick

**State:** Done 2026-11-06, pinned `keyboard_joystick`.

<a id="input-002"></a>

## INPUT-002 — PADL(2)/PADL(3) host binding

**State:** Done 2026-10-19: the right stick drives paddles 2/3, pinned `joystick_square_gate`.

<a id="input-008"></a>

## INPUT-008 — //e and //c keyboard encoder ROMs as the reference for the key map

**Priority:** 🟢 · **State:** Ready (2026-11-23).

`341-0132-D` (//e) and `342-0132-C` (//c) are the AY-5-3600 encoder ROMs:
key matrix × Shift/Ctrl/Caps → ASCII. POM2 maps host characters to ASCII by
hand (`Keyboard.cpp`, `KeyChord.h`). Both ROMs are in RetroBIOS's
`apple2ee.zip` / `apple2e.zip`, at the pinned commit. POM2 already holds the
French one (`342-0326-a.f12`).

**Acceptance criterion:** a test that decodes the ROM table and checks
POM2's map against it for every Shift/Ctrl combination of the US keyboard.
Each difference is either fixed or recorded as an intentional host-side
choice.
