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

// The ADTPro Server window's small drawing pieces (AdtProServer_ImGui.cpp
// draws the setup and the bar at the top, AdtProServer_Apple.cpp what to do
// on the Apple II): one look for both files. Internal to the window: sizes
// are multiples of the font size (the interface zoom), text wraps instead
// of being cut, and a disabled item still says why in its tooltip.

#ifndef POM2_ADTPRO_SERVER_WIDGETS_H
#define POM2_ADTPRO_SERVER_WIDGETS_H

#include "FilePathPicker.h"
#include "IconsFontAwesome6.h"
#include "Pom2Theme.h"
#include "Utf8Path.h"
#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace pom2::adtui {

inline float em() { return ImGui::GetFontSize(); }
inline ImVec4 colour(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

inline std::string fileName(const std::string& path)
{
    const std::string name = utf8(fsPath(path).filename());
    return name.empty() ? path : name;
}

// A tooltip of wrapped text on the item just drawn — a disabled one too,
// which is where the user asks "why can I not click this?".
inline void tip(const char* text)
{
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) return;
    if (!ImGui::BeginTooltip()) return;
    ImGui::PushTextWrapPos(em() * 26.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}
inline void tip(const std::string& text) { tip(text.c_str()); }

inline void helpMark(const char* text)
{
    ImGui::TextDisabled("(?)");
    tip(text);
}

inline void wrapped(const ImVec4& c, const std::string& text)
{
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

inline void dim(const std::string& text) { wrapped(colour(palette().textDim), text); }

inline float buttonWidth(const char* label)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    return ImGui::CalcTextSize(label, nullptr, true).x + 2 * st.FramePadding.x + st.ItemSpacing.x;
}

inline float browseWidth() { return nativeFileDialogAvailable() ? buttonWidth("Browse...") : 0.0f; }

// The next field takes the rest of the line but `trailing` (the buttons
// after it), and never less than a few characters.
inline void fillWidth(float trailing = 0.0f)
{
    ImGui::SetNextItemWidth(std::max(em() * 6.0f, ImGui::GetContentRegionAvail().x - trailing));
}

// A column of labels with their fields at one x. Below a width there is no
// room for both: the label goes above its field ("stacked").
struct Form {
    float x0 = 0, labelW = 0;
    bool  stacked = false;

    Form(std::initializer_list<const char*> labels)
    {
        const ImGuiStyle& st = ImGui::GetStyle();
        float w = 0;
        for (const char* l : labels) w = std::max(w, ImGui::CalcTextSize(l).x);
        x0 = ImGui::GetCursorPosX();
        labelW = w + ImGui::CalcTextSize(" (?)").x + 2 * st.ItemSpacing.x;
        stacked = ImGui::GetContentRegionAvail().x < labelW + em() * 24.0f;
    }
    void label(const char* text, const char* help = nullptr) const
    {
        if (!stacked) ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(text);
        if (help) { ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x); helpMark(help); }
        if (!stacked) ImGui::SameLine(x0 + labelW);
    }
    // A second line that belongs to the field above it.
    void under() const { if (!stacked) ImGui::SetCursorPosX(x0 + labelW); }
};

// A tick box whose label wraps instead of being cut at a narrow width.
inline bool wrappedCheckbox(const char* id, const std::string& label, bool* value)
{
    bool changed = ImGui::Checkbox(id, value);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(label.c_str());
    ImGui::PopTextWrapPos();
    // The words tick the box too, as a plain Checkbox's label does.
    if (ImGui::IsItemClicked()) { *value = !*value; changed = true; }
    return changed;
}

// The next radio button on the same line if it fits there, else on the next one.
inline void flow(const char* nextLabel)
{
    const ImGuiStyle& st = ImGui::GetStyle();
    const float w = ImGui::CalcTextSize(nextLabel).x + ImGui::GetFrameHeight() + st.ItemInnerSpacing.x;
    ImGui::SameLine(0.0f, em() * 1.2f);
    if (ImGui::GetContentRegionAvail().x < w) ImGui::NewLine();
}

