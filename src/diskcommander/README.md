# Disk Commander

Disk Commander is an embeddable C++17 Dear ImGui window. It owns its two
panes, dialogs, previews, transfer queue and undo history. Disk Library can
request that an image be opened. It does not own the window or its textures.

## Build and test without the emulator

From the repository root, with the vendored ImGui sources available, run

```sh
cmake -S src/diskcommander/portable -B build-diskcommander
cmake --build build-diskcommander
ctest --test-dir build-diskcommander --output-on-failure
```

This builds a static library and a test using an in-memory ImGui context.
The test creates a temporary ProDOS image, checks the saved location, moves
focus away and reopens the window. It also opens a window without callbacks,
edits a host text file (Escape keeps the text, a save keeps the file's line
endings, `LineEndings.h`) and deletes a file whose backup names are taken.
It copies to a CP/M and a Pascal image, renames and deletes there (`FlatVolume.h`),
copies, deletes and undoes in a partition of a hard disk, and runs the DOS 3.3 tools
from the Tools menu. The library compiles the 7z decoder, which is C
(`cmake/Pom2Lzma.cmake`).
It reads the listed order for both directions of the Name and Type headings.
No window system, graphics driver or running emulation is needed for this test.

## Embedding in POM1

Use `add_subdirectory(path/to/pom2/src/diskcommander/portable diskcommander-build)`
and link the host to `diskcommander`. Define the host's `imgui` target first,
or set `DISKCOMMANDER_IMGUI_DIR` to its ImGui sources and link the same ImGui
implementation in the host. Use the same ImGui configuration for both.
The module uses ImGui internals to identify focused child windows.

```cpp
#include "DiskCommander_ImGui.h"

// Keep this instance for the lifetime of the UI.
pom2::DiskCommander_ImGui commander;

// When the user chooses the menu item
commander.open();                  // or commander.open(imagePath)

// Between ImGui::NewFrame() and ImGui::Render()
commander.render();
```

An image or archive the user opens is read and decoded on a thread of the
window's own (`CatalogOpenJob.h`): the pane says "Opening…" with a Cancel
button and takes the catalog on the UI thread once it is ready. Opening
something else, a host folder, or closing the window drops the result, so the
host sees no stall; destroying the window waits for a read already running.
The refresh after an edit stays on the UI thread. Every hook below is still
called on the UI thread only. Link the host with the platform's threads
library (the portable target links `Threads::Threads` itself).

Check `commander.hasFocus()` before handling conflicting emulator shortcuts.
Destroy the window while the graphics backend and callback targets are alive.

Start with an empty `DiskCommanderHost`. Add callbacks as the host supports them.
The POM2 implementation lives in [MainWindow_DiskCommander.cpp](../MainWindow_DiskCommander.cpp).

- Supply `listMounted` and `choose` for drive selection and native dialogs.
- Pair `upload` with `release` for picture previews. Texture IDs must be
  compatible with the host's ImGui renderer.
- Store `readFavorite` and `saveFavorite` values verbatim. Slots 1–9 hold
  locations, 10–11 hold the panels and 21–29 hold program favorites.
- Include `DiskFileImport.h` to inspect staged edits. Provide `commit` only
  after implementing checks for mounted, shared and
  modified images. Without this hook the staged image edits are unavailable.
  The host filesystem operations, including extraction, remain available.
- Connect RAM access, program actions, command entry, AY playback and capture
  reports separately. No emulator object is part of the window API.

The portable build uses shared disk, archive, BASIC, graphics and AY readers
from the POM2 source tree and the vendored readers in `third_party`. Keep that
tree available when building. The exact source list is in
[portable/CMakeLists.txt](portable/CMakeLists.txt) and [Sources.cmake](Sources.cmake).
When integrating with a host that already builds some readers, compile each
implementation only once. The portable target omits the original 6502 players
for Fantavision, Take One and Graphics Magician. The full POM2 build keeps
`GuestGraphics.cpp` and those previews.
