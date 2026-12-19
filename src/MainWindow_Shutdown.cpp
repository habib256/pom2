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

#include "AiControlServer.h"
#include "EmulationController.h"
#include "HgrPaintEditor.h"
#include "HgrSpriteEditor.h"
#include "PageMonitorView.h"
#include "ToolGraphics.h"
#include "ProgramLoad.h"
#include "SessionLoadQueue.h"
#include "ThanksPictures.h"
#include "debugger/Debugger_ImGui.h"
#include "imagewriter/ImageWriter_ImGui.h"
#include "memoryheatmap/MemoryHeatmap_ImGui.h"
#include "screeninspector/ScreenInspector_ImGui.h"
#include "textpaint/TextEditor.h"

void MainWindow::stopMachineForShutdown()
{
    if (auto queue = controller->sessionLoadQueue()) queue->close();
    // Pending requests can still use the CPU and memory. Stop accepting
    // work and close the machine links before stopping the worker.
    aiServer->stop();
    if (diskSwapHold_) diskSwapHold_->settle(false);
    diskSwapHold_.reset();
    stopAdtMachineLinks();   // the deck must not keep a pointer to a line about to die (MainWindow_AdtPro.cpp)
    controller->stop();
    memHeatmap_->detach(*controller);   // Memory and the debugger point into it
    debuggerPanel->detachTrace(*controller);   // so does the debugger's trace
}

// main() destroys MainWindow while the GL context is still current.
void MainWindow::releaseToolTextures()
{
    if (hgrPaintEditor)  hgrPaintEditor->releaseGL();
    if (pageMonitor_)    pageMonitor_->releaseGL();
    if (textEditor_)     textEditor_->releaseGL();
    if (hgrSpriteEditor) hgrSpriteEditor->releaseGL();
    if (imageWriterPanel) imageWriterPanel->shutdown();
    if (screenInspector_) screenInspector_->releaseTexture();
}

void MainWindow::releaseWindowTextures()
{
    diskInspector_.releaseTextures();
    pom2::toolgraphics::release(aboutImageTex_);
    if (thanksPictures_) thanksPictures_->release();
    pom2::toolgraphics::release(kbImageTex_);
    pom2::toolgraphics::release(cardMonitorTex_);
}
