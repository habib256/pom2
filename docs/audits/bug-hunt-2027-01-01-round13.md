# GROUiK, Paint save names, 1 January 2027

[100 executable cases](../../tests/grouik_save.h) exercise the names Paint
offers and the paths it hands to the host. There are twelve cases on each
of the eight HGR, GR, DHGR and DLGR pages, plus a failed PNG export on
page 2 of each mode.

| Scenario | Cases | Failed before | Failed after |
|---|---:|---:|---:|
| Existing plain name or mixed-case HGR extension | 16 | 0 | 0 |
| Explicit valid tag or legacy HGR extension on a new file | 16 | 0 | 0 |
| Literal hash, malformed suffix or numbered drawing with an old tag | 24 | 24 | 0 |
| Tagged destination already exists | 8 | 0 | 0 |
| Failed raw save or PNG export | 12 | 12 | 0 |
| Raw suggestion after mixed-case PNG export | 8 | 8 | 0 |
| Basename following a directory path over 512 bytes | 8 | 8 | 0 |
| Cancel the native picker on a new drawing | 8 | 0 | 0 |
| **Total** | **100** | **52** | **0** |

## Findings

Existing files already kept the selected name. New names containing a
literal hash could miss their page tag. Paint now uses the shared host
tag parser. A cancelled selection or a failed save no longer replaces
the last successful name. Storing only the basename avoids truncating it
after a long directory path. PNG suffix matching ignores case.

## Reproduce

```sh
cmake --build build --target test_hgr_paint_editor
ctest --test-dir build -R '^grouik_save$' -V
```

The test creates temporary directory entries for existence checks. A host
double supplies picker responses, records requested destinations and
simulates write failures. Long paths are passed as strings. This does
not validate OS dialog rendering, filesystem path limits or PNG encoding.
