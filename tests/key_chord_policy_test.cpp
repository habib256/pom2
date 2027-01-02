// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// Two guards over the keyboard input path, both for defects that are only
// reachable on hardware CI does not have.
//
// 1. The POLICY in KeyChord.h — GLFW-free by construction, so the AZERTY /
//    QWERTZ / macOS-French cases that broke it can be driven here instead of
//    on a borrowed laptop — and the host-Alt state machine in HostAltKeys.h
//    (when a held Alt is Open- / Solid-Apple), driven through its orderings,
//    plus a source check that MainWindow wires it (each frame, before each
//    reset by key).
//
// 2. A SOURCE SCAN for the Emscripten GLFW entry points that are implemented
//    as `abort('… not implemented.')` in the upstream port. An abort() tears
//    the whole WASM module down — the page reports a load failure and the
//    machine is gone — and none of these are compile errors (an unguarded
//    `glfwGetKeyName` dies on the first Ctrl-C in Applesoft). The scan is a
//    mini-preprocessor: it walks the #if/#ifdef/#else/#endif nesting and fails
//    on any call site still compiled when __EMSCRIPTEN__ is defined.

#include "TestTempPath.h"
#include "HostAltKeys.h"
#include "KeyChord.h"
#include "keyboard/KeyRouting.h"

#include <cstdio>
#include <filesystem>
#if !defined(_WIN32)
#include <unistd.h>
#endif
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifndef POM2_SOURCE_DIR
#define POM2_SOURCE_DIR .   // bare, as CMake passes it: POM2_STR adds the quotes
#endif
#define POM2_STR2(x) #x
#define POM2_STR(x) POM2_STR2(x)

