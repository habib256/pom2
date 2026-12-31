// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// Settings round-trip regression test (round 10 #4/#5).
//
// The line-oriented key=value store must round-trip ARBITRARY string values:
//   #4 a value containing '#' was truncated on reload (load stripped after
//      the first '#' anywhere) — silently breaking disk paths like
//      "/home/u/My#Disks/game.dsk".
//   #5 a value containing a newline split into two lines, the second dropped.
// Both are fixed: '#' is a comment only at line start, and values are
// escaped (\\, \n, \r) on save / unescaped on load.
//
// Extended 2026-07-30 with the TYPED accessors, which this file previously only
// spot-checked as raw strings — and floats did not in fact round-trip:
// `ostringstream` defaults to 6 significant digits, so 1.0f/3.0f wrote as
// "0.333333" and read back as a DIFFERENT float. Every persisted float (all
// five volumes, ui_scale, and the ~15 NTSC/CRT + voxel shader parameters) thus
// shifted on the first save/load cycle. setFloat now emits the shortest width
// that round-trips, capped at max_digits10.
//
// Also pins BOUNDARY whitespace: load() trims each line (to drop a CRLF '\r'
// artifact), so a value with leading/trailing space or tab only survives
// because escapeValue encodes those positions specially.
//
// Drives save()→load() through a real file by pointing HOME at a temp dir.

#include "TestTempPath.h"
#include "Settings.h"
#include "ResourcePaths.h"
#include "SettingRebuild.h"
#include "SettingsList.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

