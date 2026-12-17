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

// AyKeysEditor — see the header. The window is one instrument, drawn with
// the primitives of AySynthPanel.h. Top to bottom:
//   1. the panel, sections packed into rows that wrap with the width:
//      TUNE (the display: title, position, seek bar, format, chip clock),
//      PLAYER (Load, Play/Pause, Stop, Loop), CHIP (8910 | 8913), TARGET
//      CLOCK (Mockingboard | Atari ST | Spectrum | As written - greyed
//      until a tune is loaded), KEYS VOICE (channel, tone, noise, envelope),
//      NOISE / LEVEL / ENVELOPE (three knobs and the shape), KEYBOARD
//      (octave, layout, panic), CHANNEL MONITOR (each chip decoded, LED
//      level bars), REGISTERS (each chip raw), INFORMATION (the clock the
//      tune was written for and where that came from, the rescale in
//      effect, the loader's notes, the status line)
//   2. the piano, the full width, kept at the bottom of the window: the
//      panel scrolls above it when the window is too short

#include "aykeys/AyKeysEditor.h"

#include "aykeys/AySynthPanel.h"
#include "aykeys/AyTuneLoader.h"
#include "aykeys/Pt3Player.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <utility>
#include <vector>

namespace aykeys {

namespace {

/// A tune file larger than this is not an AY tune (the largest YM5 of a long
/// demo is a few MB uncompressed).
constexpr std::size_t kMaxFileBytes = 32u * 1024u * 1024u;

/// Channel colours: A red, B green, C blue — the tune's second chip in a
/// lighter shade, the keyboard in amber.
ImU32 channelColour(int chip, int ch)
{
    static const ImU32 kTune[2][3] = {
        { IM_COL32(230, 80, 80, 255), IM_COL32(80, 200, 100, 255), IM_COL32(90, 140, 240, 255) },
        { IM_COL32(245, 160, 160, 255), IM_COL32(160, 230, 170, 255), IM_COL32(170, 200, 250, 255) },
    };
    if (chip >= 2) return IM_COL32(245, 190, 60, 255);
    return kTune[chip][ch];
}

/// The envelope shape as a drawing ([B] GI AY-3-8910 data sheet, envelope
/// shape table: shapes 0-3 = 9, 4-7 = 15).
const char* shapeName(int s)
{
    static const char* kNames[16] = {
        "\\___", "\\___", "\\___", "\\___", "/___", "/___", "/___", "/___",
        "\\\\\\\\", "\\___", "\\/\\/", "\\^^^", "////", "/^^^", "/\\/\\", "/___",
    };
    return kNames[s & 0x0F];
}

const char* noteName(int note, char* buf, std::size_t n)
{
    static const char* kNames[12] = { "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-" };
    if (note < 0 || note >= kNoteCount) { std::snprintf(buf, n, "---"); return buf; }
    std::snprintf(buf, n, "%s%d", kNames[note % 12], note / 12);
    return buf;
}

std::string baseName(const std::string& path)
{
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string clockText(double hz)
{
    char b[32];
    std::snprintf(b, sizeof b, "%.4f MHz", hz / 1e6);
    return b;
}

std::string timeText(double seconds)
{
    if (seconds < 0) seconds = 0;
    const int m = static_cast<int>(seconds) / 60;
    char b[32];
    std::snprintf(b, sizeof b, "%d:%04.1f", m, seconds - m * 60);
    return b;
}

namespace pn = panel;
using panel::em;

/// Space between two controls of a section, and between two sections.
float controlGap() { return em(0.35f); }
float sectionGap() { return em(0.35f); }

/// Where a row of buttons starts in a section's rectangle, so that it sits
/// in the middle: a button keeps room for a two-line caption, and a row
/// whose captions have one line moves up by half of the unused one.
float buttonRowY(ImVec2 origin, ImVec2 inner, int captionLines)
{
    return origin.y + (inner.y - pn::ledButtonHeight()) * 0.5f -
           (captionLines < 2 ? em(pn::kSilkScale) * 0.5f : 0.0f);
}

/// The width `n` buttons with these captions take side by side.
float buttonsWidth(const char* const* captions, int n)
{
    float w = controlGap() * static_cast<float>(n - 1);
    for (int i = 0; i < n; ++i) w += pn::ledButtonWidth(captions[i]);
    return w;
}

// The captions, as silk-screened ('\n' = a second line). The play button's
// column is as wide as its longer caption, so it does not move.
const char* const kPlayerCaptions[4]  = { "LOAD", "PAUSE", "STOP", "LOOP" };
const char* const kVoicingCaptions[2] = { "8910", "8913" };
const char* const kChannelCaptions[3] = { "A", "B", "C" };
const char* const kGateCaptions[3]    = { "TONE", "NOISE", "ENV" };

/// The channel monitor's columns, em. One group per channel (a level bar
/// that takes what is left, E, note, period, T N), then noise, then envelope.
constexpr float kMonLabel = 3.3f, kMonChanFixed = 7.9f, kMonBarMin = 2.6f, kMonNoise = 2.4f, kMonEnv = 5.3f,
                kMonGroupGap = 0.8f, kMonPad = 0.4f;
enum : unsigned { kMonA = 1, kMonB = 2, kMonC = 4, kMonNoiseBit = 8, kMonEnvBit = 16, kMonAll = 31 };

float monitorWidth(unsigned mask)
{
    float w = kMonLabel + kMonPad * 2.0f;
    int groups = 0;
    for (int ch = 0; ch < 3; ++ch)
        if (mask & (1u << ch)) { w += kMonChanFixed + kMonBarMin; ++groups; }
    if (mask & kMonNoiseBit) { w += kMonNoise; ++groups; }
    if (mask & kMonEnvBit) { w += kMonEnv; ++groups; }
    return em(w + kMonGroupGap * static_cast<float>(groups - 1));
}

/// Height of the registers display for `rows` chips.
float registersBody(int rows) { return em(0.25f + 0.8f + 1.0f * static_cast<float>(rows) + 0.25f); }

/// The piano's geometry for a given width: as many octaves as fit at a
/// playable key width, all eight when the panel is wide.
struct PianoGeometry {
    int   octaves;
    float whiteW, whiteH;
};

PianoGeometry pianoGeometry(float width)
{
    PianoGeometry g;
    g.octaves = std::clamp(static_cast<int>(width / (7.0f * em(1.1f))), 2, 8);
    g.whiteW = std::max(4.0f, std::floor(width / static_cast<float>(g.octaves * 7)));
    g.whiteH = std::clamp(g.whiteW * 4.2f, em(4.5f), em(8.0f));
    return g;
}

/// The targets, in ChipTarget order (the buttons' order).
const char* const kTargetLabels[kChipTargetCount] = { "Mockingboard", "Atari ST", "Spectrum", "As written" };
/// The same, as silk-screened on the panel.
const char* const kTargetCaptions[kChipTargetCount] = { "MOCKING\nBOARD", "ATARI\nST", "ZX\nSPECTRUM", "AS\nWRITTEN" };

/// What a tune written for `fromHz` becomes on a chip at `toHz`.
std::string rescaleText(double fromHz, double toHz)
{
    if (fromHz == toHz) return "its own clock: the registers play exactly as written";
    char b[96];
    std::snprintf(b, sizeof b, "tone, noise and envelope periods x%.4f, rounded", toHz / fromHz);
    return b;
}

}  // namespace

AyKeysEditor::AyKeysEditor(IAyKeysHost* host)
    : host_(host), engine_(host->engine())
{
    keyRegs_[7] = 0xFF;                       // every gate shut, as the engine starts
    engine_.setLoop(loop_);
    applyClock();
}

double AyKeysEditor::chipClock() const
{
    const AyTimeline* t = engine_.tune();
    return targetClockHz(target_, host_->mockingboardClockHz(), t ? t->clockHz : 0.0);
}

// The chips' clock is the target the user chose, the host's machine for the
// Mockingboard (a profile switch moves it between NTSC and PAL), the tune's
// own for "As written" (a new tune moves it). The tune is always rescaled
// from its own clock to the chips' — the engine reads the tune's clock at
// every write — and a tune on its own clock passes through byte for byte.
void AyKeysEditor::applyClock()
{
    const double clock = chipClock();
    if (clock == appliedClock_) return;
    appliedClock_ = clock;
    engine_.setClock(clock, true);
    if (heldNote_ >= 0) sendKeyRegisters(false);   // same note, new period
}

void AyKeysEditor::render()
{
    // Voice the chips as the cards are voiced (Ay3_8910.h's process-wide
    // choice) the first time the window shows — not at construction, which
    // runs before the host has read its settings. The window's own switch
    // takes over from there.
    if (!voicingSynced_) {
        voicingSynced_ = true;
        voicing8913_ = pom2::ay::voicing() == pom2::ay::Voicing::Ay8913;
        engine_.setVoicing(voicing8913_ ? pom2::ay::Voicing::Ay8913 : pom2::ay::Voicing::Ay8910);
    }
    rendered_ = true;
    engine_.collectGarbage();
    applyClock();
    edit_ = InstrumentEdit{};

    // The instrument's body over the whole window: the panel face between
    // two wooden cheeks. It does not scroll; what is on it does.
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 clip0 = dl->GetClipRectMin(), clip1 = dl->GetClipRectMax();
    const float cheek = avail.x >= em(30.0f) ? em(1.0f) : em(0.5f), margin = em(0.45f);
    pn::chassis(dl, clip0, clip1, std::max(0.0f, at.x - clip0.x) + cheek,
                std::max(0.0f, clip1.x - (at.x + avail.x)) + cheek);
    const float innerX = std::floor(at.x + cheek + margin);
    const float innerW = std::max(em(8.0f), std::floor(avail.x - (cheek + margin) * 2.0f));

    // The keyboard keeps the bottom of the window, the panel scrolls above
    // it when the window is too short for all its sections.
    // What a tall window has left once the sections are all in view goes to
    // the keys first, up to a real key's proportions, then to INFORMATION.
    const PianoGeometry piano = pianoGeometry(innerW);
    const float felt = em(0.3f), below = em(0.5f), gap = em(0.35f);
    float whiteH = piano.whiteH;
    if (panelNeed_ > 0.0f) {
        const float spare = avail.y - gap - felt - below - panelNeed_ - whiteH;
        const float tallest = std::max(whiteH, std::min(piano.whiteW * 6.0f, em(12.0f)));
        if (spare > 0.0f) whiteH = std::floor(std::min(tallest, whiteH + spare));
    }
    const float panelH = std::max(em(9.0f), std::floor(avail.y - gap - felt - whiteH - below));
    ImGui::SetCursorScreenPos(ImVec2(innerX, at.y));
    if (ImGui::BeginChild("panel", ImVec2(innerW, panelH), ImGuiChildFlags_NavFlattened,
                          ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_HorizontalScrollbar))
        renderPanel();
    ImGui::EndChild();
    ImGui::SetCursorScreenPos(ImVec2(innerX, at.y + panelH + gap + felt));
    renderKeyboard(innerW, whiteH);

    // A held note follows the controls live; only a new shape (or switching
    // the envelope on) restarts the envelope, as a real R13 store would.
    if (edit_.changed && heldNote_ >= 0) {
        if (inst_.channel != keyChannel_) {
            keyRegs_[8 + keyChannel_] = 0;
            engine_.keyWrite(static_cast<uint8_t>(8 + keyChannel_), 0);
        }
        sendKeyRegisters(edit_.shape || (edit_.envToggled && inst_.envelope));
    }
    renderLoadPrompt();
}

// ── the panel: sections packed into rows ───────────────────────────────

namespace {

enum class Section { Display, Player, Chip, Clock, Voice, Sound, Keyboard, Monitor, Registers, Info };

struct Slot {
    Section     section;
    const char* title;
    float       width;      // what its controls need, the section's padding included
    float       body;       // height of its controls
    bool        flex;       // takes the row's spare width
    ImU32       rule;
    unsigned    arg;
};

}  // namespace

void AyKeysEditor::renderPanel()
{
    const float width = ImGui::GetContentRegionAvail().x;
    pn::brandStrip("AY KEYBOARD", "THREE-VOICE PROGRAMMABLE SOUND GENERATOR", width);

    const AyTimeline* t = engine_.tune();
    const int rows = (t ? std::clamp(t->chips, 1, 2) : 0) + 1;           // chips shown: the tune's, the keys'
    const float pad = pn::sectionPadX() * 2.0f;
    const float buttons = pn::ledButtonHeight(), knobs = pn::knobHeight();
    const float monitorBody = em(0.2f + 0.85f + 1.05f * static_cast<float>(rows) + 0.25f);
    const float registers = registersBody(rows);
    const float clockWidth = buttonsWidth(kTargetCaptions, kChipTargetCount);
    const float voiceWidth = buttonsWidth(kChannelCaptions, 3) + em(0.6f) + buttonsWidth(kGateCaptions, 3);
    const float soundWidth = pn::knobWidth() * 3.0f + em(3.6f) + controlGap() * 3.0f;
    const float keyboardWidth = em(1.5f * 3.0f) + em(0.3f) + pn::ledButtonWidth("AZERTY") +
                                pn::ledButtonWidth("PANIC") + controlGap() * 2.0f;

    Slot slots[13];
    int n = 0;
    const auto add = [&](Section s, const char* title, float w, float body, bool flex = false,
                         ImU32 rule = pn::kAccent, unsigned arg = 0) {
        slots[n++] = Slot{ s, title, w + pad, body, flex, rule, arg };
    };
    add(Section::Display, "TUNE", em(17.0f), em(4.45f), true);
    add(Section::Player, "PLAYER", buttonsWidth(kPlayerCaptions, 4), buttons);
    add(Section::Chip, "CHIP", buttonsWidth(kVoicingCaptions, 2), buttons);
    add(Section::Clock, "TARGET CLOCK", clockWidth, buttons);
    add(Section::Voice, "KEYS VOICE", voiceWidth, buttons);
    add(Section::Sound, "NOISE / LEVEL / ENVELOPE", soundWidth, knobs);
    add(Section::Keyboard, "KEYBOARD", keyboardWidth, buttons);
    // One wide monitor when it fits, else a section per channel.
    if (monitorWidth(kMonAll) + pad <= width) {
        add(Section::Monitor, "CHANNEL MONITOR", monitorWidth(kMonAll), monitorBody, true, pn::kAccent, kMonAll);
    } else {
        add(Section::Monitor, "CHANNEL A", monitorWidth(kMonA), monitorBody, true, channelColour(0, 0), kMonA);
        add(Section::Monitor, "CHANNEL B", monitorWidth(kMonB), monitorBody, true, channelColour(0, 1), kMonB);
        add(Section::Monitor, "CHANNEL C", monitorWidth(kMonC), monitorBody, true, channelColour(0, 2), kMonC);
        add(Section::Monitor, "NOISE / ENVELOPE", monitorWidth(kMonNoiseBit | kMonEnvBit), monitorBody, true,
            pn::kAccent, kMonNoiseBit | kMonEnvBit);
    }
    add(Section::Registers, "REGISTERS", em(kMonLabel + 14.0f * 1.5f + 0.8f), registers);
    add(Section::Info, "INFORMATION", em(14.0f), std::max(registers, em(3.3f)), true);

    // Rows: every section that fits goes on the row; a row's spare width
    // goes to its flexible sections (to all, when it has none), and it has
    // one height.
    const float gap = sectionGap();
    int rowEnd[IM_ARRAYSIZE(slots)];
    float rowBody[IM_ARRAYSIZE(slots)];
    int rowCount = 0;
    float total = 0.0f;
    for (int i = 0; i < n;) {
        int j = i;
        float used = slots[i].width, body = slots[i].body;
        while (j + 1 < n && used + gap + slots[j + 1].width <= width) {
            ++j;
            used += gap + slots[j].width;
            body = std::max(body, slots[j].body);
        }
        rowEnd[rowCount] = j;
        rowBody[rowCount++] = body;
        total += std::ceil(body + pn::sectionChromeHeight()) + (i ? gap : 0.0f);
        i = j + 1;
    }
    // What the window has left under the last row goes to it: it ends with
    // INFORMATION, whose text then needs no scrolling. (The keys took their
    // share first: render() sizes them from `panelNeed_`.)
    panelNeed_ = ImGui::GetCursorPosY() + total + 2.0f;
    const float left = ImGui::GetContentRegionAvail().y - total - 2.0f;
    if (left > 0.0f) rowBody[rowCount - 1] += left;

    ImVec2 at = ImGui::GetCursorScreenPos();
    for (int row = 0, i = 0; row < rowCount; ++row) {
        const int j = rowEnd[row];
        float used = gap * static_cast<float>(j - i);
        int flexible = 0;
        for (int k = i; k <= j; ++k) {
            used += slots[k].width;
            flexible += slots[k].flex ? 1 : 0;
        }
        const float spare = std::max(0.0f, width - used);
        const float height = std::ceil(rowBody[row] + pn::sectionChromeHeight());
        float x = at.x;
        for (int k = i; k <= j; ++k) {
            const Slot& slot = slots[k];
            float w = slot.width;
            if (flexible) w += slot.flex ? spare / static_cast<float>(flexible) : 0.0f;
            else          w += spare / static_cast<float>(j - i + 1);
            w = std::floor(w);
            ImGui::SetCursorScreenPos(ImVec2(std::floor(x), at.y));
            ImVec2 origin, inner;
            if (pn::beginSection(slot.title, slot.title, ImVec2(w, height), slot.rule, &origin, &inner)) {
                switch (slot.section) {
                case Section::Display:   sectionDisplay(origin, inner); break;
                case Section::Player:    sectionPlayer(origin, inner); break;
                case Section::Chip:      sectionChip(origin, inner); break;
                case Section::Clock:     sectionClock(origin, inner); break;
                case Section::Voice:     sectionVoice(origin, inner); break;
                case Section::Sound:     sectionSound(origin, inner); break;
                case Section::Keyboard:  sectionKeyboard(origin, inner); break;
                case Section::Monitor:   sectionMonitor(origin, inner, slot.arg); break;
                case Section::Registers: sectionRegisters(origin, inner); break;
                case Section::Info:      sectionInfo(origin, inner); break;
                }
            }
            pn::endSection();
            x += w + gap;
        }
        at.y += height + (row + 1 < rowCount ? gap : 0.0f);
        i = j + 1;
    }
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y - 1.0f));
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
}

