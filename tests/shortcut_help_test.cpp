// POM2 — GPL-3.0-or-later
// The F1 window's panel section (ShortcutHelpSection.h), fed the titles the
// windows really build. The Memory Viewer section never appeared: the match
// was on "Memory Viewer", the windows are "Memory viewer · Hex###Memory viewer".
#include "ShortcutHelpSection.h"
#include "memoryviewer/MemoryViewerPolicy.h"

#include <cstdio>
#include <string>

namespace {
int failures = 0;
void check(bool ok, const char* what)
{
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}
} // namespace

int main()
{
    using pom2::ShortcutHelpSection;
    using pom2::shortcutHelpPanelName;
    using pom2::shortcutHelpSection;

    // As DebugCoordinator titles the viewers: windowId(i) + " · " + view
    // + "###" + windowId(i).
    for (int i = 0; i < pom2::memview::kViewerCount; ++i) {
        const std::string id = pom2::memview::windowId(i);
        for (const char* view : {"Hex", "Code", "aux1"}) {
            const std::string title = id + " \xc2\xb7 " + view + "###" + id;
            check(shortcutHelpSection(shortcutHelpPanelName(title)) ==
                      ShortcutHelpSection::MemoryViewer,
                  "every Memory Viewer title opens its section");
        }
    }
    check(shortcutHelpSection(shortcutHelpPanelName("Debugger")) == ShortcutHelpSection::Debugger,
          "Debugger");
    check(shortcutHelpSection("Drives") == ShortcutHelpSection::Disks &&
              shortcutHelpSection("Disk Library") == ShortcutHelpSection::Disks,
          "Drives and Disk Library share the disk keys");
    check(shortcutHelpSection("Disk Inspector") == ShortcutHelpSection::DiskInspector, "Disk Inspector");
    check(shortcutHelpSection("Apple II Screen") == ShortcutHelpSection::Screen, "screen");
    check(shortcutHelpSection("Rewind") == ShortcutHelpSection::Rewind, "rewind");
    check(shortcutHelpSection(shortcutHelpPanelName("##hidden")) == ShortcutHelpSection::None &&
              shortcutHelpSection("Slot Configuration") == ShortcutHelpSection::None,
          "no section for a window with no keys of its own");
    if (failures) return 1;
    std::puts("shortcut_help: OK");
    return 0;
}
