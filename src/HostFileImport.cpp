// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// HostFileImport — see the header.

#include "HostFileImport.h"

#include "AppleSingle.h"
#include "ApplesoftTokenizer.h"
#include "HostFileTag.h"
#include "Utf8Path.h"

#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <utility>

namespace pom2 {

std::vector<uint8_t> textToProdos(const std::vector<uint8_t>& host)
{
    std::vector<uint8_t> out;
    out.reserve(host.size());
    for (std::size_t i = 0; i < host.size(); ++i) {
        if (host[i] == '\r' && i + 1 < host.size() && host[i + 1] == '\n') continue;
        out.push_back(host[i] == '\n' ? uint8_t('\r') : host[i]);
    }
    return out;
}

bool looksLikeBasicListing(const std::vector<std::uint8_t>& data)
{
    bool digitFirst = false, seenInk = false;
    // A UTF-8 BOM is an editor's, not the program's (the tokenizer skips it).
    std::size_t start = 0;
    if (data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) start = 3;
    for (std::size_t i = start; i < data.size(); ++i) {
        const std::uint8_t b = data[i];
        const bool lineEnd = b == '\n' || b == '\r';
        // A stored program always contains NUL terminators. Other control
        // bytes can be literal source, including DOS Ctrl-D in a string.
        if (b == 0) return false;
        if (!seenInk && b != ' ' && b != '\t' && !lineEnd) {
            seenInk    = true;
            digitFirst = b >= '0' && b <= '9';
        }
    }
    return digitFirst;
}

bool importHostFile(const std::string& hostPath, const std::vector<std::uint8_t>& bytes,
                    ImportedFile& out, std::string& error, const ImportOptions& options)
{
    ImportedFile file;
    const std::filesystem::path host(pom2::fsPath(hostPath));
    std::string base = pom2::utf8(host.filename());

    // The name first: it gives the Apple name in every case, and the type
    // when nothing better does. A tagged name keeps its extension —
    // `HELLO.BAS#FC0801` is the file `HELLO.BAS`.
    std::uint8_t  namedType = 0;
    std::uint16_t namedAux  = 0;
    const bool tagged = stripHostFileTag(base, namedType, namedAux);
    // `%2ePROFILE#040000` is the guest's `.PROFILE`: the leading-dot escape
    // counts on a TAGGED name only, as in the host folder (HostFileTag.h).
    // (The strip takes the whole `%2e` off; the period goes back here.)
    if (tagged && stripHostLeadingDotEscape(base)) base.insert(0, 1, '.');
    if (!tagged) {
        namedType = prodosTypeFromExtension(pom2::utf8(host.extension()));
        base.resize(base.size() - strippedExtensionLength(base));
    }
    file.name      = base;
    file.type      = namedType;
    file.aux       = namedAux;
    file.auxStated = tagged;
    file.data      = bytes;

    // A tag names the file's own type and aux, so the bytes under it are the
    // file: a guest file that IS an AppleSingle (a cc65 build kept on the
    // disk) leaves as `NAME#TTAAAA` and must come back byte for byte. The
    // unwrap used to run on every name, and such a file came back as the
    // fork it wraps.
    if (options.unwrapAppleSingle && !tagged &&
        applesingle::looksLikeAppleSingle(bytes.data(), bytes.size())) {
        applesingle::File wrapped;
        if (!applesingle::decode(bytes, wrapped, error)) {
            error = "AppleSingle: " + error;
            return false;
        }
        // A resource fork (entry 2) is half of a GS/OS extended file
        // ([B] ProDOS 8 TN #25, storage type $5) — an S16 application's
        // code lives there. Neither tool writes an extended file, and the
        // data fork alone under the original type is a broken program, so
        // dropping it is the user's call, never a silent one.
        if (!wrapped.resource.empty() && !options.dropResourceFork) {
            error = "AppleSingle: it carries a " + std::to_string(wrapped.resource.size()) +
                    "-byte resource fork, which this volume cannot hold "
                    "(--data-fork-only stores the data fork alone)";
            return false;
        }
        file.data = std::move(wrapped.data);
        file.note = "AppleSingle unwrapped";
        if (!wrapped.resource.empty())
            file.note += ", its " + std::to_string(wrapped.resource.size()) +
                         "-byte resource fork DROPPED";
        if (wrapped.hasProdosInfo) {
            file.type      = static_cast<std::uint8_t>(wrapped.fileType);
            file.aux       = static_cast<std::uint16_t>(wrapped.auxType);
            file.auxStated = true;
            char text[40];
            std::snprintf(text, sizeof text, " (type $%02X, aux $%04X)", file.type, file.aux);
            file.note += text;
        }
        // `prog.as` / `PROG.AS` is the wrapper's own extension, not part of
        // the Apple name (the unwrap never runs on a tagged name).
        const std::string ext = pom2::utf8(host.extension());
        if (ext.size() == 3 && (ext[1] == 'a' || ext[1] == 'A') &&
            (ext[2] == 's' || ext[2] == 'S') && file.name.size() > 3)
            file.name.resize(file.name.size() - 3);
    }

    // What the caller imposes (-t, -a) replaces what the name or the wrapper
    // said, BEFORE the tokenize decision: `-t T` on a `.bas` listing used to
    // store the tokenized program as a text file, and `-t A` on a `.txt`
    // listing stored ASCII as an Applesoft program, because the decision
    // below read the name's type.
    if (options.type >= 0) file.type = static_cast<std::uint8_t>(options.type);
    if (options.aux >= 0) {
        file.aux       = static_cast<std::uint16_t>(options.aux);
        file.auxStated = true;
    }
    // An Applesoft file nothing gave an aux is at $0801: what the ProDOS
    // host folder assigns an untagged `.bas` (ProDOSVolume.cpp) and the aux
    // `hostNameForType` writes as plain `.bas`. Left at $0000, a BAS file
    // went out as `HELLO.bas` and came back with aux $0000. Not "stated":
    // it is the default, as BASIC.SYSTEM's own.
    if (file.type == kProdosTypeApplesoft && !file.auxStated) file.aux = kApplesoftLoadAddress;

    if (options.tokenizeListings && file.type == kProdosTypeApplesoft &&
        looksLikeBasicListing(file.data)) {
        const std::uint16_t load = file.aux;
        std::vector<std::uint8_t> program;
        std::vector<applesoft::TokenizeError> errors;
        const std::string text(file.data.begin(), file.data.end());
        if (!applesoft::tokenize(text, program, errors, load)) {
            error = "not a usable Applesoft listing";
            for (std::size_t i = 0; i < errors.size() && i < 3; ++i) {
                error += "\n  ";
                if (errors[i].sourceLine > 0)
                    error += "line " + std::to_string(errors[i].sourceLine) + ": ";
                error += errors[i].message;
            }
            if (errors.size() > 3)
                error += "\n  … and " + std::to_string(errors.size() - 3) + " more";
            return false;
        }
        file.data      = std::move(program);
        file.aux       = load;
        file.auxStated = true;
        if (!file.note.empty()) file.note += "; ";
        file.note += "listing tokenized";
    }
    out = std::move(file);
    return true;
}

}  // namespace pom2
