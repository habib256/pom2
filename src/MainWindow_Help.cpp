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
#include "Apple2Display.h"
#include "BugReportUrl.h"
#include "ShortcutHelpSection.h"
#include "SystemProfile.h"
#include "Version.h"
#include "imgui.h"
#include "imgui_internal.h"

#include <string>
#include <utility>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include "ChildProcess.h"
#include "UnsavedMediaNotice_ImGui.h"
#include "Utf8Path.h"
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;

namespace {
// xdg-open, detached: a double fork, so nothing waits for the browser, in a
// new session, with every descriptor above stdio closed. ImGui's opener
// closes none, and nothing in POM2 opens its sockets with SOCK_CLOEXEC: the
// browser would keep the AI-control (6503) and FujiNet (1985) listeners
// bound after POM2 quits (ChildProcess.cpp, trap 2). ChildProcess itself
// does not fit: it ends its child's process group, the browser with it.
// False when nothing could be started (no xdg-open, no fork).
bool openUrlDetached(const std::string& url)
{
    // Everything the children use is made before fork: after it, only
    // async-signal-safe calls (execve on a path resolved here, not execvp).
    const std::string opener = pom2::ChildProcess::findOnPath("xdg-open");
    if (opener.empty()) return false;   // the link is on the clipboard already
    const char* argv[] = {opener.c_str(), url.c_str(), nullptr};
    std::vector<std::string> environment = pom2::hostProgramEnvironment();
    std::vector<char*> envp;
    for (auto& entry : environment) envp.push_back(entry.data());
    envp.push_back(nullptr);
    const long openMax = ::sysconf(_SC_OPEN_MAX);
    const int maxFd = openMax > 0 && openMax < 65536 ? static_cast<int>(openMax) : 65536;
    const pid_t child = ::fork();
    if (child < 0) return false;
    if (child == 0) {
        ::setsid();
        if (::fork() != 0) ::_exit(0);   // the grandchild is adopted by init
        bool closed = false;
#if defined(SYS_close_range)
        closed = ::syscall(SYS_close_range, 3u, ~0u, 0u) == 0;
#endif
        for (int fd = 3; !closed && fd < maxFd; ++fd) ::close(fd);
        ::execve(argv[0], const_cast<char* const*>(argv), envp.data());
        ::_exit(127);
    }
    int status = 0;
    while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {}   // the first child exits at once
    return true;
}
} // namespace
// The same opener for a FOLDER (UnsavedMediaNotice_ImGui.cpp): xdg-open on a
// directory starts a file manager, which may stay in the foreground too.
bool pom2::openHostPathDetached(const std::string& path) { return openUrlDetached(path); }
#endif

void MainWindow::openShortcutHelp()
{
    const ImGuiWindow* focused = ImGui::GetCurrentContext()->NavWindow;
    shortcutHelpPanel_ = pom2::shortcutHelpPanelName(focused ? focused->RootWindow->Name : "");
    shortcutHelpRequested_ = true;
}