namespace {

int failures = 0;
void check(bool cond, const char* what)
{
    if (cond) std::printf("[ OK ] %s\n", what);
    else    { std::printf("FAIL: %s\n", what); ++failures; }
}

using namespace pom2::keychord;

// ── 1. The policy ───────────────────────────────────────────────────────

void testLayoutLetter()
{
    // A layout that names the key with a letter wins over the position.
    // AZERTY: the key at QWERTY's A position is capped 'Q'.
    check(letterFromKeyName("q", kKeyA) == 'Q',
          "the LAYOUT's letter wins over the US position");
    check(letterFromKeyName("A", kKeyA) == 'A', "an uppercase name is kept");

    // A key whose layout name is NOT a letter must yield nothing. On AZERTY
    // the key at QWERTY's M position types ',': falling back to 'M' would make
    // Ctrl+',' a Ctrl-M, i.e. RETURN.
    check(letterFromKeyName(",", 77 /* GLFW_KEY_M */) == 0,
          "a punctuation key is not the US letter at its position");
    check(letterFromKeyName(";", 77) == 0, "…for any punctuation");
    check(letterFromKeyName("\xd1\x81", kKeyA + 2) == 'C',
          "a non-Latin cap falls back to the US position — Ctrl-C must reach Applesoft");
    // A multi-byte cap (a non-Latin layout) is NOT "no letter": the key
    // falls back to its US position, or Ctrl-C could never break Applesoft.
    check(letterFromKeyName("\xD0\xB9", kKeyA) != 0,
          "a multi-byte key name falls back to the US position");

    // The fallback's own case: GLFW has no name at all (non-printable key, or
    // the browser, where the entry point must not even be called).
    check(letterFromKeyName(nullptr, kKeyA) == 'A',
          "no name at all falls back to the US position");
    check(letterFromKeyName("", kKeyZ) == 'Z', "…as does an empty name");
    check(letterFromKeyName(nullptr, 256 /* GLFW_KEY_ESCAPE */) == 0,
          "and a non-letter position is still nothing");
}

void testAltGr()
{
    // Windows AltGr = the RIGHT Alt reported as CONTROL|ALT.
    const int altGrMods = kModControl | kModAlt;
    check(isAltGr(altGrMods, /*rightAltHeld=*/true, /*windows=*/true),
          "Windows: right Alt + CONTROL|ALT is AltGr");
    check(!isAltGr(altGrMods, /*rightAltHeld=*/false, true),
          "Windows: the LEFT Alt with Ctrl is a real Ctrl+Alt chord");
    check(!isAltGr(altGrMods, true, /*windows=*/false),
          "elsewhere the same modifiers are a real Ctrl+Alt chord");
    check(!isAltGr(kModAlt, true, true),
          "Alt alone is not AltGr (Linux AltGr carries no CONTROL)");

    // Chords must not fire on AltGr: AltGr+F and AltGr+G are how several
    // layouts type ordinary characters, and both chords are routed even when
    // an ImGui text field has focus.
    check(!chordMayFire(altGrMods, true, true),
          "Windows AltGr does not fire Ctrl+Alt+F / Ctrl+Alt+G");
    check(chordMayFire(altGrMods, false, true),
          "a left-Alt Ctrl+Alt chord still fires on Windows");
    check(chordMayFire(altGrMods, true, false),
          "and every chord still fires off Windows");
}

void testCtrlLetter()
{
    check(isCtrlLetter(kModControl, false, true), "plain Ctrl injects a Ctrl-letter");
    check(isCtrlLetter(kModControl | kModShift, false, false), "Ctrl+Shift still does");
    check(!isCtrlLetter(kModControl | kModAlt, /*rightAlt=*/true, /*windows=*/true),
          "Windows AltGr does NOT (AltGr+E typed $05)");
    check(isCtrlLetter(kModControl | kModAlt, /*rightAlt=*/false, /*windows=*/true),
          "Open-Apple (left Alt) + Ctrl is still a Ctrl-letter: OA+Ctrl+S is $13");
    check(isCtrlLetter(kModControl | kModAlt, true, /*windows=*/false),
          "off Windows, Solid-Apple + Ctrl is a Ctrl-letter too");
    check(!isCtrlLetter(kModAlt, false, false), "Alt alone is not Ctrl");
    check(!isCtrlLetter(0, false, false), "no modifier is not Ctrl");
}

void testAltAppleKeys()
{
    check(altDrivesAppleKeys(0, /*enabled=*/true, /*windows=*/false, false),
          "Alt drives Open/Solid Apple by default");
    check(!altDrivesAppleKeys(0, /*enabled=*/false, false, false),
          "keyboard_alt_apple_keys=false takes the wire away "
          "(macOS French Option types { } [ ] | and was pressing fire)");
    check(altDrivesAppleKeys(kModControl | kModAlt, true, /*windows=*/true,
                             /*isRightAlt=*/false),
          "Windows Ctrl + LEFT Alt is not AltGr — Open-Apple + Ctrl must still work");
    check(!altDrivesAppleKeys(kModControl | kModAlt, true, /*windows=*/true,
                              /*isRightAlt=*/true),
          "Windows AltGr never presses Solid-Apple");
    check(altDrivesAppleKeys(kModControl | kModAlt, true, /*windows=*/false,
                             /*isRightAlt=*/true),
          "…but the same modifiers elsewhere still do");

    // The global chords are matched on their letter key's own mods, not on
    // the Alt edge: Ctrl+Alt+F/G and the quick slots stay global from an editor.
    check(routeHostKey(/*uiCaptures=*/true, /*global=*/true, false),
          "Ctrl+Alt+F / Ctrl+Alt+G still route while an editor holds the keys");
    check(quickSlotChord(kKey0 + 3, kModControl | kModAlt, false, false,
                         /*typingText=*/false).action == QuickSlotKey::Load,
          "Ctrl+Alt+3 loads slot 3 from a focused editor (not a text field)");
}

// ── 2. The Emscripten abort()-stub scan ─────────────────────────────────

// GLFW entry points Emscripten's port implements as abort(): every
// `name: (...) => abort(` line of src/lib/libglfw.js, derived from
// emscripten 6.0.8 (2026-11-07, WASM-6). glfwSetWindowIcon / SizeLimits /
// AspectRatio are silent no-ops there, so not listed. The CI WASM job
// re-derives the list from the toolchain it pins (6.0.9) and fails on a name
// missing here: tools/check_glfw_abort_stubs.sh.
const char* const kAbortStubs[] = {
    "glfwBroadcastCond",
    "glfwCreateCond",
    "glfwCreateMutex",
    "glfwDestroyCond",
    "glfwDestroyMutex",
    "glfwFreeImage",
    "glfwGetDesktopMode",
    "glfwGetGammaRamp",
    "glfwGetJoystickGUID",
    "glfwGetJoystickHats",
    "glfwGetJoystickUserPointer",
    "glfwGetKeyName",
    "glfwGetKeyScancode",
    "glfwGetRequiredInstanceExtensions",
    "glfwGetTimerFrequency",
    "glfwGetTimerValue",
    "glfwGetWindowFrameSize",
    "glfwJoystickIsGamepad",
    "glfwLoadMemoryTexture2D",
    "glfwLoadTexture2D",
    "glfwLoadTextureImage2D",
    "glfwLockMutex",
    "glfwReadImage",
    "glfwReadMemoryImage",
    "glfwSetCharModsCallback",
    "glfwSetGammaRamp",
    "glfwSetJoystickUserPointer",
    "glfwSetWindowMonitor",
    "glfwSignalCond",
    "glfwUnlockMutex",
    "glfwWaitCond",
};

// Thread spawns. `pom2::guardedThread` is POM2's own wrapper (ThreadGuard.h)
// and `std::thread` the raw form; both are fatal in the browser.
const char* const kThreadSpawns[] = {
    "pom2::guardedThread",
    "guardedThread",
    "std::" "thread(",                   // split: a name, not a use of <thread>
    "std::" "async(std::launch::async",
};

// Every TU of src/ the browser build compiles (WASM-6): the POM2 target
// compiles the whole SOURCES list for WASM, all but the host tools' mains.
bool scannedForBrowser(const std::filesystem::path& p)
{
    const std::string name = p.filename().string();
    if (p.extension() != ".cpp") return false;
    if (name.rfind("pom2_", 0) == 0) return false;            // host tools' mains
    return true;
}

/// Would a line at this preprocessor nesting be COMPILED with __EMSCRIPTEN__
/// defined? The stack holds one entry per open conditional:
///   +1 = "this branch requires __EMSCRIPTEN__ to be UNdefined"
///    0 = anything else (unrelated condition, or the Emscripten branch)
/// A line is browser-reachable when no open frame excludes Emscripten.
struct PpFrame { bool excludesEmscripten; bool sawEmscriptenCond; };

/// How many browser-reachable lines the last scan inspected: the POSITIVE
/// CONTROL. If the PpFrame model broke so that every line looked excluded,
/// the scan would inspect nothing and pass. `testNoEmscriptenAbortStubs`
/// asserts this is non-trivial, and `testScannerSeesWhatItShould` feeds the
/// scanner fixtures with a known answer.
int g_linesInspected = 0;

bool scanFile(const std::string& path)
{
    std::ifstream f(path);
    if (!f) {
        std::printf("FAIL: cannot open %s for the Emscripten scan\n",
                    path.c_str());
        ++failures;
        return false;
    }
    std::vector<PpFrame> stack;
    std::string line;
    int lineNo = 0;
    bool ok = true;
    while (std::getline(f, line)) {
        ++lineNo;
        std::string s = line;
        // left-trim
        std::size_t b = s.find_first_not_of(" \t");
        s = (b == std::string::npos) ? std::string() : s.substr(b);

        if (!s.empty() && s[0] == '#') {
            const bool hasEms = s.find("__EMSCRIPTEN__") != std::string::npos;
            // `#if !defined(__EMSCRIPTEN__)` (or `!__EMSCRIPTEN__`) excludes
            // the browser exactly like #ifndef (WASM-6); taken for an
            // Emscripten branch it is a false alarm inside, and the real
            // branch after #else goes unscanned. An `||` makes the
            // branch reachable from either side, so it is scanned both ways
            // (conservative).
            const bool negated = s.find("!defined(__EMSCRIPTEN__)") != std::string::npos ||
                                 s.find("! defined(__EMSCRIPTEN__)") != std::string::npos ||
                                 s.find("!__EMSCRIPTEN__") != std::string::npos;
            const bool orCond = s.find("||") != std::string::npos;
            // POM2_HAS_SOCKETS is 0 exactly under Emscripten (Pom2Build.h):
            // `#if POM2_HAS_SOCKETS` excludes the browser, `#if
            // !POM2_HAS_SOCKETS` is its branch, and #else flips either.
            const bool hasSockets = s.find("POM2_HAS_SOCKETS") != std::string::npos;
            const bool socketsNeg = s.find("!POM2_HAS_SOCKETS") != std::string::npos;
            if (s.rfind("#ifndef", 0) == 0)
                stack.push_back({hasEms, hasEms});
            else if ((s.rfind("#if ", 0) == 0) && hasSockets && !hasEms && !orCond)
                stack.push_back({!socketsNeg, true});
            else if (s.rfind("#ifdef", 0) == 0 || s.rfind("#if", 0) == 0)
                stack.push_back({negated && !orCond, hasEms && !orCond});
            else if (s.rfind("#elif", 0) == 0) {
                if (!stack.empty()) stack.back().excludesEmscripten = false;
            } else if (s.rfind("#else", 0) == 0) {
                // The other branch of an __EMSCRIPTEN__ conditional flips it.
                if (!stack.empty() && stack.back().sawEmscriptenCond)
                    stack.back().excludesEmscripten =
                        !stack.back().excludesEmscripten;
            } else if (s.rfind("#endif", 0) == 0) {
                if (!stack.empty()) stack.pop_back();
            }
            continue;
        }
        if (s.rfind("//", 0) == 0) continue;          // whole-line comment

        bool browserReachable = true;
        for (const auto& fr : stack)
            if (fr.excludesEmscripten) { browserReachable = false; break; }
        if (!browserReachable) continue;
        ++g_linesInspected;

        // A THREAD SPAWN is browser-fatal too. The browser build has no
        // pthreads by design, so `pthread_create` answers ENOTSUP and
        // `std::thread`'s constructor throws — into a build with no exception
        // landing pads at all (`-fignore-exceptions` is emcc's default and
        // nothing turns it off), so the throw reaches abort(). Correctly
        // guarded spawners (BlockWriteBackExecutor, EmulationController's
        // WriteBackQueue, the socket workers) are invisible here.
        for (const char* fn : kThreadSpawns) {
            const std::string needle = std::string(fn) + "(";
            const std::size_t at = s.find(needle);
            if (at == std::string::npos) continue;
            const std::size_t cm = s.find("//");
            if (cm != std::string::npos && cm < at) continue;
            std::printf("FAIL: %s:%d spawns a thread outside an "
                        "__EMSCRIPTEN__ guard — the browser build has no "
                        "pthreads, so this throws into a build with no "
                        "landing pads and abort()s the whole module\n",
                        path.c_str(), lineNo);
            ++failures;
            ok = false;
            break;          // one report per line, not one per spelling
        }

        for (const char* fn : kAbortStubs) {
            const std::string needle = std::string(fn) + "(";
            const std::size_t at = s.find(needle);
            if (at == std::string::npos) continue;
            // Ignore a mention inside a trailing comment.
            const std::size_t cm = s.find("//");
            if (cm != std::string::npos && cm < at) continue;
            std::printf("FAIL: %s:%d calls %s outside an __EMSCRIPTEN__ "
                        "guard — that entry point is an abort() stub in the "
                        "browser port and kills the whole module\n",
                        path.c_str(), lineNo, fn);
            ++failures;
            ok = false;
        }
    }
    return ok;
}

// ── HostAltKeys: the ORDERINGS, not just the predicates ─────────────────
// Each check below fails if the typing gate, the reset hold, the re-publish
// at the end of typing, the AltGr exclusions or the change detection is
// taken out of HostAltKeys.h.
using pom2::hostalt::HostAltKeys;
using pom2::hostalt::typingText;

bool lv(const HostAltKeys::Levels& l, bool open, bool solid, bool changed)
{
    return l.open == open && l.solid == solid && l.changed == changed;
}

void testTypingTextPredicate()
{
    // The caller's predicate never sees WantCaptureKeyboard: a mouse button
    // held on the Apple II screen (WantCaptureKeyboard true, no text field,
    // no editor) is NOT typing.
    check(!typingText(/*wantTextInput=*/false, /*editorKeysAreText=*/false),
          "mouse held on the Apple II screen is not typing");
    check(typingText(true, false), "an active ImGui text field is typing");
    check(typingText(false, true), "an editor that declared its keys text is typing");
    check(typingText(true, true), "both is typing");
}

void testHostAltOrderings()
{
    {   // Alt down over the screen → typing starts → released → typing ends
        // with Alt still down → pressed again → Alt up.
        HostAltKeys h;
        check(lv(h.onFrame(false), false, false, false), "idle frame: nothing, no change");
        check(lv(h.onAlt(false, true, kModAlt, false), true, false, true),
              "Left Alt over the screen presses Open-Apple");
        check(lv(h.onFrame(false), true, false, false),
              "a frame with no typing keeps it, and is no change");
        check(lv(h.onFrame(true), false, false, true),
              "typing starts: Open-Apple released while Alt is still held");
        check(lv(h.onFrame(true), false, false, false), "still typing: stays up, no change");
        check(lv(h.onFrame(false), true, false, true),
              "typing ends with Alt still held: pressed again with NO new press edge");
        check(lv(h.onAlt(false, false, 0, false), false, false, true), "Alt up releases");
        check(!h.openApple() && !h.solidApple(), "nothing published at the end");
    }
    {   // Alt down while typing → nothing → typing ends → published.
        HostAltKeys h;
        h.onFrame(true);
        check(lv(h.onAlt(true, true, kModAlt, false), false, false, false),
              "Right Alt pressed while typing publishes nothing (Option types ] there)");
        check(lv(h.onAlt(true, true, kModAlt, false), false, false, false),
              "its auto-repeat while typing publishes nothing either");
        check(lv(h.onFrame(false), false, true, true),
              "typing ends with it held: Solid-Apple published");
        check(lv(h.onAlt(true, false, 0, false), false, false, true), "released");
    }
    {   // Mouse held on the Apple II screen: the caller passes typingText()
        // — false there — so a held Alt stays published across the click.
        HostAltKeys h;
        h.onAlt(false, true, kModAlt, false);
        check(lv(h.onFrame(typingText(false, false)), true, false, false),
              "Open-Apple + click on the Apple II screen keeps Open-Apple down");
    }
    {   // Reset while typing with Alt down publishes for the reset, and holds
        // until the Alt is released.
        HostAltKeys h;
        h.onFrame(true);
        h.onAlt(false, true, kModAlt, false);
        check(!h.openApple(), "precondition: typing keeps Open-Apple up");
        check(lv(h.onReset(), true, false, true),
              "F12 while typing in the Debugger: Open-Apple published BEFORE the reset");
        check(lv(h.onFrame(true), true, false, false),
              "the next typing frame does not take it back before the ROM reads it");
        check(lv(h.onAlt(false, false, 0, false), false, false, true), "Alt released ends it");
        h.onAlt(false, true, kModAlt, false);
        check(!h.openApple(), "a NEW press while still typing is not held by the old reset");
        check(lv(h.onReset(), true, false, true), "a reset again shows it");
    }
    {   // Reset with no Alt held changes nothing; both Alts at a reset.
        HostAltKeys h;
        h.onFrame(true);
        check(lv(h.onReset(), false, false, false), "reset with no Alt held: no change");
        h.onAlt(false, true, kModAlt, false);
        h.onAlt(true, true, kModAlt, false);
        check(lv(h.onReset(), true, true, true), "both Alts held at a reset: both keys");
        h.onAlt(true, false, kModAlt, false);
        check(h.openApple() && !h.solidApple(), "releasing one Alt keeps the other's hold");
    }
    {   // Windows AltGr never publishes — not over the screen, not at a reset.
        HostAltKeys h;
        check(lv(h.onAlt(true, true, kModControl | kModAlt, /*windows=*/true), false, false, false),
              "Windows AltGr (Right Alt with CONTROL) does not press Solid-Apple");
        check(lv(h.onReset(), false, false, false), "nor at a reset");
        check(h.rightAltDown(), "…but it is tracked as physically down (the chords' AltGr test)");
        check(lv(h.onAlt(true, true, kModAlt, true), false, false, false),
              "a repeat without CONTROL does not turn AltGr into Solid-Apple");
        h.onAlt(true, false, 0, true);
        check(lv(h.onAlt(true, true, kModAlt, true), false, true, true),
              "a later Right Alt press without CONTROL on Windows is Solid-Apple");
        check(lv(h.onAlt(true, true, kModControl | kModAlt, true), false, true, false),
              "adding CONTROL during a hold does not turn Solid-Apple into AltGr");
        h.onAlt(true, false, 0, true);
        check(lv(h.onAlt(false, true, kModControl | kModAlt, true), true, false, true),
              "Windows Ctrl + LEFT Alt is Open-Apple (Open-Apple + Ctrl-Reset)");
    }
    {   // Linux AltGr (level 3): proven by a key typed with no ALT bit.
        HostAltKeys h;
        h.onAlt(true, true, kModAlt, /*windows=*/false);
        check(h.solidApple(), "Right Alt on Linux starts as Solid-Apple");
        check(lv(h.onKeyPress(kKeyA + ('Q' - 'A'), 0, false), false, false, true),
              "a key with no ALT bit proves AltGr: Solid-Apple released");
        check(lv(h.onAlt(true, true, kModAlt, false), false, false, false),
              "its auto-repeat does not press it again");
        check(lv(h.onReset(), false, false, false), "nor does a reset");
        h.onAlt(true, false, 0, false);
        check(lv(h.onAlt(true, true, kModAlt, false), false, true, true),
              "the proof ends with the release");
    }
    {   // The setting.
        HostAltKeys h;
        h.onAlt(false, true, kModAlt, false);
        check(lv(h.setSetting(false), false, false, true),
              "keyboard_alt_apple_keys off while held releases Open-Apple");
        check(lv(h.onReset(), false, false, false), "a reset does not override the setting");
        check(lv(h.setSetting(false), false, false, false), "unchanged setting: no change");
        check(lv(h.setSetting(true), true, false, true), "on again with Alt held shows it");
        h.setSetting(false);
        h.onAlt(false, false, 0, false);
        check(lv(h.onAlt(false, true, kModAlt, false), false, false, false),
              "with the setting off a press publishes nothing");
    }
    {   // Focus loss releases everything, holds included.
        HostAltKeys h;
        h.onFrame(true);
        h.onAlt(false, true, kModAlt, false);
        h.onAlt(true, true, kModAlt, false);
        h.onReset();
        check(lv(h.onFocusLost(), false, false, true), "focus loss releases both keys");
        check(!h.rightAltDown(), "and forgets the physical Right Alt");
        check(lv(h.onFrame(false), false, false, false),
              "typing ending after a focus loss presses nothing");
        check(lv(h.onFocusLost(), false, false, false), "a second focus loss: no change");
    }
}

// ── The wiring: MainWindow drives the state machine ─────────────────────
// The struct alone cannot fail if MainWindow stops calling it, so these read
// the source: the per-frame typing poll, and every reset onKey issues is
// preceded by onReset() on the same thread.
std::string readSource(const char* rel)
{
    std::ifstream f(std::string(POM2_STR(POM2_SOURCE_DIR)) + "/" + rel);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void testHostAltWiring()
{
    const std::string in = readSource("src/MainWindow_Input.cpp");
    check(!in.empty(), "MainWindow_Input.cpp readable for the wiring check");
    check(in.find("hostAlt_.onFrame(pom2::hostalt::typingText(\n"
                  "        ImGui::GetIO().WantTextInput, hgrpaint::layout::takeKeysAreText()))")
              != std::string::npos,
          "the frame poll feeds onFrame with typingText(WantTextInput, editor keys)");
    check(in.find("WantCaptureKeyboard, hgrpaint") == std::string::npos &&
          in.find("typingText(ImGui::GetIO().WantCaptureKeyboard") == std::string::npos,
          "WantCaptureKeyboard is not the typing signal");
    // Every reset onKey issues: onReset() first, within the same case.
    for (const char* reset : {"controller->softReset();", "controller->hardReset();"}) {
        const size_t at = in.find(reset);
        const size_t pub = in.rfind("applyHostAlt(hostAlt_.onReset());", at);
        check(at != std::string::npos && pub != std::string::npos && at - pub < 120,
              reset[12] == 's' ? "F11 publishes the held Alts before softReset()"
                               : "F12 publishes the held Alts before hardReset()");
    }
    check(in.find("applyHostAlt(hostAlt_.onFocusLost());") != std::string::npos,
          "a host focus loss releases the Alts");
    check(in.find("applyHostAlt(hostAlt_.setSetting(on));") != std::string::npos,
          "the setting's change reaches the state machine");
    check(in.find("if (!levels.changed) return;") != std::string::npos,
          "an unchanged level is pushed as no input event");
}

// Open-Apple / Solid-Apple + key: GLFW sends no character for an Alt chord, so
// the chord's key comes from the layout name, with the //e's US shifted symbols.
void testAppleChordChar()
{
    using pom2::keychord::appleChordChar;
    check(appleChordChar("s", kKeyA + 18, false) == 's', "OA-s types s");
    check(appleChordChar("s", kKeyA + 18, true)  == 'S', "OA-S types S");
    check(appleChordChar("/", 47, true) == '?', "OA-? types ?");
    // A non-US layout: AZERTY's ',' / '?' key (GLFW_KEY_M = 77). The name is
    // the UNSHIFTED cap; once the host has typed Shift+key, the learnt '?'
    // wins over the US table's '<'.
    {
        pom2::keychord::ShiftedChars memo;
        check(appleChordChar(",", 77, true, memo.shifted(77)) == '<', "unlearnt: the US table");
        memo.notePress(77, pom2::keychord::kModShift);
        memo.noteChar('?');
        check(appleChordChar(",", 77, true, memo.shifted(77)) == '?', "learnt: OA-? on AZERTY");
        check(appleChordChar(",", 77, false, memo.shifted(77)) == ',', "unshifted: the cap");
        memo.notePress(49, pom2::keychord::kModShift);      // AZERTY '&' / '1' key
        memo.noteChar('1');
        check(appleChordChar("&", 49, true, memo.shifted(49)) == '1', "learnt: OA-1 on AZERTY");
        memo.notePress(50, pom2::keychord::kModShift | pom2::keychord::kModAlt);
        memo.noteChar('x');
        check(memo.shifted(50) == 0, "a chord with Alt teaches nothing");
    }
    check(appleChordChar("1", 49, false) == '1', "OA-1 types 1");
    check(appleChordChar(nullptr, kKeyA + 16, false) == 'q',
          "no layout name (Emscripten): the US position");
    check(appleChordChar("\xD1\x8F", kKeyA, false) == 'a',
          "a Cyrillic cap falls back to the US letter");
    check(appleChordChar(nullptr, 256, false) == 0, "Escape and friends: nothing");
    check(appleChordChar(nullptr, 32, false) == ' ',
          "OA+Space types a space (Space has no layout name)");
}

// IIe Technical Reference table 2-3: Ctrl with the punctuation keys.
void testCtrlPunctuation()
{
    using pom2::keychord::ctrlPunctCode;
    check(ctrlPunctCode("[", 91) == 0x1B, "Ctrl+[ is ESC ($1B)");
    check(ctrlPunctCode("\\", 92) == 0x1C, "Ctrl+\\ is $1C");
    check(ctrlPunctCode("]", 93) == 0x1D, "Ctrl+] is $1D");
    check(ctrlPunctCode("6", 54) == 0x1E, "Ctrl+6 (^) is $1E");
    check(ctrlPunctCode("-", 45) == 0x1F, "Ctrl+- (_) is $1F");
    check(ctrlPunctCode("2", 50) == 0x00, "Ctrl+2 (@) is $00");
    check(ctrlPunctCode(nullptr, 93) == 0x1D, "no layout name: the US position");
    check(ctrlPunctCode(",", 77) == -1, "a cap with no control code: nothing");
    check(ctrlPunctCode("\xC3\xA0", 48) == -1, "AZERTY's à: nothing");
}

// Linux AltGr arrives as RIGHT_ALT with Mod5, so the keys typed under it
// carry no ALT bit; a Mod1 Alt always does.
void testLinuxAltGr()
{
    using pom2::keychord::rightAltIsLevel3;
    check(rightAltIsLevel3(kKeyA + 16, 0, /*rightAltHeld=*/true, /*windows=*/false),
          "Right Alt held + a key without ALT = Linux AltGr");
    check(!rightAltIsLevel3(kKeyA + 16, kModAlt, true, false),
          "a real Alt (ALT bit set) is still Solid-Apple");
    check(!rightAltIsLevel3(kKeyA + 16, 0, true, /*windows=*/true),
          "Windows has its own AltGr form");
    check(!rightAltIsLevel3(340, 0, true, false), "a modifier key proves nothing");
    check(!rightAltIsLevel3(kKeyA + 16, 0, false, false), "no Right Alt held");
}

// POSITIVE CONTROL. Two fixtures with a known answer, written to a temp file:
// one whose offending call is browser-reachable (must be caught) and one where
// the same call sits under `#ifndef __EMSCRIPTEN__` (must not be). Same shape
// as `bundle_manifest --self-test` and `check_ctest_skips.sh --self-test`.
void testScannerSeesWhatItShould()
{
    namespace fs = std::filesystem;
    const fs::path dir = pom2test::tempDir() /
        ("pom2_kcp_scan_" + std::to_string(
#if defined(_WIN32)
            0
#else
            ::getpid()
#endif
        ));
    std::error_code ec;
    fs::create_directories(dir, ec);

    auto write = [&](const char* name, const std::string& body) {
        const fs::path p = dir / name;
        std::ofstream(p) << body;
        return p.string();
    };

    // Raw string literals: the fixtures are C++ source, so nothing to escape.
    // Reachable — must FAIL the scan, and must have inspected lines.
    const std::string bad = R"CPP(
void f() {
    glfwGetKeyName(1, 2);
}
)CPP";
    // The same call under #ifndef __EMSCRIPTEN__ — must pass.
    const std::string good = R"CPP(
void f() {
#ifndef __EMSCRIPTEN__
    glfwGetKeyName(1, 2);
    (void)pom2::guardedThread("x", []{});
#endif
}
)CPP";
    // An unguarded thread spawn — must FAIL.
    const std::string thread = R"CPP(
void f() {
    worker_ = pom2::guardedThread("X", []{});
}
)CPP";

    const int failuresBefore = failures;
    g_linesInspected = 0;
    const bool badOk = scanFile(write("bad.cpp", bad));
    check(!badOk, "the scanner catches a browser-reachable abort stub");
    check(g_linesInspected > 0, "the scanner actually inspected lines");

    g_linesInspected = 0;
    const bool goodOk = scanFile(write("good.cpp", good));
    check(goodOk, "the scanner leaves an #ifndef __EMSCRIPTEN__ branch alone");
    check(g_linesInspected > 0, "the scanner inspected the unguarded lines too");

    const bool threadOk = scanFile(write("thread.cpp", thread));
    check(!threadOk, "the scanner catches an unguarded thread spawn");

    // The three deliberate failures above are the control, not real defects.
    failures = failuresBefore;
    fs::remove_all(dir, ec);
}

