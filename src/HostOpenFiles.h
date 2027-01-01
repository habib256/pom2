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

// HostOpenFiles — files the HOST asks POM2 to open after launch.
//
// A file dropped on the window goes through GLFW's drop callback. One dropped on
// the Dock or Finder icon, or double-clicked (Info.plist declares the types),
// does NOT: macOS sends an `odoc` Apple Event to the application delegate's
// `application:openFiles:`, which GLFW's delegate (cocoa_init.m, 3.4) lacks.
//
// `installHostOpenFilesHandler` adds that method to GLFW's own delegate at
// runtime (objc class_addMethod: GLFW keeps every callback it registered). The
// paths land in a queue that main() drains once per frame into
// `MainWindow::onFileDrop`, on the UI thread. On Linux and Windows the queue
// stays empty: the file arrives in argv, the CLI's positional-disk path.

#ifndef POM2_HOST_OPEN_FILES_H
#define POM2_HOST_OPEN_FILES_H

#include <optional>
#include <string>
#include <vector>

namespace pom2 {

/// Hook the host's "open these files" notification. Call once after
/// `glfwInit()` — the application delegate the hook attaches to exists only
/// from then — and before the first `glfwPollEvents()`, or a file opened at
/// launch is delivered before anyone listens. No-op except on macOS.
void installHostOpenFilesHandler();

#ifdef __APPLE__
/// Relaunch the macOS app bundle through Launch Services, if running from one.
std::optional<bool> restartMacApplication(const std::string& profile);
#endif

/// Queue a path as if the host had asked for it. Thread-safe. The macOS hook
/// calls it; a test may too.
void pushHostOpenFile(std::string path);

/// Take everything queued since the last call, oldest first. Thread-safe.
std::vector<std::string> takeHostOpenFiles();

} // namespace pom2

#endif // POM2_HOST_OPEN_FILES_H
