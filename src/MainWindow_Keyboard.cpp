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

#include "MainWindow.h"
#include "AppleIIeKeyboardLayout.h"
#include "EmulationController.h"
#include "Keyboard_ImGui.h"
#include "KeyboardSkin.h"
#include "KeyChord.h"
#include "PanelTexture.h"
#include "ToolGraphics.h"
#include "SystemProfile.h"
#include "imgui.h"

#include <memory>

void MainWindow::ensureKeyboardImageLoaded()
{
    const auto& skin = pom2::keyboardSkin(activeProfile);
    if (kbImageResource_ != skin.image) {
        pom2::toolgraphics::release(kbImageTex_);
        kbImageW_ = kbImageH_ = 0;
        kbImageTried_ = false;
        kbImageError_.clear();
        kbImageResource_ = skin.image;
        if (keyboardPanel) keyboardPanel->releaseAll();
    }
    if (kbImageTried_) return;
    kbImageTried_ = true;

    kbImageTex_ = pom2::loadPanelTexture(skin.image, kbImageW_, kbImageH_, &kbImageError_);
}

void MainWindow::renderKeyboardPanel()
{
    if (!show(pom2::PanelId::Keyboard)) {
        // A latched Open-Apple must not outlive the window that shows it as
        // down: with the panel closed there is nothing to un-latch it with,
        // and the guest would see a key held forever.
        //
        // EDGE-TRIGGERED on the close, not run every frame the window is
        // shut. `keyboardPanel` is never destroyed once built, so the
        // unconditional form kept firing for the rest of the session — and
        // since it wrote $C061/$C062 directly, it also stamped the host's
        // Left/Right Alt back to false 60x/s. Dropping only THIS source and
        // letting `pushAppleKeys()` re-OR is what keeps Alt working.
        if (keyboardPanel && kbPanelWasOpen_) {
            keyboardPanel->releaseAll();
            appleKeys_.releasePanel();
            pushAppleKeys();
        }
        kbPanelWasOpen_ = false;
        return;
    }
    kbPanelWasOpen_ = true;
    ensureKeyboardImageLoaded();
    if (!keyboardPanel)
        keyboardPanel = std::make_unique<pom2::Keyboard_ImGui>();

    const auto ev = keyboardPanel->render(&show(pom2::PanelId::Keyboard), kbImageTex_,
                                          kbImageW_, kbImageH_, kbImageError_,
                                          pom2::keyboardSkin(activeProfile));

    // The Apple keys are LEVELS, not events: $C061/$C062 bit 7 reads the
    // switch, so the latch has to be pushed every frame for as long as it is
    // down, exactly like the host's Left/Right Alt in onKey.
    const auto& lat = keyboardPanel->latches();
    appleKeys_.setPanel(lat.openApple, lat.solidApple);
    pushAppleKeys();

    if (!ev.key) return;

    const pom2::KeyHotspot& k = *ev.key;
    bool consumedOneShots = false;
    // A click is no host key held down: its character arms no auto-repeat,
    // whatever host key happens to be down (Keyboard.h, queueKey). Unlocked,
    // as injectAscii: queueKey takes the keyboard's own lock.
    const auto panelKey = [this](uint8_t ascii) {
        controller->memory().queueKey(ascii, pom2::KeySource::Injected);
    };

    if (k.kind == pom2::KeyKind::Char) {
        char c = ev.latches.shift ? k.shift : k.base;
        // Caps Lock is a LETTER latch on the //e, not a shift: it uppercases
        // A-Z and leaves the digit row alone (which is why the number keys
        // still need Shift for their symbols on a real machine).
        if (ev.latches.caps && c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
        uint8_t code = static_cast<uint8_t>(c);
        if (ev.latches.control) {
            // Ctrl-A..Ctrl-Z = $01..$1A, on either case of the letter.
            const char up = (c >= 'a' && c <= 'z')
                                ? static_cast<char>(c - 'a' + 'A') : c;
            const bool iie = pom2::profileConfig(activeProfile).iieMode;
            if (!iie && ev.latches.shift && (up == 'M' || up == 'N' || up == 'P')) {
                // A ][ / ][+: Ctrl+Shift+M/N/P are GS, RS and NUL, the same
                // rule as the host keys (keyboard/KeyRouting.h guestCode,
                // [B] Apple II Reference Manual (1979) p. 7 Table 2).
                code = up == 'M' ? 0x1D : up == 'N' ? 0x1E : 0x00;
            } else if (up >= 'A' && up <= 'Z') {
                code = static_cast<uint8_t>(up - 'A' + 1);
            } else {
                // ...and Ctrl+punctuation through the SAME table the host
                // path uses ([B] Apple IIe Technical Reference Table 2-3, OCR): `2 @`
                // -> $00, `6 ^` -> $1E, `- _` -> $1F, `[` -> $1B, `\` ->
                // $1C, `]` -> $1D. Only A-Z was mapped here, so the panel
                // sent the plain character for those six caps — and $00,
                // $1E and $1F were unreachable from it at all. That matters:
                // the panel IS the documented route when
                // `keyboard_alt_apple_keys` is off or the host layout cannot
                // form the chord, i.e. exactly for the users with no other
                // way to type them.
                const char one[2] = { c, '\0' };
                const int punct = pom2::keychord::ctrlPunctCode(one, 0);
                if (punct >= 0) code = static_cast<uint8_t>(punct);
            }
        }
        panelKey(code);
        consumedOneShots = true;
    } else {
        switch (k.action) {
            case pom2::KeyAction::Esc:    panelKey(0x1B); break;
            case pom2::KeyAction::Tab:    panelKey(0x09); break;
            case pom2::KeyAction::Return: panelKey(0x0D); break;
            // $7F is what the //e's DELETE cap actually generates. It is NOT
            // the $08 the host Backspace injects — that one is the left
            // arrow's code, which is what a II/II+ had instead of a DELETE
            // key. The cap in the photo says Del, so it sends Del.
            // A ][ / ][+ has no DELETE key: nothing, as the host Delete.
            case pom2::KeyAction::Delete:
                if (pom2::profileConfig(activeProfile).iieMode) panelKey(0x7F);
                break;
            case pom2::KeyAction::Left:   panelKey(0x08); break;
            case pom2::KeyAction::Right:  panelKey(0x15); break;
            case pom2::KeyAction::Down:   panelKey(0x0A); break;
            case pom2::KeyAction::Up:     panelKey(0x0B); break;
            case pom2::KeyAction::Reset:
                // Faithful: RESET alone does nothing on a //e or a //c — the
                // key is wired through the keyboard encoder's Ctrl line so a
                // stray knock cannot reboot the machine — and the panel
                // refuses too, and says why. The 1977 ][ is the exception:
                // [B] Apple II Reference Manual (1979), RESET is "directly
                // connected to the microprocessor" (also Sather, Understanding
                // the Apple II ch. 7). The ][+'s keyboard has a slide switch
                // for it; [F] its factory position is unknown, the usual one
                // requires CTRL ([D] MAME nkbd.cpp's default), kept here.
                if (!ev.latches.control && activeProfile != pom2::SystemProfile::AppleII) {
                    tapeStatusMessage =
                        "Reset needs Control — latch CONTROL, then click Reset "
                        "(Open-Apple too for a cold boot).";
                    tapeStatusUntil = lastFrameTime + 6.0;
                    break;
                }
                // Open-Apple+Ctrl+Reset is the //e's cold boot; Ctrl+Reset
                // alone is the warm one. Same two verbs as F12 / F11.
                if (ev.latches.openApple) {
                    controller->hardReset();
                    tapeStatusMessage = "Open-Apple + Ctrl + Reset — cold boot";
                } else {
                    controller->softReset();
                    tapeStatusMessage = "Ctrl + Reset";
                }
                tapeStatusUntil  = lastFrameTime + 3.0;
                consumedOneShots = true;
                break;
            default: break;
        }
        if (k.action != pom2::KeyAction::Reset) consumedOneShots = true;
    }

    if (consumedOneShots) keyboardPanel->clearOneShots();
}
