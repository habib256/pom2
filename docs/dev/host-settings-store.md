# Settings store and layout file locations

Where `state.cfg` and `imgui.ini` are read from, and the file format and save rules of the settings store.

Files: `src/Settings.h`, `src/Settings.cpp`, `src/main.cpp`

## Locations, in order

| File | 1 | 2 | 3 |
|---|---|---|---|
| settings (`resolveStorePath`, `Settings.cpp`) | `userConfigDir()/state.cfg` | `$HOME/.pom2_state` | launch directory `pom2_state.cfg` |
| ImGui layout (`main.cpp`) | the same configuration directory | `$HOME/.pom2_imgui.ini` | launch directory `imgui.ini` |

Platform locations and the legacy layout migration:
[user guide](../USER-GUIDE.md#screenshots-and-settings).

## Format

Escaped `key=value`; comments only at line start; UTF-8 BOM accepted; unknown keys
retained; 4 MiB encoded file limit on read and write. Values escape backslash,
CR/LF and boundary whitespace; keys additionally escape `=` and a leading `#`.
Floating-point settings use a decimal point regardless of the host locale.
Very small representable values survive a save and reload. Values that
overflow or underflow to zero fall back to the setting's default.

The kiosk folder list is a separate file with one path per line. It accepts a
UTF-8 BOM and LF, CRLF or CR endings. Spaces and `#` are literal. A NUL byte
makes the list unreadable. Saving a path containing CR, LF or NUL fails and
leaves the previous list in place.

## Loading and saving

- Loading does not monitor later external edits.
- Saves publish through a unique temporary sibling and atomic replacement.
- Recovery moves an unreadable file to a timestamped unused path, adding a suffix
  when needed.
- Unchanged in-memory content is skipped only after this process has written it
  once.
- Kiosk's read-only flag suppresses saves centrally.

Test: `settings_roundtrip` (file encoding, typed accessors, configuration
resolution, unchanged-save behaviour).
