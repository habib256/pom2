// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

#include <libretro.h>

#include "BurstMonitor.h"
#include "ByteIO.h"
#include "CpuClock.h"
#include "Logger.h"
#include "MediaAutosave.h"
#include "MediaRescue.h"
#include "Ssi263.h"
#include "archive_content.hpp"
#include "cheats.hpp"
#include "core_options.hpp"
#include "disk_playlist.hpp"
#include "disk_storage.hpp"
#include "host_path.hpp"
#include "machine_profile.hpp"
#include "pad_keyboard.hpp"
#include "polled_keyboard.hpp"
#include "pad_profiles.hpp"
#include "content_vfs.hpp"
#include "program_file.hpp"
#include "tape_content.hpp"
#include "pom2/core.hpp"
#include "Utf8Path.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <map>
#include <numeric>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <ctime>
#include <exception>
#include <filesystem>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using pom2::libretro::MediaKind;
using pom2::libretro::coreOption;

VideoTiming machineTiming = POM2_TIMING_NTSC;
constexpr unsigned kWidth = 280;
constexpr unsigned kMaxWidth = 560;
constexpr unsigned kHeight = POM2_TIMING_NTSC.visibleScanlines;
constexpr unsigned kSampleRate = 44100;
constexpr unsigned kMaxAudioFrames =
    (kSampleRate * POM2_TIMING_PAL.cyclesPerFrame + POM2_TIMING_PAL.cpuClockHz - 1) / POM2_TIMING_PAL.cpuClockHz;
constexpr unsigned kMaxDiskLoadFrames = 12;

// Controller types. Port 1 is the Apple II joystick, or the RetroPad typing
// the keys most keyboard games use; port 2 is a second joystick on paddles 2-3.
constexpr unsigned kPadArrows = RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 0);
constexpr unsigned kPadIjkm = RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 1);
constexpr unsigned kPadWasd = RETRO_DEVICE_SUBCLASS(RETRO_DEVICE_JOYPAD, 2);

retro_environment_t environment = nullptr;
retro_video_refresh_t video = nullptr;
retro_audio_sample_t audioSample = nullptr;
retro_audio_sample_batch_t audioBatch = nullptr;
retro_input_poll_t pollInput = nullptr;
retro_input_state_t inputState = nullptr;
retro_log_printf_t logMessage = nullptr;
retro_led_interface driveLed{};
bool driveLedOn = false;
bool supportsExecutionPhase = false;

void showDiskRead(bool active)
{
    if (driveLed.set_led_state && active != driveLedOn) {
        driveLed.set_led_state(0, active ? 1 : 0);
        driveLedOn = active;
    }
}

std::unique_ptr<pom2::Core> core;
pom2::libretro::MachineChoice machine;

struct MountedDisk {
    std::filesystem::path path;
    MediaKind kind;
    bool writable;
    std::shared_ptr<pom2::libretro::DiskSaveLock> lease;
    // What a state says of this disk, whatever THIS machine can do with it:
    // a netplay client that restored it detached (no save folder, a lock
    // held elsewhere) must serialize the same bytes as the host.
    bool stateWritable = false;
};

// One drive as the frontend's Disc Control sees it: which playlist entry it
// holds, whether its door is open, and the medium mounted behind it. Drive 0
// takes any image; drive 1 is the Disk II's second 5.25-inch drive.
struct DriveState {
    std::optional<unsigned> index;
    bool ejected = false;
    std::optional<MountedDisk> mounted;
    unsigned framesSinceFlush = 0;
    bool flushWarning = false;
};

struct DiskState {
    std::vector<pom2::libretro::DiskEntry> images;
    std::array<DriveState, 2> drives;
    bool controllerAttached = false;
    bool smartPortAttached = false;
    bool hardDiskAttached = false;
    int smartPortSlot = 0;
    int hardDiskSlot = 0;
    std::array<bool, 8> slotUsed{};
    bool appleDiskFirmware = true;
    std::filesystem::path firmware;
    std::filesystem::path saves;
    std::filesystem::path content;
    // The private copy each image resolved to, by its identity: a restore
    // (every frame under run-ahead, every netplay rollback) reuses it instead
    // of reading and hashing the original again (bug hunt 2026-11-25).
    // Keyed by the image's bytes and its original's path: two identical
    // blank disks of one playlist each keep their entry.
    std::map<std::pair<std::uint64_t, std::string>, std::filesystem::path> copies;
    // The name the content was opened under, when the disks come from an
    // archive: the game's save folder and its pad profile follow it.
    std::filesystem::path title;
    // Files an archive unpacked under another name than v1.2.3 gave them.
    std::map<std::filesystem::path, std::filesystem::path> legacyPaths;
    // And, for members that differ by case only, the one file a case-blind
    // volume gave them all in v1.2.3.
    std::map<std::filesystem::path, std::filesystem::path> legacyTwins;
    // A DiskCopy image's earlier form (NAME.po for NAME.2mg, ArchiveNotes).
    std::map<std::filesystem::path, std::filesystem::path> previousForms;
};

struct InitialDisk {
    unsigned index;
    std::filesystem::path path;
};

DiskState disks;
std::optional<InitialDisk> initialDisk;
unsigned controlDrive = 0;   // the drive Disc Control acts on (pom2_disk_control_drive)

DriveState& controlled() { return disks.drives[controlDrive]; }

std::array<std::uint32_t, kMaxWidth * kHeight> videoPixels;
std::array<float, 2 * kMaxAudioFrames> audioFloat;
std::array<std::int16_t, 2 * kMaxAudioFrames> audioPcm;
int cycleOvershoot = 0;
unsigned machineAudioRemainder = 0;
unsigned frontendAudioRemainder = 0;
std::size_t stateCapacity = 0;
// Latched at load: retro_serialize_size() may not change (and never grow)
// once returned, and Core::supportsState() follows the media — ejecting a
// hard disk through Disc Control took the size from 10 MiB to 0 and back.
bool stateSupported = false;
bool stateCapacityWarning = false;
std::vector<std::uint8_t> stateScratch;

// Runtime options (core_options.cpp lists them).
struct RuntimeOptions {
    bool fastDiskLoading = true;
    int paddleDeadZone = 4096;
    float paddleSensitivity = 1.0f;
    bool invertX = false;
    bool invertY = false;
    bool swapAxes = false;
    bool swapButtons = false;
    bool altAppleKeys = true;
    bool uppercase = false;
    float mouseSpeed = 1.0f;
    bool writeProtectAll = false;
    unsigned autosaveFrames = 300;
    std::string_view display = "auto";
};
RuntimeOptions settings;
bool rgbWarning = false;

std::array<unsigned, 4> portDevice{RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_NONE, RETRO_DEVICE_NONE};
const pom2::libretro::PadProfile* padProfile = nullptr;   // the content's game profile, if any
bool padProfileEnabled = true;                            // pom2_pad_profile
int padProfileOption = -1;   // the option's last value: -1 until read
void releaseKeyPad();
void installDescriptors();
bool keyboardPolled();
bool noSaveFolderTold = false;   // said once a session
bool openApple = false;
bool solidApple = false;
// The host keyboard as its events left it (callback mode): edges only, so a
// key released during a rewind never sends its release to the restored
// machine. Not saved: it is the player's hands, not the machine's state.
std::bitset<512> hostKeysHeld;
bool hostOpenApple = false, hostSolidApple = false;
bool startHeld = false;
bool selectHeld = false;
pom2::libretro::PadKeyboard padKeyboard;
unsigned padButtons = 0;
bool supportsPadMask = false;
// A RetroPad typing keys repeats a held direction the way the //e keyboard
// does: after about half a second, then about fifteen times a second.
std::uint8_t repeatKey = 0;
std::uint8_t repeatFrames = 0;
std::uint16_t keyPadHeld = 0;
float mouseRemainderX = 0, mouseRemainderY = 0;

std::vector<std::optional<std::vector<pom2::libretro::CheatWrite>>> cheats;

