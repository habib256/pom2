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

// AyKeysEditor — see the header. Layout, top to bottom:
//   1. transport: Load, Play/Pause, Stop, Loop, position / length, title,
//      [8910 | 8913], [Mockingboard | Atari ST | Spectrum | As written]
//      clock ("As written" greyed until a tune is loaded); under the
//      title, the clock the tune was written for and where that came from
//      (its header, or a convention), and the rescale in effect
//   2. the registers, one row per chip, then each chip decoded
//   3. the keyboard's instrument
//   4. the piano, the full width of the window

#include "aykeys/AyKeysEditor.h"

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

/// Widths in units of the current font, so the window lays out the same at
/// every UI scale (POM2 scales fonts, not pixels).
float em(float n) { return ImGui::GetFontSize() * n; }

float buttonWidth(const char* label, bool small = false)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    return ImGui::CalcTextSize(label, nullptr, true).x + (small ? st.FramePadding.x : st.FramePadding.x * 2.0f);
}

float checkboxWidth(const char* label)
{
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
           ImGui::CalcTextSize(label, nullptr, true).x;
}

/// The next item on this line if `width` still fits, else on a new one: the
/// rows wrap instead of running off a narrow dock or a 150 % UI scale.
void flow(float width, float gap = -1.0f)
{
    ImGui::SameLine(0.0f, gap);
    if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
}

/// Segmented row of `n` buttons, one lit; returns the choice (0..n-1).
/// `disabled`, when given, greys the buttons it marks (their tooltips still
/// show, to say why).
int segmented(const char* id, const char* const* labels, const std::string* tips, int n, int value,
              const bool* disabled = nullptr)
{
    ImGui::PushID(id);
    int out = value;
    for (int i = 0; i < n; ++i) {
        if (i) ImGui::SameLine(0.0f, 1.0f);
        const bool on = value == i;
        const bool off = disabled && disabled[i];
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        ImGui::BeginDisabled(off);
        if (ImGui::SmallButton(labels[i])) out = i;
        ImGui::EndDisabled();
        if (on) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tips[i].c_str());
    }
    ImGui::PopID();
    return out;
}

/// The targets, in ChipTarget order (the buttons' order).
const char* const kTargetLabels[kChipTargetCount] = { "Mockingboard", "Atari ST", "Spectrum", "As written" };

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
    renderTransport();
    ImGui::Separator();
    renderRegisters();
    ImGui::Separator();
    renderInstrument();
    renderKeyboard();
    if (!status_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", status_.c_str());
        ImGui::PopStyleColor();
    }
    renderLoadPrompt();
}

// ── 1. transport ───────────────────────────────────────────────────────

