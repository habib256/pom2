# POM2 Apple II Emulator
# Copyright (C) 2026 VERHILLE Arnaud
#
# The Markdown files a PACKAGE carries, with links that work from a package.
#
# A package ships README.md and THIRD-PARTY.md (the notices) and NOTHING else
# of the documentation: no CHANGELOG.md, DEV.md or TODO.md (3 MB of text a
# user reads online, if at all — owner, 2026-12-04), no docs/, libretro/ or
# tests/. pic/ does ship, as application data (packaging/bundle.manifest), but
# not where the README sits on Linux or macOS, so the README's relative image
# links did not resolve there either. Copied as they are, every relative link
# in the two points at a file the user does not have — the README's whole "Documentation" section,
# reported from a Windows zip on 2026-12-03. This script writes copies whose
# relative links are absolute, on the repository at the release's own tag, so
# they open the page that matches the binary.
#
#   cmake -DPOM2_DOC_REF=v1.3.1 -DPOM2_DOC_OUT=<dir> -P packaging/package_docs.cmake
#
# One implementation for the three packagers (the CMake install() rules,
# package_windows_release.bat, package_macos_release.sh): CMake is the one
# tool all three already have. The files in the repository are not touched —
# there the relative form is the right one (GitHub and a checkout resolve it).
#
# What is rewritten: `](path)` and `](path#anchor)` where path is relative
# (no scheme, not a bare #anchor) -> https://github.com/<repo>/blob/<ref>/path;
# an image `![alt](path)` -> raw.githubusercontent.com, which serves the bytes.
# Links that are already absolute, and anchors inside the same file, are kept.
# It is a regular expression and does not know code: a link-shaped EXAMPLE
# in backticks or in a fenced block is rewritten like a link. The guard reads
# neither (code is not a link), so such an example ships as a URL — harmless,
# but reword it if that matters.
# What is NOT rewritten: a reference-style definition (`[r1]: docs/x.md`), an
# HTML `<a href="docs/x.md">`, `<img src="pic/x.png">` or
# `<video poster="pic/x.png">` stay relative, an inline link whose
# destination is on the next line (`[g](` then `docs/x.md)`) is not seen, and
# a `../` segment is rewritten into a URL that climbs out of the tag.
# README.md and THIRD-PARTY.md use none of them today; the guard refuses all
# of them rather than this script growing a Markdown parser — write the link
# inline and on one line, `[text](path)`, with a path from the repository
# root. The guard reads an HTML attribute (`href=`, `src=`, `srcset=`,
# `poster=`, quoted or not) inside a tag only, a tag split over lines
# included, and refuses a relative one; it also refuses an image on a GitHub
# `…/blob/…` page (`github.com` or `www.github.com`, in Markdown, an <img>, a
# <picture>'s <source> or a <video> poster) unless it ends in `?raw=true` —
# an HTML page, a broken picture — and an image whose alt text holds a `]`
# (`![a [1] b](pic/x.png)`): the image rule below does not see it and the
# link rule makes it a blob URL, so keep `]` out of alt text.
# UNSUPPORTED, and not recognised by the guard either: a reference definition
# inside a blockquote or a list item (`> [r1]: docs/x.md`, `- [r1]: …`), or
# one whose destination is on the next line; an HTML attribute of a tag
# that holds a `<` or `>` inside a quoted value. None is rewritten nor
# refused; do not write them.
# Guard: tools/check_package_docs.sh (ctest `package_docs`).

if(NOT DEFINED POM2_DOC_REF OR POM2_DOC_REF STREQUAL "")
    message(FATAL_ERROR "package_docs.cmake: -DPOM2_DOC_REF=<tag> is required (e.g. v1.3.1)")
endif()
if(NOT DEFINED POM2_DOC_OUT OR POM2_DOC_OUT STREQUAL "")
    message(FATAL_ERROR "package_docs.cmake: -DPOM2_DOC_OUT=<directory> is required")
endif()
if(NOT DEFINED POM2_DOC_REPO)
    set(POM2_DOC_REPO "habib256/pom2")
endif()
if(NOT DEFINED POM2_DOC_ROOT)
    get_filename_component(POM2_DOC_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
endif()

# The Markdown files a packager may take — and the only ones. Both sit at the
# repository root, so a relative link in them is relative to that root.
set(_files README.md THIRD-PARTY.md)

set(_blob "https://github.com/${POM2_DOC_REPO}/blob/${POM2_DOC_REF}/")
set(_raw  "https://raw.githubusercontent.com/${POM2_DOC_REPO}/${POM2_DOC_REF}/")
# A relative target: path characters only — a ':' (a scheme) or a leading '#'
# cannot match, so absolute links and same-file anchors pass through.
set(_path "[A-Za-z0-9_./%-]+")

file(MAKE_DIRECTORY "${POM2_DOC_OUT}")
foreach(_f IN LISTS _files)
    if(NOT EXISTS "${POM2_DOC_ROOT}/${_f}")
        message(FATAL_ERROR "package_docs.cmake: ${POM2_DOC_ROOT}/${_f} not found")
    endif()
    file(READ "${POM2_DOC_ROOT}/${_f}" _text)
    # A Windows checkout may hold CRLF; file(WRITE) must not get a CR to
    # double. The package's copy is LF, which every Markdown reader takes.
    string(REPLACE "\r\n" "\n" _text "${_text}")
    # Images first: once absolute they no longer match the link rule.
    string(REGEX REPLACE "(!\\[[^]]*\\]\\()(${_path}\\))" "\\1${_raw}\\2" _text "${_text}")
    string(REGEX REPLACE "(\\]\\()(${_path}(#[^)]*)?\\))" "\\1${_blob}\\2" _text "${_text}")
    file(WRITE "${POM2_DOC_OUT}/${_f}" "${_text}")
endforeach()