retro_input_descriptor inputDescriptors[] = {
    {0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Joystick X"},
    {0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y, "Joystick Y"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Joystick Left"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Joystick Right"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "Joystick Up"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "Joystick Down"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Button 0 / Open Apple / Space"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "Button 1 / Solid Apple / Return"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Return"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Escape"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3, "Show / hide Apple keyboard"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R3, "Next disk"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "Keyboard shift"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "Keyboard delete"},
    {1, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Paddle 2"},
    {1, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y, "Paddle 3"},
    {1, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Button 2"},
    {}
};

const retro_controller_description port1Types[] = {
    {"Apple II joystick", RETRO_DEVICE_JOYPAD},
    {"Keyboard: arrows, Space, Return", kPadArrows},
    {"Keyboard: I J K M, Space, Return", kPadIjkm},
    {"Keyboard: W A S D, Space, Return", kPadWasd},
    {"None", RETRO_DEVICE_NONE},
};
const retro_controller_description port2Types[] = {
    {"Second joystick (paddles 2 and 3)", RETRO_DEVICE_JOYPAD},
    {"None", RETRO_DEVICE_NONE},
};
// Netplay carries a keyboard only as a port's device (see polled_keyboard.hpp).
const retro_controller_description port3Types[] = {
    {"None (keyboard typed directly)", RETRO_DEVICE_NONE},
    {"Keyboard (for netplay)", RETRO_DEVICE_KEYBOARD},
};
// And the mouse: netplay carries one only from a port set to the mouse.
const retro_controller_description port4Types[] = {
    {"None (mouse read with port 1)", RETRO_DEVICE_NONE},
    {"Mouse (for netplay)", RETRO_DEVICE_MOUSE},
};
const retro_controller_info controllerInfo[] = {
    {port1Types, 5},
    {port2Types, 2},
    {port3Types, 2},
    {port4Types, 2},
    {nullptr, 0},
};
constexpr unsigned kKeyboardPort = 2;
constexpr unsigned kMousePort = 3;

std::string_view option(const char* key)
{
    return coreOption(environment, key);
}

// A number from a core option, or `fallback`. No std::stoi: a malformed value
// in a hand-edited configuration would throw, and RetroArch's web build
// cannot catch (bug hunt 2026-11-25).
long numberOption(const char* key, long fallback)
{
    const std::string text(option(key));
    char* end = nullptr;
    const long value = std::strtol(text.c_str(), &end, 10);
    return end && end != text.c_str() && *end == '\0' ? value : fallback;
}

// "12.5%": the dead zone, the volumes, the speeds (core_options.cpp). A
// value that is not one keeps the option's own default.
float percentOption(const char* key, float fallback)
{
    return pom2::libretro::percentValue(option(key), fallback);
}

void reportError(const std::string& detail)
{
    if (logMessage)
        logMessage(RETRO_LOG_ERROR, "POM2: %s\n", detail.c_str());
    else
        std::fprintf(stderr, "POM2: %s\n", detail.c_str());

    if (environment) {
        retro_message message{detail.c_str(), 300};
        environment(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
    }
}

void notify(const std::string& text)
{
    if (logMessage) logMessage(RETRO_LOG_INFO, "POM2: %s\n", text.c_str());
    if (!environment) return;
    retro_message_ext message{text.c_str(), 3000, 1, RETRO_LOG_INFO, RETRO_MESSAGE_TARGET_OSD,
                              RETRO_MESSAGE_TYPE_NOTIFICATION_ALT, -1};
    environment(RETRO_ENVIRONMENT_SET_MESSAGE_EXT, &message);
}

pom2::DisplayMode displayModeFor(std::string_view value)
{
    using pom2::DisplayMode;
    if (value == "composite-medium") return DisplayMode::CompositeMedium;
    if (value == "composite-sharp") return DisplayMode::CompositeSharp;
    if (value == "composite-oe") return DisplayMode::CompositeOpenEmulator;
    if (value == "applewin-monitor") return DisplayMode::AppleWinMonitor;
    if (value == "applewin-tv") return DisplayMode::AppleWinTv;
    if (value == "applewin-idealized") return DisplayMode::AppleWinIdealized;
    if (value == "mono-white") return DisplayMode::MonoWhite;
    if (value == "mono-green") return DisplayMode::MonoGreen;
    if (value == "mono-amber") return DisplayMode::MonoAmber;
    if (value == "rgb") return DisplayMode::Rgb;
    if (value == "auto" && core && core->rgbCardAttached()) return DisplayMode::Rgb;
    return DisplayMode::Composite;
}

// ---- Frameskip: drop the drawing, never the emulation -------------------

enum class Frameskip { Off, Auto, Threshold };
Frameskip frameskip = Frameskip::Off;
unsigned frameskipThreshold = 33;
bool audioBufferActive = false;
unsigned audioBufferOccupancy = 0;
bool audioUnderrunLikely = false;
unsigned framesSkipped = 0;
bool canDupe = false;
unsigned pendingAudioLatency = 0;    // what retro_run sends next (see sendPendingAudioLatency)
bool audioLatencyPending = false;

void RETRO_CALLCONV audioBufferStatus(bool active, unsigned occupancy, bool underrunLikely)
{
    audioBufferActive = active;
    audioBufferOccupancy = occupancy;
    audioUnderrunLikely = underrunLikely;
}

// RetroArch calls back with its audio buffer's fill; while frameskip is on
// it also keeps a few frames of audio latency to have something to skip on.
// Skipping draws nothing: the frame's emulation, sound and state are the same
// (a netplay peer that skips stays in step; libretro_netplay.py checks it).
void configureFrameskip(Frameskip wanted)
{
    if (wanted == frameskip || !environment) return;
    retro_audio_buffer_status_callback callback{audioBufferStatus};
    const bool registered = wanted != Frameskip::Off &&
        environment(RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK, &callback);
    if (!registered) {
        environment(RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK, nullptr);
        audioBufferActive = false;
        wanted = Frameskip::Off;
    }
    const double fps = double(machineTiming.cpuClockHz) / machineTiming.cyclesPerFrame;
    // Six frames, rounded up to a multiple of 32 ms as the API asks.
    pendingAudioLatency = wanted == Frameskip::Off ? 0
        : static_cast<unsigned>(std::ceil(6.0 * 1000.0 / fps / 32.0)) * 32;
    audioLatencyPending = true;
    frameskip = wanted;
    framesSkipped = 0;
}

// [B] libretro.h (src/third_party/libretro/libretro.h, as vendored),
// RETRO_ENVIRONMENT_SET_MINIMUM_AUDIO_LATENCY: "This can only be called from
// within retro_run()". configureFrameskip is reached from retro_load_game and
// retro_unload_game too, so it only records the latency; retro_run sends it.
void sendPendingAudioLatency()
{
    if (!audioLatencyPending || !environment) return;
    audioLatencyPending = false;
    environment(RETRO_ENVIRONMENT_SET_MINIMUM_AUDIO_LATENCY, &pendingAudioLatency);
}

bool skipThisFrame()
{
    if (frameskip == Frameskip::Off || !audioBufferActive || !canDupe) return false;
    const bool low = frameskip == Frameskip::Auto ? audioUnderrunLikely
                                                  : audioBufferOccupancy < frameskipThreshold;
    if (!low || framesSkipped >= 3) {   // never more than three in a row
        framesSkipped = 0;
        return false;
    }
    ++framesSkipped;
    return true;
}

void applyRuntimeOptions()
{
    settings.paddleDeadZone = static_cast<int>(32768.0f * percentOption("pom2_paddle_deadzone", 0.125f));
    settings.paddleSensitivity = percentOption("pom2_paddle_sensitivity", 1.0f);
    const auto axes = option("pom2_joystick_axes");
    settings.invertX = axes == "invert-x" || axes == "invert-both";
    settings.invertY = axes == "invert-y" || axes == "invert-both";
    settings.swapAxes = axes == "swap";
    settings.swapButtons = option("pom2_swap_buttons") == "enabled";
    settings.altAppleKeys = option("pom2_alt_apple_keys") != "disabled";
    // Off: the Alt keys press nothing, and nothing they pressed stays down.
    if (!settings.altAppleKeys && !keyboardPolled()) openApple = solidApple = false;
    const auto upper = option("pom2_uppercase");
    settings.uppercase = upper == "enabled"
        || (upper == "auto" && (machine.kind == pom2::libretro::MachineKind::IIPlus
                                || machine.kind == pom2::libretro::MachineKind::II));
    settings.mouseSpeed = percentOption("pom2_mouse_speed", 1.0f);
    settings.fastDiskLoading = option("pom2_fast_disk_loading") != "disabled";
    settings.writeProtectAll = option("pom2_write_protect") == "enabled";
    controlDrive = option("pom2_disk_control_drive") == "2" ? 1 : 0;
    const double fps = double(machineTiming.cpuClockHz) / machineTiming.cyclesPerFrame;
    const auto seconds = static_cast<unsigned>(std::max(0L, numberOption("pom2_autosave_interval", 5)));
    settings.autosaveFrames = std::max(1u, static_cast<unsigned>(std::lround(seconds * fps)));
    if (!core) return;
    core->setSpeakerVolume(percentOption("pom2_speaker_volume", 1.0f));
    core->setMockingboardVolume(percentOption("pom2_mockingboard_volume", 1.0f));
    core->setDriveSoundVolume(percentOption("pom2_drive_sound_volume", 1.0f));
    settings.display = option("pom2_display");
    if (!core->setDisplayMode(displayModeFor(settings.display))) {
        core->setDisplayMode(pom2::DisplayMode::Composite);
        if (!rgbWarning) reportError("The RGB display needs the Le Chat Mauve RGB card (Core Options, restart).");
        rgbWarning = true;
    }
    // A PAL //e's monitor (the desktop's CRT Settings ▸ Monitor); kept on
    // any machine, it acts only on a PAL //e in the composite colour modes.
    const bool philips = pom2::palMonitorFromKey(std::string(option("pom2_pal_monitor")).c_str())
                         == pom2::PalMonitor::PhilipsCm8802;
    core->setPalMonitor(philips ? pom2::PalMonitorModel::PhilipsCm8802 : pom2::PalMonitorModel::JvcTm1010pn);
    core->setCrossColour(percentOption("pom2_cross_colour", pom2::kCrossColourGain));
    // Acted on when the OPTION changes, not when it differs from the flag: a
    // state sets the flag (the host's profile, for a netplay client), and
    // an unrelated option change (a volume) must not undo it on one peer.
    const int profileWanted = option("pom2_pad_profile") != "disabled" ? 1 : 0;
    if (profileWanted != padProfileOption) {
        padProfileOption = profileWanted;
        if ((profileWanted != 0) != padProfileEnabled) {
            releaseKeyPad();
            padProfileEnabled = profileWanted != 0;
            if (core) installDescriptors();
        }
    }
    const auto skip = option("pom2_frameskip");
    frameskipThreshold = static_cast<unsigned>(std::max(0L, numberOption("pom2_frameskip_threshold", 33)));
    configureFrameskip(skip == "auto" ? Frameskip::Auto : skip == "manual" ? Frameskip::Threshold : Frameskip::Off);
    pom2::libretro::updateOptionVisibility(environment);
}

std::uint8_t typed(std::uint8_t ascii)
{
    if (settings.uppercase && ascii >= 'a' && ascii <= 'z') return static_cast<std::uint8_t>(ascii - 32);
    return ascii;
}

unsigned appleKey(unsigned keycode, std::uint32_t character, std::uint16_t modifiers)
{
    switch (keycode) {
    case RETROK_RETURN:
    case RETROK_KP_ENTER:  return 0x0d;
    case RETROK_BACKSPACE:
    case RETROK_LEFT:      return 0x08;
    case RETROK_RIGHT:     return 0x15;
    case RETROK_UP:        return 0x0b;
    case RETROK_DOWN:      return 0x0a;
    case RETROK_ESCAPE:    return 0x1b;
    case RETROK_TAB:       return 0x09;
    case RETROK_DELETE:    return 0x7f;
    default:              break;
    }
    if ((modifiers & RETROKMOD_CTRL) && keycode >= RETROK_a && keycode <= RETROK_z)
        return keycode - RETROK_a + 1;
    if (character >= 0x20 && character <= 0x7e)
        return character;
    if (character == 0 && keycode >= RETROK_SPACE && keycode <= RETROK_z) {
        const bool uppercase = bool(modifiers & RETROKMOD_SHIFT)
                            != bool(modifiers & RETROKMOD_CAPSLOCK);
        return uppercase && keycode >= RETROK_a ? keycode - 'a' + 'A' : keycode;
    }
    return 0;
}

// ---- MIDI out: the Passport card's bytes to RetroArch's MIDI driver ------

retro_midi_interface midiOut{};
bool midiOutAvailable = false;
std::uint64_t lastMidiTick = 0;
bool midiCycleKnown = false;
std::vector<pom2::Core::MidiByte> midiBytes;

// After the frame: each byte with the microseconds since the one before,
// from the SLOT-BUS ticks its stop bit ended on — never the CPU cycles: under
// an accelerator a cycle is worth a different time on each side of a change
// of speed (a Zip Chip slows slot 2 for every access to the card), and one
// clock cannot convert a stream that mixes the two. Frames RetroArch runs with the
// audio off (run-ahead, a netplay rollback replaying) would send their notes
// a second time: those are dropped. The card itself is in the state.
void sendMidi(bool audible)
{
    if (!core || !core->passportMidiAttached()) return;
    core->drainMidi(midiBytes);
    if (!audible || !midiOutAvailable || midiBytes.empty() || !midiOut.output_enabled || !midiOut.write ||
        !midiOut.output_enabled())
        return;
    const double busHz = core->midiBusHz();
    const double ticksPerMicrosecond = (busHz > 0.0 ? busHz : machineTiming.cpuClockHz) / 1e6;
    for (const auto& b : midiBytes) {
        double delta = 0;
        if (midiCycleKnown && b.busTick > lastMidiTick)
            delta = static_cast<double>(b.busTick - lastMidiTick) / ticksPerMicrosecond;
        lastMidiTick = b.busTick;
        midiCycleKnown = true;
        midiOut.write(b.byte, static_cast<std::uint32_t>(std::min(delta, 4.0e9)));
    }
    if (midiOut.flush) midiOut.flush();
}

bool keyboardPolled()
{
    return (portDevice[kKeyboardPort] & RETRO_DEVICE_MASK) == RETRO_DEVICE_KEYBOARD;
}

// A key the netplay keyboard (port 3) holds this frame: the pad releasing
// the same key (its A is Return too) must leave it down, or the keyboard
// would see it released and type it again (bug hunt 2026-11-25).
bool keyboardHolds(std::uint16_t token)
{
    return keyboardPolled() && inputState && inputState(kKeyboardPort, RETRO_DEVICE_KEYBOARD, 0, token) != 0;
}

void releasePadKey(std::uint16_t token)
{
    if (core && !keyboardHolds(token)) core->setKeyHeld(token, false);
}

void RETRO_CALLCONV keyboardEvent(bool down, unsigned keycode,
                                 std::uint32_t character, std::uint16_t modifiers)
{
    // A keyboard read as a device takes its keys from input_state alone: an
    // event here as well would type every key twice.
    if (keycode == RETROK_LALT) hostOpenApple = down;
    if (keycode == RETROK_RALT) hostSolidApple = down;
    if (!down && keycode < hostKeysHeld.size()) hostKeysHeld[keycode] = false;
    if (!core || keyboardPolled()) return;
    if (settings.altAppleKeys) {
        if (keycode == RETROK_LALT) openApple = down;
        if (keycode == RETROK_RALT) solidApple = down;
    }

    const unsigned ascii = appleKey(keycode, character, modifiers);
    // The libretro keyboard keycodes fit in the SDK's 512 physical key tokens.
    if (keycode != RETROK_UNKNOWN && keycode < 512 && (ascii != 0 || !down)) {
        core->setKeyHeld(static_cast<std::uint16_t>(keycode), down);
        hostKeysHeld[keycode] = down;   // what a restore puts back (restoreRetroState)
    }
    if (down && ascii != 0)
        core->queueKey(typed(static_cast<std::uint8_t>(ascii)));
}

bool padPressed(unsigned id)
{
    return (padButtons & (1u << id)) != 0;
}

float stickAxis(unsigned port, unsigned id)
{
    if (!inputState) return 0.0f;
    const auto value = inputState(port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, id);
    if (std::abs(int(value)) < settings.paddleDeadZone) return 0.0f;
    return std::clamp(settings.paddleSensitivity * value / (value < 0 ? 32768.0f : 32767.0f), -1.0f, 1.0f);
}

float padAxis(unsigned id, unsigned negative, unsigned positive)
{
    const int dpad = int(padPressed(positive)) - int(padPressed(negative));
    if (dpad != 0) return static_cast<float>(dpad);
    return stickAxis(0, id);
}

void nextDisk();

unsigned readPad(unsigned port)
{
    unsigned buttons = 0;
    if (!inputState) return 0;
    if (supportsPadMask)
        return static_cast<std::uint16_t>(inputState(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_MASK));
    for (unsigned id = 0; id <= RETRO_DEVICE_ID_JOYPAD_R3; ++id)
        if (inputState(port, RETRO_DEVICE_JOYPAD, 0, id)) buttons |= 1u << id;
    return buttons;
}

// RetroPad buttons that type keys, and hold them for the //e's any-key-down
// flag. The first `directions` bindings repeat while held, as a key does.
// `keyPadHeld` (in the saved state) remembers which are down.
struct KeyBinding { unsigned button; std::uint8_t ascii; std::uint16_t token; };

void applyBindings(const KeyBinding* bindings, unsigned count, unsigned directions)
{
    // The repeat belongs to the pad only while one of its directions was
    // down: otherwise it is the netplay keyboard's (port 3), which repeats on
    // its own (bug hunt 2026-11-25).
    const bool directionWasHeld = directions && (keyPadHeld & ((1u << directions) - 1)) != 0;
    std::uint8_t pressedKey = 0;
    for (unsigned i = 0; i < count; ++i) {
        const bool down = padPressed(bindings[i].button);
        const bool was = (keyPadHeld & (1u << i)) != 0;
        // Two buttons may hold one key (Wizardry: A and Start, both Return):
        // releasing one leaves the key down while the other is held.
        bool shared = false;
        for (unsigned j = 0; j < count && !down; ++j)
            shared |= j != i && bindings[j].token == bindings[i].token && padPressed(bindings[j].button);
        if (down != was && down) core->setKeyHeld(bindings[i].token, true);
        else if (down != was && !shared) releasePadKey(bindings[i].token);
        if (down && !was) {
            core->queueKey(typed(bindings[i].ascii));
            if (i < directions) {
                pressedKey = bindings[i].ascii;
                repeatFrames = 0;
            }
        }
        keyPadHeld = static_cast<std::uint16_t>(down ? keyPadHeld | (1u << i) : keyPadHeld & ~(1u << i));
    }
    if (pressedKey) {
        repeatKey = pressedKey;
        return;
    }
    // Repeat only the most recently pressed direction, while it is held.
    bool held = false;
    for (unsigned i = 0; i < directions; ++i)
        held |= (keyPadHeld & (1u << i)) && bindings[i].ascii == repeatKey;
    if (!held) {
        if (directionWasHeld) {
            repeatKey = 0;
            repeatFrames = 0;
        }
        return;
    }
    if (++repeatFrames >= 30 && (repeatFrames - 30) % 4 == 0) core->queueKey(typed(repeatKey));
    if (repeatFrames > 60) repeatFrames = 34;
}

// The RetroPad as a keyboard (port 1's three keyboard types).
std::array<KeyBinding, 6> keyPadBindings(unsigned device)
{
    const KeyBinding arrows[] = {
        {RETRO_DEVICE_ID_JOYPAD_UP, 0x0b, RETROK_UP}, {RETRO_DEVICE_ID_JOYPAD_DOWN, 0x0a, RETROK_DOWN},
        {RETRO_DEVICE_ID_JOYPAD_LEFT, 0x08, RETROK_LEFT}, {RETRO_DEVICE_ID_JOYPAD_RIGHT, 0x15, RETROK_RIGHT}};
    const KeyBinding ijkm[] = {
        {RETRO_DEVICE_ID_JOYPAD_UP, 'I', RETROK_i}, {RETRO_DEVICE_ID_JOYPAD_DOWN, 'M', RETROK_m},
        {RETRO_DEVICE_ID_JOYPAD_LEFT, 'J', RETROK_j}, {RETRO_DEVICE_ID_JOYPAD_RIGHT, 'K', RETROK_k}};
    const KeyBinding wasd[] = {
        {RETRO_DEVICE_ID_JOYPAD_UP, 'W', RETROK_w}, {RETRO_DEVICE_ID_JOYPAD_DOWN, 'S', RETROK_s},
        {RETRO_DEVICE_ID_JOYPAD_LEFT, 'A', RETROK_a}, {RETRO_DEVICE_ID_JOYPAD_RIGHT, 'D', RETROK_d}};
    const KeyBinding* directions = device == kPadIjkm ? ijkm : device == kPadWasd ? wasd : arrows;
    const std::array<KeyBinding, 6> bindings{directions[0], directions[1], directions[2], directions[3],
        KeyBinding{RETRO_DEVICE_ID_JOYPAD_B, ' ', RETROK_SPACE},
        KeyBinding{RETRO_DEVICE_ID_JOYPAD_A, 0x0d, RETROK_RETURN}};
    return bindings;
}

void applyKeyPad(unsigned device)
{
    const auto bindings = keyPadBindings(device);
    applyBindings(bindings.data(), static_cast<unsigned>(bindings.size()), 4);
}

// ---- Per-game pad profiles (pad_profiles.hpp) ------------------------------

constexpr unsigned kProfileOrder[] = {
    RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN, RETRO_DEVICE_ID_JOYPAD_LEFT,
    RETRO_DEVICE_ID_JOYPAD_RIGHT, RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_A,
    RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_L,
    RETRO_DEVICE_ID_JOYPAD_R, RETRO_DEVICE_ID_JOYPAD_L2, RETRO_DEVICE_ID_JOYPAD_R2,
    RETRO_DEVICE_ID_JOYPAD_START, RETRO_DEVICE_ID_JOYPAD_SELECT};

bool profileActive()
{
    return padProfile && padProfileEnabled && portDevice[0] == RETRO_DEVICE_JOYPAD;
}

// What a button does under the profile: its own entry, else the standard
// joystick layout (B, A the joystick buttons; Start Return, Select Escape).
pom2::libretro::PadAssign profileAssign(unsigned id)
{
    using pom2::libretro::PadAction;
    auto assign = padProfile->buttons[id];
    if (assign.action != PadAction::Default) return assign;
    if (id == RETRO_DEVICE_ID_JOYPAD_B) assign.action = PadAction::Button0;
    else if (id == RETRO_DEVICE_ID_JOYPAD_A) assign.action = PadAction::Button1;
    else if (id == RETRO_DEVICE_ID_JOYPAD_START) { assign.action = PadAction::Key; assign.ascii = 0x0d; assign.token = RETROK_RETURN; }
    else if (id == RETRO_DEVICE_ID_JOYPAD_SELECT) { assign.action = PadAction::Key; assign.ascii = 0x1b; assign.token = RETROK_ESCAPE; }
    else if (id <= RETRO_DEVICE_ID_JOYPAD_RIGHT && id >= RETRO_DEVICE_ID_JOYPAD_UP) assign.action = PadAction::Joystick;
    else assign.action = PadAction::None;
    return assign;
}

unsigned profileBindings(std::array<KeyBinding, 14>& out, unsigned& directions)
{
    unsigned n = 0;
    directions = 0;
    for (unsigned id : kProfileOrder) {
        const auto assign = profileAssign(id);
        if (assign.action != pom2::libretro::PadAction::Key) continue;
        out[n++] = {id, assign.ascii, assign.token};
        if (id >= RETRO_DEVICE_ID_JOYPAD_UP && id <= RETRO_DEVICE_ID_JOYPAD_RIGHT) ++directions;
    }
    return n;
}

void applyProfile()
{
    using pom2::libretro::PadAction;
    std::array<KeyBinding, 14> bindings{};
    unsigned directions = 0;
    const unsigned count = profileBindings(bindings, directions);
    applyBindings(bindings.data(), count, directions);
    // The joystick: the D-pad unless it types keys, the left stick always.
    float x = padProfile->dpadKeys() ? stickAxis(0, RETRO_DEVICE_ID_ANALOG_X)
        : padAxis(RETRO_DEVICE_ID_ANALOG_X, RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT);
    float y = padProfile->dpadKeys() ? stickAxis(0, RETRO_DEVICE_ID_ANALOG_Y)
        : padAxis(RETRO_DEVICE_ID_ANALOG_Y, RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN);
    if (settings.swapAxes) std::swap(x, y);
    if (settings.invertX) x = -x;
    if (settings.invertY) y = -y;
    core->setJoystickAxes(x, y);
    bool button0 = false, button1 = false;
    for (unsigned id : kProfileOrder) {
        const auto action = profileAssign(id).action;
        if (action == PadAction::Button0) button0 |= padPressed(id);
        if (action == PadAction::Button1) button1 |= padPressed(id);
    }
    if (settings.swapButtons) std::swap(button0, button1);
    core->setPaddleButton(0, openApple || button0);
    core->setPaddleButton(1, solidApple || button1);
}

// The controls menu: the standard names, with the profile's own for the
// buttons it changes ("Key U: dig left").
std::vector<retro_input_descriptor> profileDescriptors;
std::vector<std::string> profileDescriptorText;

std::string keyName(std::uint8_t ascii, std::uint16_t token)
{
    // Ctrl-J is $0A, the //e's down arrow, Ctrl-H its left arrow, Ctrl-M
    // Return: the key held tells them apart, the code does not.
    if (ascii < 0x20 && token >= RETROK_a && token <= RETROK_z)
        return std::string("Ctrl-") + static_cast<char>('A' + (token - RETROK_a));
    switch (ascii) {
    case 0x0d: return "Return";
    case 0x1b: return "Escape";
    case 0x09: return "Tab";
    case 0x7f: return "Delete";
    case 0x20: return "Space";
    case 0x08: return "Left arrow";
    case 0x15: return "Right arrow";
    case 0x0b: return "Up arrow";
    case 0x0a: return "Down arrow";
    default: break;
    }
    if (ascii < 0x20) return std::string("Ctrl-") + static_cast<char>(ascii + '@');
    return std::string(1, static_cast<char>(ascii));
}

void installDescriptors()
{
    if (!environment) return;
    if (!profileActive()) {
        environment(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, inputDescriptors);
        return;
    }
    profileDescriptors.clear();
    profileDescriptorText.clear();
    profileDescriptorText.reserve(64);
    for (const auto& d : inputDescriptors) {
        if (!d.description) break;
        const bool joypad0 = d.port == 0 && d.device == RETRO_DEVICE_JOYPAD;
        std::string text = d.description;
        if (joypad0) {
            const auto assign = profileAssign(d.id);
            using pom2::libretro::PadAction;
            if (assign.action == PadAction::Key)
                text = "Key " + keyName(assign.ascii, assign.token) + (assign.label.empty() ? "" : ": " + assign.label);
            else if (assign.action == PadAction::None && padProfile->buttons[d.id].action == PadAction::None)
                continue;   // the profile turns it off; L3, R3 and the keyboard's Y / X keep their names
            else if (!assign.label.empty())
                text += ": " + assign.label;
        }
        profileDescriptorText.push_back(text);
        profileDescriptors.push_back(d);
    }
    // Buttons the standard list leaves out (L, R, L2, R2) when the profile
    // gives them a key.
    for (unsigned id : kProfileOrder) {
        const auto assign = profileAssign(id);
        if (assign.action != pom2::libretro::PadAction::Key) continue;
        const bool listed = std::any_of(profileDescriptors.begin(), profileDescriptors.end(),
            [id](const retro_input_descriptor& d) {
                return d.port == 0 && d.device == RETRO_DEVICE_JOYPAD && d.id == id;
            });
        if (listed) continue;
        profileDescriptorText.push_back("Key " + keyName(assign.ascii, assign.token) +
                                        (assign.label.empty() ? "" : ": " + assign.label));
        profileDescriptors.push_back({0, RETRO_DEVICE_JOYPAD, 0, id, nullptr});
    }
    for (std::size_t i = 0; i < profileDescriptors.size(); ++i)
        profileDescriptors[i].description = profileDescriptorText[i].c_str();
    profileDescriptors.push_back({});
    environment(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, profileDescriptors.data());
}

void releaseKeyPad()
{
    const std::uint16_t tokens[] = {RETROK_UP, RETROK_DOWN, RETROK_LEFT, RETROK_RIGHT,
                                    RETROK_i, RETROK_m, RETROK_j, RETROK_k,
                                    RETROK_w, RETROK_s, RETROK_a, RETROK_d, RETROK_SPACE, RETROK_RETURN};
    if (keyPadHeld && core) {
        for (auto token : tokens) releasePadKey(token);
        if (padProfile) {
            std::array<KeyBinding, 14> bindings{};
            unsigned directions = 0;
            const unsigned count = profileBindings(bindings, directions);
            for (unsigned i = 0; i < count; ++i) releasePadKey(bindings[i].token);
        }
    }
    // The pad's own repeat; a key the netplay keyboard repeats is its own.
    if (keyPadHeld) {
        repeatKey = 0;
        repeatFrames = 0;
    }
    keyPadHeld = 0;
}

// The keyboard as a device, every frame (polled_keyboard.hpp). A press is a
// key down that the machine does not hold yet: the held keys are part of the
// saved state, so a rollback replays the same presses from the same inputs.
void applyPolledKeyboard()
{
    if (!inputState || !keyboardPolled()) return;
    const auto down = [](unsigned key) {
        return inputState(kKeyboardPort, RETRO_DEVICE_KEYBOARD, 0, key) != 0;
    };
    const bool shift = down(RETROK_LSHIFT) || down(RETROK_RSHIFT);
    std::uint16_t modifiers = 0;
    if (shift) modifiers |= RETROKMOD_SHIFT;
    if (down(RETROK_LCTRL) || down(RETROK_RCTRL)) modifiers |= RETROKMOD_CTRL;
    if (settings.altAppleKeys) {
        openApple = down(RETROK_LALT);
        solidApple = down(RETROK_RALT);
    }
    // The RetroPad's keyboard modes hold some of the same keys.
    const bool padTyping = keyPadHeld != 0;
    std::size_t count = 0;
    const unsigned* keys = pom2::libretro::polledKeys(count);
    for (std::size_t i = 0; i < count; ++i) {
        const unsigned key = keys[i];
        const bool pressed = down(key);
        const auto token = static_cast<std::uint16_t>(key);
        if (pressed == core->keyHeld(token)) continue;
        if (!pressed && padTyping) continue;
        const unsigned ascii = appleKey(key, pom2::libretro::usCharacter(key, shift), modifiers);
        if (ascii != 0 || !pressed) core->setKeyHeld(token, pressed);
        if (pressed && ascii != 0) {
            core->queueKey(typed(static_cast<std::uint8_t>(ascii)));
            if (!padTyping) {
                repeatKey = static_cast<std::uint8_t>(ascii);
                repeatFrames = 0;
            }
        }
    }
    // No host auto-repeat reaches a device read: the last key typed repeats
    // while it is held, at the RetroPad keyboard's pace (both are saved).
    if (padTyping || repeatKey == 0) return;
    bool held = false;
    for (std::size_t i = 0; i < count && !held; ++i)
        held = core->keyHeld(static_cast<std::uint16_t>(keys[i]))
            && appleKey(keys[i], pom2::libretro::usCharacter(keys[i], shift), modifiers) == repeatKey;
    if (!held) {
        repeatKey = 0;
        repeatFrames = 0;
        return;
    }
    if (++repeatFrames >= 30 && (repeatFrames - 30) % 4 == 0) core->queueKey(typed(repeatKey));
    if (repeatFrames > 60) repeatFrames = 34;
}

void applyInput()
{
    applyPolledKeyboard();
    const unsigned device = portDevice[0];
    const bool padEnabled = (device & RETRO_DEVICE_MASK) == RETRO_DEVICE_JOYPAD;
    padButtons = padEnabled ? readPad(0) : 0;
    if (core->mouseAttached() && inputState) {
        // Port 4 set to the mouse is the netplay mouse: RetroArch sends and
        // replays that port's mouse, never the one read beside port 1's pad.
        const bool netplayMouse = (portDevice[kMousePort] & RETRO_DEVICE_MASK) == RETRO_DEVICE_MOUSE;
        const unsigned port = netplayMouse ? kMousePort : 0;
        const auto mouse = [port](unsigned id) { return inputState(port, RETRO_DEVICE_MOUSE, 0, id); };
        int dx = 0, dy = 0;
        if (netplayMouse) {
            // No carried fraction: it is not in the saved state, so a
            // rollback would replay the motion differently.
            dx = static_cast<int>(std::lround(settings.mouseSpeed * mouse(RETRO_DEVICE_ID_MOUSE_X)));
            dy = static_cast<int>(std::lround(settings.mouseSpeed * mouse(RETRO_DEVICE_ID_MOUSE_Y)));
            mouseRemainderX = mouseRemainderY = 0;
        } else {
            // Keep the fraction a slow speed would drop, so no motion is lost.
            mouseRemainderX += settings.mouseSpeed * mouse(RETRO_DEVICE_ID_MOUSE_X);
            mouseRemainderY += settings.mouseSpeed * mouse(RETRO_DEVICE_ID_MOUSE_Y);
            dx = static_cast<int>(mouseRemainderX);
            dy = static_cast<int>(mouseRemainderY);
            mouseRemainderX -= dx;
            mouseRemainderY -= dy;
        }
        core->moveMouse(dx, dy, mouse(RETRO_DEVICE_ID_MOUSE_LEFT) != 0);
    }
    // The second joystick: paddles 2 and 3 and push button 2.
    if ((portDevice[1] & RETRO_DEVICE_MASK) == RETRO_DEVICE_JOYPAD && inputState) {
        const auto paddle = [](float axis) {
            return static_cast<std::uint8_t>(std::lround((std::clamp(axis, -1.0f, 1.0f) + 1.0f) * 127.5f));
        };
        const unsigned second = readPad(1);
        const auto dpad = [second](unsigned negative, unsigned positive) {
            return float(int((second >> positive) & 1) - int((second >> negative) & 1));
        };
        const float x = dpad(RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT);
        const float y = dpad(RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN);
        core->setPaddle(2, paddle(x != 0 ? x : stickAxis(1, RETRO_DEVICE_ID_ANALOG_X)));
        core->setPaddle(3, paddle(y != 0 ? y : stickAxis(1, RETRO_DEVICE_ID_ANALOG_Y)));
        core->setPaddleButton(2, ((second >> RETRO_DEVICE_ID_JOYPAD_B) & 1) != 0);
    }

    const bool wasOpen = padKeyboard.open;
    const bool swap = padPressed(RETRO_DEVICE_ID_JOYPAD_R3) && !(padKeyboard.held & (1u << RETRO_DEVICE_ID_JOYPAD_R3));
    const auto key = padKeyboard.update(static_cast<std::uint16_t>(padButtons));
    if (key) core->queueKey(typed(key));
    if (wasOpen || padKeyboard.open) {
        releaseKeyPad();
        // On the frame the keyboard closes, a button still down (the Start
        // that closed it, a direction) was pressed for the keyboard: mark it
        // held, so the pad types it only once released and pressed again.
        // Only on that frame: marked while open, releaseKeyPad would release
        // the host keyboard's keys every frame (bug hunt 2026-11-25).
        if (wasOpen && !padKeyboard.open) {
            std::array<KeyBinding, 14> bindings{};
            unsigned count = 0;
            if (profileActive()) {
                unsigned directions = 0;
                count = profileBindings(bindings, directions);
            } else if (device == kPadArrows || device == kPadIjkm || device == kPadWasd) {
                const auto pad = keyPadBindings(device);
                std::copy(pad.begin(), pad.end(), bindings.begin());
                count = static_cast<unsigned>(pad.size());
            }
            for (unsigned i = 0; i < count; ++i)
                if (padPressed(bindings[i].button)) keyPadHeld = static_cast<std::uint16_t>(keyPadHeld | (1u << i));
        }
        core->setJoystickAxes(0, 0);
        core->setPaddleButton(0, openApple);
        core->setPaddleButton(1, solidApple);
        startHeld = padPressed(RETRO_DEVICE_ID_JOYPAD_START);
        selectHeld = padPressed(RETRO_DEVICE_ID_JOYPAD_SELECT);
        return;
    }
    if (swap) nextDisk();
    if (profileActive()) {
        // The game's profile types its keys; Start and Select are part of it.
        applyProfile();
        startHeld = padPressed(RETRO_DEVICE_ID_JOYPAD_START);
        selectHeld = padPressed(RETRO_DEVICE_ID_JOYPAD_SELECT);
        return;
    }
    const bool keyPad = device == kPadArrows || device == kPadIjkm || device == kPadWasd;
    if (keyPad) {
        applyKeyPad(device);
        core->setJoystickAxes(0, 0);
        core->setPaddleButton(0, openApple);
        core->setPaddleButton(1, solidApple);
    } else {
        releaseKeyPad();
        float x = padAxis(RETRO_DEVICE_ID_ANALOG_X, RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_RIGHT);
        float y = padAxis(RETRO_DEVICE_ID_ANALOG_Y, RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_DOWN);
        if (settings.swapAxes) std::swap(x, y);
        if (settings.invertX) x = -x;
        if (settings.invertY) y = -y;
        core->setJoystickAxes(x, y);
        const bool b = padPressed(RETRO_DEVICE_ID_JOYPAD_B), a = padPressed(RETRO_DEVICE_ID_JOYPAD_A);
        core->setPaddleButton(0, openApple || (settings.swapButtons ? a : b));
        core->setPaddleButton(1, solidApple || (settings.swapButtons ? b : a));
    }

    const bool start = padPressed(RETRO_DEVICE_ID_JOYPAD_START);
    const bool select = padPressed(RETRO_DEVICE_ID_JOYPAD_SELECT);
    if (start && !startHeld) core->queueKey(0x0d);
    if (select && !selectHeld) core->queueKey(0x1b);
    startHeld = start;
    selectHeld = select;
}

void clearInput()
{
    releaseKeyPad();
    padKeyboard = {};
    padButtons = 0;
    openApple = false;
    solidApple = false;
    startHeld = false;
    selectHeld = false;
    mouseRemainderX = mouseRemainderY = 0;
    repeatKey = 0;
    repeatFrames = 0;
    hostKeysHeld.reset();   // a key-up lost to a menu or a focus change ends here
    hostOpenApple = hostSolidApple = false;
    if (core) core->releaseHeldKeys();
}

// ---- Memory map: the layout RetroAchievements gives the Apple II -----------
// [D] rcheevos src/rcheevos/consoleinfo.c:303-308 @ 1433173220
// (_rc_memory_regions_appleii): main RAM at $00000-$0FFFF and aux at
// $10000-$1FFFF, each with AppleWin's arrangement of the language card:
// bank 1 of $D000 at $C000 (AppleWin MemGetPtrBANK1, RAppleWin's reader).
// Every piece is a power of two long and aligned on it: RetroArch's
// mmap_preprocess_descriptors (runloop.c @ v1.22.2) gives up on the whole map
// at the first descriptor that is not, which leaves its cheat search with no
// selects; so the 48 KB below the language card is two pieces, 32 + 16 KB.

struct MapPiece {
    pom2::RamBank bank;
    std::uint32_t offset;   ///< into the bank
    std::uint32_t length;   ///< 0 = to the end of the bank
    std::uint32_t start;
    const char* space;
};

constexpr MapPiece kMapPieces[] = {
    {pom2::RamBank::Main, 0x0000, 0x8000, 0x00000, "Main"},
    {pom2::RamBank::Main, 0x8000, 0x4000, 0x08000, "Main"},
    {pom2::RamBank::LanguageCard1, 0, 0, 0x0C000, "Main language card bank 1"},
    {pom2::RamBank::LanguageCard2, 0, 0, 0x0D000, "Main language card bank 2"},
    {pom2::RamBank::LanguageCardHigh, 0, 0, 0x0E000, "Main language card"},
    {pom2::RamBank::Aux, 0x0000, 0x8000, 0x10000, "Aux"},
    {pom2::RamBank::Aux, 0x8000, 0x4000, 0x18000, "Aux"},
    {pom2::RamBank::AuxLanguageCard1, 0, 0, 0x1C000, "Aux language card bank 1"},
    {pom2::RamBank::AuxLanguageCard2, 0, 0, 0x1D000, "Aux language card bank 2"},
    {pom2::RamBank::AuxLanguageCardHigh, 0, 0, 0x1E000, "Aux language card"},
};

/// The piece's bytes, or {nullptr, 0} when the machine lacks the bank.
pom2::RamRegion pieceRegion(const MapPiece& piece)
{
    const auto region = core->ramRegion(piece.bank);
    if (!region.data || piece.offset >= region.size) return {};
    const auto rest = region.size - piece.offset;
    return {region.data + piece.offset, piece.length ? std::min<std::size_t>(piece.length, rest) : rest};
}

std::uint8_t* memoryCell(std::uint32_t address)
{
    if (!core) return nullptr;
    for (const auto& piece : kMapPieces) {
        const auto region = pieceRegion(piece);
        if (region.data && address >= piece.start && address < piece.start + region.size)
            return region.data + (address - piece.start);
    }
    return nullptr;
}

void registerMemoryMap()
{
    static std::array<retro_memory_descriptor, std::size(kMapPieces)> descriptors;
    unsigned count = 0;
    for (const auto& piece : kMapPieces) {
        const auto region = pieceRegion(piece);
        if (!region.data) continue;
        retro_memory_descriptor descriptor{};
        descriptor.flags = RETRO_MEMDESC_SYSTEM_RAM;
        descriptor.ptr = region.data;
        descriptor.start = piece.start;
        descriptor.len = region.size;
        descriptor.addrspace = piece.space;
        descriptors[count++] = descriptor;
    }
    retro_memory_map map{descriptors.data(), count};
    environment(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &map);
}

void applyCheats()
{
    for (const auto& cheat : cheats) {
        if (!cheat) continue;
        for (const auto& write : *cheat) {
            auto* cell = memoryCell(write.address);
            if (cell && (!write.compare || *cell == *write.compare)) *cell = write.value;
        }
    }
}

// ---- Video and audio ------------------------------------------------------

void renderVideo()
{
    if (!video) return;
    const auto frame = core->renderFrame();
    const auto width = static_cast<unsigned>(std::min(frame.width, int(kMaxWidth)));
    const auto height = static_cast<unsigned>(std::min(frame.height, int(kHeight)));
    for (unsigned y = 0; y < height; ++y) {
        const auto* row = frame.pixels + std::size_t(y) * frame.width;
        auto* out = videoPixels.data() + std::size_t(y) * width;
        for (unsigned x = 0; x < width; ++x) {
            const auto rgba = row[x];
            // The SDK packs bytes as 0xAABBGGRR and libretro expects 0x00RRGGBB.
            out[x] = ((rgba & 0xff) << 16) | (rgba & 0xff00) | ((rgba >> 16) & 0xff);
        }
    }
    padKeyboard.draw(videoPixels.data(), width, height);
    video(videoPixels.data(), width, height, width * sizeof(videoPixels[0]));
}

unsigned audioFramesForTick(unsigned& remainder)
{
    // Distribute fractional samples over consecutive video frames.
    remainder += kSampleRate * machineTiming.cyclesPerFrame;
    const auto frames = remainder / machineTiming.cpuClockHz;
    remainder %= machineTiming.cpuClockHz;
    return frames;
}

void outputAudio(unsigned machineFrames)
{
    const auto frames = audioFramesForTick(frontendAudioRemainder);
    // The machine and frontend have different fractional phases after a burst.
    // The final emulated frame is at most one sample shorter or longer.
    if (frames > machineFrames) {
        audioFloat[2 * machineFrames] = audioFloat[2 * (machineFrames - 1)];
        audioFloat[2 * machineFrames + 1] = audioFloat[2 * (machineFrames - 1) + 1];
    }
    for (unsigned i = 0; i < 2 * frames; ++i)
        audioPcm[i] = static_cast<std::int16_t>(
            std::lround(std::clamp(audioFloat[i], -1.0f, 1.0f) * 32767.0f));

    if (audioBatch) {
        audioBatch(audioPcm.data(), frames);
    } else if (audioSample) {
        for (unsigned i = 0; i < 2 * frames; i += 2)
            audioSample(audioPcm[i], audioPcm[i + 1]);
    }
}

unsigned runFrame()
{
    // Charge any extra cycles at the end of a 6502 instruction to the next frame.
    const int budget = machineTiming.cyclesPerFrame - cycleOvershoot;
    cycleOvershoot = core->runVideo(budget) - budget;
    const auto frames = audioFramesForTick(machineAudioRemainder);
    core->pullAudio(audioFloat.data(), frames, kSampleRate);
    return frames;
}

// ---- Disks ------------------------------------------------------------------

std::string optionalRom(const DiskState& state, const char* name)
{
    if (!state.appleDiskFirmware) return {};
    const auto path = state.firmware / pom2::fsPath(name);
    std::error_code missing;
    return std::filesystem::exists(path, missing) ? pom2::libretro::sdkPath(path) : std::string{};
}

int freeSlot(const DiskState& state, std::initializer_list<int> preferred)
{
    for (int slot : preferred)
        if (!state.slotUsed[slot]) return slot;
    return 0;
}

bool attachController(pom2::Core& target, DiskState& state, MediaKind kind)
{
    const bool slotted = pom2::libretro::hasSlots(machine.kind);
    switch (kind) {
    case MediaKind::DiskII:
        if (state.controllerAttached) return true;
        // A //c's $C600 is its own ROM: only the sequencer is Apple's to give.
        if (!target.attachDiskII(slotted ? optionalRom(state, "disk2.rom") : std::string{},
                                 optionalRom(state, "diskii_p6.rom"))) break;
        // A 13-sector disk boots through Apple's 341-0009 when it is there,
        // else POM2's own (a //c's $C600 is its ROM: no 13-sector boot).
        if (slotted && !target.setDiskII13SectorRoms(optionalRom(state, "disk2_13.rom"),
                                                     optionalRom(state, "diskii_p6_13.rom"))) break;
        state.controllerAttached = true;
        state.slotUsed[6] = true;
        return true;
    case MediaKind::SmartPort:
        if (state.smartPortAttached) return true;
        if (machine.kind != pom2::libretro::MachineKind::IIcPlus) {
            const int slot = slotted ? freeSlot(state, {5, 7, 4, 2, 1}) : 5;
            if (!slot) {
                reportError("No free slot for the 3.5\" SmartPort controller.");
                return false;
            }
            if (!target.attachSmartPort(slot)) break;
            state.smartPortSlot = slot;
            state.slotUsed[slot] = true;
        }
        state.smartPortAttached = true;
        return true;
    case MediaKind::HardDisk: {
        if (state.hardDiskAttached) return true;
        const int slot = slotted ? freeSlot(state, {7, 5, 4, 2, 1}) : 7;
        if (!slot) {
            reportError("No free slot for the hard disk controller.");
            return false;
        }
        if (!target.attachHardDisk(slot)) break;
        state.hardDiskSlot = target.hardDiskSlot();
        if (slotted) state.slotUsed[slot] = true;
        state.hardDiskAttached = true;
        return true;
    }
    }
    reportError(target.lastError());
    return false;
}

bool insertMedia(pom2::Core& target, MediaKind kind, int drive, const std::string& path)
{
    switch (kind) {
    case MediaKind::DiskII:    return target.insertDisk(drive, path);
    case MediaKind::SmartPort: return target.insertSmartPortDisk(0, path);
    case MediaKind::HardDisk:  return target.insertHardDisk(0, path);
    }
    return false;
}

bool protectMedia(pom2::Core& target, MediaKind kind, int drive)
{
    switch (kind) {
    case MediaKind::DiskII:    return target.setDiskWriteProtected(drive, true);
    case MediaKind::SmartPort: return target.setSmartPortDiskWriteProtected(0, true);
    case MediaKind::HardDisk:  return target.setHardDiskWriteProtected(0, true);
    }
    return false;
}

bool mediaProtected(pom2::Core& target, MediaKind kind, int drive)
{
    switch (kind) {
    case MediaKind::DiskII:    return target.diskWriteProtected(drive);
    case MediaKind::SmartPort: return target.smartPortDiskWriteProtected(0);
    case MediaKind::HardDisk:  return target.hardDiskWriteProtected(0);
    }
    return true;
}

bool ejectMedia(pom2::Core& target, MediaKind kind, int drive)
{
    switch (kind) {
    case MediaKind::DiskII:    return target.ejectDisk(drive);
    case MediaKind::SmartPort: return target.ejectSmartPortDisk(0);
    case MediaKind::HardDisk:  return target.ejectHardDisk(0);
    }
    return false;
}

pom2::libretro::StorageNames storageNames(const DiskState& state, const pom2::libretro::DiskEntry& image)
{
    pom2::libretro::StorageNames names;
    names.title = state.title;
    // A playlist names its disks "folder/./NAME": compared normalised.
    const auto find = [&state](const std::filesystem::path& path) {
        const auto wanted = path.lexically_normal();
        for (const auto& entry : state.legacyPaths)
            if (entry.first.lexically_normal() == wanted) return entry.second;
        return std::filesystem::path();
    };
    names.legacyContent = find(state.content);
    names.legacyOriginal = find(image.path);
    const auto wanted = image.path.lexically_normal();
    for (const auto& entry : state.legacyTwins)
        if (entry.first.lexically_normal() == wanted) names.legacyOriginalAlt = entry.second;
    for (const auto& entry : state.previousForms)
        if (entry.first.lexically_normal() == wanted) names.previousOriginal = entry.second;
    return names;
}

bool mountDisk(pom2::Core& target, DiskState& state, const pom2::libretro::DiskEntry& image, int drive)
{
    const auto kind = image.kind();
    if (drive == 1 && kind != MediaKind::DiskII) {
        reportError("Drive 2 is a 5.25-inch Disk II drive: " + image.label + " goes in drive 1.");
        return false;
    }
    for (const auto& other : state.drives) {
        if (other.mounted && other.mounted->kind == kind && kind != MediaKind::DiskII) {
            reportError(image.label + ": the other drive already holds this kind of disk.");
            return false;
        }
    }
    pom2::libretro::DiskStorage storage{image.path};
    std::shared_ptr<pom2::libretro::DiskSaveLock> lease;
    bool storageFailed = false;
    // One disk in both drives: the drive that mounted it first saves it.
    // This one runs detached, and a state says so (stateWritable below), so
    // a restore cannot bind both drives to one working copy.
    const auto heldByOtherDrive = [&state, drive](const std::filesystem::path& path) {
        const auto& other = state.drives[1 - drive].mounted;
        return other && other->path == path;
    };
    if (!settings.writeProtectAll && state.saves.empty() && !noSaveFolderTold) {
        noSaveFolderTold = true;
        reportError("The frontend gives no save folder: disks can be written, and nothing is kept.");
    }
    if (!settings.writeProtectAll) {
        std::string error;
        storage = pom2::libretro::openDiskStorage(state.saves, state.content, image.path, error,
                                                  pom2::libretro::DiskStorageAccess::CreateIfMissing,
                                                  storageNames(state, image));
        if (!error.empty()) {
            storage = {image.path};
            storageFailed = true;
            // The player would otherwise lose every save of the session
            // without a word (a path too long, a folder that cannot be made).
            reportError(image.label + ": nothing will be saved this session, its save copy cannot be made (" +
                        error + ").");
        } else if (storage.privateCopy) {
            if (!heldByOtherDrive(storage.path)) lease = pom2::libretro::lockDiskStorage(storage.path);
            state.copies[{image.identity, pom2::utf8(image.path)}] = storage.path;
        }
        // Held by another instance (RetroArch's second run-ahead instance
        // always meets the first one's lock): a log line, not a message.
        if (storage.privateCopy && !lease && !heldByOtherDrive(storage.path) && logMessage)
            logMessage(RETRO_LOG_WARN, "POM2: Disk copy is held by another instance: nothing is saved from this one: %s\n",
                       pom2::utf8(storage.path).c_str());
    }
    if (!attachController(target, state, kind)) return false;

    const auto path = pom2::libretro::sdkPath(storage.path);
    if (path.empty()) {
        reportError("Windows cannot open " + pom2::utf8(storage.path) +
                    " by a narrow path: rename the file or its folder with characters of your system's language.");
        return false;
    }
    if (!insertMedia(target, kind, drive, path)) {
        reportError("Cannot insert disk " + pom2::utf8(image.path) + ": " + target.lastError());
        return false;
    }
    // Only a private copy with a write lease may reach a file. Without one,
    // a floppy whose original is writable is DETACHED, not protected: the
    // guest writes in memory, as after a state restore, so this machine runs
    // as its netplay peers do (a protected disk diverged at the first write,
    // bug hunt 2026-11-25). Protected stay: "write-protect every disk" and a
    // read-only original (the disk's own notch).
    const bool notched = !settings.writeProtectAll && !state.saves.empty() && !storageFailed && !storage.privateCopy;
    const bool detach = !lease && !settings.writeProtectAll && !notched;
    if (detach && !(kind == MediaKind::DiskII ? target.detachDisk(drive)
                    : kind == MediaKind::SmartPort ? target.detachSmartPortDisk(0) : target.detachHardDisk())) {
        const auto reason = target.lastError();
        ejectMedia(target, kind, drive);
        reportError("Cannot mount disk " + path + ": " + reason);
        return false;
    }
    if (!lease && !detach && !protectMedia(target, kind, drive)) {
        const auto reason = target.lastError();
        ejectMedia(target, kind, drive);
        reportError("Cannot write-protect disk " + path + ": " + reason);
        return false;
    }
    const bool protectedDisk = mediaProtected(target, kind, drive);
    if (protectedDisk) lease.reset();
    const bool savesHere = lease != nullptr && !protectedDisk;
    // A hard disk's save states carry the blocks it changed from the original.
    if (kind == MediaKind::HardDisk && !target.setHardDiskStateBase(pom2::libretro::sdkPath(image.path)) && logMessage)
        logMessage(RETRO_LOG_WARN, "POM2: no save states for this hard disk: %s\n", target.lastError().c_str());
    auto& slot = state.drives[drive];
    slot.mounted = MountedDisk{storage.path, kind, savesHere, std::move(lease),
                               !protectedDisk && !heldByOtherDrive(storage.path)};
    slot.framesSinceFlush = 0;
    slot.flushWarning = false;
    return true;
}

bool flushMountedDisk(pom2::Core& target, const DiskState& state, int drive)
{
    const auto& mounted = state.drives[drive].mounted;
    if (!mounted || !mounted->writable) return true;
    switch (mounted->kind) {
    case MediaKind::DiskII:    return target.flushDisk(drive);
    case MediaKind::SmartPort: return target.flushSmartPortDisk(0);
    case MediaKind::HardDisk:  return target.flushHardDisk(0);
    }
    return true;
}

bool flushAllDisks(pom2::Core& target, const DiskState& state)
{
    bool ok = true;
    for (int drive = 0; drive < 2; ++drive) ok = flushMountedDisk(target, state, drive) && ok;
    return ok;
}

bool ejectMountedDisk(pom2::Core& target, DiskState& state, int drive)
{
    auto& mounted = state.drives[drive].mounted;
    if (!mounted) return true;
    if (!flushMountedDisk(target, state, drive)) return false;
    const bool ejected = ejectMedia(target, mounted->kind, drive);
    if (ejected) mounted.reset();
    return ejected;
}

bool keepDiskEffects()
{
    if (!supportsExecutionPhase) return true;
    auto phase = RETRO_EXECUTION_PHASE_RETAINED;
    // A REPLAY frame is kept in place of the earlier run's (libretro.h):
    // only a SPECULATIVE one is thrown away (bug hunt 2026-11-25).
    return !environment(RETRO_ENVIRONMENT_GET_EXECUTION_PHASE, &phase)
        || phase != RETRO_EXECUTION_PHASE_SPECULATIVE;
}

void autosaveMountedDisk()
{
    // Counted on every frame whatever its phase: the count is in the state,
    // and two netplay peers must hold the same one after a rollback.
    const bool keep = keepDiskEffects();
    for (int drive = 0; drive < 2; ++drive) {
        auto& slot = disks.drives[drive];
        if (!slot.mounted || !slot.mounted->writable) continue;
        if (++slot.framesSinceFlush < settings.autosaveFrames || !keep) continue;
        // In the middle of a sector write the save waits, at the threshold,
        // for the first frame after it: a WOZ would take the sector half
        // written. The test reads emulated state, so netplay peers agree.
        if (slot.mounted->kind == MediaKind::DiskII && core->diskBeingWritten(drive)) {
            slot.framesSinceFlush = settings.autosaveFrames;
            continue;
        }
        slot.framesSinceFlush = 0;
        try {
            if (flushMountedDisk(*core, disks, drive)) {
                slot.flushWarning = false;
                continue;
            }
            if (!slot.flushWarning) reportError(core->lastError());
        } catch (const std::exception& error) {
            if (!slot.flushWarning) reportError(error.what());
        }
        slot.flushWarning = true;
    }
}

bool RETRO_CALLCONV setDiskEjected(bool ejected)
{
    auto& slot = controlled();
    if (slot.ejected == ejected) return true;
    if (!core) return false;
    try {
        if (ejected && !ejectMountedDisk(*core, disks, int(controlDrive))) {
            reportError(core->lastError());
            return false;
        }
        if (!ejected && slot.index && !mountDisk(*core, disks, disks.images[*slot.index], int(controlDrive)))
            return false;
        slot.ejected = ejected;
        if (ejected) showDiskRead(false);
        return true;
    } catch (const std::exception& error) {
        reportError(error.what());
        return false;
    }
}

bool RETRO_CALLCONV getDiskEjected() { return controlled().ejected; }
unsigned RETRO_CALLCONV getDiskCount() { return static_cast<unsigned>(disks.images.size()); }
unsigned RETRO_CALLCONV getDiskIndex() { return controlled().index.value_or(getDiskCount()); }

bool RETRO_CALLCONV setDiskIndex(unsigned index)
{
    auto& slot = controlled();
    if (!slot.ejected) return false;
    if (index >= getDiskCount()) {
        slot.index.reset();
    } else {
        if (disks.images[index].path.empty()) return false;
        slot.index = index;
    }
    return true;
}

void nextDisk()
{
    const unsigned count = getDiskCount();
    if (count < 2 || controlled().ejected || !keepDiskEffects()) return;
    const auto previous = getDiskIndex();
    const auto& other = disks.drives[1 - controlDrive];
    const auto usable = [&](unsigned i) {
        return !disks.images[i].path.empty() && !(other.mounted && other.index == i)
            && (controlDrive == 0 || disks.images[i].kind() == MediaKind::DiskII);
    };
    unsigned next = previous < count ? (previous + 1) % count : 0;
    while (next != previous && !usable(next)) {
        next = (next + 1) % count;
        if (next == 0 && previous >= count) return;
    }
    if (next == previous || !setDiskEjected(true)) return;
    if (!setDiskIndex(next) || !setDiskEjected(false)) {
        if (setDiskIndex(previous)) setDiskEjected(false);
        return;
    }
    const std::string label = (controlDrive ? "Drive 2: " : "") + disks.images[next].label;
    retro_message message{label.c_str(), 120};
    environment(RETRO_ENVIRONMENT_SET_MESSAGE, &message);
}

bool replaceDiskUnguarded(unsigned index, const retro_game_info* game);

// Called from RetroArch's C code: nothing may unwind into it. The libretro
// layer throws nothing for bad content; this catches what is left
// (allocation) on a native build.
bool RETRO_CALLCONV replaceDisk(unsigned index, const retro_game_info* game)
{
    try {
        return replaceDiskUnguarded(index, game);
    } catch (const std::exception& error) {
        reportError(error.what());
        return false;
    }
}

bool replaceDiskUnguarded(unsigned index, const retro_game_info* game)
{
    if (!controlled().ejected || index >= getDiskCount()) return false;
    // Never the disk the other drive is playing: its slot would name an image
    // it does not hold, and a state would bind that disk to the new image's
    // copy (bug hunt 2026-11-25).
    for (auto& slot : disks.drives)
        if (slot.index == index && slot.mounted) return false;   // in the other drive
    disks.copies.erase({disks.images[index].identity, pom2::utf8(disks.images[index].path)});
    if (!game) {
        disks.images.erase(disks.images.begin() + index);
        for (auto& slot : disks.drives) {
            if (slot.index == index) slot.index.reset();
            else if (slot.index && *slot.index > index) --*slot.index;
        }
        return true;
    }
    if (!game->path || !*game->path) return false;
    std::string error;
    const auto contentCache = (disks.saves.empty() ? disks.firmware : disks.saves / "pom2") / "content";
    const auto reachable = pom2::libretro::localizeContent(game->path, contentCache, error);
    if (reachable.empty()) {
        reportError(error);
        return false;
    }
    auto path = pom2::fsPath(reachable);
    if (pom2::libretro::isArchive(path)) {
        // An archive's first disk, from the same cache as content.
        const auto cache = (disks.saves.empty() ? disks.firmware : disks.saves / "pom2") / "archives";
        pom2::libretro::ArchiveNotes notes;
        path = pom2::libretro::unpackArchive(path, cache, error, &notes);
        for (auto& entry : notes.legacy) disks.legacyPaths[entry.first] = entry.second;
        for (auto& entry : notes.legacyTwin) disks.legacyTwins[entry.first] = entry.second;
        for (auto& entry : notes.previousForm) disks.previousForms[entry.first] = entry.second;
        if (error.empty() && !notes.notice.empty()) reportError(notes.notice);
        if (error.empty() && pom2::libretro::isProgramFile(path))
            error = pom2::utf8(path.filename()) + " is a program, not a disk";
        if (error.empty()) {
            auto list = pom2::libretro::loadDiskList(path, error);
            if (error.empty()) disks.images[index] = std::move(list.front());
        }
    } else {
        auto image = pom2::libretro::loadDiskImage(path, error);
        if (error.empty()) disks.images[index] = std::move(image);
    }
    if (!error.empty()) {
        reportError(error);
        return false;
    }
    return true;
}

bool RETRO_CALLCONV addDisk()
{
    if (!core) return false;
    try {
        disks.images.emplace_back();
        return true;
    } catch (const std::exception& error) {
        reportError(error.what());
        return false;
    }
}

bool RETRO_CALLCONV setInitialDisk(unsigned index, const char* path)
{
    initialDisk.reset();
    if (!path || !*path) return false;
    std::error_code error;
    auto absolute = std::filesystem::absolute(pom2::fsPath(path), error);
    if (error) {
        reportError(std::string("Cannot resolve ") + path + ": " + error.message());
        return false;
    }
    initialDisk = InitialDisk{index, std::move(absolute)};
    return true;
}

bool copyDiskField(const std::string& value, char* buffer, std::size_t length)
{
    if (!buffer || length <= value.size()) return false;
    std::memcpy(buffer, value.c_str(), value.size() + 1);
    return true;
}

bool RETRO_CALLCONV getDiskPath(unsigned index, char* buffer, std::size_t length)
{
    if (index >= getDiskCount() || disks.images[index].path.empty()) return false;
    try {
        return copyDiskField(pom2::utf8(disks.images[index].path), buffer, length);
    } catch (const std::exception&) {
        return false;
    }
}

bool RETRO_CALLCONV getDiskLabel(unsigned index, char* buffer, std::size_t length)
{
    return index < getDiskCount() && !disks.images[index].path.empty()
        && copyDiskField(disks.images[index].label, buffer, length);
}

void registerDiskControl()
{
    unsigned version = 0;
    if (environment(RETRO_ENVIRONMENT_GET_DISK_CONTROL_INTERFACE_VERSION, &version) && version >= 1) {
        retro_disk_control_ext_callback callbacks{
            setDiskEjected, getDiskEjected, getDiskIndex, setDiskIndex,
            getDiskCount, replaceDisk, addDisk, setInitialDisk, getDiskPath, getDiskLabel
        };
        if (environment(RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE, &callbacks)) return;
    }
    retro_disk_control_callback callbacks{
        setDiskEjected, getDiskEjected, getDiskIndex, setDiskIndex, getDiskCount, replaceDisk, addDisk
    };
    environment(RETRO_ENVIRONMENT_SET_DISK_CONTROL_INTERFACE, &callbacks);
}

// ---- Loading ----------------------------------------------------------------

// The expansion cards the options ask for. False only when the machine
// cannot be built at all; a card that does not fit is reported and skipped.
bool installCards(pom2::Core& target, DiskState& state, std::string& summary)
{
    const bool slotted = pom2::libretro::hasSlots(machine.kind);
    const auto rgb = option("pom2_rgb_card");
    if (rgb == "enabled" || (rgb == "auto" && machine.dix)) {
        const auto model = slotted ? pom2::RgbCardModel::LeChatMauveFeline
                                   : pom2::RgbCardModel::LeChatMauveIIcAdapter;
        if (target.attachRgbCard(7, model)) {
            if (slotted) state.slotUsed[7] = true;
            summary += " · Le Chat Mauve";
        } else {
            reportError("Le Chat Mauve RGB card: " + target.lastError());
        }
    }
    if (slotted && option("pom2_mouse") == "enabled") {
        const auto modelOption = option("pom2_mouse_model");
        std::error_code mcuProbe;
        const bool mcu = modelOption == "mcu"
            || (modelOption == "auto" && std::filesystem::exists(state.firmware / "mouse_341-0269.bin", mcuProbe));
        if (!target.attachMouse(4, mcu ? pom2::MouseModel::AppleMouse : pom2::MouseModel::AppleMouseAppleWin,
                                pom2::libretro::sdkPath(state.firmware))) {
            reportError("AppleMouse needs mouse_341-0270-c.bin in the pom2 firmware folder: " + target.lastError());
            return false;
        }
        state.slotUsed[4] = true;
        summary += " · AppleMouse slot 4";
    }
    const auto board = option("pom2_mockingboard");
    if (board != "disabled") {
        const auto model = board == "sound2"    ? pom2::MockingboardModel::SoundII
                         : board == "megaaudio" ? pom2::MockingboardModel::MegaAudio
                                                : pom2::MockingboardModel::AC;
        int slot = 4;
        const auto slotOption = option("pom2_mockingboard_slot");
        if (slotOption != "auto") slot = static_cast<int>(std::clamp(numberOption("pom2_mockingboard_slot", 4), 1L, 7L));
        else if (machine.dix || state.slotUsed[4]) slot = 2;
        if (slotted && state.slotUsed[slot]) {
            reportError("Sound card: slot " + std::to_string(slot) + " is taken; the card was left out.");
        } else if (board == "phasor") {
            if (target.attachPhasor(slot)) {
                state.slotUsed[slot] = true;
                summary += " · Phasor slot " + std::to_string(slot);
            } else {
                reportError("Phasor: " + target.lastError());
            }
        } else if (target.attachMockingboard(slot, model)) {
            if (slotted) state.slotUsed[slot] = true;
            summary += slotted ? " · Mockingboard slot " + std::to_string(slot) : " · Mockingboard 4c";
        } else {
            reportError("Mockingboard: " + target.lastError());
        }
    }
    if (option("pom2_midi") == "passport" && slotted) {
        const int slot = freeSlot(state, {2, 1, 3, 5, 7, 4});
        if (!slot) {
            reportError("MIDI card: no free slot; the card was left out.");
        } else if (target.attachPassportMidi(slot)) {
            state.slotUsed[slot] = true;
            summary += " · Passport MIDI slot " + std::to_string(slot);
        } else {
            reportError("MIDI card: " + target.lastError());
        }
    }
    const auto accel = option("pom2_accelerator");
    const bool plus = machine.kind == pom2::libretro::MachineKind::IIcPlus;
    const auto model = accel == "zip" || (accel == "auto" && plus) ? pom2::Accelerator::ZipChip
                     : accel == "fastchip" ? pom2::Accelerator::FastChip : pom2::Accelerator::None;
    if (model != pom2::Accelerator::None) {
        if (target.setAccelerator(model))
            summary += model == pom2::Accelerator::FastChip ? " · FASTChip" : plus ? " · 4 MHz" : " · Zip Chip";
        else
            reportError("Accelerator: " + target.lastError());
    }
    const auto clock = option("pom2_clock");
    if (clock != "disabled") {
        if (target.attachNoSlotClock(clock == "host" ? -1 : static_cast<std::int64_t>(std::time(nullptr))))
            summary += " · No-Slot Clock";
        else
            reportError("No-Slot Clock: " + target.lastError());
    }
    if (option("pom2_drive_sounds") == "enabled") {
        const auto samples = state.firmware / "floppy_samples";
        if (target.attachDriveSounds(pom2::libretro::sdkPath(samples))) summary += " · drive sounds";
        else reportError("Disk drive sounds need MAME's samples in " + pom2::utf8(samples));
    }
    return true;
}

bool bootMedia(pom2::Core& target, const MountedDisk& mounted)
{
    switch (mounted.kind) {
    case MediaKind::DiskII:
        // A real power-on: the ROM's reset routine, then its slot scan finds
        // the Disk II. Jumping straight to $C600 (bootDisk) skips the reset's
        // set-up, and DIGIDREAM and the fastloader WOZ stay black after it.
        // The 1977 ][ has no autostart ROM: its owner typed 6 Ctrl-P.
        if (machine.kind == pom2::libretro::MachineKind::II) return target.bootDisk();
        target.coldBoot();
        return true;
    case MediaKind::SmartPort:
        // A //e lets its ROM scan the slots and enter the SmartPort boot ROM,
        // as the DIX master expects; a //c boots its 3.5" port from $C500.
        if (!pom2::libretro::hasSlots(machine.kind) && target.bootSlot(5)) return true;
        target.coldBoot();
        return true;
    case MediaKind::HardDisk:
        // A //c's hard disk hangs off its 3.5" port, which $C500 boots.
        if (target.bootSlot(pom2::libretro::hasSlots(machine.kind) ? disks.hardDiskSlot : 5)) return true;
        target.coldBoot();
        return true;
    }
    return false;
}

bool loadGame(const retro_game_info* game, const std::optional<InitialDisk>& requestedDisk)
{
    const char* systemDirectory = nullptr;
    if (!environment || !environment(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &systemDirectory)
            || !systemDirectory || !*systemDirectory) {
        reportError("Set the frontend system directory and place apple2e.rom and "
                    "apple2e_char.rom in its pom2 subfolder.");
        return false;
    }
    auto pixelFormat = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &pixelFormat)) {
        reportError("The frontend must support XRGB8888 video.");
        return false;
    }

    DiskState state;
    std::optional<pom2::libretro::ProgramImage> program;
    std::optional<pom2::libretro::TapePlan> tape;
    state.firmware = pom2::fsPath(systemDirectory) / "pom2";
    // The SSI 263's chip model, when its parameter ROM is with the firmware:
    // only the desktop app installed it, and a Mockingboard here always spoke
    // with the recordings (bug hunt 2026-12-20). SHA-256-gated, as there.
    if (!pom2::Ssi263::nativeAvailable())
        (void)pom2::Ssi263::refreshVoice(pom2::utf8(state.firmware / "ssi263a.bin"), "auto");
    state.appleDiskFirmware = option("pom2_disk2_firmware") != "pom2";
    state.slotUsed[3] = true;   // the //e's 80 columns are internal; keep the slot clear
    const char* saveDirectory = nullptr;
    if (environment(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &saveDirectory) && saveDirectory && *saveDirectory)
        state.saves = pom2::fsPath(saveDirectory);
    {
        // Absolute once: the paths made from it are compared with content's.
        std::error_code relative;
        const auto absolute = std::filesystem::absolute(state.saves, relative);
        if (!relative && !state.saves.empty()) state.saves = absolute;
    }
    // A disk the unload cannot save goes to a rescue copy beside its image,
    // or here when that folder cannot take it; the log callback says where
    // (MediaRescue.h). No next launch shows a notice: the log is the notice.
    pom2::setMediaRescueFallbackDir(pom2::utf8(
        (state.saves.empty() ? state.firmware : state.saves / "pom2") / "unsaved-media"));
    if (game) {
        if (!game->path || !*game->path) {
            reportError("A filesystem path is required for a disk image or M3U playlist.");
            return false;
        }
        // A path only the frontend's VFS opens (Android's saf://) becomes a
        // local copy first (content_vfs.hpp).
        std::string vfsError;
        const auto contentCache = (state.saves.empty() ? state.firmware : state.saves / "pom2") / "content";
        const auto reachable = pom2::libretro::localizeContent(game->path, contentCache, vfsError);
        if (reachable.empty()) {
            reportError(vfsError);
            return false;
        }
        std::error_code absolute;
        state.content = std::filesystem::absolute(pom2::fsPath(reachable), absolute);
        std::string error;
        if (absolute) error = "Cannot resolve " + reachable + ": " + absolute.message();
        // An archive unpacks beside the private disk copies, so its disks
        // keep them from one session to the next.
        if (error.empty() && pom2::libretro::isArchive(state.content)) {
            const auto cache = (state.saves.empty() ? state.firmware : state.saves / "pom2") / "archives";
            // "Karateka (1984).zip" names the game, not the disk inside it;
            // "Game.dsk.gz" is Game.
            state.title = state.content;
            {
                // Only when what is left still ends in a medium's extension:
                // "Dr. Who.gz" is Dr. Who, "Karateka v1.1.gz" Karateka v1.1.
                const auto folded = [](std::string text) {
                    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    return text;
                };
                static const char* const kMedia[] = {".dsk", ".do", ".po", ".nib", ".woz", ".d13", ".2mg", ".2img",
                    ".hdv", ".bin", ".bas", ".wav", ".aci", ".shk", ".sdk", ".bxy", ".dc", ".dc42", ".image"};
                const auto inner = folded(pom2::utf8(state.title.stem().extension()));
                if (folded(pom2::utf8(state.title.extension())) == ".gz" &&
                    std::any_of(std::begin(kMedia), std::end(kMedia), [&inner](const char* e) { return inner == e; }))
                    state.title = state.title.stem();
            }
            pom2::libretro::ArchiveNotes notes;
            state.content = pom2::libretro::unpackArchive(state.content, cache, error, &notes);
            state.legacyPaths = std::move(notes.legacy);
            state.legacyTwins = std::move(notes.legacyTwin);
            state.previousForms = std::move(notes.previousForm);
            if (error.empty() && !notes.notice.empty()) reportError(notes.notice);
        }
        // Nothing here throws on bad content (a zip with no disk, a broken
        // M3U): RetroArch's web build cannot catch, and a throw would end the
        // page instead of showing this message (bug hunt 2026-11-25).
        if (error.empty()) {
            if (pom2::libretro::isProgramFile(state.content))
                program = pom2::libretro::loadProgram(state.content, error);
            else if (pom2::libretro::isTapeFile(state.content))
                tape = pom2::libretro::planTape(state.content, error);
            else
                state.images = pom2::libretro::loadDiskList(state.content, error);
        }
        if (!error.empty()) {
            reportError(error);
            return false;
        }
    }

    // The game's pad profile, by the disk's own title, then its file names.
    {
        std::vector<std::string> names;
        if (!state.images.empty()) {
            const auto title = pom2::libretro::wozMetaTitle(state.images.front().path);
            if (!title.empty()) names.push_back(title + ".x");
            names.push_back(pom2::utf8(state.images.front().path));
        }
        if (!state.content.empty()) names.push_back(pom2::utf8(state.content));
        if (!state.title.empty()) names.push_back(pom2::utf8(state.title));
        padProfile = pom2::libretro::findPadProfile(names);
    }

    pom2::libretro::MachineRequest request;
    request.machine = option("pom2_machine");
    request.standard = option("pom2_video_standard");
    request.cpu = option("pom2_cpu");
    request.dix = option("pom2_dix_preset");
    request.firmware = state.firmware;
    if (!state.images.empty()) {
        request.firstDisk = state.images.front().path;
        request.firstDiskIs35 = state.images.front().smartPort();
    }
    if (tape) {
        request.prefer = tape->prefer;
        request.needsCassette = true;
    }
    std::string error;
    if (!pom2::libretro::chooseMachine(request, machine, error)) {
        reportError(error);
        return false;
    }

    auto target = std::make_unique<pom2::Core>(machine.config);
    // The core never saves a tape: the guest's $C020 edges are heard, never
    // captured. Any access to $C020-$C02F on a ][ / ][+ / //e started a
    // capture, and one in progress made save states, rewind, run-ahead and
    // netplay stop for the rest of the session (bug hunt 2026-12-09).
    target->setCassetteCaptureEnabled(false);
    // RamWorks III: before the ROM, as the card is in the slot at power-on.
    const auto ramworks = option("pom2_ramworks");
    const int banks = ramworks == "256k" ? 4 : ramworks == "512k" ? 8 : ramworks == "1m" ? 16
                    : ramworks == "3m" ? 48 : ramworks == "8m" ? 128 : 1;
    const bool ramWorksFits = banks > 1 && pom2::libretro::hasSlots(machine.kind)
        && machine.kind != pom2::libretro::MachineKind::IIPlus && machine.kind != pom2::libretro::MachineKind::II;
    if (ramWorksFits && !target->setRamWorksBanks(banks)) reportError("RamWorks: " + target->lastError());
    if (!target->loadRom(pom2::libretro::sdkPath(machine.rom), machine.lowerBank)) {
        reportError("Cannot load the " + machine.name + " firmware at " + pom2::utf8(machine.rom) + ": "
                    + target->lastError());
        return false;
    }
    if (!target->loadCharacterRom(pom2::libretro::sdkPath(machine.characterRom))) {
        reportError("Cannot load the character ROM at " + pom2::utf8(machine.characterRom) + ": "
                    + target->lastError());
        return false;
    }
    std::string summary = machine.name;
    if (ramWorksFits) summary += " · RamWorks " + std::string(ramworks);
    if (!installCards(*target, state, summary)) return false;
    if (machine.kind == pom2::libretro::MachineKind::IIcPlus) state.slotUsed[6] = true;
    target->setAudioSampleRate(kSampleRate);
    machineTiming = machine.config.timing == pom2::VideoTiming::PAL ? POM2_TIMING_PAL : POM2_TIMING_NTSC;
    applyRuntimeOptions();   // the write-protect setting is needed before the first mount

    state.drives[1].ejected = true;   // drive 2 starts empty
    std::string tapeNote;
    if (game && !program && !tape) {
        unsigned first = 0;
        std::error_code pathError;
        if (requestedDisk && requestedDisk->index < state.images.size()
                && std::filesystem::equivalent(state.images[requestedDisk->index].path,
                                                requestedDisk->path, pathError))
            first = requestedDisk->index;
        state.drives[0].index = first;
        disks = std::move(state);   // the controllers read the machine's choice
        if (!mountDisk(*target, disks, disks.images[first], 0)) return false;
        // Drive 2 takes the next 5.25-inch disk of the playlist, when asked.
        if (option("pom2_drive2") == "next" && disks.drives[0].mounted->kind == MediaKind::DiskII) {
            for (unsigned step = 1; step < disks.images.size(); ++step) {
                const unsigned i = (first + step) % disks.images.size();
                if (disks.images[i].kind() != MediaKind::DiskII) continue;
                disks.drives[1].index = i;
                if (!mountDisk(*target, disks, disks.images[i], 1)) return false;
                disks.drives[1].ejected = false;
                break;
            }
        }
        if (!bootMedia(*target, *disks.drives[0].mounted)) {
            reportError("Cannot boot disk " + std::string(game->path) + ": " + target->lastError());
            return false;
        }
    } else {
        disks = std::move(state);
        target->coldBoot();
        if (!pom2::libretro::hasSlots(machine.kind)) {
            // A //c's drive is built in and its ROM boots it at power-on,
            // waiting for a disk that never comes. Its owner presses
            // Ctrl-Reset after the ROM has marked the machine powered up,
            // which lands in BASIC: do the same.
            if (!attachController(*target, disks, MediaKind::DiskII)) return false;
            target->coldBoot();
            target->runVideo(static_cast<int>(machineTiming.cpuClockHz * 2));
            target->softReset();
        }
        if (program) {
            // At the BASIC prompt: the program in RAM, as LOAD or BLOAD would
            // leave it, then typed in to start it.
            target->runVideo(static_cast<int>(machineTiming.cpuClockHz * 2));
            if (!target->writeRam(pom2::RamBank::Main, program->address, program->bytes.data(),
                                  program->bytes.size())) {
                reportError("Cannot load the program: " + target->lastError());
                return false;
            }
            if (program->applesoft) {
                // TXTTAB, then VARTAB, ARYTAB, STREND and PRGEND at the end.
                const auto end = static_cast<std::uint16_t>(program->address + program->bytes.size());
                const std::uint8_t lo = end & 0xff, hi = end >> 8;
                const std::uint8_t start[2] = {0x01, 0x08};
                const std::uint8_t pointers[6] = {lo, hi, lo, hi, lo, hi};
                const std::uint8_t prgend[2] = {lo, hi};
                target->writeRam(pom2::RamBank::Main, 0x67, start, 2);
                target->writeRam(pom2::RamBank::Main, 0x69, pointers, 6);
                target->writeRam(pom2::RamBank::Main, 0xAF, prgend, 2);
            }
            target->pasteText(program->command);
        }
        if (tape) {
            // At the power-on prompt: the tape in the deck, the command that
            // loads and starts it typed, PLAY pressed. The deck starts when
            // the ROM's READ first polls $C060.
            target->runVideo(static_cast<int>(machineTiming.cpuClockHz * 2));
            if (!target->loadCassette(pom2::libretro::sdkPath(disks.content))) {   // `state` moved into `disks` above
                reportError("Cannot load the tape: " + target->lastError());
                return false;
            }
            const auto command = pom2::libretro::tapeCommand(*tape, machine.kind, tapeNote);
            // pasteText drops control keys (a clipboard paste); a leading one
            // (the ]['s Ctrl-B) is typed first, and the paste queues behind it.
            std::size_t typed = 0;
            while (typed < command.size() && command[typed] != '\r'
                   && static_cast<unsigned char>(command[typed]) < 0x20)
                target->queueKey(static_cast<std::uint8_t>(command[typed++]));
            if (typed < command.size()) target->pasteText(command.substr(typed));
            target->playCassette();
        }
    }

    // The ABI buffer may never grow after a content load. A state carries
    // both drives' media: reserve the two largest images of the playlist,
    // and at least a standard SmartPort disk even when starting BASIC.
    constexpr std::size_t minimumDiskBudget = 1u << 20;
    constexpr std::size_t maxEmbeddedDisk = 16u << 20;
    const bool pal = machine.config.timing == pom2::VideoTiming::PAL;
    // Every RamWorks bank rides in the state: 80 KiB each (aux + its LC).
    const std::size_t ramWorksBytes =
        static_cast<std::size_t>(std::max(0, target->ramWorksBanks() - 1)) * 80u * 1024u;
    const std::size_t machineBudget = (pal ? (1536u << 10) : (1u << 20)) + ramWorksBytes;
    std::vector<std::size_t> sizes;
    for (const auto& image : disks.images) {
        std::error_code sizeError;
        const auto size = std::filesystem::file_size(image.path, sizeError);
        if (!sizeError && size <= maxEmbeddedDisk && image.kind() != MediaKind::HardDisk)
            sizes.push_back(static_cast<std::size_t>(size));
    }
    std::sort(sizes.rbegin(), sizes.rend());
    // A hard disk's state is the blocks it changed: room for 8 MiB of them.
    const bool hardDisk = std::any_of(disks.images.begin(), disks.images.end(),
        [](const auto& image) { return image.kind() == MediaKind::HardDisk; });
    const std::size_t diskBudget = std::max(minimumDiskBudget, sizes.empty() ? 0 : sizes[0])
                                 + (sizes.size() > 1 ? sizes[1] : 0) + (hardDisk ? (8u << 20) : 0);
    stateCapacity = machineBudget + diskBudget;
    core = std::move(target);
    applyRuntimeOptions();
    registerMemoryMap();
    retro_keyboard_callback keyboard{keyboardEvent};
    environment(RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK, &keyboard);
    installDescriptors();
    if (padProfile) summary += " · pad profile: " + padProfile->title;
    stateSupported = core->supportsState();
    if (!stateSupported) summary += " · no save states";
    if (!tapeNote.empty()) summary += " · " + tapeNote;
    notify(summary);
    return true;
}

// ---- Save states --------------------------------------------------------------

constexpr std::uint8_t kRetroStateMagic[] = {'P', '2', 'L', 'R', 5};
// Magic, then: length, playlist, 2 x (backing identity, index, frames since
// flush, flags), overshoot, two audio remainders, input flags, pad keyboard,
// held keys, repeat, then (version 5) the pad profile, the port-1 key table
// the held keys index, the mouse's two fractions; checksum.
constexpr std::size_t kRetroStateHeader =
    sizeof(kRetroStateMagic) + 4 + 8 + 2 * (8 + 4 + 4 + 1) + 4 * 3 + 1 + 2 + 2 + 2 + 2 + 2 + 1 + 4 + 4 + 8;
// Version 4 (libretro v1.2.3): the same without the version-5 fields.
constexpr std::uint8_t kRetroStateVersion4 = 4;
constexpr std::size_t kRetroStateHeader4 = kRetroStateHeader - (2 + 1 + 4 + 4);

// Which table `keyPadHeld`'s bits index: they mean different keys under the
// joystick's profile and under each keyboard type of port 1.
std::uint8_t keyTableId()
{
    if (profileActive()) return 4;
    const unsigned device = portDevice[0];
    return device == kPadArrows ? 1 : device == kPadIjkm ? 2 : device == kPadWasd ? 3 : 0;
}

// Every key a pad table can hold, released: what a state held under
// another table cannot be told apart from (deterministic on both peers).
void releaseEveryPadKey()
{
    if (!core) return;
    const std::uint16_t tokens[] = {RETROK_UP, RETROK_DOWN, RETROK_LEFT, RETROK_RIGHT,
                                    RETROK_i, RETROK_m, RETROK_j, RETROK_k,
                                    RETROK_w, RETROK_s, RETROK_a, RETROK_d, RETROK_SPACE, RETROK_RETURN,
                                    RETROK_ESCAPE};   // a profile's default Select
    for (auto token : tokens) releasePadKey(token);
    for (const auto& profile : pom2::libretro::padProfiles())
        for (const auto& button : profile.buttons)
            if (button.action == pom2::libretro::PadAction::Key) releasePadKey(button.token);
    keyPadHeld = 0;
    repeatKey = 0;
    repeatFrames = 0;
}
constexpr unsigned kNoDisk = UINT32_MAX;

std::uint64_t pathIdentity(const std::filesystem::path& path, std::uint64_t hash = 0xcbf29ce484222325ull)
{
    const auto text = pom2::utf8(path);
    return pom2::hashMediaBytes(reinterpret_cast<const std::uint8_t*>(text.c_str()),
                                text.size() + 1, hash);
}

// A state names its disks by what they hold (DiskEntry::identity), so it
// loads on another machine with the same content where the paths differ: a
// netplay client is sent the host's state and must take it. States written
// before 2026-11-24 named them by path; those still load where they were made.
std::uint64_t playlistIdentity()
{
    std::uint64_t hash = 0x504f4d324e455431ull;   // "POM2NET1"
    for (const auto& image : disks.images)
        hash = pom2::hashMediaBytes(reinterpret_cast<const std::uint8_t*>(&image.identity),
                                    sizeof(image.identity), hash);
    return hash;
}

std::uint64_t legacyPlaylistIdentity()
{
    auto hash = pathIdentity(disks.content);
    for (const auto& image : disks.images) hash = pathIdentity(image.path, hash);
    return hash;
}

bool saveRetroState(void* data, std::size_t size)
{
    if (!core || !data || size < stateCapacity) return false;
    const auto warnOnce = [](const std::string& message) {
        if (!stateCapacityWarning) {
            stateCapacityWarning = true;
            reportError(message);
        }
    };
    if (!core->saveState(stateScratch)) {
        warnOnce("Save state unavailable: " + core->lastError());
        return false;
    }
    if (stateScratch.size() > stateCapacity - kRetroStateHeader) {
        warnOnce("Save state exceeds this session's fixed buffer. Load the large disk as content "
                 "or include it in the playlist from startup to reserve more space.");
        return false;
    }
    using namespace pom2::byteio;
    std::vector<std::uint8_t> header(std::begin(kRetroStateMagic), std::end(kRetroStateMagic));
    putU32(header, static_cast<std::uint32_t>(stateScratch.size()));
    putU64(header, playlistIdentity());
    for (const auto& slot : disks.drives) {
        const bool writable = slot.mounted && slot.mounted->stateWritable;
        // A private copy is named by the original it copies, which both
        // netplay peers have, and not by where this machine keeps it.
        putU64(header, writable && slot.index ? disks.images[*slot.index].identity : 0);
        putU32(header, slot.index.value_or(kNoDisk));
        // Always 0: when this machine last saved is its own business (the
        // interval is a core option netplay does not sync). The field stays
        // for the format.
        putU32(header, 0);
        putU8(header, (slot.ejected ? 1 : 0) | (slot.mounted ? 2 : 0) | (writable ? 4 : 0));
    }
    putU32(header, static_cast<std::uint32_t>(cycleOvershoot));
    putU32(header, machineAudioRemainder);
    putU32(header, frontendAudioRemainder);
    putU8(header, (openApple ? 1 : 0) | (solidApple ? 2 : 0) | (startHeld ? 4 : 0) |
                  (selectHeld ? 8 : 0) | (driveLedOn ? 16 : 0));
    putU8(header, padKeyboard.column);
    putU8(header, padKeyboard.row | (padKeyboard.open ? 16 : 0) | (padKeyboard.shifted ? 32 : 0));
    putU16(header, padKeyboard.held);
    putU16(header, keyPadHeld);
    putU8(header, repeatKey);
    putU8(header, repeatFrames);
    // The pad profile in play: a netplay client takes the host's with its
    // state, so a .dsk named differently on the two machines still maps the
    // same buttons to the same keys (bug hunt 2026-11-25). 0 = none.
    const auto& profiles = pom2::libretro::padProfiles();
    putU16(header, padProfile && padProfileEnabled
                       ? static_cast<std::uint16_t>(padProfile - profiles.data() + 1) : 0);
    putU8(header, keyTableId());
    // The mouse's fraction between frames (a speed off 100 %): run-ahead
    // replays the same frames, and lost it on every restore.
    putU32(header, static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(mouseRemainderX * 65536.0f))));
    putU32(header, static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(mouseRemainderY * 65536.0f))));
    const auto headerHash = pom2::hashMediaBytes(header.data(), header.size());
    putU64(header, pom2::hashMediaBytes(stateScratch.data(), stateScratch.size(), headerHash));
    auto* bytes = static_cast<std::uint8_t*>(data);
    std::memcpy(bytes, header.data(), header.size());
    std::memcpy(bytes + header.size(), stateScratch.data(), stateScratch.size());
    const auto used = header.size() + stateScratch.size();
    std::memset(bytes + used, 0, stateCapacity - used);
    return true;
}