void AyKeysEditor::renderTransport()
{
    const AyTimeline* t = engine_.tune();
    const AyKeysEngine::Status st = engine_.status();
    const bool current = t && st.gen == engine_.tuneGen();

    if (ImGui::Button("Load...")) doLoad();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("A PT3, VGM / VGZ or YM tune. Dropping the file on POM2's window\n"
                          "loads it here too.");
    ImGui::SameLine();
    ImGui::BeginDisabled(!t);
    if (ImGui::Button(current && st.playing ? "Pause" : "Play")) {
        if (current && st.playing) engine_.pause(); else engine_.play();
    }
    ImGui::SameLine();
    if (ImGui::Button("Stop")) engine_.stop();
    ImGui::SameLine();
    if (ImGui::Checkbox("Loop", &loop_)) engine_.setLoop(loop_);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("At the end, go back to the tune's loop point (PT3: its loop\n"
                          "position; YM: its loop frame; VGM: its loop offset, if any).");
    ImGui::EndDisabled();
    flow(buttonWidth("8910", true) + buttonWidth("8913", true) + 1.0f, em(1.0f));
    static const char* const kVoicingLabels[2] = { "8910", "8913" };
    static const std::string kVoicingTips[2] = {
        "AY-3-8910: a counter fires at or past its period (POM2's default)",
        "AY-3-8913: a counter fires on equality only, as measured on real\n8913s (AyPsgSynth.h)",
    };
    const int v = segmented("voicing", kVoicingLabels, kVoicingTips, 2, voicing8913_ ? 1 : 0);
    if ((v == 1) != voicing8913_) {
        voicing8913_ = v == 1;
        engine_.setVoicing(voicing8913_ ? pom2::ay::Voicing::Ay8913 : pom2::ay::Voicing::Ay8910);
    }

    // The target clock: four choices, each tooltip saying what it does to
    // the tune loaded now (or that the piano is in tune on it).
    const double mb = host_->mockingboardClockHz();
    std::string tips[kChipTargetCount] = {
        "What this tune gives on an Apple II: the chips run at the Apple bus clock,\n" + clockText(mb) +
            ", as a Mockingboard's AY does (it follows the profile's video\n"
            "standard, NTSC or PAL). Load a Spectrum or Atari ST tune and judge\n"
            "whether it is worth taking for the Apple II. The default.",
        "The chips run at the Atari ST's YM2149 clock, " + clockText(kAtariStClockHz) + ".",
        "The chips run at a ZX Spectrum 128's AY clock, " + clockText(kSpectrumClockHz) + ".",
        t ? "The chips run at the clock the tune was written for, " + clockText(t->clockHz) +
                ":\nthe reference to compare a conversion with."
          : std::string("The chips run at the clock the tune was written for: the\n"
                        "reference to compare a conversion with. Load a tune first."),
    };
    const bool disabled[kChipTargetCount] = { false, false, false, t == nullptr };
    for (int i = 0; i < kChipTargetCount; ++i) {
        if (disabled[i]) continue;
        const double to = targetClockHz(static_cast<ChipTarget>(i), mb, t ? t->clockHz : 0.0);
        tips[i] += t ? "\nThis tune, written for " + clockText(t->clockHz) + ": " + rescaleText(t->clockHz, to) +
                           (t->clockHz == to ? "" : "\n(high notes, noise and the envelope cannot follow exactly)")
                     : std::string("\nThe piano plays in tune on it: a key's period is worked out for this clock.");
    }
    float targetsWidth = 2.0f;
    for (const char* l : kTargetLabels) targetsWidth += buttonWidth(l, true);
    flow(targetsWidth, em(0.8f));
    const int c = segmented("clock", kTargetLabels, tips, kChipTargetCount, static_cast<int>(target_), disabled);
    if (c != static_cast<int>(target_)) {
        target_ = static_cast<ChipTarget>(c);
        applyClock();
    }

    if (t) {
        if (t->lengthTicks && t->tickRate) {
            const ImS64 start = 0, end = t->lengthTicks;
            ImS64 tick = current ? st.tick : 0;
            const double rate = t->tickRate;
            const std::string position = timeText(tick / rate) + " / " + timeText(end / rate);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::SliderScalar("##Tune position", ImGuiDataType_S64, &tick, &start, &end,
                                    position.c_str(), ImGuiSliderFlags_NoInput))
                engine_.seek(static_cast<uint32_t>(tick));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click or drag to seek");
        }
        std::string line = t->title.empty() ? tuneName_ : t->title;
        if (!t->author.empty()) line += "  -  " + t->author;
        line += "   [" + t->format + ", " + std::to_string(t->chips) + " AY, " +
                std::to_string(t->tickRate) + " Hz]";
        ImGui::TextWrapped("%s", line.c_str());
        // The clock, never silently: what the tune was written for, who says
        // so, and what the chips do with it.
        std::string written = "Written for " + clockText(t->clockHz);
        if (!t->clockName.empty()) written += ", " + t->clockName;
        written += std::string(t->clockSource == ClockSource::Header ? "  -  stated by the file: "
                                                                     : "  -  by convention: ") +
                   t->clockOrigin;
        ImGui::TextWrapped("%s", written.c_str());
        const double to = chipClock();
        const std::string played = "Played at " + clockText(to) + " (" +
                                   kTargetLabels[static_cast<int>(target_)] + "): " + rescaleText(t->clockHz, to);
        ImGui::TextWrapped("%s", played.c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.3f, 1.0f));
        for (const std::string& n : t->notes) ImGui::TextWrapped("%s", n.c_str());
        ImGui::PopStyleColor();
    }
}

// ── 2. registers ───────────────────────────────────────────────────────