// ── the tune: display, transport, chip, clock ──────────────────────────

void AyKeysEditor::sectionDisplay(ImVec2 o, ImVec2 s)
{
    const AyTimeline* t = engine_.tune();
    const AyKeysEngine::Status st = engine_.status();
    const bool current = t && st.gen == engine_.tuneGen();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    pn::displayFrame(dl, o, ImVec2(o.x + s.x, o.y + s.y));
    const ImVec2 a(o.x + em(0.45f), o.y + em(0.22f));
    const float w = s.x - em(0.9f);
    dl->PushClipRect(a, ImVec2(a.x + w, o.y + s.y - em(0.1f)), true);

    // Line 1: the title (its author; the whole line as a tooltip), scrolling
    // when it is longer than the display. A load that FAILED takes the line,
    // in red, until the next load or the display is clicked: the tune that
    // goes on playing is not the file just asked for.
    std::string line = t ? (t->title.empty() ? tuneName_ : t->title) : std::string("NO TUNE");
    if (t && !t->author.empty()) line += "  -  " + t->author;
    const double now = ImGui::GetTime();
    if (statusError_) {
        const double age = now - statusAt_;
        const bool flash = age < 2.0 && static_cast<int>(age * 4.0) % 2 == 1;
        pn::marqueeText(dl, a, w, flash ? pn::shade(pn::kVfdRed, 0.45f) : pn::kVfdRed, status_.c_str(),
                        age - 2.0);
    } else {
        pn::marqueeText(dl, a, w, t ? pn::kVfd : pn::kVfdDim, line.c_str(), now - titleAt_);
    }

    // Line 2: the position in seven segments, the length, PLAY and LOOP.
    const bool seekable = t && t->lengthTicks && t->tickRate;
    const uint32_t end = seekable ? t->lengthTicks : 0;
    const uint32_t tick = current && seekable ? std::min(st.tick, end) : 0;
    const float segH = em(1.2f), y1 = a.y + em(1.3f);
    const std::string position = seekable ? timeText(tick / static_cast<double>(t->tickRate)) : std::string("-:--.-");
    pn::sevenSeg(dl, ImVec2(a.x, y1), segH, position.c_str(), pn::kVfd, pn::kVfdGhost);
    if (seekable) {
        const std::string length = "/ " + timeText(end / static_cast<double>(t->tickRate));
        pn::scaledText(dl, ImVec2(a.x + pn::sevenSegWidth(position.c_str(), segH) + em(0.3f), y1 + segH - em(0.82f)),
                       0.82f, pn::kVfdDim, length.c_str());
    }
    const float flagW = std::max(pn::scaledTextWidth(0.72f, "PLAY"), pn::scaledTextWidth(0.72f, "LOOP"));
    pn::scaledText(dl, ImVec2(a.x + w - flagW, y1 - em(0.05f)), 0.72f,
                   current && st.playing ? pn::kVfd : pn::kVfdGhost, "PLAY");
    pn::scaledText(dl, ImVec2(a.x + w - flagW, y1 + em(0.65f)), 0.72f, t && loop_ ? pn::kVfd : pn::kVfdGhost, "LOOP");

    // Line 3: the position as a bar; click or drag on it to seek.
    const float y2 = y1 + segH + em(0.22f), barH = em(0.45f);
    const int segments = std::max(8, static_cast<int>(w / em(0.5f)));
    pn::ledBar(dl, ImVec2(a.x, y2), ImVec2(w, barH),
               seekable ? static_cast<int>(std::lround(static_cast<double>(tick) / end * segments)) : 0, segments,
               pn::kVfd);

    // Line 4: what the file is, and the clock the chips run at.
    const float y3 = y2 + barH + em(0.18f);
    const std::string clock = clockText(chipClock());
    const float clockW = pn::scaledTextWidth(0.8f, clock.c_str());
    if (t) {
        const std::string what = t->format + "   " + std::to_string(t->chips) + " AY   " +
                                 std::to_string(t->tickRate) + " Hz";
        if (pn::scaledTextWidth(0.8f, what.c_str()) + em(0.6f) + clockW <= w)
            pn::scaledText(dl, ImVec2(a.x, y3), 0.8f, pn::kVfdDim, what.c_str());
    }
    pn::scaledText(dl, ImVec2(a.x + w - clockW, y3), 0.8f, pn::kVfdDim, clock.c_str());
    dl->PopClipRect();

    ImGui::SetCursorScreenPos(a);
    if (statusError_) {
        if (ImGui::InvisibleButton("##error", ImVec2(w, em(1.1f)))) statusError_ = false;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n(click to dismiss)", status_.c_str());
    } else {
        ImGui::Dummy(ImVec2(w, em(1.1f)));
        if (t && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s   [%s, %d AY, %u Hz]", line.c_str(), t->format.c_str(), t->chips,
                              static_cast<unsigned>(t->tickRate));
    }
    ImGui::SetCursorScreenPos(ImVec2(a.x, y2 - em(0.12f)));
    ImGui::BeginDisabled(!seekable);
    ImGui::InvisibleButton("##Tune position", ImVec2(w, barH + em(0.24f)));
    ImGui::EndDisabled();
    if (seekable && ImGui::IsItemActive()) {
        const float f = std::clamp((ImGui::GetIO().MousePos.x - a.x) / w, 0.0f, 1.0f);
        const uint32_t want = static_cast<uint32_t>(std::lround(static_cast<double>(f) * end));
        if (ImGui::IsItemActivated() || want != seekTick_) {
            seekTick_ = want;
            engine_.seek(want);
        }
    } else if (seekable && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Click or drag to seek");
    }
}

