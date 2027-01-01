#!/usr/bin/env bash
#
# stage_data.sh — copy POM2's package payload into a staging tree, and verify a
# staged tree against the same list.
#
# The list itself lives in packaging/bundle.manifest and is NOT duplicated here.
# CMake reads that manifest for its install() rules and for the WASM
# --preload-file arguments; this script is for the packagers that do not go
# through `cmake --install` — the macOS .app and the Windows .zip. (The AppImage
# does go through `cmake --install`, so it inherits the manifest for free.)
#
# Usage:
#   stage_data.sh <dest>            copy the desktop payload into <dest>
#   stage_data.sh --verify <dest>   assert the payload is there and nothing
#                                   from the deny list leaked in
#   stage_data.sh --self-test       stage into a temp dir, verify, clean up
#   stage_data.sh --verify-wasm-sources
#                                   every `wasm` entry exists, non-empty, in
#                                   the source tree (the release WASM job,
#                                   before the build: CMake drops a missing
#                                   --preload-file, so the browser bundle
#                                   could ship without its //c + //e ROMs)
#   stage_data.sh --list [kind]     print manifest entries (dir|file|lazy|wasm|deny|
#                                   all|parsed — `parsed` is CMake's dump format)
#
# `--verify` is the guard every CI package job runs. It exists because both
# failure modes are SILENT: a missing font drops the UI to ImGui's bitmap face
# with blank icon boxes, and a leaked disks_5.4/ turns a 6 MB download into a
# 200 MB one carrying media that is not ours to redistribute. Neither shows up
# as a build error.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MANIFEST="$REPO_ROOT/packaging/bundle.manifest"

die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }
log() { printf '%s\n' "$*"; }

[ -f "$MANIFEST" ] || die "manifest not found: $MANIFEST"

# Read the manifest into its arrays (one per kind). Blank lines and #-comments are dropped;
# an unknown kind is a hard error rather than a silent skip, so a typo in the
# manifest cannot quietly remove a font from every package.
DIRS=() FILES_SRC=() FILES_DST=() LAZY_SRC=() LAZY_DST=() WASM=() DENY=() DENYGLOB=()
while read -r kind src dst _rest; do
    case "$kind" in
        ''|'#'*) continue ;;
        dir)  [ -n "$src" ] || die "manifest: 'dir' with no path";  DIRS+=("$src") ;;
        file|lazy) [ -n "$src" ] || die "manifest: '$kind' with no path"
              if [ "$kind" = lazy ]; then
                  LAZY_SRC+=("$src"); LAZY_DST+=("${dst:-$src}")
              fi
              FILES_SRC+=("$src"); FILES_DST+=("${dst:-$src}") ;;
        wasm) WASM+=("$src") ;;
        deny) DENY+=("$src") ;;
        denyglob) DENYGLOB+=("$src") ;;
        *)    die "manifest: unknown entry kind '$kind' (dir|file|lazy|wasm|deny|denyglob)" ;;
    esac
done < <(sed 's/#.*//' "$MANIFEST")

# ─── --verify-wasm-sources ──────────────────────────────────────────────────
# The one payload kind no parser validated (PKG-3, bug hunt 2026-11-01).
if [ "${1:-}" = "--verify-wasm-sources" ]; then
    bad=0
    for x in "${WASM[@]:-}" "${LAZY_SRC[@]:-}"; do
        [ -n "$x" ] || continue
        p="$REPO_ROOT/$x"
        if [ -d "$p" ]; then
            [ -n "$(ls -A "$p" 2>/dev/null)" ] || { printf 'EMPTY   %s\n' "$x" >&2; bad=1; }
        elif [ ! -s "$p" ]; then
            printf 'MISSING %s\n' "$x" >&2; bad=1
        fi
    done
    [ "$bad" -eq 0 ] || die "a wasm payload entry is absent: the browser bundle would ship without it"
    printf 'stage_data: every wasm entry is present\n'
    exit 0
fi