bool restoreRetroState(const void* data, std::size_t size)
{
    if (!core || !data || size < kRetroStateHeader4 ||
        std::memcmp(data, kRetroStateMagic, sizeof(kRetroStateMagic) - 1)) return false;
    const auto version = static_cast<const std::uint8_t*>(data)[sizeof(kRetroStateMagic) - 1];
    if (version != kRetroStateMagic[sizeof(kRetroStateMagic) - 1] && version != kRetroStateVersion4) return false;
    // Every header byte inside the buffer before any is read.
    if (size < (version == kRetroStateVersion4 ? kRetroStateHeader4 : kRetroStateHeader)) return false;
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    pom2::byteio::Reader reader(bytes, size);
    reader.pos = sizeof(kRetroStateMagic);
    const auto length = reader.u32();
    const auto playlist = reader.u64();
    bool legacy = playlist != playlistIdentity();
    // A v1.2.3 state of a multi-disk archive: v1.2.3 listed the disks in byte
    // order of their unpacked paths, today's list is in natural order
    // ("Disk 2" before "Disk 10"). The same disks in that older order are
    // the same playlist: its indices are mapped onto today's.
    std::vector<unsigned> olderOrder;   // v1.2.3's position -> today's index
    if (legacy && !disks.title.empty() && disks.images.size() > 1) {
        std::vector<unsigned> order(disks.images.size());
        std::iota(order.begin(), order.end(), 0u);
        const auto was = [](const pom2::libretro::DiskEntry& image) {
            const auto wanted = image.path.lexically_normal();
            for (const auto& entry : disks.legacyPaths)
                if (entry.first.lexically_normal() == wanted) return entry.second;
            return wanted;
        };
        std::sort(order.begin(), order.end(),
                  [&](unsigned a, unsigned b) { return was(disks.images[a]) < was(disks.images[b]); });
        std::uint64_t hash = 0x504f4d324e455431ull;   // as playlistIdentity
        for (const unsigned index : order)
            hash = pom2::hashMediaBytes(reinterpret_cast<const std::uint8_t*>(&disks.images[index].identity),
                                        sizeof(disks.images[index].identity), hash);
        if (hash == playlist) {
            olderOrder = std::move(order);
            legacy = false;
        }
    }
    if (legacy && playlist != legacyPlaylistIdentity()) return false;
    struct SavedDrive {
        std::uint64_t backing;
        std::uint32_t index, framesSinceFlush;
        bool ejected, mounted, writable;
    };
    std::array<SavedDrive, 2> saved{};
    for (auto& drive : saved) {
        drive.backing = reader.u64();
        drive.index = reader.u32();
        drive.framesSinceFlush = reader.u32();
        const auto flags = reader.u8();
        drive.ejected = (flags & 1) != 0;
        drive.mounted = (flags & 2) != 0;
        drive.writable = (flags & 4) != 0;
        if (flags > 7) return false;
        if (!olderOrder.empty() && drive.index != kNoDisk) {
            if (drive.index >= olderOrder.size()) return false;
            drive.index = olderOrder[drive.index];
        }
    }
    const auto overshoot = reader.u32();
    const auto machineRemainder = reader.u32(), frontendRemainder = reader.u32();
    const auto flags = reader.u8(), column = reader.u8(), rowFlags = reader.u8();
    const auto held = reader.u16();
    const auto keysHeld = reader.u16();
    const auto keyRepeated = reader.u8(), repeatCount = reader.u8();
    const bool carriesProfile = version != kRetroStateVersion4;
    const unsigned profileId = carriesProfile ? reader.u16() : 0u;
    const unsigned keyTable = carriesProfile ? reader.u8() : 0u;
    const auto mouseX = carriesProfile ? static_cast<std::int32_t>(reader.u32()) : 0;
    const auto mouseY = carriesProfile ? static_cast<std::int32_t>(reader.u32()) : 0;
    const auto headerHash = pom2::hashMediaBytes(bytes, reader.pos);
    const auto checksum = reader.u64();
    if (stateCapacity < reader.pos || length > stateCapacity - reader.pos || !reader.has(length) ||
        checksum != pom2::hashMediaBytes(bytes + reader.pos, length, headerHash) ||
        overshoot > 256 || machineRemainder >= static_cast<unsigned>(machineTiming.cpuClockHz) ||
        frontendRemainder >= static_cast<unsigned>(machineTiming.cpuClockHz) || flags > 31 ||
        column >= 12 || (rowFlags & 15) >= 4 || (rowFlags & 192) || keysHeld >= (1u << 14) ||
        profileId > pom2::libretro::padProfiles().size() || keyTable > 4 ||
        mouseX < -65536 || mouseX > 65536 || mouseY < -65536 || mouseY > 65536) return false;

    std::array<std::optional<MountedDisk>, 2> restored;
    std::array<std::string, 2> backing;
    for (int drive = 0; drive < 2; ++drive) {
        const auto& s = saved[drive];
        if ((s.index != kNoDisk && s.index >= disks.images.size()) || (s.mounted && s.index == kNoDisk) ||
            (s.mounted && s.ejected) || (s.writable && !s.mounted) || bool(s.backing) != s.writable)
            return false;
        if (!s.mounted) continue;
        const auto& image = disks.images[s.index];
        if (drive == 1 && image.kind() != MediaKind::DiskII) return false;
        std::filesystem::path path = image.path;
        std::shared_ptr<pom2::libretro::DiskSaveLock> lease;
        bool writable = s.writable && !settings.writeProtectAll;
        if (s.writable && !legacy && s.backing != image.identity) return false;
        if (writable) {
            // The copy this image resolved to before, else resolve it now. A
            // copy the state needs and this player never made (a netplay
            // join after the host changed disks) is made from the original:
            // the state's disk replaces it at the next flush.
            const auto cached = disks.copies.find({image.identity, pom2::utf8(image.path)});
            if (cached != disks.copies.end() && !legacy) {
                path = cached->second;
            } else {
                std::string error;
                const auto storage = pom2::libretro::openDiskStorage(disks.saves, disks.content, image.path, error,
                    legacy ? pom2::libretro::DiskStorageAccess::ExistingOnly
                           : pom2::libretro::DiskStorageAccess::CreateIfMissing,
                    storageNames(disks, image));
                // A save folder that cannot be used here refuses only a
                // state of the older format; today's comes back detached.
                if (legacy && (!error.empty() || !storage.privateCopy)) return false;
                // A state of the older format names its copy by path: the
                // name of that time (hashes, before 2026-11-25) or today's.
                if (legacy && s.backing != pathIdentity(storage.path) &&
                    s.backing != pathIdentity(pom2::libretro::legacyStoragePath(disks.saves, disks.content, image.path,
                                                                                storageNames(disks, image))))
                    return false;
                // No copy can be made here (no save folder, the original
                // write-protected): the disk comes back detached, as the
                // option "write-protect every disk" brings it, instead of the
                // state being refused — a netplay join included.
                if (!error.empty() || !storage.privateCopy) writable = false;
                path = !error.empty() ? image.path : storage.path;
                if (!legacy && storage.privateCopy) disks.copies[{image.identity, pom2::utf8(image.path)}] = path;
            }
        }
        // One working copy, one writer: drive 2 holding drive 1's disk comes
        // back detached, as mountDisk leaves it (drive 1 holds its lock). A
        // state written before 2026-12-22 still marks such a drive 2
        // writable, and was handed drive 1's lease here: both drives then
        // saved into one file.
        if (writable && drive == 1 && restored[0] && restored[0]->writable && restored[0]->path == path) {
            writable = false;
            path = image.path;
        }
        if (writable) {
            for (const auto& live : disks.drives)
                if (live.mounted && live.mounted->path == path && live.mounted->lease) lease = live.mounted->lease;
            if (!lease) lease = pom2::libretro::lockDiskStorage(path);
            // Held elsewhere (RetroArch's second run-ahead instance, another
            // RetroArch on the same saves): restore the disk detached rather
            // than refuse the state; it simply does not save from here.
            if (!lease) {
                writable = false;
                path = image.path;
            }
        }
        if (writable) {
            backing[drive] = pom2::libretro::sdkPath(path);
            if (backing[drive].empty()) return false;
        }
        restored[drive] = MountedDisk{std::move(path), image.kind(), writable, std::move(lease), s.writable};
    }
    pom2::Core::StateBackings backings;
    // A hard disk is restored in place, block by block, so it takes no backing.
    if (restored[0] && restored[0]->kind == MediaKind::SmartPort) backings.smartPort = backing[0];
    else if (!restored[0] || restored[0]->kind == MediaKind::DiskII) backings.disk[0] = backing[0];
    backings.disk[1] = backing[1];
    // A state rolls back its own disks. Writes to a disk it does not hold
    // are independent and would otherwise vanish when the controller is restored.
    const auto preserveOutgoingDisks = [&] {
        for (int drive = 0; drive < 2; ++drive) {
            const auto& live = disks.drives[drive].mounted;
            if (!live || !live->writable) continue;
            bool kept = false;
            for (const auto& next : restored)
                kept |= next && next->writable && next->path == live->path;
            if (!kept && !(keepDiskEffects() && flushMountedDisk(*core, disks, drive))) return false;
        }
        return true;
    };
    if (!core->loadState(bytes + reader.pos, length, backings, preserveOutgoingDisks)) {
        // RetroArch says only that the state failed: the log says why.
        if (logMessage)
            logMessage(RETRO_LOG_WARN, "POM2: save state refused: %s\n", core->lastError().c_str());
        return false;
    }

    for (int drive = 0; drive < 2; ++drive) {
        auto& slot = disks.drives[drive];
        slot.index = saved[drive].index == kNoDisk ? std::nullopt : std::optional<unsigned>(saved[drive].index);
        slot.ejected = saved[drive].ejected;
        slot.mounted = std::move(restored[drive]);
        // The live count is kept (see saveRetroState); a state of before
        // carries one, which is taken.
        if (saved[drive].framesSinceFlush != 0) slot.framesSinceFlush = saved[drive].framesSinceFlush;
        slot.flushWarning = false;
    }
    cycleOvershoot = static_cast<int>(overshoot);
    machineAudioRemainder = machineRemainder;
    frontendAudioRemainder = frontendRemainder;
    openApple = (flags & 1) != 0;
    solidApple = (flags & 2) != 0;
    startHeld = (flags & 4) != 0;
    selectHeld = (flags & 8) != 0;
    padKeyboard = {held, column, static_cast<std::uint8_t>(rowFlags & 15),
                   (rowFlags & 16) != 0, (rowFlags & 32) != 0};
    keyPadHeld = keysHeld;
    repeatKey = keyRepeated;
    if (carriesProfile) {
        // The profile the state was played with (the host's, for a netplay
        // client): the same buttons type the same keys on both machines.
        const auto* profile = profileId ? &pom2::libretro::padProfiles()[profileId - 1u] : nullptr;
        const auto* active = padProfile && padProfileEnabled ? padProfile : nullptr;
        if (profile != active) {
            if (profile) {
                padProfile = profile;
                padProfileEnabled = true;
            } else {
                padProfileEnabled = false;   // the state played without one
            }
            installDescriptors();
        }
        mouseRemainderX = static_cast<float>(mouseX) / 65536.0f;
        mouseRemainderY = static_cast<float>(mouseY) / 65536.0f;
    }
    repeatFrames = repeatCount;
    // Held keys saved under another port-1 table (WASD then arrows, a
    // profile then a keyboard type): their bits mean other keys here.
    if (carriesProfile ? keyTable != keyTableId() : keyPadHeld >= (1u << 6) && !profileActive())
        releaseEveryPadKey();
    // The host keyboard sends edges only: a key released while a state the
    // PLAYER loaded was held in it (a load, a rewind step) would stay down in
    // the machine forever. Such a key is released; nothing else is touched —
    // no key is pressed, the pad's keys stay as the state has them — so a
    // restore of the machine's own state changes nothing in it (save, load,
    // save gives the same bytes). Never for run-ahead or netplay restores:
    // they must leave both peers identical, and they replay inputs that are
    // already consistent with their states (bug hunt 2026-11-25, pass 3).
    int restoreContext = RETRO_SAVESTATE_CONTEXT_NORMAL;
    const bool playerLoad = !environment(RETRO_ENVIRONMENT_GET_SAVESTATE_CONTEXT, &restoreContext) ||
                            restoreContext == RETRO_SAVESTATE_CONTEXT_NORMAL;
    if (playerLoad && !keyboardPolled()) {
        std::bitset<512> padTokens;
        padTokens.reset();
        {
            // The keys the pad holds NOW: the bindings in force (a profile's
            // defaults included: Start is Return, Select Escape) whose bit is set.
            std::array<KeyBinding, 14> bindings{};
            unsigned count = 0;
            if (profileActive()) {
                unsigned directions = 0;
                count = profileBindings(bindings, directions);
            } else if (portDevice[0] == kPadArrows || portDevice[0] == kPadIjkm || portDevice[0] == kPadWasd) {
                const auto pad = keyPadBindings(portDevice[0]);
                std::copy(pad.begin(), pad.end(), bindings.begin());
                count = static_cast<unsigned>(pad.size());
            }
            for (unsigned i = 0; i < count; ++i)
                if ((keyPadHeld & (1u << i)) && bindings[i].token < padTokens.size()) padTokens[bindings[i].token] = true;
        }
        for (std::size_t key = 0; key < hostKeysHeld.size(); ++key) {
            const auto token = static_cast<std::uint16_t>(key);
            if (!hostKeysHeld[key] && !padTokens[key] && core->keyHeld(token)) core->setKeyHeld(token, false);
        }
        openApple = openApple && hostOpenApple && settings.altAppleKeys;
        solidApple = solidApple && hostSolidApple && settings.altAppleKeys;
    }
    showDiskRead((flags & 16) != 0);
    midiCycleKnown = false;   // the next byte starts a new time line
    // A state the player loaded (or a rewind step) moves the drives; the
    // run-ahead's own restores replay a timeline the sounds already played.
    int context = RETRO_SAVESTATE_CONTEXT_NORMAL;
    if (!environment(RETRO_ENVIRONMENT_GET_SAVESTATE_CONTEXT, &context) ||
        context == RETRO_SAVESTATE_CONTEXT_NORMAL)
        core->resyncDriveSounds();
    return true;
}

} // namespace