void testNoEmscriptenAbortStubs()
{
    const std::string root = POM2_STR(POM2_SOURCE_DIR);
    bool allOk = true;
    g_linesInspected = 0;
    int files = 0;
    for (const auto& e : std::filesystem::recursive_directory_iterator(root + "/src")) {
        if (!e.is_regular_file() || !scannedForBrowser(e.path())) continue;
        allOk &= scanFile(e.path().string());
        ++files;
    }
    // 290 translation units on 2026-11-07: a floor well under it, so a
    // broken directory walk (scanning a handful) cannot pass.
    check(files > 250, "the Emscripten scan walked the whole of src/");
    check(allOk,
          "no Emscripten abort()-stub GLFW call or thread spawn is reachable "
          "in the browser build");
    // The scan must have LOOKED. A PpFrame model that excluded everything
    // would otherwise pass by inspecting nothing.
    check(g_linesInspected > 50000,
          "the Emscripten scan inspected a plausible number of lines");
    std::printf("  (the Emscripten scan inspected %d browser-reachable lines)\n",
                g_linesInspected);
}

// Quick save / load: Ctrl+Alt+1…9 load, Ctrl+Alt+Shift+1…9 save,
// Ctrl+Alt+0 undo, Ctrl+Alt+Shift+0 a new file — on the top row's positions,
// never AltGr, never Super, never while a text field is being typed in, and
// never stealing what the Apple types with Ctrl and a digit.
void testQuickSlotChords()
{
    const int ctrlAlt = kModControl | kModAlt;
    for (int n = 1; n <= 9; ++n) {
        const auto load = quickSlotChord(kKey0 + n, ctrlAlt, false, false, false);
        const auto save = quickSlotChord(kKey0 + n, ctrlAlt | kModShift, false, false, false);
        if (load.action != QuickSlotKey::Load || load.slot != n ||
            save.action != QuickSlotKey::Save || save.slot != n) {
            check(false, "Ctrl+Alt+N loads, Ctrl+Alt+Shift+N saves");
            return;
        }
    }
    check(true, "Ctrl+Alt+1-9 load slot N, Ctrl+Alt+Shift+1-9 save it");
    check(quickSlotChord(kKey0, ctrlAlt, false, false, false).action == QuickSlotKey::UndoLoad,
          "Ctrl+Alt+0 undoes the last load");
    check(quickSlotChord(kKey0, ctrlAlt | kModShift, false, false, false).action == QuickSlotKey::SaveNew,
          "Ctrl+Alt+Shift+0 saves to a new file");
    // The Apple's own Ctrl+digit (Ctrl+2 = NUL, Ctrl+6 = RS; Ctrl+Shift+2 is
    // a //e's Ctrl-@) stays the Apple's: no Alt, no chord.
    check(quickSlotChord(kKey2, kModControl, false, false, false).action == QuickSlotKey::None &&
          quickSlotChord(kKey6, kModControl | kModShift, false, false, false).action == QuickSlotKey::None,
          "Ctrl+digit and Ctrl+Shift+digit are the Apple's");
    check(quickSlotChord(kKey0 + 3, kModAlt, false, false, false).action == QuickSlotKey::None,
          "Alt+digit alone (Open-Apple + digit) is the Apple's");
    // Windows AltGr is CONTROL|ALT on the right Alt: AltGr+digit types @ # {
    // on AZERTY, and must never save or load.
    check(quickSlotChord(kKey0 + 3, ctrlAlt, /*rightAlt=*/true, /*windows=*/true, false).action ==
              QuickSlotKey::None,
          "Windows AltGr+digit is a character, not a chord");
    check(quickSlotChord(kKey0 + 3, ctrlAlt, /*rightAlt=*/false, /*windows=*/true, false).action ==
              QuickSlotKey::Load,
          "left Ctrl + left Alt on Windows is the chord");
    check(quickSlotChord(kKey0 + 3, ctrlAlt, /*rightAlt=*/true, /*windows=*/false, false).action ==
              QuickSlotKey::Load,
          "right Alt off Windows is no AltGr: the chord");
    check(quickSlotChord(kKey0 + 3, ctrlAlt | kModSuper, false, false, false).action == QuickSlotKey::None,
          "with Super (Cmd / Win) it is the system's");
    check(quickSlotChord(kKey0 + 3, ctrlAlt, false, false, /*typingText=*/true).action == QuickSlotKey::None,
          "a text field being typed in keeps its keys");
    check(quickSlotChord(65 /* GLFW_KEY_A */, ctrlAlt, false, false, false).action == QuickSlotKey::None &&
          quickSlotChord(kKeyF, ctrlAlt, false, false, false).action == QuickSlotKey::None &&
          quickSlotChord(320 /* GLFW_KEY_KP_0 */, ctrlAlt, false, false, false).action == QuickSlotKey::None,
          "letters (Ctrl+Alt+F / G stay theirs) and the numeric pad are not slots");
}

}  // namespace

