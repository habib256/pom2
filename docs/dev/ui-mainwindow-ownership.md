# MainWindow: what it owns, what its header may include

What `MainWindow.h` may include, who owns plugins, panels and cards, and what a header change rebuilds.

Files: `src/MainWindow.h`, `src/MainWindow*.cpp`, `src/main.cpp`

- `MainWindow.h` is forward-declaration-only for every plugin, panel and controller. It includes only the headers of
  by-value members (`M6502.h`, `Apple2Display.h`, `Mat4.h`, `MouseGrab.h`, `Pom2Theme.h`, `PrinterScreenDump.h`,
  `PanelRegistry.h`, `SlotConnectors.h`, `PostScriptRender.h`, …: its include block is the list) and `imgui.h`.
- Plugins, panels and coordinators are owning `std::unique_ptr<T>` members (plus a `vector<unique_ptr<>>` of disk
  panels). Constructor, destructor and accessor bodies are out of line, so `unique_ptr` destruction sees a complete type.
- Rebuild cost: `touch src/cassettedeck/CassetteDeck_ImGui.h` rebuilds the deck and its callers;
  `touch MainWindow.h` rebuilds every TU of the MainWindow family and `main.cpp`.
- **No `*Card` pointer is cached.** The accessors (`MainWindow::primaryDiskII()`, `primaryHdvCard()`, `hdvDevice()`, …)
  resolve from the SlotBus on each call, and what they return is raw and non-owning: `SlotBus` owns the cards, and a
  topology rebuild must not leave a stale pointer behind.
- **Keys** (`main.cpp`): the GLFW char callback is gated by ImGui keyboard capture; key events go to
  `MainWindow::onKey`, gated in `keyboard/KeyRouting.h`, so editing widgets do not leak into the Apple II.

See also: [memory viewer](ui-memory-viewer.md), [screenshots](ui-screenshot.md), docs/dev/ui-mainwindow-files.md § The MainWindow family.
