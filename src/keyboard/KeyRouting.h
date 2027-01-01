// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "KeyChord.h"
#include "MouseGrab.h"
#include "NationalKeys.h"

namespace pom2::keyrouting {

// GLFW positions checked by the host adapter in MainWindow_Input.cpp.
// Keep routing independent of the window, the CPU and the ImGui frame.
enum Key : int {
    Space = 32, Grave = 96, World1 = 161, World2 = 162,
    Escape = 256, Enter, Tab, Backspace, Insert, Delete, Right, Left, Down, Up,
    F1 = 290, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    Pad0 = 320, PadEnter = 335, PadEqual = 336
};
enum class Edge { Release, Press, Repeat };
enum class Overlay { None, DiskSwap, KioskMenu, KioskKeys };
struct Context {
    bool captured = false;
    bool typing = false;
    bool commander = false;
    bool kiosk = false;
    Overlay overlay = Overlay::None;
    bool rightAlt = false;
    bool windows = false;
};

// Only the Apple key matrix raises AKD ($C010 bit 7). The ISO keys type
// characters, whereas the host's Insert, Home, End and Page keys do not.
inline bool characterKey(int key)
{
    return (key >= Space && key <= Grave) || key == World1 || key == World2 ||
           (key >= Escape && key <= Up && key != Insert) ||
           (key >= Pad0 && key <= PadEqual);
}

enum class Action {
    Captured, Track, Guest, Help, Swap, Pause, Speed, Screenshot, Kiosk,
    SoftReset, HardReset, FullscreenGrab, ToggleGrab, QuickSlot, Paste, Palette
};
struct Route {
    Action action;
    bool suppressChar = false;
    keychord::QuickSlotChord quick{};
};

// Captured stops before the joystick and modifier wires. Track updates
// those wires without sending a character or triggering a host command.
inline Route route(int key, char letter, int mods, Edge edge, const Context& ctx)
{
    using namespace keychord;
    const bool release = edge == Edge::Release;
    const bool press = edge == Edge::Press;
    const bool plain = !(mods & (kModShift | kModControl | kModAlt | kModSuper));
    const bool ctrl = isCtrlLetter(mods, ctx.rightAlt, ctx.windows);
    const auto quick = quickSlotChord(key, mods, ctx.rightAlt, ctx.windows, ctx.typing);
    const bool palette = ctrl && letter == 'P' && (mods & kModShift);
    Action global = Action::Track;
    if (chordMayFire(mods, ctx.rightAlt, ctx.windows)) {
        if (mousegrab::isFullscreenChord(key, mods)) global = Action::FullscreenGrab;
        else if (mousegrab::isToggleChord(key, mods)) global = Action::ToggleGrab;
        else if (key == kKeyF && ctrl && (mods & kModAlt)) global = Action::Kiosk;
    }
    const bool alt = key == kKeyLeftAlt || key == kKeyRightAlt;
    if (key >= F1 && key <= F12) {
        if (!routeFunctionKey(key - F1 + 1, ctx.captured, ctx.commander && !ctx.kiosk, release))
            return {Action::Captured};
    } else if (!routeHostKey(ctx.captured, alt || palette || global != Action::Track ||
                            quick.action != QuickSlotKey::None, release)) {
        return {Action::Captured};
    }

    // Releases must survive focus changes, even when the press went to the guest.
    if (release || alt || ctx.overlay == Overlay::DiskSwap) return {Action::Track};
    if (key == F2) return {press && plain ? Action::Swap : Action::Track};
    if (global != Action::Track) return {press ? global : Action::Track, true};
    // Windows can compose a second character for Ctrl+Alt+digit on AZERTY.
    if (quick.action != QuickSlotKey::None)
        return {press ? Action::QuickSlot : Action::Track, true, quick};

    const bool menu = ctx.overlay != Overlay::None;
    if (key == F3)
        return {press && plain && (!menu || ctx.overlay == Overlay::KioskKeys)
                    ? Action::Pause : Action::Track};
    if (key == F4) return {press && plain ? Action::Speed : Action::Track};
    if (key == F9) return {press ? Action::Screenshot : Action::Track};
    if (key == F10) return {press ? Action::Kiosk : Action::Track};
    // The kiosk menu polls arrows, Enter and Escape itself.
    if (menu) return {Action::Track};
    // Auto-repeat belongs to the machine clock, including the absence of
    // automatic repeat on a ][ or ][+. Never repeat reset or paste either.
    if (!press) return {Action::Track, characterKey(key)};
    if (key == F1) return {plain && !ctx.kiosk ? Action::Help : Action::Track};
    if (key == F11) return {Action::SoftReset};
    if (key == F12) return {Action::HardReset};
    if (ctrl && letter == 'V') return {Action::Paste, true};
    if (palette) return {Action::Palette, true};
    return {characterKey(key) ? Action::Guest : Action::Track};
}

// -1 leaves text composition to the character callback. Zero is a real
// Apple keyboard byte (Ctrl+@). Resolve Apple modifiers after AltGr detection.
inline int guestCode(int key, const char* name, char letter, int mods, const Context& ctx,
                     bool iieMode, bool appleHeld, char learntShift,
                     nationalkeys::Set national = nationalkeys::Set::None)
{
    switch (key) {
        case Enter: case PadEnter: return 0x0D;
        case Backspace: case Left: return 0x08;
        case Delete: return iieMode ? 0x7F : -1;
        case Right: return 0x15;
        case Up: return 0x0B;
        case Down: return 0x0A;
        case Escape: return 0x1B;
        case Tab: return 0x09;
        default: break;
    }
    if (keychord::isCtrlLetter(mods, ctx.rightAlt, ctx.windows)) {
        // A ][ / ][+ types `]` `^` `@` as Shift+M, N, P, and Ctrl turns those
        // three into GS, RS and NUL. [B] Apple II Reference Manual (1979) p. 7,
        // Table 2 (page image): M $CD/$8D/$DD/$9D, N $CE/$8E/$DE/$9E,
        // P $D0/$90/$C0/$80 (alone / CTRL / SHIFT / both). The //e's Shift
        // changes nothing there: [B] Apple IIe Technical Reference (1985)
        // Table 2-3 p. 15 (page image), M both = $0D. (Ctrl+Shift+P on the
        // host is POM2's command palette, so NUL comes from the on-screen
        // keyboard there.)
        if (!iieMode && (mods & keychord::kModShift)) {
            if (letter == 'M') return 0x1D;
            if (letter == 'N') return 0x1E;
            if (letter == 'P') return 0x00;
        }
        if (letter) return letter - 'A' + 1;
        if (const int code = nationalkeys::chord(national, name, true, (mods & keychord::kModShift) != 0);
            code >= 0) return code;
        // Ctrl leaves every other key what it is — digits, Space, most
        // punctuation — and the host sends no character with Ctrl held (GLFW
        // on X11 and Windows), so they are resolved here. The //e's six
        // exceptions are ctrlPunctCode's. A ][ / ][+ has no key of its own
        // for them: Ctrl changes only its letter keys, the three above.
        // [B] Apple IIe Technical Reference (1985) Table 2-3 pp. 14-15 (page
        //     image) and the keyboard ROMs 342-0132-C / 341-0132-D decoded
        //     ([C]); Apple II Reference Manual (1979) p. 7 Table 2 (page
        //     image) for the ][ / ][+. (The US ROM dumps differ from the printed
        //     tables on three chords: Ctrl+`-` $2D in both (the manual and
        //     Sather IIe Table 7.2 pp. 7-16/7-17, page image: $1F);
        //     Ctrl+Shift+`\` $7F in both (Sather: $1C); Ctrl+`2` $32 in
        //     342-0132-C only ($00). The printed values are kept. [C] The US half of the international keyboard
        //     ROM (341-0150-A, inside roms/342-0326-a.f12) gives $1F too; [B]
        //     Apple's French //e manual of 1982, Table 2-4 a p. 16 (page
        //     image), prints $2D. Real keyboards may differ.)
        if (const int code = iieMode ? keychord::ctrlPunctCode(name, key) : -1; code >= 0) return code;
        const char c = keychord::appleChordChar(name, key, (mods & keychord::kModShift) != 0, learntShift);
        return c ? c : -1;
    }
    if (appleHeld) {
        const bool shift = (mods & keychord::kModShift) != 0;
        if (const int code = nationalkeys::chord(national, name, false, shift);
            code >= 0 && !(shift && learntShift)) return code;
        const char c = keychord::appleChordChar(name, key, (mods & keychord::kModShift) != 0, learntShift);
        if (c) return c;
    }
    return -1;
}

} // namespace pom2::keyrouting
