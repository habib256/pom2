// POM2 — GPL-3.0-or-later
#include "NativeFileDialog.h"
#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#elif !defined(__APPLE__) && !defined(__EMSCRIPTEN__)
#include "ChildProcess.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace pom2 {
std::string withDefaultExtension(const std::string& path, const std::string& extCsv)
{
    const std::string first = extCsv.substr(0, extCsv.find(','));
    if (path.empty() || first.empty() || first == "*") return path;
    const auto p = std::filesystem::u8path(path);
    if (p.has_extension() || !p.has_filename()) return path;
    return path + "." + first;
}
#if defined(__APPLE__)
// AppKit implementation is compiled as Objective-C++.
#else
bool nativeFileDialogAvailable()
{
#if defined(_WIN32)
    return true;
#elif defined(__EMSCRIPTEN__)
    return false;
#else
    // Once per process. The panels ask on EVERY frame (a Browse button's
    // width, a SmartPort card's 8-14 rows twice each), and a miss stats every
    // system directory, every PATH entry and the usual extra homes: hundreds
    // of stat calls per frame on the UI thread when zenity is absent, frame
    // stalls with a PATH or $HOME on NFS (bug hunt 2026-11-17). A helper
    // removed later is caught where it matters: nativeFileDialog looks it up
    // again and answers Unavailable.
    static const bool available = !ChildProcess::findOnPath("zenity").empty() ||
                                  !ChildProcess::findOnPath("kdialog").empty();
    return available;
#endif
}