void AyKeysEditor::sectionPlayer(ImVec2 o, ImVec2 s)
{
    const AyTimeline* t = engine_.tune();
    const AyKeysEngine::Status st = engine_.status();
    const bool playing = t && st.gen == engine_.tuneGen() && st.playing;
    float x = o.x + (s.x - buttonsWidth(kPlayerCaptions, 4)) * 0.5f;
    const float y = buttonRowY(o, s, 1);
    const auto column = [&](int i) {
        const ImVec2 p(x, y);
        x += pn::ledButtonWidth(kPlayerCaptions[i]) + controlGap();
        return p;
    };
    ImVec2 p = column(0);
    if (pn::ledButton("load", "LOAD", p, pn::ledButtonWidth("LOAD"), false, pn::kCapIvory, 0, pn::Glyph::Load))
        doLoad();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Load... a PT3, VGM / VGZ or YM tune. Dropping the file on POM2's\n"
                          "window loads it here too.");
    p = column(1);
    if (pn::ledButton("play", playing ? "PAUSE" : "PLAY", p, pn::ledButtonWidth("PAUSE"), playing, pn::kCapIvory,
                      pn::kLedGreen, playing ? pn::Glyph::Pause : pn::Glyph::Play, !t)) {
        if (playing) engine_.pause(); else engine_.play();
    }
    p = column(2);
    if (pn::ledButton("stop", "STOP", p, pn::ledButtonWidth("STOP"), false, pn::kCapIvory, 0, pn::Glyph::Stop, !t))
        engine_.stop();
    p = column(3);
    if (pn::ledButton("loop", "LOOP", p, pn::ledButtonWidth("LOOP"), loop_, pn::kCapAmber, pn::kLedRed,
                      pn::Glyph::None, !t)) {
        loop_ = !loop_;
        engine_.setLoop(loop_);
    }
    if (t && ImGui::IsItemHovered())
        ImGui::SetTooltip("At the end, go back to the tune's loop point (PT3: its loop\n"
                          "position; YM: its loop frame; VGM: its loop offset, if any).");
}

