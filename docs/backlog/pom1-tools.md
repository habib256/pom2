# Embedding Apple II tools in POM1

The ten tools below can be built as C++17 libraries without the POM2
application, CPU, memory controller or OpenGL. They use shared Apple II
readers and models from this repository. Keep the source tree available
when building. The individual directories are not complete source bundles.

## Verify the portable build

From the repository root with the vendored ImGui sources available, run

```sh
cmake -S cmake/portable-tools -B build-tools
cmake --build build-tools
ctest --test-dir build-tools --output-on-failure
```

[The smoke test](../../tests/portable_tools_smoke.cpp) supplies a synthetic
machine and an in-memory texture backend. It exercises Applesoft and
Integer BASIC, opens the nine windows, clicks New on the cassette deck,
checks the order of its commands, navigates the command palette with the
keyboard, closes Disk Inspector while observing
a drive and checks that all textures are released. It does not test a POM1
machine or render GPU pixels.

## Integrate a host

If the host already builds Dear ImGui, define its `imgui` target first.
Use the same ImGui version and configuration for every window. The supplied
[build file](../../cmake/portable-tools/CMakeLists.txt) also works as a subdirectory.

```cmake
add_subdirectory(path/to/pom2/cmake/portable-tools apple-tools EXCLUDE_FROM_ALL)
target_link_libraries(my_frontend PRIVATE disklibrary diskinspector memoryviewer
    basiclisting screeninspector imagewriter cassettedeck joystickpanel crtsettings commandpalette)
```

Link only the targets you use. Disk Inspector uses the catalog and media
readers from [Disk Commander](../../src/diskcommander/README.md).
The ImGui tools that zoom share the gesture router. ImageWriter uses
`stb_image_write` if that target exists, otherwise the portable build
supplies it. Define each implementation only once.

| Target and source directory | Data and actions supplied by the host | POM2 example |
| --- | --- | --- |
| [commandpalette](../../src/commandpalette/) | Supply the host commands with stable IDs, labels, shortcuts, availability and check marks. Pass a colour palette to `render` and dispatch the returned ID when `executed` is true. | [MainWindow_Commands.cpp](../../src/MainWindow_Commands.cpp) |
| [joystickpanel](../../src/joystickpanel/) | Supply the detected devices, current binding and effective Apple II button and paddle values. Apply the result after drawing. The host polls the hardware and persists preferences. | [MainWindow_Joystick.cpp](../../src/MainWindow_Joystick.cpp) |
| [crtsettings](../../src/crtsettings/) | Supply a palette, monitor type, available decoder features and per-monitor overrides. Apply the changed values to the host's video pipeline. The panel does not include a renderer. | [MainWindow_CrtPanel.cpp](../../src/MainWindow_CrtPanel.cpp) |
| [cassettedeck](../../src/cassettedeck/) | Pass a `DeckSnapshot` to `render` and apply the returned commands in order after drawing. Seek offsets are seconds. The host owns file dialogs and tape formats. | [Pom2CassetteDeck.cpp](../../src/cassettedeck/Pom2CassetteDeck.cpp) |
| [disklibrary](../../src/disklibrary/) | Provide ordered search roots, file classification, compatible drives and colors through `DiskLibraryHost`. Pass mounted paths, favorites and recents to `render`. Handle the returned mount, eject and open requests outside the window. The optional thumbnail loader runs in a worker. | [MainWindow_DiskLibrary.cpp](../../src/MainWindow_DiskLibrary.cpp) |
| [diskinspector](../../src/diskinspector/) | Return drive snapshots with stable drive and mount IDs through `inspector::Host`. Copy flux under the host lock, then count it outside the lock. Continue calling `render` when closed so observation stops. | [Pom2DiskInspector.cpp](../../src/Pom2DiskInspector.cpp) and [DiskInspectorDevices.cpp](../../src/DiskInspectorDevices.cpp) |
| [memoryviewer](../../src/memoryviewer/) | Capture a 64 KiB CPU view, banks and registers once. Share the frame across viewers. Draw without a machine lock and apply queued edits afterwards. Supply labels, parsing and a font in `Context`. | [Pom2MemoryViewer.cpp](../../src/Pom2MemoryViewer.cpp) and [DebugCoordinator.cpp](../../src/DebugCoordinator.cpp) |
| [basiclisting](../../src/basiclisting/) | Give `readBasicListing` a side-effect-free main RAM reader. It returns the dialect, text and Applesoft conversion report. The host chooses how to export the text. | [MainWindow_BasicListing.cpp](../../src/MainWindow_BasicListing.cpp) |
| [screeninspector](../../src/screeninspector/) | Implement `ScreenInspectorHost` for one draw. Capture the picture and beam position together. Answer mode and split queries from the snapshot. Supply switch locations, fetched bytes, debugger actions and page export. | [Pom2ScreenInspector.cpp](../../src/Pom2ScreenInspector.cpp) |
| [imagewriter](../../src/imagewriter/) | Feed the shared printer model and supply the source and history callbacks in `HostInfo`. Call `runPendingSave` with a path chooser after releasing the printer lock. | [MainWindow_ImageWriter.cpp](../../src/MainWindow_ImageWriter.cpp) |

Provide [ToolGraphics.h](../../src/ToolGraphics.h) once for windows with
textures. A texture ID is an unsigned token usable by the ImGui renderer.
Upload tightly packed RGBA pixels and set the ID to zero on release.
[POM2's OpenGL implementation](../../src/Pom2ToolGraphics.cpp) is one example.
Release inspector and printer textures and destroy the library before
shutting down the graphics backend.

The paint, sprite and text editors already share `IHgrPaintHost`. AY Keys and
SFX Beep use `IAyKeysHost` and `ISfxHost`. ADTPro still uses POM2 settings,
theme and audio services in `adtpro/AdtProServer_ImGui.cpp`.
