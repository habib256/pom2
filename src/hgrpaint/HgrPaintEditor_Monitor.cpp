// HgrPaintEditor_Monitor.cpp — the editor's page row, and its read-only
// page monitor.
//
// The monitor shows one video page as the machine holds it, live, while the
// program runs: HGR / GR / DHGR / DLGR like the editor, and TEXT too. It
// writes NOTHING — no byte, and no soft switch (the editor's own page
// buttons drive the machine's display so the screen follows the canvas; a
// monitor that did that would break the very double buffering it is there
// to watch). It can follow the page on screen, or the one behind it.
//
// Split shows two such views side by side, each with its own choice, for a
// program that changes mode or page during the frame: a point hovered in one
// is read at the same beam position in the other (the status lines; no mark
// is drawn on the pictures). (A rail along each view
// showing the lines the beam displayed from it was drawn and removed on
// 2026-11-29; its rule is still in PageMonitor.h.)
//
// Idea from French Touch's AppleWin fork (fenarinarsa, "page monitor",
// v1.29.15v100FT): a second view of the page a demo is drawing into while
// the other one is displayed.
//
// This file is portable (shared with POM1): everything machine-specific
// goes through IHgrPaintHost (liveVideo, the render* pipelines).

#include "HgrPaintEditor.h"
#include "PageMonitor.h"
#include "PaintLayout.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>