void testRouting()
{
    using namespace pom2::keyrouting;
    Context ctx;
    const auto press = [&](int key, int mods = 0, char letter = 0) {
        return route(key, letter, mods, Edge::Press, ctx);
    };
    const int ctrlAlt = kModControl | kModAlt;
    ctx.commander = true;
    for (bool captured : {false, true}) {
        ctx.captured = captured;
        for (int key = F3; key <= F8; ++key)
            check(press(key).action == Action::Captured, "Commander keeps the whole F3-F8 range");
        check(press(F2).action == Action::Swap && press(F9).action == Action::Screenshot,
              "Commander leaves swap and screen capture available");
    }
    check(press(Left).action == Action::Captured &&
          route(Left, 0, 0, Edge::Release, ctx).action == Action::Track,
          "the UI owns new arrows but cannot swallow a release");
    ctx.commander = false;
    check(press(F3).action == Action::Pause && press(F4).action == Action::Speed,
          "pause and speed return outside Commander");
    check(press(F11).action == Action::SoftReset && press(F12).action == Action::HardReset,
          "reset stays reachable in a text field");
    for (int key = F1; key <= F12; ++key) {
        const auto repeat = route(key, 0, 0, Edge::Repeat, ctx);
        check(repeat.action == Action::Track || repeat.action == Action::Captured,
              "held function keys cannot retrigger commands");
    }
    ctx.typing = true;
    check(press(kKey2, ctrlAlt).action == Action::Captured, "no quick load while editing text");
    ctx.windows = ctx.rightAlt = true;
    check(press(kKeyF, ctrlAlt, 'F').action == Action::Captured &&
          press('G', ctrlAlt, 'G').action == Action::Captured,
          "AltGr cannot grab the pointer or toggle kiosk from an editor");
    ctx = {};
    const auto save = press(kKey2, ctrlAlt | kModShift);
    check(save.action == Action::QuickSlot && save.quick.action == QuickSlotKey::Save &&
          save.quick.slot == 2 && save.suppressChar, "save consumes the AZERTY character");
    const auto repeat = route(kKey2, 0, ctrlAlt, Edge::Repeat, ctx);
    check(repeat.action == Action::Track && repeat.suppressChar, "held quick load never repeats");
    check(press('G', ctrlAlt, 'G').action == Action::ToggleGrab &&
          press(Enter, kModAlt).action == Action::FullscreenGrab, "pointer controls");
    check(press('P', kModControl, 'P').action == Action::Guest &&
          guestCode('P', "p", 'P', kModControl, ctx, true, false, 0) == 0x10,
          "Ctrl-P reaches CP/M");
    check(press('P', kModControl | kModShift, 'P').action == Action::Palette &&
          press('V', kModControl, 'V').action == Action::Paste, "palette and clipboard chords");
    check(guestCode(kKey2, "@", 0, kModControl, ctx, true, false, 0) == 0,
          "Ctrl-@ injects zero, distinct from no byte");
    // [B] Apple II Reference Manual (1979) p. 7 Table 2 (page image): on a
    // ][ / ][+ Ctrl+Shift+M/N/P give $9D/$9E/$80; on a //e (Table 2-3 p. 15)
    // Shift changes nothing there.
    const int ctrlShift = kModControl | kModShift;
    check(guestCode('M', "m", 'M', ctrlShift, ctx, false, false, 0) == 0x1D &&
          guestCode('N', "n", 'N', ctrlShift, ctx, false, false, 0) == 0x1E &&
          guestCode('P', "p", 'P', ctrlShift, ctx, false, false, 0) == 0x00,
          "][+ Ctrl+Shift+M/N/P are GS, RS and NUL");
    check(guestCode('M', "m", 'M', kModControl, ctx, false, false, 0) == 0x0D &&
          guestCode('G', "g", 'G', ctrlShift, ctx, false, false, 0) == 0x07,
          "][+ Ctrl+M is still RETURN, and Shift changes no other letter");
    check(guestCode('M', "m", 'M', ctrlShift, ctx, true, false, 0) == 0x0D &&
          guestCode('P', "p", 'P', ctrlShift, ctx, true, false, 0) == 0x10,
          "//e Ctrl+Shift+M/P are the plain control letters");
    check(guestCode(Delete, nullptr, 0, 0, ctx, false, false, 0) == -1 &&
          guestCode(Delete, nullptr, 0, 0, ctx, true, false, 0) == 127,
          "forward Delete belongs to the //e and //c");
    // [B] Apple IIc Technical Reference, 2nd ed., Tables E-3 (pp. 484-485),
    // E-4 (p. 486), E-5 (pp. 487-488): alone, Control, Shift, both. The host
    // sends no character with Ctrl or an Apple key held.
    {
        using pom2::nationalkeys::Set;
        const auto chord = [&](Set s, const char* cap, int m, bool apple, char learnt = 0) {
            return guestCode(kKey2, cap, 0, m, ctx, true, apple, learnt, s);
        };
        const char *eAcute = "\xC3\xA9", *aGrave = "\xC3\xA0", *cCedil = "\xC3\xA7", *oUml = "\xC3\xB6";
        check(chord(Set::French, eAcute, 0, true) == 0x7B &&
              chord(Set::French, eAcute, kModShift, true) == 0x32 &&
              chord(Set::French, eAcute, kModControl, false) == 0x7B &&
              chord(Set::French, aGrave, kModControl, false) == 0x00 &&
              chord(Set::French, cCedil, kModControl, false) == 0x1C &&
              chord(Set::French, cCedil, ctrlShift, false) == 0x1C, "French caps with Ctrl and Apple keys");
        check(chord(Set::Canadian, aGrave, kModControl, false) == 0x7F &&
              chord(Set::German, oUml, kModControl, false) == 0x1C &&
              chord(Set::German, oUml, kModShift, true) == 0x5C, "Canadian and German caps");
        check(chord(Set::French, eAcute, kModShift, true, '9') == '9',
              "the layout's own shifted character still wins");
        check(chord(Set::None, eAcute, 0, true) == '2' && chord(Set::British, eAcute, 0, true) == '2' &&
              chord(Set::French, eAcute, 0, false) == -1, "an American set changes nothing");
    }
    check(!characterKey(Insert) && !characterKey(F1) && characterKey(World1) &&
          characterKey(PadEnter), "only matrix keys raise AKD");
    ctx.kiosk = true;
    ctx.overlay = Overlay::KioskMenu;
    check(press(Enter).action == Action::Track && press(F3).action == Action::Track &&
          press(F10).action == Action::Kiosk, "kiosk overlay owns input but allows exit");
    ctx.overlay = Overlay::KioskKeys;
    check(press(F3).action == Action::Pause, "kiosk key band allows pause");
    ctx.overlay = Overlay::DiskSwap;
    check(press(F2).action == Action::Track && press(F12).action == Action::Track,
          "disk swap blocks another swap and reset");
}