# ─── --list ─────────────────────────────────────────────────────────────────
if [ "${1:-}" = "--list" ]; then
    case "${2:-all}" in
        dir)  printf '%s\n' "${DIRS[@]:-}" ;;
        wasm) printf '%s\n' "${WASM[@]:-}" ;;
        deny) printf '%s\n' "${DENY[@]:-}" ;;
        file) for i in "${!FILES_SRC[@]}"; do
                  printf '%s\t%s\n' "${FILES_SRC[$i]}" "${FILES_DST[$i]}"; done ;;
        lazy) for i in "${!LAZY_SRC[@]}"; do
                  printf '%s\t%s\n' "${LAZY_SRC[$i]}" "${LAZY_DST[$i]}"; done ;;
        all)  printf '%s\n' "${DIRS[@]:-}"
              for i in "${!FILES_SRC[@]}"; do printf '%s\n' "${FILES_DST[$i]}"; done ;;
        # The same shape CMake dumps to <build>/bundle_manifest.parsed, so
        # `bundle_manifest_install` can prove the two parsers agree.
        parsed)
              for x in "${DIRS[@]:-}"; do [ -n "$x" ] && printf 'dir\t%s\n' "$x"; done
              for i in "${!FILES_SRC[@]}"; do
                  printf 'file\t%s\t%s\n' "${FILES_SRC[$i]}" "${FILES_DST[$i]}"; done
              for x in "${LAZY_DST[@]:-}"; do [ -n "$x" ] && printf 'lazy\t%s\n' "$x"; done
              for x in "${WASM[@]:-}"; do [ -n "$x" ] && printf 'wasm\t%s\n' "$x"; done
              for x in "${DENY[@]:-}"; do [ -n "$x" ] && printf 'deny\t%s\n' "$x"; done
              for x in "${DENYGLOB[@]:-}"; do [ -n "$x" ] && printf 'denyglob\t%s\n' "$x"; done
              ;;
        *)    die "--list takes dir|file|lazy|wasm|deny|all|parsed" ;;
    esac
    exit 0
fi

# ─── stage ──────────────────────────────────────────────────────────────────
stage() {
    local dest="$1"
    mkdir -p "$dest"
    for d in "${DIRS[@]:-}"; do
        [ -n "$d" ] || continue
        # A missing roms/ or fonts/ is fatal, not a warning: it produces a
        # package that starts and then behaves wrongly, which is worse than one
        # that never gets built.
        [ -d "$REPO_ROOT/$d" ] || die "manifest lists dir '$d' but it does not exist"
        mkdir -p "$dest/$d"
        cp -R "$REPO_ROOT/$d/." "$dest/$d/"
        # A `dir` copies the WORKING TREE, not what git tracks, so anything
        # dropped in the folder and never committed rides along. Prune the
        # deny-globbed names right back out — archives in particular, which the
        # emulator cannot read anyway.
        # -iname, and no `-type f`: `Foo.ZIP` and a `bar.zip/` DIRECTORY are
        # the same leak as `foo.zip`, and the case-sensitive file-only form
        # let both through. -depth so a matching directory's contents are
        # removed before the directory itself.
        for g in "${DENYGLOB[@]:-}"; do
            [ -n "$g" ] || continue
            find "$dest/$d" -depth -iname "$g" -print -exec rm -rf {} +
        done
        # And every `deny` name, at any depth: a denied folder NESTED inside an
        # allowed one (roms/hdv/, say) was copied wholesale by the `cp -R`
        # above and only ever caught — if at all — by --verify afterwards.
        for x in "${DENY[@]:-}"; do
            [ -n "$x" ] || continue
            find "$dest/$d" -depth -name "$(basename "$x")" -print -exec rm -rf {} +
        done
        log "staged dir  $d"
    done
    for i in "${!FILES_SRC[@]}"; do
        local src="${FILES_SRC[$i]}" dst="${FILES_DST[$i]}"
        [ -f "$REPO_ROOT/$src" ] || die "manifest lists file '$src' but it does not exist"
        mkdir -p "$dest/$(dirname "$dst")"
        cp "$REPO_ROOT/$src" "$dest/$dst"
        log "staged file $src -> $dst"
    done
}