int main()
{
    namespace fs = std::filesystem;
    const fs::path home = pom2test::tempDir() / "pom2_settings_rt_home";
    fs::remove_all(home);
    fs::create_directories(home);
    // POM2_CONFIG_DIR comes before HOME: exported, it names the developer's own settings.
    ::unsetenv("POM2_CONFIG_DIR");
    ::setenv("HOME", home.string().c_str(), 1);
    // HOME alone does not pin the config directory on Linux/BSD:
    // userConfigDir() prefers XDG_CONFIG_HOME whenever it is set, and a
    // GitHub runner sets it. Left alone, this test resolved to the machine's
    // REAL ~/.config/POM2 — which it then truncates with a 4 MB junk file to
    // exercise the oversize guard — and the "does not cache" check below
    // compared a sandbox path against a machine path and aborted. Both
    // variables point into the sandbox for the whole run.
#if !defined(_WIN32) && !defined(__APPLE__)
    ::setenv("XDG_CONFIG_HOME", (home / "config").string().c_str(), 1);
#endif

    const std::string kHash   = "/home/u/My#Disks/game.dsk";   // '#' mid-value
    const std::string kLeadHash = "#literal-hash-start";        // '#' at value start
    const std::string kNewline = "line1\nline2\nline3";         // embedded newlines
    const std::string kBack    = "weird\\path\\name";           // backslashes
    const std::string kPlain   = "PlainValue123";
    const std::string kDriveLikeNote = "C:\nsecond line";

    {
        pom2::Settings s;
        s.setString("disk_path", kHash);
        s.setString("lead",      kLeadHash);
        s.setString("note",      kNewline);
        s.setString("back",      kBack);
        s.setString("plain",     kPlain);
        s.setString("drive_note", kDriveLikeNote);
        s.setInt   ("num",       4242);
        s.setBool  ("flag",      true);
        assert(s.save());
    }

    {
        pom2::Settings s;
        assert(s.load());
        assert(s.getString("disk_path") == kHash   && "'#' mid-value must survive");
        assert(s.getString("lead")      == kLeadHash&& "'#'-leading value must survive");
        assert(s.getString("note")      == kNewline && "embedded newlines must survive");
        assert(s.getString("back")      == kBack    && "backslashes must survive");
        assert(s.getString("plain")     == kPlain);
        assert(s.getString("drive_note") == kDriveLikeNote);
        // Sanity: the ints/bools still parse.
        assert(s.getString("num")  == "4242");
        assert(s.getString("flag") == "true" || s.getString("flag") == "1");
    }

    // ── Boundary whitespace: load() trims, so only escaping saves these ──
    {
        const std::vector<std::string> ws = {
            " ", "  ", "\t", " \t ", " lead", "trail ", " both ", "  two  ",
            "\tleadtab", "trailtab\t",
        };
        pom2::Settings w;
        for (size_t i = 0; i < ws.size(); ++i) w.setString("w" + std::to_string(i), ws[i]);
        assert(w.save());
        pom2::Settings r;
        assert(r.load());
        for (size_t i = 0; i < ws.size(); ++i) {
            const std::string k = "w" + std::to_string(i);
            if (r.getString(k, "<<missing>>") != ws[i]) {
                std::printf("FAIL: boundary-whitespace value %s did not round-trip "
                            "(want %zu bytes, got %zu)\n", k.c_str(), ws[i].size(),
                            r.getString(k, "").size());
                return 1;
            }
        }
    }

    // ── Typed accessors, floats especially ──────────────────────────────
    {
        const std::vector<int> ints = { 0, 1, -1, 127, -128, 32767, -32768,
                                        2147483647, -2147483647 };
        // 1/3 and 2/3 are the cases the 6-digit default got wrong; the rest
        // cover the exponent forms and everyday slider values.
        const std::vector<float> floats = { 0.0f, 1.0f, -1.0f, 0.5f, 0.75f,
                                            1.0f / 3.0f, 2.0f / 3.0f,
                                            1e-6f, 1e6f, -2.5e-3f, 0.1f, 0.2f };
        pom2::Settings s;
        for (size_t i = 0; i < ints.size(); ++i)   s.setInt  ("i" + std::to_string(i), ints[i]);
        for (size_t i = 0; i < floats.size(); ++i) s.setFloat("f" + std::to_string(i), floats[i]);
        s.setBool("bt", true);
        s.setBool("bf", false);
        assert(s.save());

        pom2::Settings r;
        assert(r.load());
        int bad = 0;
        for (size_t i = 0; i < ints.size(); ++i) {
            const std::string k = "i" + std::to_string(i);
            const int got = r.getInt(k, -999999);
            if (got != ints[i]) {
                std::printf("FAIL: int %s want %d got %d\n", k.c_str(), ints[i], got);
                ++bad;
            }
        }
        for (size_t i = 0; i < floats.size(); ++i) {
            const std::string k = "f" + std::to_string(i);
            const float got = r.getFloat(k, -1e30f);
            if (got != floats[i]) {
                std::printf("FAIL: float %s want %.9g got %.9g (stored \"%s\")\n",
                            k.c_str(), double(floats[i]), double(got),
                            r.getString(k, "?").c_str());
                ++bad;
            }
        }
        if (r.getBool("bt", false) != true || r.getBool("bf", true) != false) {
            std::printf("FAIL: bool round-trip\n");
            ++bad;
        }
        if (bad) { fs::remove_all(home); return 1; }
    }

    // ── A Windows path typed by hand (bug hunt 2026-11-17) ───────────────
    // `\n` / `\t` are escapes, so `C:\new\test` came back as "C:" + newline
    // + "ew" + tab. POM2's own writer doubles backslashes, so a value with a
    // drive letter and ONE backslash is a hand edit, taken literally; what
    // POM2 writes still round-trips, newlines included.
    {
        pom2::Settings w;
        w.setString("own_path", "C:\\new\\x.dsk");
        w.setString("own_nl",   "C:x\nfoo");                 // a real newline
        w.setString("own_cr",   "D:\rfile");
        w.setString("own_tab",  "E:\t");
        w.setString("own_space", "F: ");
        assert(w.save());
        {
            std::ofstream f(w.getStorePath(), std::ios::app | std::ios::binary);
            f << "hand_path=C:\\new\\test\\saves\\game.dsk\r\n";
        }
        pom2::Settings r;
        assert(r.load());
        assert(r.getString("hand_path", "") == "C:\\new\\test\\saves\\game.dsk" &&
               "a hand-typed Windows path was unescaped");
        assert(r.getString("own_path", "") == "C:\\new\\x.dsk");
        assert(r.getString("own_nl", "") == "C:x\nfoo");
        assert(r.getString("own_cr") == "D:\rfile");
        assert(r.getString("own_tab") == "E:\t");
        assert(r.getString("own_space") == "F: ");
    }

    // ── A UNC path typed by hand (bug hunt 2026-12-22) ───────────────────
    // `\\nas\new\disk.dsk` came back as `\nas` + newline + `ew…`. The `\d`
    // in it is no escape POM2's writer emits, so the value is a hand edit and
    // is kept verbatim; a POM2-written value with a real newline (and one
    // with a leading backslash pair) still round-trips.
    {
        pom2::Settings w;
        w.setString("own_unc", "\\\\nas\\share\nnext");      // real newline
        assert(w.save());
        {
            std::ofstream f(w.getStorePath(), std::ios::app | std::ios::binary);
            f << "unc=\\\\nas\\new\\disk.dsk\n";
        }
        pom2::Settings r;
        assert(r.load());
        assert(r.getString("unc", "") == "\\\\nas\\new\\disk.dsk" &&
               "a hand-typed UNC path was unescaped");
        assert(r.getString("own_unc", "") == "\\\\nas\\share\nnext");
    }

    // ── Partial parses are NOT values (round 11 #39) ─────────────────────
    // state.cfg's header invites hand-editing, and `std::stoi`/`std::stof`
    // stop at the first character they cannot use and report success on what
    // they got: "6503 # typo" was read as the CPU clock 6503, "4M" as 4, and
    // "1.5x" as 1.5f. A value that is not entirely a number must fall back to
    // the caller's default — the rule CliDispatcher::parseIntPositive already
    // applies to command-line numbers.
    {
        pom2::Settings s;
        s.setString("bad_int_comment", "6503 # was 1022727");
        s.setString("bad_int_unit",    "4M");
        s.setString("bad_int_trail",   "12abc");
        s.setString("bad_float_unit",  "1.5x");
        s.setString("bad_float_pct",   "80%");
        s.setString("empty_val",       "");
        // Still accepted: a clean number, and one padded with blanks (load()
        // trims the line, but an escaped boundary space survives).
        s.setString("good_int",        "1022727");
        s.setString("good_int_pad",    " 42 ");
        s.setString("good_float",      "0.25");
        s.setString("nan_float",       "nan");
        s.setString("inf_float",       "-inf");
        assert(s.save());

        pom2::Settings r;
        assert(r.load());
        int bad = 0;
        auto wantInt = [&](const char* k, int def, int want) {
            const int got = r.getInt(k, def);
            if (got != want) {
                std::printf("FAIL: getInt(%s) want %d got %d\n", k, want, got);
                ++bad;
            }
        };
        auto wantFloat = [&](const char* k, float def, float want) {
            const float got = r.getFloat(k, def);
            if (got != want) {
                std::printf("FAIL: getFloat(%s) want %g got %g\n",
                            k, double(want), double(got));
                ++bad;
            }
        };
        wantInt("bad_int_comment", 1022727, 1022727);
        wantInt("bad_int_unit",    -7,      -7);
        wantInt("bad_int_trail",   -7,      -7);
        wantInt("empty_val",       -7,      -7);
        wantInt("good_int",        -7,      1022727);
        wantInt("good_int_pad",    -7,      42);
        wantFloat("bad_float_unit", 3.0f,   3.0f);
        wantFloat("nan_float",      0.5f,   0.5f);
        wantFloat("inf_float",      0.5f,   0.5f);
        wantFloat("bad_float_pct",  3.0f,   3.0f);
        wantFloat("good_float",    -1.0f,   0.25f);
        // A missing key is still the default, and getString is untouched by
        // any of this (the raw text is what a path setting needs).
        wantInt("no_such_key", 5, 5);
        assert(r.getString("bad_int_unit") == "4M");
        if (bad) { fs::remove_all(home); return 1; }
    }

    // ── The Joystick panel's binding survives a restart (round 11 #40) ────
    // Only `joystick_square_gate` was ever written, so the pad the user
    // picked, the deadzone they dialled and the two invert flags came back
    // as defaults every launch. `joystick_host` also doubles as the
    // "the user decided" marker: -1 means "(none)" and must not be
    // auto-re-bound, which is why MainWindow reads it with a -2 sentinel
    // rather than a plain -1 default.
    {
        pom2::Settings s;
        s.setInt  ("joystick_host",       -1);
        s.setFloat("joystick_deadzone",   0.175f);
        s.setBool ("joystick_invert_x",   true);
        s.setBool ("joystick_invert_y",   false);
        s.setBool ("joystick_square_gate", false);
        assert(s.save());

        pom2::Settings r;
        assert(r.load());
        assert(r.getInt  ("joystick_host",       -2) == -1);
        assert(r.getFloat("joystick_deadzone",   0.10f) == 0.175f);
        assert(r.getBool ("joystick_invert_x",   false) == true);
        assert(r.getBool ("joystick_invert_y",   true)  == false);
        assert(r.getBool ("joystick_square_gate", true) == false);
        // Absent on a fresh install → the sentinel survives, and the
        // auto-binder stays in charge.
        pom2::Settings fresh;
        assert(fresh.getInt("joystick_host", -2) == -2);
    }

    // A damaged or hostile line-oriented state file must be rejected before
    // getline can grow a multi-megabyte string during application startup.
    {
        pom2::Settings pathProbe;
        std::ofstream huge(pathProbe.getStorePath(),
                           std::ios::binary | std::ios::trunc);
        assert(huge);
        huge.seekp(4 * 1024 * 1024);
        huge.put('x');
        huge.close();
        pom2::Settings rejected;
        assert(!rejected.load());
        // ...and the defaults this session then runs on are not renamed over
        // it: the first save moves the refused file aside, byte for byte.
        const fs::path file(rejected.getStorePath());
        // Existing recovery copies can share the timestamp picked by this save.
        const auto now = std::time(nullptr);
        std::vector<fs::path> archived;
        for (int delta = -2; delta <= 10; ++delta) {
            auto old = file;
            old += ".unreadable-" + std::to_string(now + delta);
            { std::ofstream out(old, std::ios::binary); out << "previous recovery"; }
            archived.push_back(old);
        }
        rejected.setString("after_refusal", "1");
        assert(rejected.save());
        for (const auto& old : archived) {
            std::ifstream in(old, std::ios::binary);
            const std::string contents{std::istreambuf_iterator<char>(in), {}};
            assert(contents == "previous recovery" && "a recovery copy was replaced");
            in.close();
            fs::remove(old);
        }
        int kept = 0;
        for (const auto& e : fs::directory_iterator(file.parent_path())) {
            const std::string nm = e.path().filename().string();
            if (nm.rfind("state.cfg.unreadable-", 0) == 0 ||
                nm.rfind(".pom2_state.unreadable-", 0) == 0) {
                assert(fs::file_size(e.path()) == 4u * 1024u * 1024u + 1u);
                fs::remove(e.path());
                ++kept;
            }
        }
        assert(kept == 1 && "a refused settings file is kept aside");
        pom2::Settings reread;
        assert(reread.load() && reread.getString("after_refusal") == "1");
    }

    // Saving must enforce the loader's limit on the encoded bytes.
    {
        constexpr std::size_t limit = 4u * 1024u * 1024u;
        pom2::Settings s;
        s.setString("payload", "");
        assert(s.save());
        const fs::path file(s.getStorePath());
        const auto overhead = static_cast<std::size_t>(fs::file_size(file));
        std::string payload((limit - overhead) / 2, '\\');
        payload.append((limit - overhead) % 2, 'x');
        s.setString("payload", payload);
        assert(s.save() && fs::file_size(file) == limit);
        pom2::Settings r;
        assert(r.load() && r.getString("payload") == payload);
        s.setString("payload", payload + "x");
        assert(!s.save() && "settings must refuse a file the loader cannot read");
        assert(fs::file_size(file) == limit);
        pom2::Settings unchanged;
        assert(unchanged.load() && unchanged.getString("payload") == payload);
    }

    // ── Where the file goes is ONE decision ──────────────────────────────
    // Settings and the ImGui layout used to resolve their directory with two
    // hand-copied platform dances, and under Emscripten they had drifted:
    // neither knew about the IDBFS mount, so the browser build wrote both to
    // a filesystem that does not survive a reload. Both now call
    // pom2::userConfigDir(); this pins that the store still lands under it.
    {
        pom2::Settings probe;
        const fs::path dir  = pom2::userConfigDir();
        const fs::path file = fs::path(probe.getStorePath());
        assert(!dir.empty() && "a writable HOME must yield a config dir");
        assert(fs::is_directory(dir) && "userConfigDir creates its directory");
        assert(file.parent_path() == dir &&
               "state.cfg lives in userConfigDir()");
        assert(file.filename() == "state.cfg");
        // And it follows the environment rather than a cached first answer —
        // the ImGui ini path is resolved from a different call site at a
        // different moment in startup.
        const fs::path other = home / "elsewhere";
        fs::create_directories(other);
#if defined(__APPLE__)
        ::setenv("HOME", other.string().c_str(), 1);
#elif !defined(_WIN32)
        ::setenv("XDG_CONFIG_HOME", (other / "config").string().c_str(), 1);
#endif
#ifndef _WIN32
        assert(pom2::userConfigDir() != dir &&
               "userConfigDir must not cache its first answer");
        ::setenv("HOME", home.string().c_str(), 1);
#  if !defined(__APPLE__)
        ::setenv("XDG_CONFIG_HOME", (home / "config").string().c_str(), 1);
#  endif
        assert(pom2::userConfigDir() == dir);
#endif
    }

    // ── An unchanged save writes nothing ─────────────────────────────────
    // The browser build has no "on exit" moment (main() never returns under
    // simulate_infinite_loop), so it persists the whole session on a 10 s
    // heartbeat. That is only affordable because a save whose content matches
    // the last one is skipped. Proven by deleting the file underneath: a save
    // that still writes would recreate it.
    {
        pom2::Settings s;
        s.setString("alpha", "one");
        assert(s.save());
        const fs::path file(s.getStorePath());
        assert(fs::exists(file));
        fs::remove(file);
        assert(s.save() && "an unchanged save reports success");
        assert(!fs::exists(file) && "an unchanged save does not write");
        // A real change writes again.
        s.setString("alpha", "two");
        assert(s.save());
        assert(fs::exists(file));
        // Including a change that only REMOVES nothing and adds a key —
        // equality is over the whole store, not over one value.
        fs::remove(file);
        s.setBool("beta", true);
        assert(s.save());
        assert(fs::exists(file) && "a new key counts as a change");
    }

    // ── The list encoding, now that two translation units share it ───────
    // MainWindow_StartupSettings.cpp reads these values and MainWindow_Session.cpp writes
    // them; before SettingsList.h they were two copies of one separator.
    {
        const std::vector<std::string> paths = {
            "/home/u/My Disks/game one.dsk",     // spaces
            "/home/u/a,b;c:d.dsk",               // every punctuation a naive
                                                 // separator would have used
            "/home/u/My#Disks/x.dsk",            // '#'
        };
        const std::string packed = pom2::joinSettingList(paths);
        assert(pom2::splitSettingList(packed) == paths);
        // Through the store, where escaping also applies.
        pom2::Settings s;
        s.setString("library_recents", packed);
        assert(s.save());
        pom2::Settings back;
        assert(back.load());
        assert(pom2::splitSettingList(back.getString("library_recents")) == paths);
        // Empty list, and a trailing separator from a hand-edited file.
        assert(pom2::joinSettingList({}).empty());
        assert(pom2::splitSettingList("").empty());
        assert(pom2::splitSettingList(std::string("a") + pom2::kSettingListSep)
               == std::vector<std::string>{"a"});
        // ARCH-006: an entry holding the separator byte is left out rather
        // than coming back as two bogus paths; its neighbours survive.
        const std::string odd = std::string("/home/u/x") + pom2::kSettingListSep + "y.dsk";
        assert(pom2::splitSettingList(pom2::joinSettingList({"/a.dsk", odd, "/b.dsk"}))
               == (std::vector<std::string>{"/a.dsk", "/b.dsk"}));
    }

    // ── KEYS, which were never escaped ──────────────────────────────────
    // load() decides where a record starts and where it splits BEFORE it
    // unescapes anything, so two characters in a KEY corrupted the store
    // while the same characters in a VALUE were fine:
    //   '='   the split is on the first '=', so "a=b" landed as key "a",
    //         value "b=v" — a different setting, silently.
    //   '#'   at position 0 made the whole line a comment; the key vanished.
    // (Bug hunt 2026-09-06 #H24.)
    {
        const std::string kEqKey   = "weird=key";
        const std::string kHashKey = "#hashkey";
        pom2::Settings s;
        s.setString(kEqKey,   "eqvalue");
        s.setString(kHashKey, "hashvalue");
        s.setString("plain",  "kept");
        assert(s.save());

        pom2::Settings back;
        assert(back.load());
        assert(back.getString(kEqKey,   "MISSING") == "eqvalue");
        assert(back.getString(kHashKey, "MISSING") == "hashvalue");
        assert(back.getString("plain",  "MISSING") == "kept");
        // ...and nothing invented a key from the mangled halves.
        assert(back.getString("weird", "MISSING") == "MISSING");
    }

    // ── A UTF-8 BOM must not eat the first key ──────────────────────────
    // What a Windows editor leaves behind when a user hand-edits the file
    // the header invites them to edit. Three bytes glued to the first key,
    // one setting lost, no message.
    {
        pom2::Settings seed;
        seed.setString("aaa_first", "one");
        seed.setString("zzz_last",  "two");
        assert(seed.save());

        const fs::path file(seed.getStorePath());
        std::string all;
        {
            std::ifstream in(file, std::ios::binary);
            all.assign(std::istreambuf_iterator<char>(in),
                       std::istreambuf_iterator<char>());
        }
        {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << "\xEF\xBB\xBF" << all;
        }
        pom2::Settings back;
        assert(back.load());
        assert(back.getString("aaa_first", "MISSING") == "one");
        assert(back.getString("zzz_last",  "MISSING") == "two");
    }

    // ── The store holds the AI control token: 0600, not 0644 ────────────
    // And a failed save must not leave its temp file behind: the name is
    // unique per call now, so debris would accumulate one file per attempt.
    {
        pom2::Settings s;
        s.setString("ai_control_token", "s3cret");
        assert(s.save());
        const fs::path file(s.getStorePath());
#if !defined(_WIN32)
        const auto perms = fs::status(file).permissions();
        assert((perms & fs::perms::group_all) == fs::perms::none);
        assert((perms & fs::perms::others_all) == fs::perms::none);
        assert((perms & fs::perms::owner_read) != fs::perms::none);
        assert((perms & fs::perms::owner_write) != fs::perms::none);
#endif
        // Make the commit fail without permission tricks: a directory at the
        // store's own path makes the rename fail.
        fs::remove(file);
        fs::create_directory(file);
        s.setString("something_new", "x");
        assert(!s.save());
        int debris = 0;
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(file.parent_path(), ec)) {
            const std::string nm = e.path().filename().string();
            if (nm.size() > 8 && nm.compare(nm.size() - 8, 8, ".pom2tmp") == 0)
                ++debris;
        }
        assert(debris == 0);
        fs::remove_all(file);
    }

    // ── An undo must restore ABSENT as absent, not as "" ────────────────
    // `getString(key, "")` collapses the two cases `has()` exists to tell
    // apart: a missing `slot_N_card` means "use the default card map", an
    // empty one means "no card in that slot". Both Slot Config undo paths
    // wrote the collapsed form back, so a refused Apply on a fresh install
    // (nothing saved yet) turned all seven slots into explicit blanks and the
    // next launch came up with no Disk II, no mouse and no sound card.
    {
        pom2::Settings s;
        const pom2::Settings::Saved absent = s.capture("slot_6_card");
        assert(!absent.present && absent.value.empty());
        s.setString("slot_6_card", "cffa");
        s.restore("slot_6_card", absent);
        assert(!s.has("slot_6_card"));                 // absent, NOT ""
        assert(s.getString("slot_6_card", "diskii") == "diskii");

        // The other direction still round-trips, empty value included.
        s.setString("slot_6_card", "diskii");
        const pom2::Settings::Saved had = s.capture("slot_6_card");
        assert(had.present && had.value == "diskii");
        s.setString("slot_6_card", "cffa");
        s.restore("slot_6_card", had);
        assert(s.has("slot_6_card") && s.getString("slot_6_card", "") == "diskii");

        s.setString("slot_5_card", "");
        const pom2::Settings::Saved emptyOnPurpose = s.capture("slot_5_card");
        assert(emptyOnPurpose.present && emptyOnPurpose.value.empty());
        s.setString("slot_5_card", "smartport35");
        s.restore("slot_5_card", emptyOnPurpose);
        assert(s.has("slot_5_card"));                  // "" is a statement
        assert(s.getString("slot_5_card", "smartport35").empty());

        s.setString("disk", "missing.po");
        s.holdUnresolvedPath("disk");
        s.setString("disk", "");
        assert(s.getString("disk") == "missing.po");
        const auto held = s.capture("disk");
        s.setString("disk", "replacement.po");
        s.restore("disk", held);
        s.setString("disk", "");
        assert(s.getString("disk") == "missing.po");
        s.restore("disk", {true, ""});
        assert(s.has("disk") && s.getString("disk", "fallback").empty());

        s.setString("disk", "missing-again.po");
        s.holdUnresolvedPath("disk");
        s.erase("disk");
        s.setString("disk", "");
        assert(s.has("disk") && s.getString("disk", "fallback").empty());
    }

    // Reusing an instance must load a replacement store, including defaults
    // when the settings file has been removed in the meantime.
    {
        pom2::Settings s;
        const fs::path file(s.getStorePath());
        { std::ofstream out(file); out << "previous=one\n"; }
        assert(s.load() && s.has("previous"));
        { std::ofstream out(file); out << "current=two\n"; }
        assert(s.load() && s.getString("current") == "two" && !s.has("previous"));
        fs::remove(file);
        assert(!s.load() && s.empty());
    }

    // ── A setting the MACHINE has to take leaves nothing behind on refusal ──
    // The Abstraction Levels panel's CCS 7710 / DAN ][ firmware toggles saved
    // the key before the rebuild and never undid it: a refused rebuild kept
    // the old firmware live while the next launch ran the new one.
    {
        pom2::Settings s;
        // Refused, key absent beforehand: nothing is left.
        assert(!pom2::applySettingWithRebuild(s, "ccs7710_firmware", "pom2",
                                              [] { return false; }));
        assert(!s.has("ccs7710_firmware"));
        // Refused, key present beforehand: the old value, not the new one.
        s.setString("ccs7710_firmware", "ccs");
        assert(!pom2::applySettingWithRebuild(s, "ccs7710_firmware", "pom2",
                                              [] { return false; }));
        assert(s.getString("ccs7710_firmware", "") == "ccs");
        // Taken: the new value stands, and the callable really ran.
        int calls = 0;
        assert(pom2::applySettingWithRebuild(s, "ccs7710_firmware", "pom2",
                                             [&] { ++calls; return true; }));
        assert(calls == 1);
        assert(s.getString("ccs7710_firmware", "") == "pom2");
        // A caller that forgot to wire the rebuild undoes its own write
        // rather than persisting a change nothing applied.
        s.setString("dan2_firmware", "eprom");
        assert(!pom2::applySettingWithRebuild(s, "dan2_firmware", "pom2", {}));
        assert(s.getString("dan2_firmware", "") == "eprom");
    }

    // ── A path-list side file keeps folders that are not mounted right now ──
    // The kiosk's ROM-folder list dropped every line that was not a directory
    // on load and saved the result, so a cabinet started once without its USB
    // stick forgot the stick's folder for good.
    {
        const fs::path list = home / "kiosk_romdirs.txt";
        const fs::path stick = home / "stick_games";
        fs::create_directories(stick);
        const std::vector<std::string> dirs = { stick.string(), (home / "share").string() };
        std::error_code ec;
        assert(pom2::writePathListFile(list, dirs, ec));
        fs::remove_all(stick);                         // the stick is unplugged
        auto back = pom2::readPathListFile(list);
        assert(back == dirs);                          // nothing pruned on read
        back.push_back((home / "more").string());      // an Add saves the lot
        assert(pom2::writePathListFile(list, back, ec));
        assert(pom2::readPathListFile(list).size() == 3);
        assert(pom2::readPathListFile(list)[0] == stick.string());
        // CRLF from a hand edit is tolerated, blank lines are not entries.
        { std::ofstream f(list, std::ios::trunc); f << "/a\r\n\n/b\n"; }
        assert((pom2::readPathListFile(list) == std::vector<std::string>{"/a", "/b"}));
        // No list yet is not a failure; one that cannot be read is, and says so.
        bool failed = true;
        assert(pom2::readPathListFile(home / "no_such_list.txt", &failed).empty() && !failed);
        assert(pom2::readPathListFile(list, &failed).size() == 2 && !failed);
        fs::create_directories(home / "unreadable_list.txt");   // opens or not, never reads
        assert(pom2::readPathListFile(home / "unreadable_list.txt", &failed).empty() && failed);
        fs::remove(home / "unreadable_list.txt");
        // Beside state.cfg; a dotfile when state.cfg is the bare $HOME fallback.
        assert(pom2::settingsSidePath("/cfg/pom2/state.cfg", "kiosk_romdirs.txt")
               == fs::path("/cfg/pom2/kiosk_romdirs.txt"));
        assert(pom2::settingsSidePath("/home/u/.pom2_state", "kiosk_romdirs.txt")
               == fs::path("/home/u/.pom2_kiosk_romdirs.txt"));
        // Nothing left behind but the list itself (atomic write, no temp).
        for (const auto& e : fs::directory_iterator(home))
            assert(e.path().extension() != ".pom2tmp");
    }

    // ── Two POM2 windows on one state.cfg ──
    // Each save put its whole store over the file: the last window closed
    // undid every setting changed in the other.
    {
        const auto need = [](bool ok, const char* what) {   // holds in Release too
            if (ok) return;
            std::fprintf(stderr, "two windows: %s\n", what);
            std::abort();
        };
        const auto onDisk = [] { pom2::Settings s; (void)s.load(); return s; };
        const fs::path file = pom2::Settings().getStorePath();
        std::error_code ec;
        fs::remove(file, ec);
        {
            pom2::Settings s;
            (void)s.load();
            s.setString("keep", "k"); s.setString("volume", "1");
            s.setString("profile", "iie"); s.setString("gone", "x");
            need(s.save(), "the first save");
        }
        pom2::Settings a, b;
        need(a.load() && b.load(), "load");
        a.setString("volume", "0.5"); a.setString("new_a", "1"); a.erase("gone");
        need(a.save(), "save A");
        b.setString("profile", "iic");
        b.setString("volume", "1");                    // written again, unchanged
        need(b.save(), "save B");
        {
            const auto d = onDisk();
            need(d.getString("volume") == "0.5", "B put its old value over A's change");
            need(d.getString("new_a") == "1", "B dropped a key A added");
            need(!d.has("gone"), "B brought back a key A erased");
            need(d.getString("profile") == "iic", "B's own change is not there");
            need(d.getString("keep") == "k", "an untouched key went");
        }
        need(b.getString("volume") == "1", "A's value entered the running B");
        // A second save of A: B's change stands, and A's own later one wins.
        a.setString("volume", "0.7");
        need(a.save(), "save A again");
        need(onDisk().getString("profile") == "iic", "A's next save undid B's");
        need(onDisk().getString("volume") == "0.7", "A's next change is lost");
        b.setString("volume", "0.2");
        need(b.save() && onDisk().getString("volume") == "0.2", "the last change of one key wins");
        // An erase here goes over the file too.
        b.erase("new_a"); b.erase("keep");
        need(b.save() && !onDisk().has("keep"), "an erase is lost");
        need(onDisk().has("new_a"), "a key this window never had was erased");
        // No file any more: the whole store is written.
        fs::remove(file, ec);
        a.setString("volume", "0.9");
        need(a.save() && onDisk().getString("profile") == "iie", "a deleted file is not written whole");
        // Saves at the same moment: every window's key is in the file.
        // Loaded first: a load is not under the lock, and on Windows one that
        // crosses another window's rename can fail.
        std::vector<pom2::Settings> stores(6);
        for (auto& s : stores) (void)s.load();
        std::vector<std::thread> windows;
        for (int w = 0; w < 6; ++w)
            windows.emplace_back([w, &s = stores[static_cast<std::size_t>(w)]] {
                for (int i = 0; i < 15; ++i) {
                    s.setInt("window_" + std::to_string(w), i);
                    (void)s.save();
                }
            });
        for (auto& t : windows) t.join();
        const auto d = onDisk();
        for (int w = 0; w < 6; ++w)
            need(d.getInt("window_" + std::to_string(w), -1) == 14, "a save lost another one's key");
    }

    fs::remove_all(home);
    std::printf("OK settings_roundtrip (#-in-value, newline, backslash, "
                "boundary whitespace, int/float/bool round-trip, partial "
                "parses rejected, joystick binding keys, config dir, "
                "unchanged-save skip, list encoding, absent-vs-empty undo, "
                "setting+rebuild revert, path-list side file, two windows)\n");
    return 0;
}
