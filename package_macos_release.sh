#!/usr/bin/env bash
#
# package_macos_release.sh — build POM2 and produce dist/POM2-macOS-v<ver>.dmg
# containing a Universal 2 (arm64 + x86_64) .app.
#
# Layout inside the bundle:
#   POM2.app/Contents/MacOS/POM2          the universal binary
#   POM2.app/Contents/Resources/POM2.icns the icon
#   POM2.app/Contents/Resources/{fonts,pic,roms}
#   POM2.app/Contents/Info.plist          from packaging/macos/Info.plist.in
#
# Asset resolution needs no special case: pom2::resourceSearchDirs() probes
# <exe>/.. , which from Contents/MacOS resolves to Contents/ — so the standard
# Resources/ location is found by adding one search root. See the note below.
#
# No firmware ships (since 2026-10-29): Contents/Resources/roms/ holds only the
# floppy and printer sound samples and roms/README.txt, and
# `packaging/stage_data.sh --verify` refuses a bundle with a ROM dump in it.
# The first launch offers to download the dumps (MainWindow_RomOffer.cpp).
#
# Env:
#   POM2_VERSION        version for the artifact name (default: from CMakeLists)
#   POM2_MACOS_ARCHS    CMAKE_OSX_ARCHITECTURES (default "arm64;x86_64")
#   CMAKE_PREFIX_PATH   where to find the universal static GLFW
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$REPO_ROOT"

BUILD_DIR="build-macos"
DIST_DIR="dist"
ARCHS="${POM2_MACOS_ARCHS:-arm64;x86_64}"
JOBS="${POM2_JOBS:-2}"
VERSION="${POM2_VERSION:-$(sed -n 's/^project(pom2_imgui VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)}"
[ -n "$VERSION" ] || VERSION="0.0"

log() { printf '\n\033[1;36m==> %s\033[0m\n' "$*"; }

[ -f imgui/imgui.cpp ] || ./setup_imgui.sh

log "Building POM2 v${VERSION} (${ARCHS})"
cmake -S . -B "$BUILD_DIR" \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_ARCHITECTURES="$ARCHS" \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=10.15 \
      -DPOM2_ENABLE_SLIRP=OFF \
      -DPOM2_ENABLE_TESTS=OFF
cmake --build "$BUILD_DIR" --parallel "$JOBS"

APP="${DIST_DIR}/POM2.app"
log "Staging ${APP}"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"

cp "$BUILD_DIR/POM2" "$APP/Contents/MacOS/POM2"
# The console binary rides along: it is what the release job runs as its boot
# smoke (`--frames 300 --screenshot`, the ROM passed with `--rom` from the
# checkout: the bundle has none) against this very bundle, which proves the .app
# starts from its own Resources — something `--help` cannot show.
[ -f "$BUILD_DIR/pom2_headless" ] && \
    cp "$BUILD_DIR/pom2_headless" "$APP/Contents/MacOS/pom2_headless"
cp packaging/macos/POM2.icns "$APP/Contents/Resources/POM2.icns"
sed "s/@POM2_VERSION@/${VERSION}/g" packaging/macos/Info.plist.in \
    > "$APP/Contents/Info.plist"

# Read-only assets, straight from packaging/bundle.manifest — the same list the
# CMake install() rules (AppImage, .deb) and the WASM --preload-file block use.
# This used to be a hand-written copy of that list and had already drifted from
# it; stage_data.sh both stages and verifies, so a package that lost a font or
# gained a deny-listed folder fails here rather than reaching a user.
packaging/stage_data.sh "$APP/Contents/Resources"
python3 packaging/fujinet/stage.py --target macos --dest "$APP/Contents/Resources"
python3 packaging/fujinet/stage.py --target macos --dest "$APP/Contents/Resources" --verify
for arch in macos-arm64 macos-x64; do
    codesign --force --sign - \
        "$APP/Contents/Resources/fujinet-pc-APPLE/$arch/fujinet"
done

# ResourcePaths probes <exe>/.. (= Contents/) and <exe>/../share/POM2. Give the
# Apple layout a home by ALSO exposing Resources/ under the name the FHS probe
# expects — a symlink costs nothing and means the packaged binary resolves
# assets through the same code path as the Linux build, with no #ifdef __APPLE__
# in the resolver.
ln -sfn Resources "$APP/Contents/share"
ln -sfn . "$APP/Contents/Resources/POM2" 2>/dev/null || true