# ─── verify ─────────────────────────────────────────────────────────────────
# Checks the payload of a STAGED tree (an .app's Resources/, a zip's root, an
# extracted AppDir's usr/share/POM2). Both halves matter: everything promised
# is present, and nothing forbidden came along.
verify() {
    local dest="$1"
    [ -d "$dest" ] || die "verify: '$dest' is not a directory"
    local failed=0

    # No firmware dump in a desktop package: roms/ may hold the floppy and
    # printer samples and the README, nothing else (bundle.manifest §
    # Firmware and dumps).
    if [ -d "$dest/roms" ]; then
        local dump
        dump="$(find "$dest/roms" -type f ! -path "$dest/roms/floppy_samples/*" \
                    ! -path "$dest/roms/printer_samples/*" \
                    ! -path "$dest/roms/README.txt" 2>/dev/null | head -1)"
        if [ -n "$dump" ]; then
            printf 'FIRMWARE %s (desktop packages ship no ROM dump)\n' "${dump#"$dest"/}" >&2
            failed=1
        fi
    fi

    for d in "${DIRS[@]:-}"; do
        [ -n "$d" ] || continue
        # "non-empty" was too weak to be a guard. The manifest installs
        # packaging/roms_README.txt INTO roms/, so a package that shipped zero
        # ROMs — the exact failure this check exists to catch, since CMake
        # skips install(DIRECTORY roms/) when the folder is absent — passed on
        # the strength of its own inventory note. Require at least one file
        # that is not a README/LICENSE-class note.
        if [ ! -d "$dest/$d" ]; then
            printf 'MISSING dir  %s\n' "$d" >&2; failed=1
        elif [ -z "$(find "$dest/$d" -type f \
                        ! -iname 'README*' ! -iname 'LICENSE*' \
                        ! -iname 'COPYING*' ! -iname '*.md' \
                        2>/dev/null | head -1)" ]; then
            printf 'EMPTY   dir  %s (only notes, no payload files)\n' "$d" >&2
            failed=1
        else
            log "OK   dir  $d"
        fi
    done
    for i in "${!FILES_SRC[@]}"; do
        local dst="${FILES_DST[$i]}"
        if [ -s "$dest/$dst" ]; then
            log "OK   file $dst"
        else
            printf 'MISSING file %s\n' "$dst" >&2; failed=1
        fi
    done

    # Deny list. Matched anywhere under the payload root, not just at the top:
    # a packager that staged `Resources/media/disks_5.4` would otherwise pass.
    for d in "${DENY[@]:-}"; do
        [ -n "$d" ] || continue
        local hit
        # No -maxdepth: it was 4, so `Resources/roms/extra/media/disks_5.4`
        # sat one level past the guard. A deny list with a depth limit is a
        # deny list with a documented way around it.
        hit=$(find "$dest" -name "$(basename "$d")" 2>/dev/null | head -1 || true)
        if [ -n "$hit" ]; then
            printf 'LEAKED  %s (found at %s)\n' "$d" "$hit" >&2; failed=1
        fi
    done

    # Deny-globbed names, anywhere in the payload. Same reason as the deny list,
    # but for things that arrive INSIDE a copied folder rather than as one.
    for g in "${DENYGLOB[@]:-}"; do
        [ -n "$g" ] || continue
        local hits
        hits=$(find "$dest" -iname "$g" 2>/dev/null | head -5 || true)
        if [ -n "$hits" ]; then
            printf 'LEAKED  files matching %s:\n%s\n' "$g" "$hits" >&2; failed=1
        fi
    done

    # The browser-only extras must not be in a desktop package either — that is
    # the whole reason they carry their own kind.
    for d in "${WASM[@]:-}"; do
        [ -n "$d" ] || continue
        if [ -e "$dest/$d" ]; then
            printf 'LEAKED  %s (wasm-only, must not ship in a desktop package)\n' "$d" >&2
            failed=1
        fi
    done

    # ASCII names only. [A] Measured 2026-11-02 on macOS 15.6, v1.1.0: one
    # `pic/à-…` file, sealed in NFC, came out of a Finder drag from the .dmg in
    # NFD. The signature no longer matched the bundle, so Gatekeeper called the
    # app "damaged" and offered no Open Anyway.
    local non_ascii
    non_ascii=$(cd "$dest" && find . | LC_ALL=C grep '[^ -~]' | head -5 || true)
    if [ -n "$non_ascii" ]; then
        printf 'NON-ASCII names (a Finder copy breaks the macOS signature):\n%s\n' "$non_ascii" >&2
        failed=1
    fi

    [ "$failed" -eq 0 ] || die "payload verification failed for '$dest'"
    log "OK: payload verified in $dest"
}

case "${1:-}" in
    --verify)
        [ $# -ge 2 ] || die "usage: stage_data.sh --verify <dest>"
        verify "$2"
        ;;
    --self-test)
        # Pinned by the `bundle_manifest` CTest. Proves the manifest parses, the
        # sources it names all exist, staging reproduces them, and the verifier
        # actually rejects a leak (a verifier that always passes is worse than
        # none — it reads as a guarantee).
        TMP="$(mktemp -d)"
        trap 'rm -rf "$TMP"' EXIT
        stage "$TMP"
        verify "$TMP"
        # Negative control: plant something from the deny list and require a
        # failure. `deny` entries are directories in the manifest.
        DENY_ONE="${DENY[0]:-}"
        if [ -n "$DENY_ONE" ]; then
            mkdir -p "$TMP/$(basename "$DENY_ONE")"
            # In a SUBSHELL: verify() reports a failure through die(), which
            # exits — inside `if` that would take this script down with it
            # instead of being caught as a false condition.
            if ( verify "$TMP" ) >/dev/null 2>&1; then
                die "self-test: verify() accepted a leaked '$DENY_ONE'"
            fi
            rm -rf "${TMP:?}/$(basename "$DENY_ONE")"
            log "OK: verify() rejects a leaked $DENY_ONE"

            # Nested past the old -maxdepth 4. This is the shape that made the
            # deny list decorative: a packager that put media under its own
            # subtree was never looked at.
            DEEP="$TMP/a/b/c/d/e/$(basename "$DENY_ONE")"
            mkdir -p "$DEEP"
            if ( verify "$TMP" ) >/dev/null 2>&1; then
                die "self-test: verify() missed a deeply nested '$DENY_ONE'"
            fi
            rm -rf "${TMP:?}/a"
            log "OK: verify() rejects a deeply nested $DENY_ONE"
        fi

        # The wasm-only extras: a desktop package that carries one must fail.
        WASM_ONE="${WASM[0]:-}"
        if [ -n "$WASM_ONE" ]; then
            mkdir -p "$TMP/$WASM_ONE"; : > "$TMP/$WASM_ONE/boot.po"
            if ( verify "$TMP" ) >/dev/null 2>&1; then
                die "self-test: verify() accepted the wasm-only '$WASM_ONE' in a desktop tree"
            fi
            rm -rf "${TMP:?}/$WASM_ONE"
            log "OK: verify() rejects the wasm-only $WASM_ONE"
        fi

        # denyglob, in the two shapes the case-sensitive `-type f -name` form
        # used to wave through: a differently-cased FILE and a matching
        # DIRECTORY.
        DENYGLOB_ONE="${DENYGLOB[0]:-}"
        FIRST_DIR="${DIRS[0]:-}"
        if [ -n "$DENYGLOB_ONE" ] && [ -n "$FIRST_DIR" ]; then
            # "*.zip" -> "SELFTEST.ZIP"
            UPPER_LEAF="SELFTEST$(printf '%s' "${DENYGLOB_ONE#\*}" | tr '[:lower:]' '[:upper:]')"
            : > "$TMP/$FIRST_DIR/$UPPER_LEAF"
            if ( verify "$TMP" ) >/dev/null 2>&1; then
                die "self-test: verify() accepted '$UPPER_LEAF' (denyglob is case-sensitive)"
            fi
            rm -f "$TMP/$FIRST_DIR/$UPPER_LEAF"
            log "OK: verify() rejects $UPPER_LEAF"

            DIR_LEAF="selftestdir${DENYGLOB_ONE#\*}"
            mkdir -p "$TMP/$FIRST_DIR/$DIR_LEAF"
            if ( verify "$TMP" ) >/dev/null 2>&1; then
                die "self-test: verify() accepted the directory '$DIR_LEAF'"
            fi
            rm -rf "${TMP:?}/$FIRST_DIR/$DIR_LEAF"
            log "OK: verify() rejects a $DIR_LEAF directory"

            NON_ASCII_LEAF=$'selftest-\xc3\xa0.txt'
            : > "$TMP/$FIRST_DIR/$NON_ASCII_LEAF"
            if ( verify "$TMP" ) >/dev/null 2>&1; then
                die "self-test: verify() accepted a non-ASCII file name"
            fi
            rm -f "$TMP/$FIRST_DIR/$NON_ASCII_LEAF"
            log "OK: verify() rejects a non-ASCII file name"

            # And staging must PRUNE both, not merely report them afterwards.
            SRC_UP="$REPO_ROOT/$FIRST_DIR/.pom2-selftest-$UPPER_LEAF"
            SRC_DIR="$REPO_ROOT/$FIRST_DIR/.pom2-selftest-$DIR_LEAF"
            TMP2="$(mktemp -d)"
            # These two are planted in the SOURCE TREE — stage() copies the
            # working tree, so there is no other way to prove it prunes them.
            # Arm the cleanup BEFORE creating them: stage() reports a missing
            # asset through die(), which exits, and the trap set at the top of
            # this branch removed only $TMP — so a failing or interrupted
            # self-test left `roms/.pom2-selftest-*` behind in the repository.
            # The `bundle_manifest` ctest runs this with cwd = the source tree.
            trap 'rm -rf "$TMP" "$TMP2" "$SRC_UP" "$SRC_DIR"' EXIT
            : > "$SRC_UP"; mkdir -p "$SRC_DIR"
            stage "$TMP2" >/dev/null
            rm -f "$SRC_UP"; rm -rf "$SRC_DIR"
            if [ -e "$TMP2/$FIRST_DIR/.pom2-selftest-$UPPER_LEAF" ] \
               || [ -e "$TMP2/$FIRST_DIR/.pom2-selftest-$DIR_LEAF" ]; then
                rm -rf "$TMP2"
                die "self-test: stage() copied a denyglob-matching entry"
            fi
            rm -rf "$TMP2"
            log "OK: stage() prunes denyglob matches, files and directories"

        # THE THIRD PARSER. stage() and CMake's install() rules both prune a
        # `bar.zip/` DIRECTORY (proved just above, and by install(DIRECTORY)'s
        # EXCLUDE'd REGEX, which CMake applies to directories as well as to
        # files). emcc does NOT: --exclude-file is fnmatch against the full
        # path of each FILE the packager walked, so `*.[zZ][iI][pP]` never sees
        # a folder. Measured 2026-09-09: roms/weird.ZIP/inside.bin SHIPPED in
        # POM2.data while both other consumers dropped it. The manifest calls
        # the two shapes the same leak, so all three consumers have to spell
        # it — and nothing else checks the WASM leg, which is never run through
        # --verify, only size-bounded at 100 MB.
        # Text check only; `bundle_manifest_install` runs the real patterns
        # through Emscripten's packager walk against planted leaks.
        if [ -f "$REPO_ROOT/CMakeLists.txt" ]; then
            grep -q -- 'POM2_WASM_EXCLUDES "${_pom2_ci_glob}" "${_pom2_ci_glob}/\*"' "$REPO_ROOT/CMakeLists.txt" \
                || die "self-test: CMakeLists.txt emits no FILE + DIRECTORY forms of the denyglob --exclude-file patterns -- a 'foo.zip/' folder inside roms/ would ship in POM2.data"
            grep -q -- 'exclude-file ${_pom2_pat}"' "$REPO_ROOT/CMakeLists.txt" \
                || die "self-test: CMakeLists.txt no longer passes POM2_WASM_EXCLUDES to emcc"
            log "OK: the WASM leg excludes denyglob matches as files AND as directories"
        fi
        fi

        # A firmware dump in a staged desktop tree must FAIL.
        TMP4="$(mktemp -d)"
        stage "$TMP4" >/dev/null
        mkdir -p "$TMP4/roms"
        printf 'dump' > "$TMP4/roms/apple2e.rom"
        if ( verify "$TMP4" ) >/dev/null 2>&1; then
            rm -rf "$TMP4"
            die "self-test: verify() accepted a package carrying roms/apple2e.rom"
        fi
        rm -rf "$TMP4"
        log "OK: verify() rejects a desktop package carrying a ROM dump"

        # A payload dir holding nothing but its README must FAIL: that is a
        # package with zero ROMs, and it used to verify clean.
        if [ -n "$FIRST_DIR" ]; then
            TMP3="$(mktemp -d)"
            mkdir -p "$TMP3"
            stage "$TMP3" >/dev/null
            find "$TMP3/$FIRST_DIR" -type f ! -iname 'README*' -delete
            if ( verify "$TMP3" ) >/dev/null 2>&1; then
                rm -rf "$TMP3"
                die "self-test: verify() accepted a '$FIRST_DIR' with no payload files"
            fi
            rm -rf "$TMP3"
            log "OK: verify() rejects a $FIRST_DIR holding only its README"
        fi

        log "OK: bundle manifest self-test passed"
        ;;
    ''|-h|--help)
        sed -n '3,/^set -e/p' "$0" | sed '$d'
        [ -z "${1:-}" ] && exit 1 || exit 0
        ;;
    *)
        stage "$1"
        verify "$1"
        ;;
esac