void retro_set_environment(retro_environment_t callback)
{
    environment = callback;
    if (!environment) return;
    bool noContent = true;
    environment(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noContent);
    pom2::libretro::registerCoreOptions(environment);
    pom2::libretro::initContentVfs(environment);
    environment(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO, const_cast<retro_controller_info*>(controllerInfo));
    bool achievements = true;
    environment(RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS, &achievements);
}

void retro_set_video_refresh(retro_video_refresh_t callback) { video = callback; }
void retro_set_audio_sample(retro_audio_sample_t callback) { audioSample = callback; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t callback) { audioBatch = callback; }
void retro_set_input_poll(retro_input_poll_t callback) { pollInput = callback; }
void retro_set_input_state(retro_input_state_t callback) { inputState = callback; }

static void forwardLog(void*, pom2::LogLevel level, const char* tag, const char* message)
{
    if (!logMessage) return;
    static constexpr retro_log_level kLevels[] = {RETRO_LOG_DEBUG, RETRO_LOG_INFO, RETRO_LOG_WARN, RETRO_LOG_ERROR};
    logMessage(kLevels[static_cast<int>(level)], "POM2 %s: %s\n", tag, message);
}

void retro_init()
{
    supportsPadMask = environment && environment(RETRO_ENVIRONMENT_GET_INPUT_BITMASKS, nullptr);
    supportsExecutionPhase = environment && environment(RETRO_ENVIRONMENT_GET_EXECUTION_PHASE, nullptr);
    if (environment)
        environment(RETRO_ENVIRONMENT_GET_LED_INTERFACE, &driveLed);
    midiOutAvailable = environment && environment(RETRO_ENVIRONMENT_GET_MIDI_INTERFACE, &midiOut);
    canDupe = false;
    if (environment) environment(RETRO_ENVIRONMENT_GET_CAN_DUPE, &canDupe);
    retro_log_callback callback{};
    if (environment && environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &callback))
        logMessage = callback.log;
    if (logMessage) pom2::log().setSink(forwardLog, nullptr);
    if (environment) registerDiskControl();
    portDevice = {RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_NONE, RETRO_DEVICE_NONE};
}