void AyKeysEditor::sectionChip(ImVec2 o, ImVec2 s)
{
    static const char* const kTips[2] = {
        "AY-3-8910: original POM2 sound model",
        "AY-3-8913: measured timing, noise and envelope restart (90-32120 001)",
    };
    float x = o.x + (s.x - buttonsWidth(kVoicingCaptions, 2)) * 0.5f;
    const float y = buttonRowY(o, s, 1);
    for (int i = 0; i < 2; ++i) {
        const float w = pn::ledButtonWidth(kVoicingCaptions[i]);
        if (pn::ledButton(kVoicingCaptions[i], kVoicingCaptions[i], ImVec2(x, y), w, voicing8913_ == (i == 1),
                          pn::kCapGrey, pn::kLedRed) &&
            voicing8913_ != (i == 1)) {
            voicing8913_ = i == 1;
            engine_.setVoicing(voicing8913_ ? pom2::ay::Voicing::Ay8913 : pom2::ay::Voicing::Ay8910);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kTips[i]);
        x += w + controlGap();
    }
}

// The target clock: four choices, each tooltip saying what it does to the
// tune loaded now (or that the piano is in tune on it).
void AyKeysEditor::sectionClock(ImVec2 o, ImVec2 s)
{
    const AyTimeline* t = engine_.tune();
    const double mb = host_->mockingboardClockHz();
    float x = o.x + (s.x - buttonsWidth(kTargetCaptions, kChipTargetCount)) * 0.5f;
    const float y = buttonRowY(o, s, 2);
    for (int i = 0; i < kChipTargetCount; ++i) {
        const bool disabled = i == static_cast<int>(ChipTarget::AsWritten) && !t;
        const float w = pn::ledButtonWidth(kTargetCaptions[i]);
        if (pn::ledButton(kTargetLabels[i], kTargetCaptions[i], ImVec2(x, y), w, static_cast<int>(target_) == i,
                          pn::kCapIvory, pn::kLedRed, pn::Glyph::None, disabled) &&
            static_cast<int>(target_) != i) {
            target_ = static_cast<ChipTarget>(i);
            applyClock();
        }
        x += w + controlGap();
        if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) continue;
        std::string tip;
        switch (static_cast<ChipTarget>(i)) {
        case ChipTarget::Mockingboard:
            tip = "Mockingboard. What this tune gives on an Apple II: the chips run at the Apple bus clock,\n" +
                  clockText(mb) +
                  ", as a Mockingboard's AY does (it follows the profile's video\n"
                  "standard, NTSC or PAL). Load a Spectrum or Atari ST tune and judge\n"
                  "whether it is worth taking for the Apple II. The default.";
            break;
        case ChipTarget::AtariSt:
            tip = "Atari ST. The chips run at the Atari ST's YM2149 clock, " + clockText(kAtariStClockHz) + ".";
            break;
        case ChipTarget::Spectrum:
            tip = "Spectrum. The chips run at a ZX Spectrum 128's AY clock, " + clockText(kSpectrumClockHz) + ".";
            break;
        case ChipTarget::AsWritten:
            tip = t ? "As written. The chips run at the clock the tune was written for, " + clockText(t->clockHz) +
                          ":\nthe reference to compare a conversion with."
                    : std::string("As written. The chips run at the clock the tune was written for: the\n"
                                  "reference to compare a conversion with. Load a tune first.");
            break;
        }
        if (!disabled) {
            const double to = targetClockHz(static_cast<ChipTarget>(i), mb, t ? t->clockHz : 0.0);
            tip += t ? "\nThis tune, written for " + clockText(t->clockHz) + ": " + rescaleText(t->clockHz, to) +
                           (t->clockHz == to ? "" : "\n(high notes, noise and the envelope cannot follow exactly)")
                     : std::string("\nThe piano plays in tune on it: a key's period is worked out for this clock.");
        }
        ImGui::SetTooltip("%s", tip.c_str());
    }
}

// ── the keyboard's instrument ──────────────────────────────────────────

