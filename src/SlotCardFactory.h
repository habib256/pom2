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

// Central slot-card construction. This factory owns implementation selection,
// ROM discovery/validation and explicit fallbacks. Runtime wiring (CPU, audio,
// transports, mounted media and SlotBus ownership) remains with the composer
// or the additive session provisioner.

#ifndef POM2_SLOT_CARD_FACTORY_H
#define POM2_SLOT_CARD_FACTORY_H

#include "SlotPeripheral.h"
#include "SystemProfile.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class SuperSerialCard;

namespace pom2 {

class Settings;

inline constexpr const char* kVideotermCharacterRomKeys[] = {
    "videoterm_char_normal_path", "videoterm_char_alternate_path"
};

class SlotCardFactory final
{
public:
    using ResourceLocator =
        std::function<std::string(std::string_view resource)>;

    struct Request {
        std::string key;
        int slot = -1;
        bool cpuIsCmos = false;
        SystemProfile profile = SystemProfile::AppleIIe;
        /// The card's own configuration — a variant, DIP switches, a jumper,
        /// a firmware choice — is read from here, so every caller (Slot
        /// Config, the session ratchet `session_catalog`) gets the card the
        /// same settings make. Null = every key at its default.
        const Settings* settings = nullptr;
    };

    struct Result {
        std::unique_ptr<SlotPeripheral> card;
        std::string requestedKey;
        std::string actualKey;
        std::string resourcePath;
        std::string status;
        std::string warningCategory;
        std::string warning;
        bool fallback = false;

        explicit operator bool() const noexcept { return card != nullptr; }
    };

    /// An empty locator selects the production ResourcePaths adapter.
    explicit SlotCardFactory(ResourceLocator locator = {});

    /// Builds every key of the slot catalog (`kCardTypes`, SlotCardCatalog.h)
    /// with its ROMs and its configuration from `Request::settings`. What
    /// stays with the composer is runtime wiring: the CPU and Memory
    /// pointers, audio rate and mixer level, host transports and network
    /// backends, the display seams. An unknown key returns an empty Result
    /// with no warning; a ROM-gated card without its dump, an empty Result
    /// with one.
    Result create(const Request& request) const;

    /// Reads an exact 2 KiB character ROM from a regular local file.
    static std::vector<uint8_t> readVideotermCharacterRom(const std::string& path);

    /// The Super Serial Card is composed by its caller (transport, keyboard
    /// sink, settings), but its EPROM is looked up here like every other card
    /// ROM. A //c-class profile gets none: its serial ports are built in and
    /// their firmware is the system ROM's. Returns the path loaded, or empty
    /// when the card keeps its hand-assembled page.
    std::string loadSuperSerialFirmware(SuperSerialCard& card,
                                        SystemProfile profile) const;

private:
    Result createMouse(const Request& request) const;
    /// The catalog keys with no ROM to look up, and the ones whose
    /// configuration lives in settings (create's second half).
    Result createConfigured(const Request& request, const Settings& settings) const;
    ResourceLocator locate_;
};

} // namespace pom2

#endif // POM2_SLOT_CARD_FACTORY_H