void retro_deinit()
{
    retro_unload_game();
    supportsExecutionPhase = false;
    driveLed = {};
    pom2::log().setSink(nullptr, nullptr);
    logMessage = nullptr;
}

unsigned retro_api_version() { return RETRO_API_VERSION; }

void retro_get_system_info(retro_system_info* info)
{
    static const std::string version = pom2::Core::sdkInfo().version;
    *info = {"POM2", version.c_str(), "dsk|do|po|nib|woz|d13|2mg|2img|hdv|m3u|zip|7z|gz|bin|bas|shk|sdk|bxy|sea|dc|dc42|image|a2r|app|wav|aci", true, true};
}

void retro_get_system_av_info(retro_system_av_info* info)
{
    *info = {{kWidth, kHeight, kMaxWidth, kHeight, 4.0f / 3.0f},
             {double(machineTiming.cpuClockHz) / machineTiming.cyclesPerFrame, kSampleRate}};
}

void retro_set_controller_port_device(unsigned port, unsigned device)
{
    if (port >= portDevice.size()) return;
    // Older frontends name the analog stick's device for the joystick.
    if ((device & RETRO_DEVICE_MASK) == RETRO_DEVICE_ANALOG) device = RETRO_DEVICE_JOYPAD;
    if (portDevice[port] == device) return;
    if (port == 0) releaseKeyPad();
    // The keyboard changes hands (polled device <-> typed characters): the
    // keys the other mode held are released.
    if (port == kKeyboardPort && core) {
        core->releaseHeldKeys();
        hostKeysHeld.reset();
        hostOpenApple = hostSolidApple = false;
        openApple = solidApple = false;
        keyPadHeld = 0;   // its keys were released with the rest
        repeatKey = 0;
        repeatFrames = 0;
    }
    if (port == 1 && core) {
        core->setPaddle(2, 128);
        core->setPaddle(3, 128);
        core->setPaddleButton(2, false);
    }
    portDevice[port] = device;
    // A profile applies only to the joystick: the controls menu follows.
    if (port == 0 && core) installDescriptors();
}

