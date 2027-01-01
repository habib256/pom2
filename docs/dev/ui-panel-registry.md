# Panel registry

How POM2 declares its windows once, and what to edit to add a panel.

Files: `src/PanelCatalog.h`, `src/PanelRegistry.h`, `src/PanelRegistry.cpp`, `src/MainWindow_Panels.cpp`

## Adding a panel

1. a row in `PanelCatalog.h`: `{id, command id, title, menu group, settings key,
   shortcut, tooltip}`, plus `defaultOpen` for fresh-install visibility. A null
   settings key means the panel deliberately starts closed every session;
2. a `draw` line in `MainWindow_Panels.cpp`;
3. a `bind` **only if it sits behind a card**: an availability predicate
   (`smartPortCard != nullptr` greys the row) and a dynamic title (a label that
   carries a slot number).

A panel with no draw line is caught at startup by `PanelRegistry::undrawn()`,
which logs it by name instead of leaving a menu row that toggles nothing.

## What is derived from it

56 rows. Menus, palette, settings keys, the browser's chrome-light and the
render loop all read the catalog; no second list exists to drift from it.

```
show(PanelId::Debugger)                     // visibility, a bool&
panelMenuGroup(PanelGroup::DevStorage)      // a whole menu section
panelMenuItem(PanelId::Crt)                 // one row, anywhere
forEachPanelCommand(add)                    // the palette's Panel category
runPanelCommand(id)                         // its dispatch
loadPanelVisibility() / savePanelVisibility()
renderPanels(delta)                         // draws the visible panels
hideAllPanels()                             // the WASM chrome-light
```

The Devices menu is one submenu per kind of device, filled from the catalog's
groups.

## Invariants

- **Order comes from the catalog, not from bind order.** `bind()` stores into an
  array indexed by `PanelId` and every view walks `kPanelCatalog`, so moving an
  unrelated binding cannot reshuffle the user's menus. Pinned by `panel_registry`.
- **Visibility lives in the registry**: one `std::array<bool, PanelId::Count>`,
  reached as `show(...)`; `MainWindow` has no `showXxx` members.
- **`PanelId` matches its row by an explicit field, not by position.**
  `panelCatalogIsComplete()` is a `static_assert` that every enumerator has
  exactly one row: a forgotten row, a duplicate or a copy-pasted enumerator is a
  build failure.
- **Deliberately a table, not self-registration.** Static registrars in 40
  translation units would scatter the UI surface back across the codebase; one
  file answers "what panels does POM2 have, where do they live, what persists".

## The render loop

`MainWindow::render` → `renderPanels(delta)` → `drawAll()` walks the catalog and
calls each panel's `draw` while it is visible. Outside the loop, because they
are not panels: the modal file dialogs, `pumpImageWriter()` (a side effect that
must run whether or not its window is open), the About box, the status bar, and
the palette overlay, which must be last so it draws above everything.

**Eleven panels are drawn while closed** (`/*always=*/true` in
`MainWindow_Panels.cpp`, each with its reason at its `draw` line): the //e
keyboard, Card Monitor, Memory Viewer, Debugger, Watch, Memory Heatmap, Disk
Inspector, Paint Editor, Text Editor, AY Keyboard and ADTPro Server. The
keyboard shows why: it latches Open-Apple / Solid-Apple, and a latch that
outlives the window showing it as down is a key the guest holds forever.
`Runtime::drawAlways` keeps `renderKeyboardPanel` called every frame so it can
act on the close edge. Pinned by `panel_registry`, because a loop silently eats
that kind of thing.
