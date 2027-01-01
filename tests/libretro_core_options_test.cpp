// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
// Every value every libretro core option offers goes through the parser the
// core reads it with. A parser that takes "12.5%" for nothing sets the analog
// dead zone to the whole stick and every volume to 100 %.
#include "core_options.hpp"
#include "BurstMonitor.h"   // palMonitorKey: the PAL monitor option's spellings

#include <cstdio>
#include <clocale>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
int failures = 0;
int percents = 0;
int palMonitors = 0;
void check(bool ok, const std::string& what)
{
    if (!ok) { std::printf("  [FAIL] %s\n", what.c_str()); ++failures; }
}

void visit(const char* key, const char* value, void*)
{
    const std::string text(value);
    // The PAL monitor's values are the application's `pal_monitor` spellings,
    // read with the one parser every host shares.
    if (std::strcmp(key, "pom2_pal_monitor") == 0) {
        pom2::PalMonitor monitor{};
        check(pom2::parsePalMonitorKey(value, monitor) &&
                  std::strcmp(pom2::palMonitorKey(monitor), value) == 0,
              std::string("pom2_pal_monitor = ") + text + " is a pal_monitor spelling");
        ++palMonitors;
    }
    if (!text.empty() && text.back() == '%') {
        ++percents;
        const float expected = static_cast<float>(std::strtod(value, nullptr) / 100.0);
        const float got = pom2::libretro::percentValue(text, -1.0f);
        check(got == expected, std::string(key) + " = " + text + " read as " + std::to_string(got));
    }
}
// A frontend with core options v2 that answers no value (every option at its
// default) and counts the visibility calls it is sent.
int displayCalls = 0;
const char* machine = "auto";
const char* mouse = "disabled";
bool modelVisible = false, midiVisible = true;
bool RETRO_CALLCONV countingEnvironment(unsigned command, void* data)
{
    switch (command) {
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
        *static_cast<unsigned*>(data) = 2;
        return true;
    case RETRO_ENVIRONMENT_GET_LANGUAGE:
        *static_cast<unsigned*>(data) = RETRO_LANGUAGE_ENGLISH;
        return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2_INTL:
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto& v = *static_cast<retro_variable*>(data);
        if (!std::strcmp(v.key, "pom2_machine")) v.value = machine;
        else if (!std::strcmp(v.key, "pom2_mouse")) v.value = mouse;
        else return false;
        return true;
    }
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY: {
        const auto& d = *static_cast<retro_core_option_display*>(data);
        if (!std::strcmp(d.key, "pom2_mouse_model")) modelVisible = d.visible;
        if (!std::strcmp(d.key, "pom2_midi")) midiVisible = d.visible;
        ++displayCalls;
    }
        return true;
    default:
        return false;
    }
}

// A frontend that links the core statically registers its options again in
// the same process, and its new menu shows every option: the core must say
// again which are hidden, so the last visibility sent may not survive the
// re-registration (kept in function statics, it would).
void checkVisibilityAfterReRegistration()
{
    using namespace pom2::libretro;
    for (int round = 1; round <= 2; ++round) {
        registerCoreOptions(countingEnvironment);
        displayCalls = 0;
        const bool changed = updateOptionVisibility(countingEnvironment);
        check(changed && displayCalls > 0,
              "round " + std::to_string(round) + ": a registration is followed by the visibility calls");
        displayCalls = 0;
        check(!updateOptionVisibility(countingEnvironment) && displayCalls == 0,
              "round " + std::to_string(round) + ": an unchanged configuration sends nothing again");
    }
}
} // namespace

int main()
{
    using pom2::libretro::percentValue;
    pom2::libretro::forEachOptionValue(visit, nullptr);
    checkVisibilityAfterReRegistration();
    machine = "iic";
    pom2::libretro::updateOptionVisibility(countingEnvironment);
    check(!midiVisible, "MIDI needs a slot");
    machine = "iie";
    mouse = "enabled";
    pom2::libretro::updateOptionVisibility(countingEnvironment);
    check(modelVisible && midiVisible, "built-in mouse to slot mouse changes menu");
    check(percentValue(std::string_view("50%\0x", 5), -1) == -1, "embedded NUL invalidates a percentage");
    if (std::setlocale(LC_NUMERIC, "fr_FR.UTF-8")) {
        check(percentValue("12.5%", -1) == 0.125f, "decimal point with French locale");
        std::setlocale(LC_NUMERIC, "C");
    }
    check(percents > 30, "the percentage options were found (" + std::to_string(percents) + " values)");
    check(palMonitors == pom2::kPalMonitorCount, "the PAL monitor option offers every monitor");
    check(percentValue("12.5%", -1.0f) == 0.125f, "12.5% is an eighth");
    check(percentValue("0%", -1.0f) == 0.0f, "0% mutes");
    check(percentValue("150", -1.0f) == 1.5f, "a bare number from an older configuration");
    check(percentValue("", 0.5f) == 0.5f && percentValue("loud", 0.5f) == 0.5f &&
          percentValue("50%%", 0.5f) == 0.5f && percentValue("nan%", 0.5f) == 0.5f &&
          percentValue("inf", 0.5f) == 0.5f, "a malformed value keeps the default");
    std::printf("libretro core options: %d percentage values, %d failure(s)\n", percents, failures);
    return failures ? 1 : 0;
}