void retro_reset()
{
    if (core) {
        clearInput();
        core->softReset();
    }
}

void retro_run()
{
    if (pollInput) pollInput();
    if (!core) return;
    bool optionsUpdated = false;
    if (environment(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &optionsUpdated) && optionsUpdated)
        applyRuntimeOptions();
    sendPendingAudioLatency();
    applyInput();
    applyCheats();
    if (core->driveSoundsAttached()) {
        // Run-ahead runs frames whose audio it discards: their head steps
        // and motor starts are heard on the frame it presents instead.
        int enabled = 3;
        const bool known = environment(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &enabled);
        core->setDriveSoundEventsEnabled(!known || (enabled & RETRO_AV_ENABLE_AUDIO) != 0);
    }
    auto frames = runFrame();
    // "Recently" in stock bus cycles (Core::diskReadRecently): one frame.
    const auto frameBusCycles = static_cast<std::uint64_t>(machineTiming.cyclesPerFrame);
    const bool readDuringFrame = core->diskReadRecently(frameBusCycles);
    showDiskRead(readDuringFrame);
    // Keep advancing the audio mixer for the frames skipped by the frontend.
    // Present the final frame's sound and picture at the normal output rate.
    bool keepLoading = settings.fastDiskLoading && readDuringFrame;
    for (unsigned i = 1; keepLoading && i < kMaxDiskLoadFrames; ++i) {
        frames = runFrame();
        keepLoading = core->diskReadRecently(frameBusCycles);
    }
    if (skipThisFrame()) video(nullptr, 0, 0, 0);
    else renderVideo();
    outputAudio(frames);
    int avEnable = 3;
    const bool avKnown = environment(RETRO_ENVIRONMENT_GET_AUDIO_VIDEO_ENABLE, &avEnable);
    sendMidi(!avKnown || (avEnable & RETRO_AV_ENABLE_AUDIO) != 0);
    autosaveMountedDisk();
    // The mounted images' lock files, kept seen for a session that runs for
    // days (MediaFileLock.h): at most once an hour, no lock held here.
    (void)pom2::refreshMountedMediaFiles();
}

