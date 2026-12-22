// POM2 — GPL-3.0-or-later
#include "SessionFilePicker.h"
#include "NativeFileDialog.h"
#include "Utf8Path.h"
#include "BrowserFiles.h"
#include "imgui.h"

#include <cstdio>
#include <filesystem>
#include <system_error>

namespace pom2 {
void SessionFilePicker::open(bool save)
{
    save_ = save; opening_ = true; closing_ = false; replacing_ = false;
    error_.clear();
#ifdef __EMSCRIPTEN__
    if (!save) {
        opening_ = false;
        chooseBrowserFile(BrowserFileKind::Session);
        return;
    }
    if (!path_[0]) setPath("/tmp/session.pom2session");
#else
    if (!path_[0]) setPath("session.pom2session");
#endif
}
bool SessionFilePicker::setPath(const std::string& path)
{
    if (path.size() >= path_.size()) {
        path_[0] = 0;
        error_ = "The selected path is too long. Choose a shorter path.";
        return false;
    }
    std::snprintf(path_.data(), path_.size(), "%s", path.c_str());
    return true;
}
void SessionFilePicker::complete(bool ok, const std::string& error, bool nameTaken)
{
    closing_ = ok;
    replacing_ = !ok && save_ && nameTaken;
    error_ = replacing_ ? std::string{} : error;
}
std::optional<SessionFileSelection> SessionFilePicker::submit(bool replace)
{
    if (!path_[0]) return {};
    auto path = pom2::fsPath(path_.data());
    // Native save panels do not all append the selected extension.
    if (save_ && path.extension().empty()) {
        path += ".pom2session";
        if (!setPath(pom2::utf8(path))) return {};
    }
    std::error_code ec;
    if (save_ && !replace && std::filesystem::exists(std::filesystem::symlink_status(path, ec))) {
        replacing_ = true;
        return {};
    }
    SessionFileSelection selection{save_, pom2::utf8(path)};
    selection.recordPaths = recordPaths_;
    selection.reopenDisks = reopenDisks_;
    selection.replaceDebugger = replaceDebugger_;
    selection.replaceExisting = replace;
    return selection;
}

namespace {
const char* kRecordPathsTip =
    "Write in the session the path of each disk image the drives hold,\n"
    "so that \"Reopen the source disks\" can put the files back later.\n"
    "A path is a full path on this computer - your user name and your\n"
    "folders: untick it for a session you will give to someone.";
const char* kReplaceDebuggerTip =
    "Opening a session restores its breakpoints, watches and symbol files\n"
    "when the debugger holds none. Tick this to let them replace the ones\n"
    "you have now (otherwise yours are kept, and the status line says so).";
const char* kReopenDisksTip =
    "Put back in each drive the disk image file the session was saved\n"
    "with, as if you changed the disk: a rebuilt image is read as it is\n"
    "now, and the guest's writes go to that file. A file that is missing\n"
    "leaves the session's own copy in the drive. Unticked, a session always\n"
    "gives the same machine.";
}

void SessionFilePicker::renderMenuOptions()
{
    ImGui::MenuItem("  Record disk paths in saved sessions", nullptr, &recordPaths_);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kRecordPathsTip);
    ImGui::MenuItem("  Reopen the source disks when opening one", nullptr, &reopenDisks_);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kReopenDisksTip);
    ImGui::MenuItem("  Session breakpoints replace mine", nullptr, &replaceDebugger_);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kReplaceDebuggerTip);
}

void SessionFilePicker::renderTick()
{
    if (save_) {
        ImGui::Checkbox("Record the disk image paths", &recordPaths_);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kRecordPathsTip);
    } else {
        ImGui::Checkbox("Reopen the source disks", &reopenDisks_);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kReopenDisksTip);
        ImGui::SameLine();
        ImGui::Checkbox("Its breakpoints replace mine", &replaceDebugger_);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kReplaceDebuggerTip);
    }
}
std::optional<SessionFileSelection> SessionFilePicker::render()
{
#ifdef __EMSCRIPTEN__
    if (opening_) {
        opening_ = false;
        return SessionFileSelection{true, "/tmp/session.pom2session"};
    }
    if (error_.empty()) return {};
    ImGui::OpenPopup("Session export");
    std::optional<SessionFileSelection> selected;
    if (ImGui::BeginPopupModal("Session export", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", error_.c_str());
        if (ImGui::Button("Retry")) {
            selected = SessionFileSelection{true, "/tmp/session.pom2session"};
            error_.clear(); ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) { error_.clear(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    return selected;
#else
    bool submitPicked = false;
    if (opening_) {
        opening_ = false;
        if (nativeFileDialogAvailable()) {
            const auto previous = pom2::fsPath(path_.data());
            std::string picked;
            const auto result = nativeFileDialog(save_, save_ ? "Save session" : "Open session",
                "pom2session", pom2::utf8(previous.parent_path()),
                save_ ? pom2::utf8(previous.filename()) : "", picked);
            if (result == FileDialogResult::Cancelled) return {};
            if (result == FileDialogResult::Selected) submitPicked = setPath(picked);
        }
        ImGui::OpenPopup("Session file");
    }
    ImGui::SetNextWindowSize(ImVec2(590, 0), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Session file", nullptr,
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) return {};
    if (closing_) {
        closing_ = false; ImGui::CloseCurrentPopup(); ImGui::EndPopup(); return {};
    }
    ImGui::TextUnformatted(save_ ? "Save session" : "Open session");
    ImGui::TextWrapped("Supported II/II+/IIe and //c-class machines, cards, floppy/block media "
        "and program tapes. Network and serial cards come back with their cable unplugged. "
        "Opening restores the recorded profile, embedded firmware and supported cards automatically.");
    ImGui::TextWrapped("Restored writable disks keep changes in RAM; save a session to retain them.");
    if (!save_) ImGui::TextWrapped("Loading replaces the current CPU, memory and supported device state.");
    renderTick();
    std::optional<SessionFileSelection> selection;
    if (submitPicked) selection = submit();
    ImGui::BeginDisabled(replacing_);
    ImGui::SetNextItemWidth(-1);
    const bool enter = ImGui::InputText("##SessionPath", path_.data(), path_.size(),
        ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::EndDisabled();
    if (!error_.empty()) ImGui::TextWrapped("%s", error_.c_str());
    if (replacing_) {
        ImGui::TextWrapped("A file already exists at this path. Replace it with this session?");
        if (ImGui::Button("Replace", ImVec2(120, 0))) selection = submit(true);
    } else {
        ImGui::BeginDisabled(!path_[0]);
        if (ImGui::Button(save_ ? "Save" : "Open", ImVec2(120, 0)) || enter)
            selection = submit();
        ImGui::EndDisabled();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        selection.reset(); replacing_ = false; ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    return selection;
#endif
}
}