void AyKeysEditor::sectionVoice(ImVec2 o, ImVec2 s)
{
    float x = o.x + (s.x - buttonsWidth(kChannelCaptions, 3) - em(0.6f) - buttonsWidth(kGateCaptions, 3)) * 0.5f;
    const float y = buttonRowY(o, s, 1);
    for (int ch = 0; ch < 3; ++ch) {
        const float w = pn::ledButtonWidth(kChannelCaptions[ch]);
        if (pn::ledButton(kChannelCaptions[ch], kChannelCaptions[ch], ImVec2(x, y), w, inst_.channel == ch,
                          pn::kCapGrey, channelColour(0, ch)) &&
            inst_.channel != ch) {
            inst_.channel = ch;
            edit_.changed = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Keys on: the keyboard's chip, channel %c", 'A' + ch);
        x += w + controlGap();
    }
    x += em(0.6f) - controlGap();
    bool* const gates[3] = { &inst_.tone, &inst_.noise, &inst_.envelope };
    static const char* const kTips[3] = {
        "Tone: the channel's square wave reaches the output",
        "Noise: the noise generator reaches the output",
        "Envelope: the envelope generator drives the channel's level\ninstead of the fixed volume",
    };
    for (int i = 0; i < 3; ++i) {
        const float w = pn::ledButtonWidth(kGateCaptions[i]);
        if (pn::ledButton(kGateCaptions[i], kGateCaptions[i], ImVec2(x, y), w, *gates[i], pn::kCapIvory,
                          pn::kLedRed)) {
            *gates[i] = !*gates[i];
            edit_.changed = true;
            if (i == 2) edit_.envToggled = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kTips[i]);
        x += w + controlGap();
    }
}

void AyKeysEditor::sectionSound(ImVec2 o, ImVec2 s)
{
    const float kw = pn::knobWidth(), shapeW = em(3.6f);
    float x = o.x + (s.x - kw * 3.0f - shapeW - controlGap() * 3.0f) * 0.5f;
    const float y = o.y + (s.y - pn::knobHeight()) * 0.5f;
    char text[16];
    std::snprintf(text, sizeof text, "%d", inst_.noisePeriod);
    edit_.changed |= pn::knob("noise", "NOISE", ImVec2(x, y), kw, &inst_.noisePeriod, 0, 31, 8, 1.0f, text,
                              !inst_.noise, "Noise period (R6, 0-31); used while Noise is on");
    x += kw + controlGap();
    std::snprintf(text, sizeof text, "%d", inst_.volume);
    edit_.changed |= pn::knob("level", "LEVEL", ImVec2(x, y), kw, &inst_.volume, 0, 15, 13, 1.0f, text,
                              inst_.envelope,
                              "Fixed volume, 0-15 (unused while the envelope drives the channel)");
    x += kw + controlGap();
    std::snprintf(text, sizeof text, "%d", inst_.envPeriod);
    edit_.changed |= pn::knob("period", "PERIOD", ImVec2(x, y), kw, &inst_.envPeriod, 0, 65535, 400, 3.0f, text,
                              !inst_.envelope,
                              "Envelope period (R11/R12): one step every 16 x period clocks");
    x += kw + controlGap();

    // The envelope shape: a small display of the waveform; a click opens the
    // sixteen of them.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool off = !inst_.envelope;
    pn::silkText(dl, x + shapeW * 0.5f, y + em(0.82f), off ? pn::kSilkDim : pn::kSilk, "SHAPE");
    const ImVec2 d0(std::floor(x), std::floor(y + em(1.12f))), d1(d0.x + shapeW, d0.y + em(1.75f));
    ImGui::SetCursorScreenPos(d0);
    ImGui::BeginDisabled(off);
    if (ImGui::InvisibleButton("shape", ImVec2(shapeW, d1.y - d0.y))) ImGui::OpenPopup("shapes");
    ImGui::EndDisabled();
    const bool hovered = !off && ImGui::IsItemHovered();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Envelope shape (R13): %X %s; each new key restarts it.\nClick to choose among the sixteen.",
                          inst_.envShape, shapeName(inst_.envShape));
    pn::displayFrame(dl, d0, d1);
    if (hovered) dl->AddRect(d0, d1, pn::kAccent, em(0.18f));
    const ImU32 ink = off ? pn::kVfdGhost : pn::kVfd;
    pn::envelopeShape(dl, ImVec2(d0.x + em(0.4f), d0.y + em(0.45f)), ImVec2(shapeW - em(0.8f), em(0.85f)),
                      inst_.envShape, ink, std::max(1.5f, em(0.11f)));
    std::snprintf(text, sizeof text, "R13 = %X", inst_.envShape);
    pn::silkText(dl, x + shapeW * 0.5f, y + pn::knobHeight(), off ? pn::kSilkDim : pn::kVfdAmber, text);

    if (ImGui::BeginPopup("shapes")) {
        const ImVec2 tile(em(3.4f), em(2.3f));
        ImDrawList* pdl = ImGui::GetWindowDrawList();
        for (int sh = 0; sh < 16; ++sh) {
            if (sh % 4) ImGui::SameLine(0.0f, em(0.3f));
            ImGui::PushID(sh);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("s", tile)) {
                inst_.envShape = sh;
                edit_.changed = edit_.shape = true;
                ImGui::CloseCurrentPopup();
            }
            const bool on = inst_.envShape == sh, hot = ImGui::IsItemHovered();
            const ImVec2 q(p.x + tile.x, p.y + tile.y);
            pn::displayFrame(pdl, p, q);
            if (on || hot) pdl->AddRect(p, q, on ? pn::kVfdAmber : pn::kAccent, em(0.18f), on ? 2.0f : 1.0f);
            char hex[4];
            std::snprintf(hex, sizeof hex, "%X", sh);
            pn::scaledText(pdl, ImVec2(p.x + em(0.3f), p.y + em(0.12f)), 0.8f, pn::kVfdDim, hex);
            pn::envelopeShape(pdl, ImVec2(p.x + em(0.4f), p.y + em(1.1f)), ImVec2(tile.x - em(0.8f), em(0.85f)), sh,
                              pn::kVfd, std::max(1.5f, em(0.11f)));
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
}

void AyKeysEditor::sectionKeyboard(ImVec2 o, ImVec2 s)
{
    const float small = em(1.5f);
    const float natural = small * 3.0f + em(0.3f) + pn::ledButtonWidth("AZERTY") + pn::ledButtonWidth("PANIC") +
                          controlGap() * 2.0f;
    float x = o.x + (s.x - natural) * 0.5f;
    const float y = buttonRowY(o, s, 1);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const char* const octaveTip = "The PC keys' lower octave (underlined on the piano)";

    // Octave: down, the digit, up.
    const float capY = y + pn::ledButtonHeight() - em(1.5f);
    pn::silkText(dl, x + small * 1.5f + em(0.15f), capY - em(0.15f), pn::kSilk, "OCTAVE");
    if (pn::ledButton("oct-", "", ImVec2(x, y), small, false, pn::kCapGrey, 0, pn::Glyph::Down, octave_ <= 0))
        --octave_;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", octaveTip);
    x += small + em(0.15f);
    const ImVec2 d0(std::floor(x), std::floor(capY)), d1(d0.x + small, d0.y + em(1.5f));
    pn::displayFrame(dl, d0, d1);
    const char digit[2] = { static_cast<char>('0' + std::clamp(octave_, 0, 9)), 0 };
    const float segH = em(1.0f);
    pn::sevenSeg(dl, ImVec2(d0.x + (small - segH * 0.62f) * 0.5f, d0.y + em(0.25f)), segH, digit, pn::kVfd,
                 pn::kVfdGhost);
    ImGui::SetCursorScreenPos(d0);
    ImGui::Dummy(ImVec2(small, em(1.5f)));
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", octaveTip);
    x += small + em(0.15f);
    if (pn::ledButton("oct+", "", ImVec2(x, y), small, false, pn::kCapGrey, 0, pn::Glyph::Up, octave_ >= 6))
        ++octave_;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", octaveTip);
    x += small + controlGap();

    float w = pn::ledButtonWidth("AZERTY");
    if (pn::ledButton("layout", "AZERTY", ImVec2(x, y), w, azerty_, pn::kCapIvory, pn::kLedRed)) azerty_ = !azerty_;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(azerty_ ? "AZERTY (press for QWERTY). PC keys: W S X D C V G B H N J , ; = lower octave,\n"
                                    "A 2 Z 3 E R 5 T 6 Y 7 U I = upper octave"
                                  : "QWERTY (press for AZERTY). PC keys: Z S X D C V G B H N J M , = lower octave,\n"
                                    "Q 2 W 3 E R 5 T 6 Y 7 U I = upper octave");
    x += w + controlGap();
    w = pn::ledButtonWidth("PANIC");
    if (pn::ledButton("panic", "PANIC", ImVec2(x, y), w, false, pn::kCapRed, 0)) panic();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Silence the keyboard's chip and stop the tune");
}

// ── what the chips receive ─────────────────────────────────────────────

namespace {

/// The chips on show, top to bottom: the tune's (one or two), the keys'.
int shownChips(const AyTimeline* t, int chips[3], const char* labels[3])
{
    const int tuneChips = t ? t->chips : 0;
    int n = 0;
    if (tuneChips >= 1) { chips[n] = 0; labels[n++] = tuneChips >= 2 ? "TUNE 1" : "TUNE"; }
    if (tuneChips >= 2) { chips[n] = 1; labels[n++] = "TUNE 2"; }
    chips[n] = 2;
    labels[n++] = "KEYS";
    return n;
}

}  // namespace

// Decoded: per channel the level as an LED bar (E = the envelope drives
// it), the note, the tone period, and the mixer gates (T tone, N noise;
// dark = gated off); then the noise period, the envelope period and shape.
void AyKeysEditor::sectionMonitor(ImVec2 o, ImVec2 s, unsigned mask)
{
    const AyKeysEngine::Status st = engine_.status();
    const double clock = chipClock();
    int chips[3];
    const char* labels[3];
    const int rows = shownChips(engine_.tune(), chips, labels);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    pn::displayFrame(dl, o, ImVec2(o.x + s.x, o.y + s.y), true);
    dl->PushClipRect(o, ImVec2(o.x + s.x, o.y + s.y), true);

    int channels = 0;
    float fixed = kMonLabel + kMonPad * 2.0f;
    int groups = 0;
    for (int ch = 0; ch < 3; ++ch)
        if (mask & (1u << ch)) { fixed += kMonChanFixed; ++channels; ++groups; }
    if (mask & kMonNoiseBit) { fixed += kMonNoise; ++groups; }
    if (mask & kMonEnvBit) { fixed += kMonEnv; ++groups; }
    fixed += kMonGroupGap * static_cast<float>(groups - 1);
    const float barW = channels ? std::max(em(1.0f), (s.x - em(fixed)) / static_cast<float>(channels)) : 0.0f;

    const float scale = 0.9f, headY = o.y + em(0.2f), rowY = headY + em(0.85f), rowH = em(1.05f);
    const ImU32 ghost = IM_COL32(52, 52, 56, 255);
    const float x0 = o.x + em(kMonPad);
    for (int i = 0; i < rows; ++i)
        pn::scaledText(dl, ImVec2(x0, rowY + rowH * static_cast<float>(i)), pn::kSilkScale, pn::kSilkDim, labels[i]);
    float x = x0 + em(kMonLabel);
    for (int ch = 0; ch < 3; ++ch) {
        if (!(mask & (1u << ch))) continue;
        char head[16];
        std::snprintf(head, sizeof head, "CHANNEL %c", 'A' + ch);
        pn::scaledText(dl, ImVec2(x, headY), pn::kSilkScale, channelColour(0, ch), head);
        for (int i = 0; i < rows; ++i) {
            const uint8_t* r = st.regs[chips[i]];
            const float y = rowY + rowH * static_cast<float>(i);
            const int tp = r[ch * 2] | (r[ch * 2 + 1] & 0x0F) << 8;
            const int amp = r[8 + ch];
            const bool env = amp & 0x10;
            const ImU32 colour = channelColour(chips[i], ch);
            const ImU32 ink = (amp & 0x1F) ? colour : ghost;
            pn::ledBar(dl, ImVec2(x, y + em(0.2f)), ImVec2(barW, em(0.55f)), env ? 15 : (amp & 0x0F), 15,
                       env ? pn::kLedAmber : colour, env ? 0.55f : 1.0f);
            float cx = x + barW + em(0.25f);
            pn::scaledText(dl, ImVec2(cx, y), scale, env ? pn::kLedAmber : ghost, "E");
            cx += em(0.9f);
            char nb[8], pb[8];
            noteName(static_cast<int>(std::lround(noteForPeriod(tp, clock))), nb, sizeof nb);
            pn::scaledText(dl, ImVec2(cx, y), scale, ink, nb);
            cx += em(2.4f);
            std::snprintf(pb, sizeof pb, "%03X", tp);
            pn::scaledText(dl, ImVec2(cx, y), scale, ink, pb);
            cx += em(2.3f);
            pn::scaledText(dl, ImVec2(cx, y), scale, (r[7] >> ch) & 1 ? ghost : colour, "T");
            pn::scaledText(dl, ImVec2(cx + em(0.8f), y), scale, (r[7] >> (ch + 3)) & 1 ? ghost : colour, "N");
        }
        x += barW + em(kMonChanFixed + kMonGroupGap);
    }
    if (mask & kMonNoiseBit) {
        pn::scaledText(dl, ImVec2(x, headY), pn::kSilkScale, pn::kSilk, "NOISE");
        for (int i = 0; i < rows; ++i) {
            char b[8];
            std::snprintf(b, sizeof b, "%02X", st.regs[chips[i]][6] & 0x1F);
            pn::scaledText(dl, ImVec2(x, rowY + rowH * static_cast<float>(i)), scale, pn::kSilk, b);
        }
        x += em(kMonNoise + kMonGroupGap);
    }
    if (mask & kMonEnvBit) {
        pn::scaledText(dl, ImVec2(x, headY), pn::kSilkScale, pn::kSilk, "ENVELOPE");
        for (int i = 0; i < rows; ++i) {
            const uint8_t* r = st.regs[chips[i]];
            const float y = rowY + rowH * static_cast<float>(i);
            char b[8];
            std::snprintf(b, sizeof b, "%04X", r[11] | r[12] << 8);
            pn::scaledText(dl, ImVec2(x, y), scale, pn::kSilk, b);
            pn::envelopeShape(dl, ImVec2(x + em(2.9f), y + em(0.2f)), ImVec2(em(2.2f), em(0.6f)), r[13] & 0x0F,
                              pn::kLedAmber, std::max(1.0f, em(0.09f)));
        }
    }
    dl->PopClipRect();
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(s);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("What each chip receives, decoded. Per channel: the level (amber,\n"
                          "with E lit: the envelope drives it), the note, the tone period\n"
                          "(hex), and the mixer gates - T tone, N noise, dark = gated off.\n"
                          "Then the noise period, the envelope period and its shape.");
}

// The fourteen registers each chip receives, raw.
void AyKeysEditor::sectionRegisters(ImVec2 o, ImVec2 s)
{
    const AyKeysEngine::Status st = engine_.status();
    int chips[3];
    const char* labels[3];
    const int rows = shownChips(engine_.tune(), chips, labels);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    s.y = std::min(s.y, registersBody(rows));               // the row may be taller: the display is not
    pn::displayFrame(dl, o, ImVec2(o.x + s.x, o.y + s.y));
    dl->PushClipRect(o, ImVec2(o.x + s.x, o.y + s.y), true);
    const float x0 = o.x + em(0.4f), cells = x0 + em(kMonLabel);
    const float pitch = (o.x + s.x - em(0.4f) - cells) / 14.0f;
    const float headY = o.y + em(0.25f), rowY = headY + em(0.8f);
    for (int r = 0; r < 14; ++r) {
        char h[8];
        std::snprintf(h, sizeof h, "R%d", r);
        const float cx = cells + pitch * (static_cast<float>(r) + 0.5f);
        pn::scaledText(dl, ImVec2(cx - pn::scaledTextWidth(0.72f, h) * 0.5f, headY), 0.72f, pn::kVfdDim, h);
        for (int i = 0; i < rows; ++i) {
            char b[4];
            std::snprintf(b, sizeof b, "%02X", st.regs[chips[i]][r]);
            pn::scaledText(dl, ImVec2(cx - pn::scaledTextWidth(0.9f, b) * 0.5f, rowY + em(1.0f) * static_cast<float>(i)),
                           0.9f, pn::kVfd, b);
        }
    }
    for (int i = 0; i < rows; ++i)
        pn::scaledText(dl, ImVec2(x0, rowY + em(1.0f) * static_cast<float>(i) + em(0.08f)), pn::kSilkScale, pn::kVfdDim,
                       labels[i]);
    dl->PopClipRect();
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(s);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The fourteen registers each chip receives, frame by frame\n"
                          "(a tune's, after the rescale to the target clock).");
}