void MainWindow::renderShortcutHelp()
{
    constexpr auto title = "Keyboard shortcuts";
    const bool requested = std::exchange(shortcutHelpRequested_, false);
    if (kioskMode()) {
        if (ImGui::BeginPopupModal(title)) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        return;
    }
    const bool close = requested && ImGui::IsPopupOpen(title);
    if (requested && !close && !ImGui::GetTopMostPopupModal()) ImGui::OpenPopup(title);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    bool open = true;
    if (!ImGui::BeginPopupModal(title, &open, ImGuiWindowFlags_AlwaysAutoResize |
                                            ImGuiWindowFlags_NoSavedSettings)) return;

    using Section = pom2::ShortcutHelpSection;
    switch (pom2::shortcutHelpSection(shortcutHelpPanel_)) {
    case Section::Debugger:
        ImGui::TextUnformatted("Debugger");
        ImGui::BulletText("Shift+F7  Step back     Ctrl+F7  Run back");
        ImGui::BulletText("Ctrl+Space  Step over     Shift+Space  Step out");
        ImGui::BulletText("Ctrl+Down  Run to cursor     Tab  Follow the PC");
        break;
    case Section::Disks:
        ImGui::TextUnformatted("Disks");
        ImGui::BulletText("F2  Change a floppy disk without rebooting");
        ImGui::BulletText("Right-click a library image for more mount options");
        break;
    case Section::DiskInspector:
        ImGui::TextUnformatted("Disk Inspector");
        ImGui::BulletText("View disk  Follow the head and the read/write trail");
        ImGui::BulletText("Timing  Pick a WOZ FLUX track and hover a bar for its interval");
        ImGui::BulletText("Refresh  Capture the disk again after writes");
        break;
    case Section::Screen:
        ImGui::TextUnformatted("Apple II Screen");
        ImGui::BulletText("Ctrl+V  Paste clipboard text into the Apple II");
        ImGui::BulletText("Ctrl+Alt+G  Toggle Mouse Card capture");
        break;
    case Section::MemoryViewer: {
        ImGui::TextUnformatted("Memory Viewer");
        const char* modifier = ImGui::GetIO().ConfigMacOSXBehaviors ? "Cmd" : "Ctrl";
        ImGui::BulletText("%s+G  Go to address     %s+F  Find", modifier, modifier);
        ImGui::BulletText("Arrow keys  Move     Page Up / Down  Scroll");
        break;
    }
    case Section::Rewind:
        ImGui::TextUnformatted("Rewind");
        ImGui::BulletText("Enable Record, then hold F6 to rewind");
        ImGui::BulletText("Release F6 to continue from the rewound point");
        break;
    case Section::None:
        break;
    }

    static constexpr const char* actions[] = {
        "Keyboard shortcuts / game menu in fullscreen",
        "Change a floppy disk (GUI and fullscreen)",
        "Pause / Resume",
        "Toggle 1x / last speed",
#ifdef __EMSCRIPTEN__
        "Browser refresh (use Run To Cursor in the Debugger)",
#else
        "Run to cursor (Debugger)",
#endif
        "Hold to rewind",
        "Step one instruction (Debugger)",
        "Step over (Debugger)",
        "Save screenshot",
        "Toggle fullscreen (also Ctrl+Alt+F)",
        "Soft reset (Ctrl-Reset)",
        "Hard reset",
    };
    if (ImGui::BeginTable("##function_keys", 2, ImGuiTableFlags_SizingFixedFit)) {
        for (int i = 0; i < 12; ++i) {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("F%d", i + 1);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(actions[i]);
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Shift+F2   On-screen keyboard in fullscreen");
    ImGui::TextDisabled("The Debugger and the other developer tools: View > Advanced tools");
    if (ImGui::Button("Close") || close || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// Help > Report a bug: a GitHub issue that already says which build it is
// about. Reports mixed the browser demo and the desktop packages.
void MainWindow::openBugReport()
{
    const auto& profile = pom2::profileConfig(activeProfile);
    const std::string mode = display ? Apple2Display::hiResModeName(display->getHiResMode()) : "?";
    const std::vector<pom2::BugReportFact> facts = bugReportFacts();
    const std::string url = pom2::bugReportUrl(POM2_VERSION_STRING, pom2::bugReportEdition(),
                                               std::string(profile.displayName), mode, facts);
    // The FULL report goes on the clipboard on every platform: the URL only
    // carries what fits in one, and pasting is the fallback when no browser
    // opens.
    const std::string fullReport = pom2::bugReportBody(POM2_VERSION_STRING, pom2::bugReportEdition(),
                                                       std::string(profile.displayName), mode, facts);
    ImGui::SetClipboardText(fullReport.c_str());
#if defined(__EMSCRIPTEN__)
    const std::string script = "window.open('" + url + "', '_blank', 'noopener')";
    emscripten_run_script(script.c_str());
    // A pop-up blocker can refuse it silently (noopener hides the result):
    // the link is on the clipboard too.
    tapeStatusMessage = "Opening the issue page; the full report is on the clipboard.";
    tapeStatusUntil = lastFrameTime + 8.0;
#elif defined(__linux__)
    // ImGui's opener waits for xdg-open, and xdg-open's generic mode runs the
    // browser in the foreground (Raspberry Pi OS): the window would stop
    // painting until the browser closes. Detached instead, with the link on
    // the clipboard in case nothing opens (bug hunt 2026-11-25).
    tapeStatusMessage = openUrlDetached(url)
        ? "Opening the issue page in your browser; the full report is on the clipboard."
        : "No browser could be opened: the report is on the clipboard, paste it in a new issue at github.com/habib256/pom2.";
    tapeStatusUntil = lastFrameTime + 8.0;
#else
    ImGuiPlatformIO& io = ImGui::GetPlatformIO();
    const bool opened = io.Platform_OpenInShellFn &&
                        io.Platform_OpenInShellFn(ImGui::GetCurrentContext(), url.c_str());
    tapeStatusMessage = opened
        ? "Opening the issue page in your browser; the full report is on the clipboard."
        : "No browser could be opened: the report is on the clipboard, paste it in a new issue at github.com/habib256/pom2.";
    tapeStatusUntil = lastFrameTime + 8.0;
#endif
}
