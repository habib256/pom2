# Configuration profiles

What a saved configuration profile holds, how it is written safely, and what the two
built-in beginner profiles set.

Files: `src/ConfigProfileStore.h`, `src/ConfigProfileStore.cpp`, `src/MainWindow_ConfigProfiles.cpp`, `src/StorageCoordinator_Routed.cpp`

A desktop profile is a directory under `<config root>/profiles/` holding `state.cfg`,
`imgui.ini` and `name.txt` (Machine ▸ Save / Open configuration profile,
`--config-profile NAME`; `ResourcePaths` selects it before settings and ImGui load).
The policy is `ConfigProfileStore.h`. Pinned by `config_profile_store`.

## Saving over an existing name

It asks first ("Replace"). `MainWindow::saveConfigProfile` writes the whole new
profile in a stage; `commitConfigProfileStage` moves each old file aside and renames
the new one in, putting every file back if one step fails. **Only those three files**:
a profile that is the running configuration also holds its personal layouts
(`layouts/`), which a directory swap would drop. The quit then writes this process's
settings and layout there, as for any running profile.

## The two built-ins, "Basic //e" and "Basic //c" (owner, 2026-12-24)

For beginners, always first in the picker (`builtinConfigs()`; keys
`builtin:basic-iie` and `builtin:basic-iic`, which no user profile can have). Each is
created on its first opening in `profiles/builtin-basic-iie` or `-iic`, never in a
`profile-…` folder, so a user's profile of the same name is never touched.
`writeMachine` says each machine outright:

| | Basic //e | Basic //c |
|---|---|---|
| `system_profile` | `iie` (Enhanced, NTSC), `ramworks_banks` 1 = 128 KB | `iic-pal` |
| Sound | Mockingboard, slot 2 | Mockingboard 4c (`iic_expansion_card`) |
| Hard disk | `hdv`, slot 7 | SmartPort unit 2 |
| 3.5" | SmartPort slot 5, two drives | SmartPort unit 1 |
| 5.25" | Disk II, slot 6 | built in |
| Picture | composite | RGB: the PAL //c's built-in Chat Mauve |

- Both add `ui_first_dock_layout = basic`, read by the first launch's dock seeding
  (`MainWindow::renderDockSpace`: `DockLayout::Basic`, a layout no menu offers: the
  screen, Drives over the Disk Library beside it), `monitor_artwork = false` and
  `show_keyboard` / `show_slot_config` = false. Speed, sound and media policy are the
  defaults. ROMs, disks and saves come from `resourceSearchDirs()` / `userDataDir()`,
  which do not depend on the configuration directory.
- `--config-profile "Basic //e"` (any case) opens a user profile of that name if there
  is one, else the built-in; the picker restarts with the key.
- Deleting one (the dialog's **Restore original…**) moves it to `deleted-profiles`
  like any profile; the next opening recreates the original.
- A configuration directory where it cannot be created refuses the opening, with
  nothing selected and no stage left.
- The Welcome window's **Simple setup for beginners** opens the dialog with the first
  one selected.
- **The one "Basic" of 1.3.3** (`profiles/builtin-basic`, the fresh-install machine)
  is no longer created. Where a user opened it, it stays listed as "Basic  (from POM2
  1.3.3)" with their changes, `--config-profile Basic` still opens it, and deleting it
  is final; elsewhere `Basic` is "Basic //e".

## Starting a disk keeps the card's drives

A disk to start goes into the SmartPort card's first bay, which takes its kind. The
empty drive that stood there moves to an empty bay of that kind
(`mountSmartPortUnitAs`, `StorageCoordinator_Routed.cpp`); otherwise a //c with a 3.5"
drive and a hard disk would end with two of the same. Pinned by `hdv_free_bay`.
