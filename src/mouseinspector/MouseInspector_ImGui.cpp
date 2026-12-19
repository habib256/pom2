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

#include "MouseInspector_ImGui.h"
#include "Logger.h"
#include <algorithm>

#include "imgui.h"

namespace pom2 {
void drawMouseInspector(const MouseInspectorHost& host, const MouseCoordinator::Snapshot& mouse,
                        MouseInspectorLog log)
{
    const float widgetW = host.screenMax.x - host.screenMin.x;
    const float widgetH = host.screenMax.y - host.screenMin.y;
    const double hostLocalX = host.hostX - double(host.screenMin.x);
    const double hostLocalY = host.hostY - double(host.screenMin.y);
    const bool hostInside =
        widgetW > 0.0f && widgetH > 0.0f &&
        host.hostX >= double(host.screenMin.x) &&
        host.hostX <= double(host.screenMax.x) &&
        host.hostY >= double(host.screenMin.y) &&
        host.hostY <= double(host.screenMax.y);
    const double fracX = widgetW > 0.0f ? hostLocalX / double(widgetW) : 0.0;
    const double fracY = widgetH > 0.0f ? hostLocalY / double(widgetH) : 0.0;
    // Apple-cursor pixels per host pixel — what onMouseMove uses to scale
    // host deltas to MCU 8-bit counts. Always derived from the constant
    // kWidth/kHeight (the widget is rendered at that aspect, not at the
    // current display resolution — see the comment in onMouseMove).
    const double sxRatio =
        widgetW > 0.0f ? double(host.logicalWidth)  / double(widgetW) : 0.0;
    const double syRatio =
        widgetH > 0.0f ? double(host.logicalHeight) / double(widgetH) : 0.0;

    const char* model = mouse.appleWinActive() ? "AppleWin HLE" :
        mouse.iicPlugged ? "Apple //c IOU" : mouse.mamePlugged ? "AppleMouse card" : "No mouse card";
    ImGui::TextWrapped("%s · %s · Button %s", model,
                       host.grabbed ? "Captured" : hostInside ? "Over Apple II screen" : "Outside Apple II screen",
                       host.buttonHeld ? "down" : "up");

    const auto& hle = mouse.appleWin;
    const auto& iic = mouse.iic;
    const bool knownClamp = mouse.appleWinActive() || (mouse.iicPlugged && iic.clampKnown);
    const int minX = mouse.appleWinActive() ? hle.iMinX : iic.minX;
    const int maxX = mouse.appleWinActive() ? hle.iMaxX : iic.maxX;
    const int minY = mouse.appleWinActive() ? hle.iMinY : iic.minY;
    const int maxY = mouse.appleWinActive() ? hle.iMaxY : iic.maxY;
    const int appleX = mouse.appleWinActive() ? hle.iX : mouse.holes.x();
    const int appleY = mouse.appleWinActive() ? hle.iY : mouse.holes.y();

    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 area(width, std::min(width * 0.62f, ImGui::GetFontSize() * 13.0f));
    const bool canDraw = area.x >= 12 && area.y >= 12;
    const bool withinClamp = knownClamp && maxX > minX && maxY > minY &&
        appleX >= minX && appleX <= maxX && appleY >= minY && appleY <= maxY;
    const bool showHost = canDraw && hostInside && !host.grabbed;
    const bool showApple = canDraw && withinClamp;
    if (canDraw) {
        const ImVec2 top = ImGui::GetCursorScreenPos();
        const ImVec2 bottom(top.x + area.x, top.y + area.y);
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(top, bottom, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f);
        draw->AddRect(top, bottom, ImGui::GetColorU32(ImGuiCol_Border), 4.0f);
        const auto point = [&](double x, double y) {
            return ImVec2(top.x + 6 + float(std::clamp(x, 0.0, 1.0)) * (area.x - 12),
                          top.y + 6 + float(std::clamp(y, 0.0, 1.0)) * (area.y - 12));
        };
        if (showHost)
            draw->AddCircle(point(fracX, fracY), 5.0f, IM_COL32(115, 200, 255, 255), 0, 2.0f);
        if (showApple)
            draw->AddCircleFilled(point((double(appleX) - minX) / (double(maxX) - minX),
                                        (double(appleY) - minY) / (double(maxY) - minY)),
                                  3.5f, IM_COL32(255, 185, 88, 255));
        ImGui::Dummy(area);
    }
    if (showHost || showApple) {
        ImGui::TextWrapped("%s%s%s", showHost ? "Blue ring · Host position" : "",
                           showHost && showApple ? "   " : "",
                           showApple ? "Amber dot · Apple position in clamp range" : "");
    } else if (host.grabbed) {
        ImGui::TextDisabled("Relative input while captured");
    } else if (canDraw && !hostInside) {
        ImGui::TextDisabled("Move the pointer over the Apple II screen");
    }
    ImGui::TextWrapped("Input counters X %u · Y %u", host.counterX, host.counterY);
    if (mouse.plugged()) ImGui::TextWrapped("%s X %d · Y %d%s",
        mouse.appleWinActive() ? "Apple cursor" : "Firmware coordinates", appleX, appleY,
        mouse.iicPlugged && !iic.settled ? " (awaiting firmware update)" :
        knownClamp && maxX > minX && maxY > minY && !withinClamp ? " (outside clamp range)" : "");

    const bool showDetails = ImGui::TreeNode("Details");
    if (showDetails) {
        // ── Host cursor ────────────────────────────────────────────────────
        if (ImGui::CollapsingHeader("Host cursor")) {
            ImGui::Text("Window coords : (%.1f, %.1f)", host.hostX, host.hostY);
            ImGui::Text("Widget-local  : (%.1f, %.1f)", hostLocalX, hostLocalY);
            ImGui::Text("Fraction      : (%.3f, %.3f)", fracX, fracY);
            ImGui::Text("Button held   : %s", host.buttonHeld ? "YES" : "no");
            ImGui::TextColored(
                hostInside ? ImVec4(0.4f, 1.0f, 0.4f, 1.0f)
                           : ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                "Inside Apple II Screen widget: %s", hostInside ? "YES" : "no");
            // Captured, "Window coords" above is GLFW's *virtual* unbounded
            // position — it walks past the window edges and the widget-local /
            // fraction rows below it stop meaning anything. Say so rather than
            // letting the numbers read as a bug.
            ImGui::TextColored(
                host.grabbed ? ImVec4(0.4f, 1.0f, 0.4f, 1.0f)
                              : ImVec4(0.6f, 0.6f, 0.6f, 1.0f),
                "Pointer captured (grab)     : %s",
                host.grabbed ? "YES — coords above are virtual" : "no");
        }

        // ── Apple II Screen widget rect ───────────────────────────────────
        if (ImGui::CollapsingHeader("Apple II Screen widget")) {
            ImGui::Text("Rect min      : (%.1f, %.1f)", host.screenMin.x, host.screenMin.y);
            ImGui::Text("Rect max      : (%.1f, %.1f)", host.screenMax.x, host.screenMax.y);
            ImGui::Text("Size          : %.1f x %.1f host px", widgetW, widgetH);
            ImGui::Text("Display res   : %d x %d (kWidth=%d kHeight=%d)",
                        host.displayWidth, host.displayHeight, host.logicalWidth, host.logicalHeight);
            ImGui::Text("Apple px/host : %.4f x %.4f (used by onMouseMove)",
                        sxRatio, syRatio);
        }

        // ── MouseCard 8-bit running counter (MainWindow side) ─────────────
        if (ImGui::CollapsingHeader("MouseCard input (8-bit counter)",
                                    ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Text("Apple counter : (%3u, %3u)  [0x%02X, 0x%02X]",
                        host.counterX, host.counterY, host.counterX, host.counterY);
            ImGui::Text("Sub-pixel acc : (%.3f, %.3f)",
                        host.subX, host.subY);
            const char* cardName =
                mouse.appleWinActive() ? "AppleWin HLE (mouseaw)" :
                mouse.iicPlugged ? "Apple //c IOU (native firmware)" :
                mouse.mamePlugged     ? "MAME-faithful (mouse)" :
                                                 "(no card plugged)";
            ImGui::Text("Active card   : %s", cardName);
        }

        // ── AppleWin HLE card-internal state ──────────────────────────────
        if (mouse.appleWinActive()) {
            if (ImGui::CollapsingHeader("AppleWin HLE — firmware state",
                                        ImGuiTreeNodeFlags_DefaultOpen)) {
                const auto& s = mouse.appleWin;
                ImGui::Text("Clamp X       : [%d .. %d]", s.iMinX, s.iMaxX);
                ImGui::Text("Clamp Y       : [%d .. %d]", s.iMinY, s.iMaxY);
                ImGui::Text("Cursor iX/iY  : (%d, %d)", s.iX, s.iY);
                ImGui::Text("Read   nX/nY  : (%d, %d)  (last MOUSE_READ snap)",
                            s.nX, s.nY);
                ImGui::Text("Buttons curr  : btn0=%d btn1=%d   prev: btn0=%d btn1=%d",
                            s.bBtn0, s.bBtn1, s.bPrevBtn0, s.bPrevBtn1);
                ImGui::Text("MODE  ($00)   : 0x%02X  on=%d intMove=%d intBtn=%d intVBL=%d",
                            s.byMode,
                            (s.byMode & 0x01) ? 1 : 0,
                            (s.byMode & 0x02) ? 1 : 0,
                            (s.byMode & 0x04) ? 1 : 0,
                            (s.byMode & 0x08) ? 1 : 0);
                ImGui::Text("STATE byte    : 0x%02X  curBtn0=%d curBtn1=%d moved=%d",
                            s.byState,
                            (s.byState & 0x80) ? 1 : 0,
                            (s.byState & 0x10) ? 1 : 0,
                            (s.byState & 0x20) ? 1 : 0);
                const char* cmdName = "(unknown)";
                switch (s.lastCmd & 0xF0) {
                    case 0x00: cmdName = "MOUSE_SET";   break;
                    case 0x10: cmdName = "MOUSE_READ";  break;
                    case 0x20: cmdName = "MOUSE_SERV";  break;
                    case 0x30: cmdName = "MOUSE_CLEAR"; break;
                    case 0x40: cmdName = "MOUSE_POS";   break;
                    case 0x50: cmdName = "MOUSE_INIT";  break;
                    case 0x60: cmdName = "MOUSE_CLAMP"; break;
                    case 0x70: cmdName = "MOUSE_HOME";  break;
                    case 0x90: cmdName = "MOUSE_TIME";  break;
                }
                ImGui::Text("Last cmd byte : 0x%02X (%s)  buffPos=%d dataLen=%d",
                            s.lastCmd, cmdName, s.buffPos, s.dataLen);
                ImGui::Text("PIA latches   : A=0x%02X  B=0x%02X", s.by6821A, s.by6821B);
            }
        } else if (mouse.iicPlugged) {
            ImGui::TextWrapped("Native //c IOU mouse: system ROM, edge detection and hardware interrupts.");
        } else if (mouse.mamePlugged) {
            if (ImGui::CollapsingHeader("MAME-faithful — card state",
                                        ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::TextDisabled(
                    "Firmware position lives inside the 68705P3 MCU RAM —");
                ImGui::TextDisabled(
                    "use the screen-hole readout below for the cursor state.");
            }
        }

        // ── AppleMouse firmware screen holes (per Apple II Mouse FAQ) ─────
        if (ImGui::CollapsingHeader("Screen holes (AppleMouse firmware)",
                                    ImGuiTreeNodeFlags_DefaultOpen)) {
            const int activeSlot = mouse.slot > 0 ? mouse.slot : 0;
            if (activeSlot < 1 || activeSlot > 7) {
                ImGui::TextDisabled("(no mouse card plugged)");
            } else {
                const auto& holes = mouse.holes;
                const int holeXlo = holes.xLo, holeXhi = holes.xHi;
                const int holeYlo = holes.yLo, holeYhi = holes.yHi;
                const int holeMode = holes.mode, holeStatus = holes.status;
                const int holeX = holes.x();
                const int holeY = holes.y();
                ImGui::Text("Slot          : %d", activeSlot);
                ImGui::Text("X = $%04X     : %d  (lo $%04X=0x%02X  hi $%04X=0x%02X)",
                            0x0478 + activeSlot, holeX,
                            0x0478 + activeSlot, holeXlo,
                            0x0578 + activeSlot, holeXhi);
                ImGui::Text("Y = $%04X     : %d  (lo $%04X=0x%02X  hi $%04X=0x%02X)",
                            0x04F8 + activeSlot, holeY,
                            0x04F8 + activeSlot, holeYlo,
                            0x05F8 + activeSlot, holeYhi);
                ImGui::Text("Mode  $%04X   : 0x%02X (bit0=mouseOn=%d)",
                            0x07F8 + activeSlot, holeMode, holeMode & 0x01);
                ImGui::Text("Status $%04X  : 0x%02X (bit7=btnDown bit5=moved)",
                            0x0778 + activeSlot, holeStatus);
            }
        }

        // ── CSV logging ───────────────────────────────────────────────────
        ImGui::Separator();
        const bool logging = log.stream != nullptr;
        if (!logging) {
            if (ImGui::Button("Start logging to CSV")) {
                log.path = "mouse_inspector.csv";
                log.stream =
                    std::make_unique<std::ofstream>(log.path);
                if (*log.stream) {
                    *log.stream
                        << "t_s,hostX,hostY,inside,widgetMinX,widgetMinY,"
                           "widgetW,widgetH,appleCntX,appleCntY,btn,"
                           "awIX,awIY,awMinX,awMaxX,awMinY,awMaxY,"
                           "awMode,awState,holeX,holeY,holeMode\n";
                    log.lastTime = 0.0;
                    pom2::log().info("MouseInspector",
                        "Logging to " + log.path);
                } else {
                    log.stream.reset();
                    pom2::log().warn("MouseInspector",
                        "Cannot open " + log.path);
                }
            }
        } else {
            if (ImGui::Button("Stop logging")) {
                log.stream.reset();
                pom2::log().info("MouseInspector",
                    "Stopped logging to " + log.path);
            }
            ImGui::SameLine();
            ImGui::TextDisabled("→ %s", log.path.c_str());
        }
        ImGui::TextDisabled(
            "CSV row per ~33 ms (panel-driven); flushed after each row.");

        ImGui::TreePop();
    } else if (log.stream) {
        ImGui::TextDisabled("CSV recording active");
        ImGui::SameLine();
        if (ImGui::SmallButton("Stop")) log.stream.reset();
    }

    // Rate-limit to ~30 Hz so a 5-minute capture stays small. Use
    // ImGui's frame time (monotonic, decoupled from emulated CPU
    // cycles) — the panel is paced by the UI loop, not the worker.
    if (log.stream) {
        const double now = ImGui::GetTime();
        if (now - log.lastTime >= 1.0 / 30.0) {
            log.lastTime = now;
            const int holeX = mouse.holes.x();
            const int holeY = mouse.holes.y();
            const int holeMode = mouse.holes.mode;
            const auto& s = mouse.appleWin;
            auto& os = *log.stream;
            os << now << ','
               << host.hostX << ',' << host.hostY << ','
               << (hostInside ? 1 : 0) << ','
               << host.screenMin.x << ',' << host.screenMin.y << ','
               << widgetW << ',' << widgetH << ','
               << int(host.counterX) << ',' << int(host.counterY) << ','
               << (host.buttonHeld ? 1 : 0) << ','
               << s.iX << ',' << s.iY << ','
               << s.iMinX << ',' << s.iMaxX << ','
               << s.iMinY << ',' << s.iMaxY << ','
               << int(s.byMode) << ',' << int(s.byState) << ','
               << holeX << ',' << holeY << ',' << holeMode << '\n';
            os.flush();
        }
    }
}

} // namespace pom2