log "Verifying the bundle"
lipo -info "$APP/Contents/MacOS/POM2"
for a in ${ARCHS//;/ }; do
    lipo -info "$APP/Contents/MacOS/POM2" | grep -qw "$a" \
        || { echo "ERROR: POM2 is missing the $a slice"; exit 1; }
done
# No absolute Homebrew/MacPorts dylib may survive — that is the failure mode
# build_universal_deps.sh exists to prevent.
LEAKED=$(otool -L "$APP/Contents/MacOS/POM2" | tail -n +2 | awk '{print $1}' \
         | grep -E '^(/usr/local|/opt/homebrew|/opt/local)' || true)
if [ -n "$LEAKED" ]; then
    echo "ERROR: .app references dylibs outside the bundle:"; echo "$LEAKED"; exit 1
fi

# Everything in the bundle, not just the manifest's payload: a non-ASCII name
# breaks the seal on a Finder copy (packaging/stage_data.sh, verify()).
NON_ASCII=$(find "$APP" | LC_ALL=C grep '[^ -~]' || true)
if [ -n "$NON_ASCII" ]; then
    echo "ERROR: non-ASCII names in the bundle:"; echo "$NON_ASCII"; exit 1
fi

# Ad-hoc signature. Not notarised (that needs an Apple Developer account), but
# an ad-hoc signature is REQUIRED on Apple Silicon: an unsigned arm64 binary is
# killed by the kernel outright rather than merely warned about by Gatekeeper.
codesign --force --deep --sign - "$APP"
codesign --verify --deep --strict --verbose=2 "$APP"

log "Building the DMG"
DMG="${DIST_DIR}/POM2-macOS-v${VERSION}.dmg"
rm -f "$DMG"
STAGE="${BUILD_DIR}/dmg-stage"
rm -rf "$STAGE"; mkdir -p "$STAGE"
cp -R "$APP" "$STAGE/"
ln -s /Applications "$STAGE/Applications"
# Not the tree's README: the DMG has no docs/ folder, so its relative links
# would all be dead. package_docs.cmake writes a copy whose links are absolute
# on this version's tag. Guard: tools/check_package_docs.sh.
cmake -DPOM2_DOC_REF="v${VERSION}" -DPOM2_DOC_OUT="${BUILD_DIR}/package_docs" \
      -P packaging/package_docs.cmake
cp "${BUILD_DIR}/package_docs/README.md" "$STAGE/README.md"
# The notices and the licence travel with every package (the DMG carried
# neither until 2026-12-04).
cp "${BUILD_DIR}/package_docs/THIRD-PARTY.md" "$STAGE/THIRD-PARTY.md"
cp LICENSE "$STAGE/LICENSE"
# hdiutil's automatic estimate can under-size a volume containing sparse
# disk images (v0.9.6 failed copying the 32 MB A2FC image). Budget logical
# file lengths, plus 25% and 64 MiB for filesystem and directory overhead.
DMG_MIB=$(find "$STAGE" -type f -exec stat -f '%z' {} + \
          | awk '{ bytes += $1 } END { print int(bytes / 1048576 * 1.25) + 64 }')
log "DMG filesystem capacity: ${DMG_MIB} MiB"
# `hdiutil create` intermittently fails with "Resource busy" on CI: a
# diskimages-helper from an earlier attach can still hold the staging tree
# (the runner even reports "Terminate orphan process: (diskimages-help)" in
# its own cleanup). Nothing about the inputs is wrong when it happens, and a
# second attempt a few seconds later succeeds — so retry rather than sink an
# eight-package release on a race inside someone else's daemon. Bounded and
# loud: four tries, then fail for real, because a genuine problem here (no
# space, a corrupt stage) must not be retried into a timeout.
dmg_attempts=4
for attempt in $(seq 1 $dmg_attempts); do
    if hdiutil create -volname "POM2 ${VERSION}" -srcfolder "$STAGE" \
                      -size "${DMG_MIB}m" -ov -format UDZO "$DMG"; then
        break
    fi
    if [ "$attempt" -eq "$dmg_attempts" ]; then
        echo "ERROR: hdiutil create failed ${dmg_attempts}x — not transient." >&2
        exit 1
    fi
    echo "hdiutil create failed (attempt ${attempt}/${dmg_attempts}) —" \
         "retrying in $((attempt * 5))s"
    # A partial .dmg would make the next -ov overwrite ambiguous.
    rm -f "$DMG"
    sleep $((attempt * 5))
done

log "Wrote ${DMG}"
ls -lh "$DMG"