namespace {

struct PageBtn { const char* label; int mode; bool p2; const char* tip; };

// Modes: 0 HGR, 1 GR, 2 DHGR, 3 DLGR, 4 TEXT (the monitor only).
const PageBtn kPages[10] = {
    { "HGR",   0, false, "HIRES page 1 ($2000)" },
    { "HGR2",  0, true,  "HIRES page 2 ($4000)" },
    { "GR",    1, false, "Lo-res GR page 1 ($0400)" },
    { "GR2",   1, true,  "Lo-res GR page 2 ($0800)" },
    { "DHGR",  2, false, "Double hi-res page 1 (aux+main $2000)" },
    { "DHGR2", 2, true,  "Double hi-res page 2 (aux+main $4000)" },
    { "DLGR",  3, false, "Double lo-res page 1 (aux+main $0400)" },
    { "DLGR2", 3, true,  "Double lo-res page 2 (aux+main $0800)" },
    { "TEXT",  4, false, "Text page 1 ($0400; 80 columns when 80COL is on)" },
    { "TEXT2", 4, true,  "Text page 2 ($0800)" },
};

const char* modeName(int mode, bool col80)
{
    switch (mode) {
    case 0:  return "HGR";
    case 1:  return "GR";
    case 2:  return "DHGR";
    case 3:  return "DLGR";
    default: return col80 ? "TEXT80" : "TEXT40";
    }
}

const char* const kFollow[] = { "Page picked", "Page on screen", "Page behind" };

// The follow combo, as wide as its longest choice so the preview is never cut.
float followComboWidth()
{
    float w = 0.0f;
    for (const char* f : kFollow) w = std::max(w, ImGui::CalcTextSize(f).x);
    return w + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
}

// The page entries this host can show: the double modes need an aux bank,
// TEXT a text pipeline (and is the monitor's only).
bool pageShown(const PageBtn& b, bool dbl, bool text)
{
    return !((b.mode == 2 || b.mode == 3) && !dbl) && !(b.mode == 4 && !text);
}

// The mode and page a view shows: its own pick, or the page on screen /
// behind it.
void applyFollow(int follow, hgrpaint::VideoPage on, int& mode, bool& page2)
{
    if (follow == 0) return;
    mode  = on.mode;
    page2 = (follow == 1) ? on.page2 : !on.page2;
}

const char* pageLabel(int mode, bool page2)
{
    for (const PageBtn& b : kPages)
        if (b.mode == mode && b.p2 == page2) return b.label;
    return "?";
}

// One view's choice in the split, as ONE combo: follow the page on screen,
// the page behind it, or a page picked from the list (which stops following).
void viewCombo(const char* id, float w, int& follow, int& mode, bool& page2,
               bool dbl, bool text)
{
    ImGui::SetNextItemWidth(w);
    const char* preview = follow == 1 ? kFollow[1] : follow == 2 ? kFollow[2]
                                                                 : pageLabel(mode, page2);
    if (ImGui::BeginCombo(id, preview, ImGuiComboFlags_HeightLarge)) {
        for (int f = 1; f <= 2; ++f)
            if (ImGui::Selectable(kFollow[f], follow == f)) follow = f;
        ImGui::Separator();
        for (const PageBtn& b : kPages) {
            if (!pageShown(b, dbl, text)) continue;
            if (ImGui::Selectable(b.label, follow == 0 && mode == b.mode && page2 == b.p2)) {
                follow = 0; mode = b.mode; page2 = b.p2;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", b.tip);
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("What this view shows: the page on screen, the page behind it,\n"
                          "or one page picked from the list.");
}

} // namespace

void hgrpaint::HgrPaintEditor::renderPageButtons(layout::Flow& row)
{
    const bool dbl  = host && host->supportsDhgr();
    const bool text = monitor && host && host->supportsTextPages();
    auto shown = [&](const PageBtn& b) { return pageShown(b, dbl, text); };
    // Split: each view picks its own page above it, so the row has none.
    const bool pages = !(monitor && monSplit);
    // The pages are one group: together on a line when they fit.
    if (pages) {
        float w = 0.0f;
        int n = 0;
        for (const PageBtn& b : kPages)
            if (shown(b)) { w += layout::buttonWidth(b.label); ++n; }
        row.keep(w + ImGui::GetStyle().ItemSpacing.x * static_cast<float>(n - 1));
    }
    const int  curMode = monitor ? monMode
                                 : dlgrMode ? 3 : dhgrMode ? 2 : grMode ? 1 : 0;
    const bool curP2 = monitor ? monPage2 : page2;
    for (const PageBtn& b : kPages) {
        if (!pages || !shown(b)) continue;
        row.next(layout::buttonWidth(b.label));
        const bool sel = (curMode == b.mode && curP2 == b.p2);
        if (sel) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(58, 96, 150, 255));
        if (ImGui::Button(b.label)) {
            if (monitor) {
                // Picking a page stops following: the monitor stays on it.
                monMode = b.mode; monPage2 = b.p2; monFollow = 0;
            } else {
                switchPage(b.mode, b.p2);
                // Drive the live machine's soft switches to the picked page/mode
                // so the screen follows the editor. Done on every click (even
                // re-picking the current page) so it also re-asserts the display
                // if a program had left the machine in text/another page.
                if (host) {
                    if (b.mode == 2)      host->setDisplayModeDhgr(b.p2);
                    else if (b.mode == 3) host->setDisplayModeDlgr(b.p2);
                    else host->setDisplayMode(b.mode == 1, b.p2);
                }
            }
        }
        if (sel) ImGui::PopStyleColor();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(monitor ? "%s \xE2\x80\x94 show it (stops following)"
                                      : "%s \xE2\x80\x94 switch page/mode (clears undo history)",
                              b.tip);
    }

    // The Monitor switch (and, on, what it follows) after the pages: one
    // group, so the switch never sits alone on a line of its own.
    {
        const float sp = ImGui::GetStyle().ItemSpacing.x;
        float w = layout::checkboxWidth("Monitor");
        if (monitor) w += sp + layout::checkboxWidth("Split");
        if (monitor && !monSplit) w += sp + followComboWidth();
        row.keep(w);
    }
    row.next(layout::checkboxWidth("Monitor"));
    if (ImGui::Checkbox("Monitor", &monitor) && monitor) followLiveVideo();
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(
            "Read-only page monitor: a video page as the machine holds it, live,\n"
            "without writing a byte or a soft switch. It can follow the page on\n"
            "screen, or the one behind it (a double-buffered program's next frame).");

    if (monitor) {
        row.next(layout::checkboxWidth("Split"));
        if (ImGui::Checkbox("Split", &monSplit) && monSplit && !monSplitSeeded) seedSplitView();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip(
                "Two views side by side, each with its own page, for a program that\n"
                "changes mode or page during the frame.");
    }
    if (monitor && !monSplit) {
        const float w = followComboWidth();
        row.next(w);
        ImGui::SetNextItemWidth(w);
        ImGui::Combo("##monfollow", &monFollow, kFollow, 3);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Page on screen: what the machine displays now.\n"
                              "Page behind: the same mode, the other page \xE2\x80\x94 where a\n"
                              "double-buffered program draws its next frame.");
    }
}

void hgrpaint::HgrPaintEditor::followLiveVideo()
{
    IHgrPaintHost::LiveVideo v;
    monOnKnown = false;
    if (!host || !host->liveVideo(v)) {
        monScreen = "(this host does not report its video switches)";
        return;
    }
    // The rule, graded: hgrpaint::scannedVideoPage (HgrPaintModel.h).
    const VideoPage on = scannedVideoPage(v.text, v.hires, v.page2, v.col80,
                                          v.an3Off, v.store80, v.iie);
    const bool shownP2 = on.page2;
    const int  mode    = on.mode;
    monCol80   = v.iie && v.col80;
    monAltChar = v.altChar;

    char buf[128];
    std::snprintf(buf, sizeof buf, "On screen: %s page %d%s%s",
                  modeName(mode, monCol80), shownP2 ? 2 : 1,
                  (!v.text && v.mixed) ? " + 4 text lines" : "",
                  (v.iie && v.store80) ? " (80STORE: PAGE2 = aux)" : "");
    monScreen = buf;

    monOn = on;
    monOnKnown = true;
    applyFollow(monFollow, on, monMode, monPage2);
}

// B's first choice: the page behind the one on screen when A follows the
// screen (the double-buffering pair), else A's mode on the other page.
void hgrpaint::HgrPaintEditor::seedSplitView()
{
    monSplitSeeded = true;
    if (monFollow == 1) { monBFollow = 2; return; }
    monBFollow = 0;
    monBMode   = monMode;
    monBPage2  = !monPage2;
}

bool hgrpaint::HgrPaintEditor::renderMonitorPage(int mode, bool onPage2,
                                                 const std::vector<uint8_t>& memory,
                                                 const std::vector<uint8_t>* aux,
                                                 std::vector<uint32_t>& rgba, void*& tex)
{
    const bool lores = (mode == 1 || mode == 3 || mode == 4);
    const bool wide  = (mode == 2 || mode == 3) || (mode == 4 && monCol80);
    const uint16_t base = lores ? (onPage2 ? 0x0800 : 0x0400)
                                : (onPage2 ? 0x4000 : 0x2000);
    const size_t bytes = lores ? 0x400u : static_cast<size_t>(kHiresSize);

    // [main 8 KB][aux 8 KB]: the render pipelines read the first 1 KB of a
    // lo-res half, and the whole 8 KB of a hi-res one.
    monBuf.assign(2u * kHiresSize, 0);
    const bool haveAux = aux && aux->size() >= base + bytes;
    if (memory.size() >= base + bytes)
        std::copy(memory.begin() + base, memory.begin() + base + bytes, monBuf.begin());
    if (haveAux)
        std::copy(aux->begin() + base, aux->begin() + base + bytes,
                  monBuf.begin() + kHiresSize);

    const int w = wide ? 2 * kHiresWidth : kHiresWidth;
    rgba.assign(static_cast<size_t>(w) * kHiresHeight, 0xFF000000u);
    if (host) {
        const uint8_t* mainP = monBuf.data();
        const uint8_t* auxP  = monBuf.data() + kHiresSize;
        switch (mode) {
        case 0: host->renderHgrPage(mainP, rgba.data(), !ntscColor, false); break;
        case 1: host->renderHgrPage(mainP, rgba.data(), !ntscColor, true);  break;
        case 2: host->renderDhgrPage(auxP, mainP, rgba.data(), !ntscColor); break;
        case 3: host->renderDlgrPage(auxP, mainP, rgba.data(), !ntscColor); break;
        default:
            host->renderTextPage(mainP, haveAux ? auxP : nullptr, monCol80,
                                 monAltChar, rgba.data(), !ntscColor);
            break;
        }
        tex = host->uploadTexture(tex, rgba.data(), w, kHiresHeight, /*linear=*/false);
    }
    return haveAux;
}

void hgrpaint::HgrPaintEditor::renderMonitor(const std::vector<uint8_t>& memory,
                                             const std::vector<uint8_t>* aux)
{
    followLiveVideo();
    {
        layout::Flow row;
        renderPageButtons(row);
        row.next(layout::checkboxWidth("Colour"));
        ImGui::Checkbox("Colour", &ntscColor);
    }
    // What the machine shows and what this view shows: wrapped, never cut.
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    if (monSplit)
        ImGui::TextWrapped("%s  \xC2\xB7  read-only", monScreen.c_str());
    else
        ImGui::TextWrapped("%s  \xC2\xB7  showing %s page %d  \xC2\xB7  read-only", monScreen.c_str(),
                           modeName(monMode, monCol80), monPage2 ? 2 : 1);
    ImGui::PopStyleColor();
    ImGui::Separator();
    if (monSplit) { renderMonitorSplit(memory, aux); return; }

    const bool lores = (monMode == 1 || monMode == 3 || monMode == 4);
    const bool dbl   = (monMode == 2 || monMode == 3);
    const bool wide  = dbl || (monMode == 4 && monCol80);
    const uint16_t base = lores ? (monPage2 ? 0x0800 : 0x0400)
                                : (monPage2 ? 0x4000 : 0x2000);
    const bool haveAux = renderMonitorPage(monMode, monPage2, memory, aux, monRgba, monTex);
    if (dbl && !haveAux) ImGui::TextDisabled("(no aux bank on this machine)");

    // Fit the page to the window, 280 × 192 logical, square pixels.
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float  lineH = ImGui::GetTextLineHeightWithSpacing();
    const float  k = std::max(1.0f, std::min(avail.x / kHiresWidth,
                                             (avail.y - lineH) / kHiresHeight));
    const ImVec2 size(kHiresWidth * k, kHiresHeight * k);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    if (host && monTex) ImGui::Image(host->textureToImTexture(monTex), size);
    else                ImGui::Dummy(size);

    // The byte under the mouse: its address, its bank, its value.
    if (!ImGui::IsItemHovered()) return;
    const ImVec2 m = ImGui::GetIO().MousePos;
    const int lx = std::clamp(static_cast<int>((m.x - origin.x) / k), 0, kHiresWidth - 1);
    const int ly = std::clamp(static_cast<int>((m.y - origin.y) / k), 0, kHiresHeight - 1);
    // Byte column in the 40-byte grid, or the 80-cell grid of a double mode /
    // 80 columns (even cells from aux, odd from main — the order the
    // renderers use, Apple2Display::renderText80 / renderDhgr).
    const int col = wide ? (lx * 2) / 7 : lx / 7;
    const bool inAux = wide && (col % 2 == 0);
    const int byteCol = wide ? col / 2 : col;
    const int off = lores ? grBlockOffset(byteCol, ly / 4)
                          : (hgrRowAddress(ly) - kHiresBase) + byteCol;
    if (off < 0) return;
    const uint16_t addr = static_cast<uint16_t>(base + off);
    if (inAux && !haveAux) return;
    const std::vector<uint8_t>& src = inAux ? *aux : memory;
    if (addr >= src.size()) return;
    ImGui::SetTooltip("$%04X %s = $%02X\n%s %d, %s %d", addr, inAux ? "aux" : "main",
                      src[addr], lores ? "text row" : "line",
                      lores ? ly / 8 : ly, wide ? "cell" : "byte column", col);
}

// ── Split: two views side by side ──────────────────────────────────────────
// Each view: its name and its choice above, its rail on the left, the page at
// the SAME scale in both (so the rows line up), and under the pair one status
// line per view. Every size follows the font; the pair fits the window.
void hgrpaint::HgrPaintEditor::renderMonitorSplit(const std::vector<uint8_t>& memory,
                                                  const std::vector<uint8_t>* aux)
{
    struct View {
        const char* name; const char* id;
        int* follow; int* mode; bool* page2;
        std::vector<uint32_t>* rgba; void** tex;
        bool haveAux;
    };
    View views[2] = {
        { "A", "##monviewA", &monFollow,  &monMode,  &monPage2,  &monRgba,  &monTex,  false },
        { "B", "##monviewB", &monBFollow, &monBMode, &monBPage2, &monBRgba, &monBTex, false },
    };
    const bool dblOk  = host && host->supportsDhgr();
    const bool textOk = host && host->supportsTextPages();
    // Two pages and nothing else (owner, 2026-11-29): the rail along each
    // view, the crosshair and cell outline marking the hovered point in both,
    // and the two status lines under them were all built with the split and
    // removed the same day — a monitor shows the pages, unmarked; the Beam
    // Inspector above is where a point of the screen is read. The rules are
    // still in PageMonitor.h (`railAt`, `monitorCellAt`), tested, for a host
    // or a later view that wants them.

    // ── Geometry, before anything is drawn ──
    const ImGuiStyle& st = ImGui::GetStyle();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float gap     = std::floor(st.ItemSpacing.x * 2.0f);
    const float halfW   = std::floor((avail.x - gap) * 0.5f);
    const float headH   = ImGui::GetFrameHeight() + st.ItemSpacing.y;
    const float roomH   = avail.y - headH - st.ItemSpacing.y;
    const float k = std::max(0.25f, std::min(halfW / kHiresWidth, roomH / kHiresHeight));
    const ImVec2 size(std::floor(kHiresWidth * k), std::floor(kHiresHeight * k));
    const float labelW = std::max(ImGui::CalcTextSize("A").x, ImGui::CalcTextSize("B").x);
    const float comboW = std::min(followComboWidth(),
                                  std::max(ImGui::GetFrameHeight() * 2.0f,
                                           halfW - labelW - st.ItemSpacing.x));
    // A column is as wide as its picture (or its choice), so B sits next to A
    // when the height is what limits the scale.
    const float colW = std::min(halfW, std::max(size.x, labelW + st.ItemSpacing.x + comboW));

    for (int i = 0; i < 2; ++i) {
        View& v = views[i];
        const float x = start.x + static_cast<float>(i) * (colW + gap);
        ImGui::SetCursorScreenPos(ImVec2(x, start.y));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(v.name);
        ImGui::SameLine();
        viewCombo(v.id, comboW, *v.follow, *v.mode, *v.page2, dblOk, textOk);
        if (monOnKnown) applyFollow(*v.follow, monOn, *v.mode, *v.page2);
        v.haveAux = renderMonitorPage(*v.mode, *v.page2, memory, aux, *v.rgba, *v.tex);

        const ImVec2 at(x, start.y + headH);
        monViewAt[i] = at;
        ImGui::SetCursorScreenPos(at);
        if (host && *v.tex) ImGui::Image(host->textureToImTexture(*v.tex), size);
        else                ImGui::Dummy(size);
    }
    monViewSize = size;
}