bool retro_load_game(const retro_game_info* game)
{
    auto requestedDisk = std::exchange(initialDisk, std::nullopt);
    retro_unload_game();
    try {
        if (loadGame(game, requestedDisk)) return true;
    } catch (const std::exception& error) {
        reportError(error.what());
    }
    disks = {};
    return false;
}

void retro_unload_game()
{
    showDiskRead(false);
    try {
        if (core && !flushAllDisks(*core, disks)) reportError(core->lastError());
    } catch (const std::exception& error) {
        reportError(error.what());
    }
    core.reset();
    machine = {};
    machineTiming = POM2_TIMING_NTSC;
    disks = {};
    cheats.clear();   // libretro.h promises no retro_cheat_reset between two games
    initialDisk.reset();
    clearInput();
    cycleOvershoot = 0;
    machineAudioRemainder = 0;
    frontendAudioRemainder = 0;
    stateCapacity = 0;
    stateSupported = false;
    midiCycleKnown = false;
    stateCapacityWarning = false;
    padProfile = nullptr;
    padProfileOption = -1;   // the next game reads the option afresh
    configureFrameskip(Frameskip::Off);
    audioLatencyPending = false;   // nothing is sent from here (libretro.h: only within retro_run)
    rgbWarning = false;
}

unsigned retro_get_region() { return machineTiming.standard == VideoStandard::PAL ? RETRO_REGION_PAL : RETRO_REGION_NTSC; }
bool retro_load_game_special(unsigned, const retro_game_info*, std::size_t) { return false; }
std::size_t retro_serialize_size() { return core && stateSupported ? stateCapacity : 0; }
bool retro_serialize(void* data, std::size_t size)
{
    try { return saveRetroState(data, size); }
    catch (const std::exception&) { return false; }
}
bool retro_unserialize(const void* data, std::size_t size)
{
    try { return restoreRetroState(data, size); }
    catch (const std::exception&) { return false; }
}

void retro_cheat_reset()
{
    cheats.clear();
}

void retro_cheat_set(unsigned index, bool enabled, const char* code)
{
    if (index >= 4096) return;
    if (cheats.size() <= index) cheats.resize(index + 1);
    cheats[index].reset();
    if (!enabled || !code) return;
    cheats[index] = pom2::libretro::parseCheat(code);
    if (!cheats[index] && logMessage)
        logMessage(RETRO_LOG_WARN, "POM2: cheat %u is not ADDR:VV, ADDR?CC:VV or AAAAAAVV: %s\n", index, code);
}

void* retro_get_memory_data(unsigned id)
{
    if (!core || (id & RETRO_MEMORY_MASK) != RETRO_MEMORY_SYSTEM_RAM) return nullptr;
    return core->ramRegion(pom2::RamBank::Main).data;
}

std::size_t retro_get_memory_size(unsigned id)
{
    if (!core || (id & RETRO_MEMORY_MASK) != RETRO_MEMORY_SYSTEM_RAM) return 0;
    return core->ramRegion(pom2::RamBank::Main).size;
}