void AyKeysEditor::renderRegisters()
{
    const AyTimeline* t = engine_.tune();
    const AyKeysEngine::Status st = engine_.status();
    const int tuneChips = t ? t->chips : 0;
    const double clock = chipClock();

    const ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg |
                                  ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoHostExtendX;
    if (ImGui::BeginTable("regs", 15, flags)) {
        ImGui::TableSetupColumn("chip");
        for (int r = 0; r < 14; ++r) {
            char h[8];
            std::snprintf(h, sizeof h, "R%d", r);
            ImGui::TableSetupColumn(h);
        }
        ImGui::TableHeadersRow();
        auto row = [&](const char* label, int chip) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(label);
            for (int r = 0; r < 14; ++r) {
                ImGui::TableNextColumn();
                ImGui::Text("%02X", st.regs[chip][r]);
            }
        };
        if (tuneChips >= 1) row(tuneChips == 2 ? "Tune 1" : "Tune", 0);
        if (tuneChips >= 2) row("Tune 2", 1);
        row("Keys", 2);
        ImGui::EndTable();
    }

    // Decoded: per channel the period, its note, the amplitude (E =
    // envelope) and the mixer gates (T tone, N noise; '-' = gated off).
    const ImGuiTableFlags dflags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerV |
                                   ImGuiTableFlags_NoHostExtendX;
    if (ImGui::BeginTable("decoded", 6, dflags)) {
        for (const char* h : { "", "A: period note vol", "B", "C", "noise", "envelope" })
            ImGui::TableSetupColumn(h);
        ImGui::TableHeadersRow();
        auto decoded = [&](const char* label, int chip) {
            const uint8_t* r = st.regs[chip];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(label);
            for (int ch = 0; ch < 3; ++ch) {
                const int tp = r[ch * 2] | (r[ch * 2 + 1] & 0x0F) << 8;
                const int amp = r[8 + ch];
                char nb[8];
                const int note = static_cast<int>(std::lround(noteForPeriod(tp, clock)));
                char ampText[4];
                if (amp & 0x10) std::snprintf(ampText, sizeof ampText, "E");
                else            std::snprintf(ampText, sizeof ampText, "%d", amp & 0x0F);
                ImGui::TableNextColumn();
                ImGui::PushStyleColor(ImGuiCol_Text, (amp & 0x1F) ? channelColour(chip, ch)
                                                                  : ImGui::GetColorU32(ImGuiCol_TextDisabled));
                ImGui::Text("%03X %-3s %-2s %c%c", tp, noteName(note, nb, sizeof nb), ampText,
                            (r[7] >> ch) & 1 ? '-' : 'T', (r[7] >> (ch + 3)) & 1 ? '-' : 'N');
                ImGui::PopStyleColor();
            }
            ImGui::TableNextColumn();
            ImGui::Text("%02X", r[6] & 0x1F);
            ImGui::TableNextColumn();
            ImGui::Text("%04X %s", r[11] | r[12] << 8, shapeName(r[13]));
        };
        if (tuneChips >= 1) decoded(tuneChips == 2 ? "Tune 1" : "Tune", 0);
        if (tuneChips >= 2) decoded("Tune 2", 1);
        decoded("Keys", 2);
        ImGui::EndTable();
    }
}

// ── 3. instrument ──────────────────────────────────────────────────────