// The clock, never silently: what the tune was written for, who says so,
// and what the chips do with it; the loader's notes; the last status.
void AyKeysEditor::sectionInfo(ImVec2 o, ImVec2 s)
{
    const AyTimeline* t = engine_.tune();
    pn::displayFrame(ImGui::GetWindowDrawList(), o, ImVec2(o.x + s.x, o.y + s.y));
    ImGui::SetCursorScreenPos(ImVec2(o.x + em(0.45f), o.y + em(0.2f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, em(0.1f)));
    if (ImGui::BeginChild("text", ImVec2(s.x - em(0.6f), s.y - em(0.35f)), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoBackground)) {
        ImGui::PushStyleColor(ImGuiCol_Text, pn::kVfd);
        if (!status_.empty()) {                              // first: it is what just happened
            ImGui::PushStyleColor(ImGuiCol_Text, statusError_ ? pn::kVfdRed : pn::kVfdDim);
            ImGui::TextWrapped("%s", status_.c_str());
            ImGui::PopStyleColor();
        }
        if (t) {
            std::string written = "Written for " + clockText(t->clockHz);
            if (!t->clockName.empty()) written += ", " + t->clockName;
            written += std::string(t->clockSource == ClockSource::Header ? "  -  stated by the file: "
                                                                         : "  -  by convention: ") +
                       t->clockOrigin;
            ImGui::TextWrapped("%s", written.c_str());
            const double to = chipClock();
            const std::string played = "Played at " + clockText(to) + " (" +
                                       kTargetLabels[static_cast<int>(target_)] + "): " +
                                       rescaleText(t->clockHz, to);
            ImGui::TextWrapped("%s", played.c_str());
            ImGui::PushStyleColor(ImGuiCol_Text, pn::kVfdAmber);
            for (const std::string& note : t->notes) ImGui::TextWrapped("%s", note.c_str());
            ImGui::PopStyleColor();
        } else {
            ImGui::TextWrapped("%s", "No tune. LOAD a PT3, VGM / VGZ or YM file, or drop one on the window. "
                                     "The piano plays the keyboard's own chip.");
        }
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

// ── 4. keyboard ────────────────────────────────────────────────────────

void AyKeysEditor::sendKeyRegisters(bool writeR13)
{
    if (heldNote_ < 0) return;
    noteOnRegisters(inst_, heldNote_, chipClock(), keyRegs_);
    keyChannel_ = inst_.channel;
    for (uint8_t r = 0; r < 13; ++r) engine_.keyWrite(r, keyRegs_[r]);
    if (writeR13) engine_.keyWrite(13, keyRegs_[13]);
}

void AyKeysEditor::pressPiano(int note)
{
    if (note < 0 || note == heldNote_) return;
    if (heldNote_ >= 0 && inst_.channel != keyChannel_) {
        keyRegs_[8 + keyChannel_] = 0;
        engine_.keyWrite(static_cast<uint8_t>(8 + keyChannel_), 0);
    }
    heldNote_ = note;
    // Every new key restarts the envelope (a driver's note-on writes R13).
    sendKeyRegisters(inst_.envelope);
}

void AyKeysEditor::releasePiano()
{
    if (heldNote_ >= 0) {
        keyRegs_[8 + keyChannel_] = 0;
        engine_.keyWrite(static_cast<uint8_t>(8 + keyChannel_), 0);
    }
    heldNote_ = -1;
}

void AyKeysEditor::panic()
{
    heldNote_ = -1;
    kbdNote_ = -1;
    pianoDown_ = false;
    for (uint8_t r = 8; r <= 10; ++r) { keyRegs_[r] = 0; engine_.keyWrite(r, 0); }
    engine_.stop();
}

void AyKeysEditor::onWindowClosed()
{
    if (!rendered_) return;
    rendered_ = false;
    onWindowHidden();
    engine_.pause();
}

void AyKeysEditor::onWindowHidden()
{
    if (!kbdActive_ && kbdNote_ < 0 && heldNote_ < 0 && !pianoDown_) return;
    kbdActive_ = false;
    kbdNote_ = -1;
    pianoDown_ = false;
    releasePiano();
}

// Two PC keyboard rows as two octaves from `octave_`, the usual tracker map:
// the bottom letter row with the home row for the sharps, then the top
// letter row with the digits.
void AyKeysEditor::handlePcKeys()
{
    ImGuiIO& io = ImGui::GetIO();
    kbdActive_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput;
    // Claim the keyboard through ImGui's own flag, the one a host already
    // honours for a text field: POM2's key callbacks then keep these keys
    // from the emulated machine and still route their global shortcuts
    // (KeyChord.h routeHostKey). Applied at the next NewFrame, so it holds
    // for as long as the window keeps the focus.
    if (kbdActive_) ImGui::SetNextFrameWantCaptureKeyboard(true);
    struct KM { ImGuiKey key; int off; };
    static const KM kQwerty[] = {
        {ImGuiKey_Z, 0}, {ImGuiKey_S, 1}, {ImGuiKey_X, 2}, {ImGuiKey_D, 3},
        {ImGuiKey_C, 4}, {ImGuiKey_V, 5}, {ImGuiKey_G, 6}, {ImGuiKey_B, 7},
        {ImGuiKey_H, 8}, {ImGuiKey_N, 9}, {ImGuiKey_J, 10}, {ImGuiKey_M, 11},
        {ImGuiKey_Comma, 12},
        {ImGuiKey_Q, 12}, {ImGuiKey_2, 13}, {ImGuiKey_W, 14}, {ImGuiKey_3, 15},
        {ImGuiKey_E, 16}, {ImGuiKey_R, 17}, {ImGuiKey_5, 18}, {ImGuiKey_T, 19},
        {ImGuiKey_6, 20}, {ImGuiKey_Y, 21}, {ImGuiKey_7, 22}, {ImGuiKey_U, 23},
        {ImGuiKey_I, 24},
    };
    static const KM kAzerty[] = {
        {ImGuiKey_W, 0}, {ImGuiKey_S, 1}, {ImGuiKey_X, 2}, {ImGuiKey_D, 3},
        {ImGuiKey_C, 4}, {ImGuiKey_V, 5}, {ImGuiKey_G, 6}, {ImGuiKey_B, 7},
        {ImGuiKey_H, 8}, {ImGuiKey_N, 9}, {ImGuiKey_J, 10}, {ImGuiKey_Comma, 11},
        {ImGuiKey_Semicolon, 12},
        {ImGuiKey_A, 12}, {ImGuiKey_2, 13}, {ImGuiKey_Z, 14}, {ImGuiKey_3, 15},
        {ImGuiKey_E, 16}, {ImGuiKey_R, 17}, {ImGuiKey_5, 18}, {ImGuiKey_T, 19},
        {ImGuiKey_6, 20}, {ImGuiKey_Y, 21}, {ImGuiKey_7, 22}, {ImGuiKey_U, 23},
        {ImGuiKey_I, 24},
    };
    const KM* map = azerty_ ? kAzerty : kQwerty;
    const int mapN = azerty_ ? IM_ARRAYSIZE(kAzerty) : IM_ARRAYSIZE(kQwerty);
    auto noteOf = [&](const KM& m) { return std::clamp(octave_ * 12 + m.off, 0, kNoteCount - 1); };
    if (kbdActive_) {
        for (int i = 0; i < mapN; ++i)
            if (ImGui::IsKeyPressed(map[i].key, /*repeat=*/false)) {
                kbdNote_ = noteOf(map[i]);
                pressPiano(kbdNote_);
            }
        if (kbdNote_ >= 0) {
            bool down = false;
            for (int i = 0; i < mapN && !down; ++i)
                down = noteOf(map[i]) == kbdNote_ && ImGui::IsKeyDown(map[i].key);
            if (!down) {
                if (heldNote_ == kbdNote_) releasePiano();
                kbdNote_ = -1;
            }
        }
    } else if (kbdNote_ >= 0) {                 // focus lost with a key down
        if (heldNote_ == kbdNote_) releasePiano();
        kbdNote_ = -1;
    }
}

void AyKeysEditor::renderKeyboard(float width, float whiteHeight)
{
    // As many octaves as fit at a playable key width, all eight when the
    // window is wide; the view keeps the PC keys' two octaves in sight.
    const PianoGeometry g = pianoGeometry(width);
    const int octaves = g.octaves;
    const int viewOct = std::clamp(octave_ - (octaves - 2) / 2, 0, 8 - octaves);
    handlePcKeys();

    const int   totalWhite = octaves * 7;
    const float whiteW = g.whiteW, whiteH = std::max(g.whiteH, whiteHeight);
    const float blackW = std::floor(whiteW * 0.62f), blackH = std::floor(whiteH * 0.62f);
    static const int whiteSemis[7] = {0, 2, 4, 5, 7, 9, 11};
    static const int blackAfter[5] = {0, 1, 3, 4, 5};
    static const int blackSemis[5] = {1, 3, 6, 8, 10};

    // Centred between the cheeks (the key width is a whole number of pixels).
    const ImVec2 size(totalWhite * whiteW, whiteH);
    ImVec2 org = ImGui::GetCursorScreenPos();
    org.x = std::floor(org.x + std::max(0.0f, width - size.x) * 0.5f);
    ImGui::SetCursorScreenPos(org);
    ImGui::InvisibleButton("piano", size);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    auto whiteNote = [&](int wi) { return (viewOct + wi / 7) * 12 + whiteSemis[wi % 7]; };
    auto blackX = [&](int o, int b) { return std::floor((o * 7 + blackAfter[b] + 1) * whiteW - blackW * 0.5f); };
    auto noteAt = [&](ImVec2 p) -> int {
        const float rx = p.x - org.x, ry = p.y - org.y;
        if (rx < 0 || rx >= size.x || ry < 0 || ry >= whiteH) return -1;
        if (ry < blackH)
            for (int o = 0; o < octaves; ++o)
                for (int b = 0; b < 5; ++b) {
                    const float bx = blackX(o, b);
                    if (rx >= bx && rx < bx + blackW) return (viewOct + o) * 12 + blackSemis[b];
                }
        return whiteNote(static_cast<int>(rx / whiteW));
    };

    const int hovered = (ImGui::IsItemHovered() || ImGui::IsItemActive()) ? noteAt(ImGui::GetIO().MousePos) : -1;
    if (ImGui::IsItemActivated()) { pianoDown_ = true; pressPiano(hovered); }
    else if (ImGui::IsItemActive() && pianoDown_ && hovered >= 0 && hovered != heldNote_) pressPiano(hovered);
    if (ImGui::IsItemDeactivated()) { releasePiano(); pianoDown_ = false; }

    // What sounds, per key: up to seven sources (3 + 3 tune channels, keys).
    const AyKeysEngine::Status st = engine_.status();
    const AyTimeline* t = engine_.tune();
    const int tuneChips = t && st.gen == engine_.tuneGen() ? t->chips : 0;
    const double clock = chipClock();
    constexpr int kMaxSources = 7;
    ImU32 lit[kNoteCount][kMaxSources];
    uint8_t litCount[kNoteCount] = {};
    auto addLit = [&](int note, ImU32 colour) {
        if (litCount[note] < kMaxSources) lit[note][litCount[note]++] = colour;
    };
    auto light = [&](int chip, const uint8_t* r) {
        for (int ch = 0; ch < 3; ++ch) {
            if ((r[7] >> ch) & 1) continue;                  // tone gated off
            if ((r[8 + ch] & 0x1F) == 0) continue;           // silent
            const int tp = r[ch * 2] | (r[ch * 2 + 1] & 0x0F) << 8;
            const int note = static_cast<int>(std::lround(noteForPeriod(tp, clock)));
            if (note >= 0 && note < kNoteCount) addLit(note, channelColour(chip, ch));
        }
    };
    for (int c = 0; c < std::min(tuneChips, 2); ++c) light(c, st.regs[c]);
    if (heldNote_ >= 0) addLit(heldNote_, channelColour(2, 0));

    auto markers = [&](int note, float x0, float x1, float yBottom) {
        const int count = litCount[note];
        if (count < 2) return;                               // one source: the fill says it
        const float w = std::max(3.0f, (x1 - x0 - 4.0f) / static_cast<float>(count));
        for (int i = 0; i < count; ++i) {
            const float x = x0 + 2.0f + w * static_cast<float>(i);
            dl->AddRectFilled(ImVec2(x, yBottom - 8.0f), ImVec2(std::min(x1, x + w - 1.0f), yBottom - 2.0f),
                              lit[note][i]);
        }
    };

    const ImVec2 end(org.x + size.x, org.y + whiteH);
    dl->AddRectFilled(org, end, IM_COL32(20, 20, 22, 255));
    for (int wi = 0; wi < totalWhite; ++wi) {
        const int note = whiteNote(wi);
        const ImVec2 p0(org.x + wi * whiteW, org.y), p1(p0.x + whiteW - 1.0f, org.y + whiteH);
        pn::whiteKey(dl, p0, p1, litCount[note] ? lit[note][0] : 0, note == heldNote_);
        markers(note, p0.x, p1.x, p1.y - em(0.3f));
        if (wi % 7 == 0) {
            char b[8];
            std::snprintf(b, sizeof b, "C%d", viewOct + wi / 7);
            const float tw = pn::scaledTextWidth(0.8f, b);
            if (tw <= whiteW - 3.0f)                         // only where it fits
                pn::scaledText(dl, ImVec2(p0.x + (whiteW - tw) * 0.5f, org.y + whiteH - em(1.75f)), 0.8f,
                               IM_COL32(100, 100, 100, 255), b);
        }
    }
    for (int o = 0; o < octaves; ++o)
        for (int b = 0; b < 5; ++b) {
            const int note = (viewOct + o) * 12 + blackSemis[b];
            const float bx = blackX(o, b);
            const ImVec2 p0(org.x + bx, org.y), p1(p0.x + blackW, org.y + blackH);
            pn::blackKey(dl, p0, p1, litCount[note] ? lit[note][0] : 0, note == heldNote_);
            markers(note, p0.x, p1.x, p1.y - em(0.45f));
        }
    pn::keyBed(dl, org, end, em(0.3f));
    // The PC keys' two octaves, underlined.
    const float u0 = org.x + (octave_ - viewOct) * 7 * whiteW;
    const float u1 = std::min(org.x + size.x, u0 + 14 * whiteW);
    const float uy = org.y + whiteH + em(0.18f), uh = std::max(2.0f, std::floor(em(0.14f)));
    if (u1 > u0)
        dl->AddRectFilled(ImVec2(u0, uy), ImVec2(u1 - 1.0f, uy + uh),
                          kbdActive_ ? IM_COL32(245, 190, 60, 255) : IM_COL32(120, 120, 120, 255));
    ImGui::Dummy(ImVec2(size.x, std::max(1.0f, em(0.5f) - ImGui::GetStyle().ItemSpacing.y)));
}

void AyKeysEditor::setStatus(std::string text, bool error)
{
    status_ = std::move(text);
    statusError_ = error;
    statusAt_ = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
}

// ── loading ────────────────────────────────────────────────────────────

bool AyKeysEditor::loadFile(const std::string& path)
{
    std::ifstream in(pom2::fsPath(path), std::ios::binary);
    if (!in) { setStatus("Cannot open " + path, true); return false; }
    in.seekg(0, std::ios::end);
    const std::streamoff len = in.tellg();
    if (len <= 0 || static_cast<uint64_t>(len) > kMaxFileBytes) {
        setStatus(baseName(path) + ": " + (len <= 0 ? "empty" : "too large for an AY tune"), true);
        return false;
    }
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<std::size_t>(len));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), len)) { setStatus("Cannot read " + path, true); return false; }
    return loadBytes(bytes, baseName(path));
}