#if !defined(_WIN32) && !defined(__APPLE__) && !defined(__EMSCRIPTEN__)
namespace {
// zenity or kdialog as a child, its answer read off its standard output.
// Selected with `path` set, Cancelled, or Unavailable.
FileDialogResult runPicker(const std::string& executable, std::vector<std::string>& owned,
                           std::string& path)
{
    std::vector<char*> argv;
    for (auto& arg : owned) argv.push_back(arg.data());
    argv.push_back(nullptr);
    // POM2's UI is English; the picker would otherwise follow the desktop's
    // language (a fr_FR session showed "Annuler" / "Ouvrir" in an English
    // UI). LANGUAGE outranks LC_ALL / LC_MESSAGES / LANG for gettext (GTK)
    // and KDE's translations, while LANG keeps its UTF-8 codeset, so host
    // file names with accents still display. Built before the fork: the child
    // may not allocate.
    std::string languageVar = "LANGUAGE=en_US:en";
    std::vector<std::string> environment = hostProgramEnvironment();
    std::vector<char*> envp;
    for (auto& e : environment)
        if (e.rfind("LANGUAGE=", 0) != 0) envp.push_back(e.data());
    envp.push_back(languageVar.data());
    envp.push_back(nullptr);
    long maxFd = ::sysconf(_SC_OPEN_MAX);
    if (maxFd < 3 || maxFd > 65536) maxFd = 65536;
    int channel[2];
    if (::pipe(channel) != 0) return FileDialogResult::Unavailable;
    const pid_t child = ::fork();
    if (child == 0) {
        // No allocation or shell after fork in this multithreaded process.
        if (::dup2(channel[1], STDOUT_FILENO) < 0) ::_exit(127);
        const int nullFd = ::open("/dev/null", O_RDWR);
        if (nullFd >= 0) { ::dup2(nullFd, STDIN_FILENO); ::dup2(nullFd, STDERR_FILENO); }
        for (int fd = 3; fd < maxFd; ++fd) ::close(fd);
        ::execve(executable.c_str(), argv.data(), envp.data());
        ::_exit(127);
    }
    ::close(channel[1]);
    if (child < 0) { ::close(channel[0]); return FileDialogResult::Unavailable; }
    char buffer[4096];
    bool readFailed = false;
    for (;;) {
        const auto count = ::read(channel[0], buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) { if (count < 0) readFailed = true; break; }
        if (path.size() + static_cast<size_t>(count) <= 32768)
            path.append(buffer, static_cast<size_t>(count));
        else readFailed = true;
    }
    ::close(channel[0]);
    int status = 0;
    pid_t waited;
    do { waited = ::waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
    if (waited < 0 || readFailed || !WIFEXITED(status) || WEXITSTATUS(status) > 1)
        return FileDialogResult::Unavailable;
    if (WEXITSTATUS(status) == 1) { path.clear(); return FileDialogResult::Cancelled; }
    if (!path.empty() && path.back() == '\n') path.pop_back();
    return path.empty() ? FileDialogResult::Cancelled : FileDialogResult::Selected;
}
} // namespace
#endif

FileDialogResult nativeFileDialog(bool save, const std::string& title,
    const std::string& extCsv, const std::string& directory,
    const std::string& name, std::string& path)
{
    path.clear();
#if defined(__EMSCRIPTEN__)
    (void)save; (void)title; (void)extCsv; (void)directory; (void)name;
    return FileDialogResult::Unavailable;
#else
    std::string patterns;
    for (size_t start = 0; start < extCsv.size();) {
        const size_t end = extCsv.find(',', start);
        if (!patterns.empty()) patterns += ';';
        patterns += "*." + extCsv.substr(start, end == std::string::npos ? end : end - start);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    if (patterns.empty()) patterns = "*";
#if defined(_WIN32)
    std::vector<wchar_t> buffer(32768, 0);
    const auto initialName = std::filesystem::u8path(name).wstring();
    if (initialName.size() >= buffer.size()) return FileDialogResult::Unavailable;
    std::copy(initialName.begin(), initialName.end(), buffer.begin());
    const auto wideTitle = std::filesystem::u8path(title).wstring();
    const auto wideDir = std::filesystem::u8path(directory).wstring();
    std::wstring filter = L"Supported files";
    filter.push_back(0); filter += std::filesystem::u8path(patterns).wstring();
    filter.push_back(0); filter += L"All files"; filter.push_back(0);
    filter += L"*.*"; filter.push_back(0); filter.push_back(0);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = GetActiveWindow();
    dialog.lpstrTitle = wideTitle.c_str();
    dialog.lpstrInitialDir = wideDir.empty() ? nullptr : wideDir.c_str();
    dialog.lpstrFilter = filter.c_str();
    dialog.lpstrFile = buffer.data();
    dialog.nMaxFile = static_cast<DWORD>(buffer.size());
    // The chooser adds it itself, so the overwrite prompt sees the final name.
    const auto defaultExt = std::filesystem::u8path(extCsv.substr(0, extCsv.find(','))).wstring();
    if (save && !defaultExt.empty()) dialog.lpstrDefExt = defaultExt.c_str();
    dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST |
        (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    const bool selected = save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog);
    if (!selected) return CommDlgExtendedError() ? FileDialogResult::Unavailable : FileDialogResult::Cancelled;
    path = std::filesystem::path(buffer.data()).u8string();
#else
    const auto initial = directory.empty() ? std::filesystem::u8path(name) :
        std::filesystem::u8path(directory) / std::filesystem::u8path(name);
    std::string executable = ChildProcess::findOnPath("zenity");
    std::vector<std::string> owned;
    if (!executable.empty()) {
        for (char& c : patterns) if (c == ';') c = ' ';
        owned = {executable, "--file-selection", "--title=" + title,
            "--filename=" + initial.u8string(), "--file-filter=" + patterns};
        if (save) { owned.push_back("--save"); owned.push_back("--confirm-overwrite"); }
    } else {
        executable = ChildProcess::findOnPath("kdialog");
        if (executable.empty()) return FileDialogResult::Unavailable;
        for (char& c : patterns) if (c == ';') c = ' ';
        owned = {executable, "--title", title, save ? "--getsavefilename" : "--getopenfilename",
            initial.u8string(), patterns};
    }
    const FileDialogResult ran = runPicker(executable, owned, path);
    if (ran != FileDialogResult::Selected) return ran;
    // zenity and kdialog leave a typed "page1" as it is (bug hunt
    // 2026-11-17: a PNG, a PDF and a tape saved with no extension). Their
    // overwrite question was about the name without it.
    if (save) path = withDefaultExtension(path, extCsv);
#endif
    return path.empty() ? FileDialogResult::Cancelled : FileDialogResult::Selected;
#endif
}

FileDialogResult nativeFolderDialog(const std::string& title, const std::string& directory,
                                    std::string& path)
{
    path.clear();
#if defined(__EMSCRIPTEN__)
    (void)title; (void)directory;
    return FileDialogResult::Unavailable;
#elif defined(_WIN32)
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto wideTitle = std::filesystem::u8path(title).wstring();
    // The folder already in the field is where the chooser opens, as on
    // macOS and Linux: SHBrowseForFolder itself starts at the Desktop, and
    // is told otherwise once its window exists.
    // [B] Microsoft Learn, BrowseCallbackProc: BFFM_INITIALIZED, then
    // BFFM_SETSELECTIONW with wParam TRUE and lParam a path. It works in the
    // old dialog and in the new one. Not run on Windows by hand.
    const std::wstring wideStart = directory.empty() ? std::wstring()
                                                     : std::filesystem::u8path(directory).wstring();
    BROWSEINFOW info{};
    info.hwndOwner = GetActiveWindow();
    info.lpszTitle = wideTitle.c_str();
    if (!wideStart.empty()) {
        info.lParam = reinterpret_cast<LPARAM>(wideStart.c_str());
        info.lpfn = [](HWND window, UINT message, LPARAM, LPARAM start) -> int {
            if (message == BFFM_INITIALIZED && start != 0)
                SendMessageW(window, BFFM_SETSELECTIONW, TRUE, start);
            return 0;
        };
    }
    // [B] Microsoft Learn, SHBrowseForFolderW, Remarks: with COM initialised
    // COINIT_MULTITHREADED on this thread the call FAILS when
    // BIF_NEWDIALOGSTYLE is set. The UI thread can be in that apartment
    // already (miniaudio's context initialises COM multithreaded and keeps
    // it), and CoInitializeEx then answers RPC_E_CHANGED_MODE: the button
    // did nothing at all. So the new style only where the apartment is
    // ours; otherwise the old dialog, which opens in either. Not run on
    // Windows by hand (bug hunt 2026-12-08).
    info.ulFlags = BIF_RETURNONLYFSDIRS;
    if (SUCCEEDED(com)) info.ulFlags |= BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE list = SHBrowseForFolderW(&info);
    FileDialogResult result = FileDialogResult::Cancelled;
    if (list) {
        std::vector<wchar_t> buffer(32768, 0);
        if (SHGetPathFromIDListEx(list, buffer.data(), static_cast<DWORD>(buffer.size()), GPFIDL_DEFAULT)) {
            path = std::filesystem::path(buffer.data()).u8string();
            result = FileDialogResult::Selected;
        } else {
            result = FileDialogResult::Unavailable;
        }
        CoTaskMemFree(list);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
#else
    std::string executable = ChildProcess::findOnPath("zenity");
    std::vector<std::string> owned;
    if (!executable.empty()) {
        owned = {executable, "--file-selection", "--directory", "--title=" + title};
        if (!directory.empty())
            owned.push_back("--filename=" + (std::filesystem::u8path(directory) / "").u8string());
    } else {
        executable = ChildProcess::findOnPath("kdialog");
        if (executable.empty()) return FileDialogResult::Unavailable;
        owned = {executable, "--title", title, "--getexistingdirectory",
                 directory.empty() ? std::string(".") : directory};
    }
    return runPicker(executable, owned, path);
#endif
}
#endif
} // namespace pom2