// A bullet whose text wraps.
inline void bullet(const std::string& text)
{
    ImGui::Bullet();
    ImGui::SameLine();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
}

// "1 min 40 s", "45 s".
inline std::string duration(double seconds)
{
    const int s = static_cast<int>(std::lround(std::max(0.0, seconds)));
    return s >= 60 ? std::to_string(s / 60) + " min " + std::to_string(s % 60) + " s" : std::to_string(s) + " s";
}

// "140 KB", "800 KB", "32 MB".
inline std::string byteSize(unsigned long long bytes)
{
    if (bytes >= 10ull * 1024 * 1024) return std::to_string(bytes / (1024 * 1024)) + " MB";
    return std::to_string((bytes + 512) / 1024) + " KB";
}

// A step's title. `ready` 1: done, in green with a check; -1: something to
// do there, in amber with a mark (the tooltip says what); 0: neither.
inline void section(const char* number, const char* title, int ready = 0, const std::string& todo = {})
{
    ImGui::Spacing();
    std::string text = std::string(number) + "   " + title;
    if (ready > 0) text += "   " ICON_FA_CIRCLE_CHECK;
    else if (ready < 0) text += "   " ICON_FA_CIRCLE_EXCLAMATION;
    if (ready != 0) ImGui::PushStyleColor(ImGuiCol_Text, colour(ready > 0 ? palette().ok : palette().warn));
    ImGui::SeparatorText(text.c_str());
    if (ready != 0) ImGui::PopStyleColor();
    if (ready > 0) tip("Ready.");
    else if (ready < 0 && !todo.empty()) tip(todo);
}

// Whether a line of the server's events reports something that went wrong
// (its own words: "Cannot open ...", "... failed", "... refused", a damaged
// message, a request given up).
inline bool eventIsError(const std::string& line)
{
    std::string l = line;
    for (char& c : l) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (const char* w : {"cannot ", "can't ", "error", "failed", "refused", "damaged", "given up", "gave up",
                          "not found", "timed out", "timeout"})
        if (l.find(w) != std::string::npos) return true;
    return false;
}

// One numbered step: the number in the accent colour, the text wrapped
// beside it. What follows the step is drawn by the caller, indented by
// stepIndent() to stay under the text.
inline float stepIndent() { return em() * 1.7f; }

inline void step(int n, const std::string& text)
{
    const float x = ImGui::GetCursorPosX();
    ImGui::TextColored(colour(palette().accent), "%d.", n);
    ImGui::SameLine(x + stepIndent());
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
}

