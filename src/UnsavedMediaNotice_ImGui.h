// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The notice the desktop shows ONCE at the launch after a quit that could not
// save a disk: where the guest's disks were kept (MediaRescue.h). The record
// is a file under user data that the rescue appended to, not a setting, so a
// kiosk session that quit badly still leaves it for the next launch; showing
// it deletes it.

#ifndef POM2_UNSAVED_MEDIA_NOTICE_IMGUI_H
#define POM2_UNSAVED_MEDIA_NOTICE_IMGUI_H

#include <string>

namespace pom2 {

/// Once per frame, from the window's frame (after the other start-up
/// modals: it waits until no popup is open). No-op in the browser build.
void renderUnsavedMediaNotice();

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
/// xdg-open, detached (MainWindow_Chrome.cpp): opening a folder must not stop
/// the window painting while a file manager runs.
bool openHostPathDetached(const std::string& path);
#endif

}  // namespace pom2

#endif // POM2_UNSAVED_MEDIA_NOTICE_IMGUI_H
