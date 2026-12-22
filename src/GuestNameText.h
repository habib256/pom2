// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// GuestNameText — a name read off a guest disk or archive, made safe for the
// two places outside POM2 it reaches: a terminal, and a host file name.
//
// A guest catalog holds any byte. A DOS 3.3 title line is full of control
// characters (Ctrl-H, inverse letters with their high bit stripped), and a
// crafted one can hold ESC ($9B less its high bit): `pom2_dos33 ls` printed
// it raw, so a catalog could send escape sequences to the user's terminal.
// And a name became a host file name as it was: on Windows `<>"|?*`, the
// control characters and the reserved device names (CON, NUL, COM1, …)
// refuse to be file names, and elsewhere a newline in a file name is a trap
// for every script that lists the folder (bug hunt 2026-12-22).
//
// Path separators are NOT this file's concern: the callers already refuse or
// map `/`, `\` and `:` (HostFileTag.h `hostNameWouldBePath`,
// CommanderTransfer's `safeLeaf`).

#ifndef POM2_GUEST_NAME_TEXT_H
#define POM2_GUEST_NAME_TEXT_H

#include <cctype>
#include <cstddef>
#include <string>

namespace pom2 {

/// For a terminal: every byte below $20 and $7F as '?'. Bytes from $80 up
/// are left as they are (a UTF-8 name an archive already decoded).
inline std::string printableGuestName(std::string name)
{
    for (char& c : name) {
        const auto b = static_cast<unsigned char>(c);
        if (b < 0x20 || b == 0x7F) c = '?';
    }
    return name;
}

/// For a host file name: the bytes printableGuestName maps and the
/// characters Windows refuses in a name (`<>"|?*`) become '_', and a name
/// whose stem is a Windows device name (CON, PRN, AUX, NUL, COM1-9, LPT1-9,
/// whatever its case and extension) gets a leading '_'. The same on every
/// host, so a file extracted on a Mac copies to a PC.
inline std::string hostSafeLeafName(std::string name)
{
    for (char& c : name) {
        const auto b = static_cast<unsigned char>(c);
        if (b < 0x20 || b == 0x7F || c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*')
            c = '_';
    }
    std::string stem = name.substr(0, name.find('.'));
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    for (char& c : stem) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    const bool numbered = stem.size() == 4 && (stem.compare(0, 3, "COM") == 0 || stem.compare(0, 3, "LPT") == 0) &&
                          stem[3] >= '1' && stem[3] <= '9';
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" || numbered) name.insert(0, 1, '_');
    return name;
}

} // namespace pom2

#endif // POM2_GUEST_NAME_TEXT_H
