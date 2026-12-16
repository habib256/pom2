// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// A modal that stays up until it is ANSWERED.
//
// ImGui closes every open popup above a window that SetNextWindowFocus()
// brings forward: Begin() calls FocusWindow(window) without
// ImGuiFocusRequestFlags_UnlessBelowModal, and FocusWindow then runs
// ClosePopupsOverWindow (imgui.cpp, FocusWindow, at the docking-branch
// commit in imgui_pin.env). POM2 focuses windows by itself during its first
// frames (the Apple II screen, the drive rack, a card's monitor, the
// Debugger at a stop), so a modal opened on the first frame — the
// first-launch ROM download offer — was closed before it was ever drawn,
// and since only its buttons record the answer, it was closed again at the
// next launch, and the next (bug hunt pass 5, 2026-12-17).
//
// keepModalRequested() re-opens such a modal on every frame until the
// caller says it was answered. Call it at the same ID-stack level as the
// BeginPopupModal() that draws it.
//
// It waits while ANOTHER popup is open at that level: OpenPopup() at the
// root replaces whatever popup is open there, so re-opening the kept modal
// over a one-shot modal opened after it (a card shortcut's confirmation, a
// layout dialog) closed that one for ever (bug hunt pass 9, 2026-12-17).
// The kept modal comes back once the other is answered.
#ifndef POM2_PERSISTENT_MODAL_H
#define POM2_PERSISTENT_MODAL_H

#include "imgui.h"

namespace pom2 {

inline void keepModalRequested(const char* title, bool unanswered)
{
    if (unanswered && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
        ImGui::OpenPopup(title);
}

} // namespace pom2

#endif // POM2_PERSISTENT_MODAL_H