// The button that IS the step (send the start-up program, play a file):
// in the accent colour and taller than the small ones around it, so that
// it is not mistaken for a "Copy these lines".
inline bool primaryButton(const char* label)
{
    const ImVec4 a = colour(palette().accent);
    const auto shade = [&](float k) { return ImVec4(a.x * k, a.y * k, a.z * k, 1.0f); };
    ImGui::PushStyleColor(ImGuiCol_Button, shade(0.55f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, shade(0.70f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, shade(0.85f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
    const ImVec2 pad = ImGui::GetStyle().FramePadding;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(pad.x * 2.0f, pad.y * 1.8f));
    const bool clicked = ImGui::Button(label);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    return clicked;
}

// What to type on the Apple II: each line in the fixed-pitch font with what
// it is beside it, in a frame, and a button that copies the keystrokes —
// `keys`, the real ones: a Return is "\n" and Ctrl-A is the control
// character itself ($01), not the word, so that pasting them types the
// command. With `offerType` (the Apple II inside POM2) a second button types
// them there; true when it was clicked.
inline bool keysBox(const char* id, const std::vector<std::pair<std::string, std::string>>& rows,
                    const std::string& keys, bool offerType = false)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    if (ImGui::BeginChild(id, ImVec2(0, 0),
                          ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding |
                              ImGuiChildFlags_Borders)) {
        if (ImGui::BeginTable("keys", 2, ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableSetupColumn("type", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch);
            for (const auto& row : rows) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                { ScopedMonoFont mono; ImGui::TextUnformatted(row.first.c_str()); }
                ImGui::TableNextColumn();
                dim(row.second);
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    bool typed = false;
    if (offerType) {
        typed = ImGui::SmallButton((std::string("Type them on the Apple II in POM2##") + id).c_str());
        tip("Types these keys on the emulated Apple II's keyboard, Control keys and Returns included.");
        ImGui::SameLine();
    }
    const bool control = keys.find('\x01') != std::string::npos;
    if (ImGui::SmallButton((std::string(rows.size() == 1 ? "Copy this line##" : "Copy these lines##") + id).c_str()))
        ImGui::SetClipboardText(keys.c_str());
    tip(control ? "Copies the keystrokes, Ctrl-A as the real control character (not the word): "
                  "invisible in a note, but typed by a terminal or a program that pastes keys."
                : "Copies the lines as text, to paste into a note or a message. On a real Apple "
                  "II they still have to be typed on its own keyboard.");
    return typed;
}

inline std::string capitalised(std::string text)
{
    if (!text.empty()) text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    return text;
}

// A path cut from the LEFT to fit `width` pixels: what the user knows a file
// or a folder by is its end (".../adtpro/disks", "LETTERS.PO"), not the
// start every path of the computer shares.
inline std::string pathTail(const std::string& path, float width)
{
    if (ImGui::CalcTextSize(path.c_str()).x <= width) return path;
    std::vector<std::string> parts;
    for (const auto& part : fsPath(path)) {
        const std::string p = utf8(part);
        if (!p.empty() && p != "/" && p != "\\") parts.push_back(p);
    }
    std::string shown = parts.empty() ? path : parts.back();
    for (std::size_t i = parts.size() >= 2 ? parts.size() - 1 : 0; i-- > 0;) {
        const std::string longer = parts[i] + "/" + shown;
        if (ImGui::CalcTextSize(("\xE2\x80\xA6/" + longer).c_str()).x > width) break;
        shown = longer;
    }
    return "\xE2\x80\xA6/" + shown;
}

// [C] ADTPro's client @ 3580637b, prodos/serial/serconfigpro.asm: BAUD RATE
// offers 19200 and 115200, nothing else.
inline constexpr const char* kHelpSpeed =
    "How fast the two machines talk, in bits per second (baud). It must be the BAUD RATE set "
    "in ADTPro on the Apple II (press G there). ADTPro offers 115200, the fastest, and 19200: "
    "choose 19200 if transfers fail. The other speeds are for other programs.";
inline constexpr const char* kHelpOpen =
    "ADTPro has no password: whoever can reach the server can read and write the disk folder "
    "and the files of step 2 while it runs. So POM2 answers this computer only, unless you "
    "choose otherwise.";
inline constexpr const char* kHelpVsDrive =
    "ADTPro's VSDrive: a file on this computer behaves as a disk drive of the Apple II, over "
    "the cable. The Apple II reads and writes the file as if it were a disk. ProDOS volumes "
    "only (.po, .hdv, .2mg).";
inline constexpr const char* kHelpSpeediboot =
    "ADTPro's Speediboot: the Apple II is given a small program through its serial port, "
    "which then loads ProDOS and ADTPro over the cable. Nothing is needed on the Apple II's "
    "side but the cable.";
inline constexpr const char* kHelpUntried =
    "This server passes POM2's own tests against the ADTPro program, on every cable, but "
    "nobody has used it with a real Apple II yet. If you do, whether it works or not, the "
    "lines of Recent events (Copy the events) tell what happened.";

} // namespace pom2::adtui

#endif // POM2_ADTPRO_SERVER_WIDGETS_H