void AyKeysEditor::renderInstrument()
{
    bool changed = false;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Keys on");
    for (int ch = 0; ch < 3; ++ch) {
        ImGui::SameLine();
        char lbl[8];
        std::snprintf(lbl, sizeof lbl, "%c##ch", 'A' + ch);
        if (ImGui::RadioButton(lbl, inst_.channel == ch)) { inst_.channel = ch; changed = true; }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The keyboard's chip, channel %c", 'A' + ch);
    }
    flow(checkboxWidth("Tone") + checkboxWidth("Noise"), em(1.0f));
    changed |= ImGui::Checkbox("Tone", &inst_.tone);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Noise", &inst_.noise);
    if (inst_.noise) {
        flow(em(5.5f));
        ImGui::SetNextItemWidth(em(5.5f));
        changed |= ImGui::SliderInt("##np", &inst_.noisePeriod, 0, 31, "noise %d");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Noise period (R6, 0-31)");
    }
    flow(em(5.0f), em(1.0f));
    ImGui::BeginDisabled(inst_.envelope);
    ImGui::SetNextItemWidth(em(5.0f));
    changed |= ImGui::SliderInt("##vol", &inst_.volume, 0, 15, "vol %d");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Fixed volume, 0-15 (unused while the envelope drives the channel)");
    flow(checkboxWidth("Envelope"));
    const bool envToggled = ImGui::Checkbox("Envelope", &inst_.envelope);
    changed |= envToggled;
    bool shapeChanged = false;
    if (inst_.envelope) {
        flow(em(5.5f));
        ImGui::SetNextItemWidth(em(5.5f));
        char shapePreview[24];
        std::snprintf(shapePreview, sizeof shapePreview, "%X %s", inst_.envShape, shapeName(inst_.envShape));
        if (ImGui::BeginCombo("##shape", shapePreview)) {
            for (int sh = 0; sh < 16; ++sh) {
                char item[24];
                std::snprintf(item, sizeof item, "%X %s", sh, shapeName(sh));
                if (ImGui::Selectable(item, inst_.envShape == sh)) { inst_.envShape = sh; shapeChanged = true; }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Envelope shape (R13); each new key restarts it");
        flow(em(7.0f));
        ImGui::SetNextItemWidth(em(7.0f));
        changed |= ImGui::DragInt("##ep", &inst_.envPeriod, 4.0f, 0, 65535, "period %d");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Envelope period (R11/R12): one step every 16 x period clocks");
    }
    changed |= shapeChanged;

    flow(em(5.5f), em(1.0f));
    ImGui::SetNextItemWidth(em(5.5f));
    ImGui::SliderInt("##oct", &octave_, 0, 6, "octave %d");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The PC keys' lower octave (underlined on the piano)");
    flow(buttonWidth("QWERTY", true) + buttonWidth("Panic", true) + ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::SmallButton(azerty_ ? "AZERTY" : "QWERTY")) azerty_ = !azerty_;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(azerty_ ? "PC keys: W S X D C V G B H N J , ; = lower octave,\n"
                                    "A 2 Z 3 E R 5 T 6 Y 7 U I = upper octave"
                                  : "PC keys: Z S X D C V G B H N J M , = lower octave,\n"
                                    "Q 2 W 3 E R 5 T 6 Y 7 U I = upper octave");
    ImGui::SameLine();
    if (ImGui::SmallButton("Panic")) panic();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Silence the keyboard's chip and stop the tune");

    // A held note follows the controls live; only a new shape (or switching
    // the envelope on) restarts the envelope, as a real R13 store would.
    if (changed && heldNote_ >= 0) {
        if (inst_.channel != keyChannel_) {
            keyRegs_[8 + keyChannel_] = 0;
            engine_.keyWrite(static_cast<uint8_t>(8 + keyChannel_), 0);
        }
        sendKeyRegisters(shapeChanged || (envToggled && inst_.envelope));
    }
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

void AyKeysEditor::renderKeyboard()
{
    // As many octaves as fit at a playable key width, all eight when the
    // window is wide; the view keeps the PC keys' two octaves in sight.
    const float avail = ImGui::GetContentRegionAvail().x;
    const int octaves = std::clamp(static_cast<int>(avail / (7.0f * em(1.1f))), 2, 8);
    const int viewOct = std::clamp(octave_ - (octaves - 2) / 2, 0, 8 - octaves);
    handlePcKeys();

    const int   totalWhite = octaves * 7;
    const float whiteW = std::floor(avail / static_cast<float>(totalWhite));
    const float whiteH = std::clamp(whiteW * 4.2f, em(4.5f), em(8.0f));
    const float blackW = whiteW * 0.62f, blackH = whiteH * 0.62f;
    static const int whiteSemis[7] = {0, 2, 4, 5, 7, 9, 11};
    static const int blackAfter[5] = {0, 1, 3, 4, 5};
    static const int blackSemis[5] = {1, 3, 6, 8, 10};

    const ImVec2 org = ImGui::GetCursorScreenPos();
    const ImVec2 size(totalWhite * whiteW, whiteH);
    ImGui::InvisibleButton("piano", size);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    auto whiteNote = [&](int wi) { return (viewOct + wi / 7) * 12 + whiteSemis[wi % 7]; };
    auto blackX = [&](int o, int b) { return (o * 7 + blackAfter[b] + 1) * whiteW - blackW * 0.5f; };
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
    std::vector<ImU32> lit[kNoteCount];
    auto light = [&](int chip, const uint8_t* r) {
        for (int ch = 0; ch < 3; ++ch) {
            if ((r[7] >> ch) & 1) continue;                  // tone gated off
            if ((r[8 + ch] & 0x1F) == 0) continue;           // silent
            const int tp = r[ch * 2] | (r[ch * 2 + 1] & 0x0F) << 8;
            const int note = static_cast<int>(std::lround(noteForPeriod(tp, clock)));
            if (note >= 0 && note < kNoteCount) lit[note].push_back(channelColour(chip, ch));
        }
    };
    for (int c = 0; c < tuneChips; ++c) light(c, st.regs[c]);
    if (heldNote_ >= 0) lit[heldNote_].push_back(channelColour(2, 0));

    auto markers = [&](int note, float x0, float x1, float yBottom) {
        const std::vector<ImU32>& v = lit[note];
        if (v.size() < 2) return;                            // one source: the fill says it
        const float w = std::max(3.0f, (x1 - x0 - 4.0f) / static_cast<float>(v.size()));
        for (std::size_t i = 0; i < v.size(); ++i) {
            const float x = x0 + 2.0f + w * static_cast<float>(i);
            dl->AddRectFilled(ImVec2(x, yBottom - 8.0f), ImVec2(x + w - 1.0f, yBottom - 2.0f), v[i]);
        }
    };

    for (int wi = 0; wi < totalWhite; ++wi) {
        const int note = whiteNote(wi);
        const ImVec2 p0(org.x + wi * whiteW, org.y), p1(p0.x + whiteW - 1.0f, org.y + whiteH);
        dl->AddRectFilled(p0, p1, lit[note].empty() ? IM_COL32(238, 238, 240, 255) : lit[note].front());
        dl->AddRect(p0, p1, IM_COL32(40, 40, 40, 255));
        markers(note, p0.x, p1.x, p1.y);
        if (wi % 7 == 0) {
            char b[8];
            std::snprintf(b, sizeof b, "C%d", viewOct + wi / 7);
            const ImVec2 ts = ImGui::CalcTextSize(b);
            if (ts.x <= whiteW - 2.0f)                       // only where it fits
                dl->AddText(ImVec2(p0.x + (whiteW - ts.x) * 0.5f, org.y + whiteH - ts.y - em(0.8f)),
                            IM_COL32(90, 90, 90, 255), b);
        }
    }
    for (int o = 0; o < octaves; ++o)
        for (int b = 0; b < 5; ++b) {
            const int note = (viewOct + o) * 12 + blackSemis[b];
            const float bx = blackX(o, b);
            const ImVec2 p0(org.x + bx, org.y), p1(p0.x + blackW, org.y + blackH);
            dl->AddRectFilled(p0, p1, lit[note].empty() ? IM_COL32(24, 24, 28, 255) : lit[note].front());
            dl->AddRect(p0, p1, IM_COL32(0, 0, 0, 255));
            markers(note, p0.x, p1.x, p1.y);
        }
    // The PC keys' two octaves, underlined.
    const float u0 = org.x + (octave_ - viewOct) * 7 * whiteW;
    const float u1 = std::min(org.x + size.x, u0 + 14 * whiteW);
    if (u1 > u0)
        dl->AddLine(ImVec2(u0, org.y + whiteH + 2.0f), ImVec2(u1, org.y + whiteH + 2.0f),
                    kbdActive_ ? IM_COL32(245, 190, 60, 255) : IM_COL32(120, 120, 120, 255), 2.0f);
    ImGui::Dummy(ImVec2(size.x, 4.0f));
}

// ── loading ────────────────────────────────────────────────────────────

bool AyKeysEditor::loadFile(const std::string& path)
{
    std::ifstream in(pom2::fsPath(path), std::ios::binary);
    if (!in) { status_ = "Cannot open " + path; return false; }
    in.seekg(0, std::ios::end);
    const std::streamoff len = in.tellg();
    if (len <= 0 || static_cast<uint64_t>(len) > kMaxFileBytes) {
        status_ = baseName(path) + ": " + (len <= 0 ? "empty" : "too large for an AY tune");
        return false;
    }
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<std::size_t>(len));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), len)) { status_ = "Cannot read " + path; return false; }

    auto tune = std::make_unique<AyTimeline>();
    std::string error;
    const Gunzip gunzip = [this](const std::vector<uint8_t>& gz, std::vector<uint8_t>& out) {
        return host_->gunzip(gz, out);
    };
    if (!loadTune(bytes, *tune, error, gunzip)) {
        status_ = baseName(path) + ": " + error;
        return false;
    }
    if (!engine_.loadTune(std::move(tune))) {
        status_ = "The audio engine is not running: the tune was not handed over.";
        return false;
    }
    tuneName_ = baseName(path);
    status_ = "Loaded " + tuneName_;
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