void testFunctionKeyFocus()
{
    for (bool captured : {false, true}) {
        for (int f = 1; f <= 12; ++f) {
            const bool commanderKey = f >= 3 && f <= 8;
            check(routeFunctionKey(f, captured, true, false) == !commanderKey,
                  "Commander keeps F3-F8 even before ImGui capture catches up");
            check(routeFunctionKey(f, captured, false, false) ==
                      (!captured || f <= 4 || f >= 9),
                  "standard function keys outside Commander respect UI capture");
            check(routeFunctionKey(f, captured, true, true),
                  "a release still reaches the host after Commander takes focus");
        }
    }
}

// US matrix rows (AY-5-3600), independent of the ROM contents. The
// supplementary keypad rows do not belong to the 56-key main matrix.
void testEncoder(const char* file, bool compact)
{
    using namespace pom2::keyrouting;
    using namespace pom2::keychord;
    std::ifstream input(std::string(POM2_STR(POM2_SOURCE_DIR)) + "/roms/" + file, std::ios::binary);
    if (!input) { std::printf("Optional encoder absent: %s\n", file); return; }
    const std::vector<unsigned char> rom(std::istreambuf_iterator<char>{input}, {});
    check(rom.size() == 2048, file);
    if (rom.size() != 2048) return;
    constexpr int matrix[80] = {
        Escape,'1','2','3','4','6','5','7','8','9',
        Tab,'q','w','e','r','y','t','u','i','o',
        'a','d','s','h','f','g','j','k',';','l',
        'z','x','c','v','b','n','m',',','.','/',
        0,0,0,0,0,0,'\\','=','0','-',
        0,0,0,0,0,0,'`','p','[',']',
        0,0,0,0,0,0,Enter,Up,Space,'\'',
        0,0,0,0,0,0,Delete,Down,Left,Right
    };
    int checked = 0;
    for (int row = 0; row < 80; ++row) {
        const int key = matrix[row];
        if (!key) continue;
        const char name[] = {key < 128 ? static_cast<char>(key) : char{}, 0};
        const char letter = key >= 'a' && key <= 'z' ? static_cast<char>(key - 32) : 0;
        for (int mods = 0; mods < 4; ++mods) {
            // A9 high = Caps off, A1/A0 active-low Control and Shift.
            const int code = guestCode(letter ? letter : key, name, letter, mods, {}, true, true, 0);
            const int value = rom[512 + row * 4 + (mods ^ 3)];
            // KeyRouting.h follows the printed US table on these chords.
            const bool exception =
                (mods == kModControl && key == '-' && value == '-' && code == 31) ||
                (mods == (kModControl | kModShift) && key == '\\' && value == 127 && code == 28) ||
                (compact && mods == kModControl && key == '2' && value == '2' && code == 0);
            if (code != value && !exception) {
                std::printf("FAIL %s row %d mods %d ROM %02X guest %02X\n", file, row, mods, value, code);
                ++failures;
            }
            ++checked;
        }
    }
    check(checked == 56 * 4, "all US matrix combinations");
}

int main()
{
    testEncoder("341-0132-d.e12", false);
    testEncoder("342-0132-c.e12", true);
    testRouting();
    testFunctionKeyFocus();
    check(routeHostKey(true, false, true), "release reaches the guest after UI focus changes");
    check(!routeHostKey(true, false, false), "UI text presses stay outside the guest");
    check(routeHostKey(true, true, false), "global shortcuts survive UI capture");
    testLayoutLetter();
    testAltGr();
    testCtrlLetter();
    testAltAppleKeys();
    testTypingTextPredicate();
    testHostAltOrderings();
    testHostAltWiring();
    testAppleChordChar();
    testCtrlPunctuation();
    testLinuxAltGr();
    testScannerSeesWhatItShould();
    testNoEmscriptenAbortStubs();
    testQuickSlotChords();

    if (failures) {
        std::printf("key_chord_policy: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("key_chord_policy OK\n");
    return 0;
}