bool AyKeysEditor::loadBytes(const std::vector<uint8_t>& bytes, const std::string& name)
{
    if (bytes.empty() || bytes.size() > kMaxFileBytes) {
        setStatus(name + ": " + (bytes.empty() ? "empty" : "too large for an AY tune"), true);
        return false;
    }
    auto tune = std::make_unique<AyTimeline>();
    std::string error;
    const Gunzip gunzip = [this](const std::vector<uint8_t>& gz, std::vector<uint8_t>& out) {
        return host_->gunzip(gz, out);
    };
    if (!loadTune(bytes, *tune, error, gunzip)) {
        setStatus(name + ": " + error, true);
        return false;
    }
    if (!engine_.loadTune(std::move(tune))) {
        setStatus("The audio engine is not running: the tune was not handed over.", true);
        return false;
    }
    tuneName_ = name;
    setStatus("Loaded " + tuneName_, false);
    titleAt_ = statusAt_;
    applyClock();
    engine_.setLoop(loop_);
    engine_.play();
    return true;
}

void AyKeysEditor::doLoad()
{
    std::string path;
    if (host_->pickFilePath(false, "Load an AY tune", "AY music (PT3, VGM, YM)", "pt3,vgm,vgz,ym", "", "",
                            path)) {
        loadFile(path);
        return;
    }
    if (host_->nativeFilePickerAvailable()) return;       // the user cancelled
    loadPromptOpen_ = true;                               // no picker: ask here
}

void AyKeysEditor::renderLoadPrompt()
{
    if (loadPromptOpen_) {
        ImGui::OpenPopup("Load an AY tune##aykeys");
        loadPromptOpen_ = false;
    }
    if (!ImGui::BeginPopupModal("Load an AY tune##aykeys", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted("PT3, VGM or YM file to load (or drop one on the window):");
    ImGui::SetNextItemWidth(420.0f);
    const bool enter = ImGui::InputText("##path", loadPath_, sizeof loadPath_, ImGuiInputTextFlags_EnterReturnsTrue);
    if ((ImGui::Button("Load") || enter) && loadPath_[0]) {
        loadFile(loadPath_);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

}  // namespace aykeys
