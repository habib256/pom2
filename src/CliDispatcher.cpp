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

// CliDispatcher.cpp — the verb parser (the Phase-C runner is CliRunner.cpp).
// Inspired by POM1's
// CliDispatcher with the POM1-card-specific verbs (sid, jukebox, codetank,
// microsd, tms9918, …) removed.

#include "CliDispatcher.h"

#include <filesystem>

#include "CpuClock.h"
#include "Logger.h"
#include "Version.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <climits>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace pom2 {
namespace {

bool endsWithIcase(const std::string& s, std::string_view suffix)
{
    if (s.size() < suffix.size()) return false;
    for (size_t i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[s.size() - suffix.size() + i]))
            != std::tolower(static_cast<unsigned char>(suffix[i]))) return false;
    }
    return true;
}

/// Parse a 16-bit address. Apple II convention: addresses are HEX.
/// "$0300", "0x0300", and bare "0300"/"2000" all parse as hex ($0300 /
/// $2000). An optional "$" or "0x"/"0X" prefix is accepted and stripped.
/// The ENTIRE token must be valid hex (no trailing garbage, no leading
/// whitespace/sign) or it's a parse error. Range $0000-$FFFF.
/// (Decimal input is intentionally NOT supported — bare tokens are hex so
/// "--run 2000" means $2000, not 2000 decimal.)
bool parseAddr16(const std::string& s, int& out)
{
    std::string_view digits(s);
    if (digits.substr(0, 2) == "0x" || digits.substr(0, 2) == "0X")
        digits.remove_prefix(2);
    else if (!digits.empty() && digits.front() == '$')
        digits.remove_prefix(1);
    uint16_t address = 0;
    const auto end = digits.data() + digits.size();
    const auto result = std::from_chars(digits.data(), end, address, 16);
    if (result.ec != std::errc{} || result.ptr != end) return false;
    out = address;
    return true;
}

bool parseIntPositive(const std::string& s, int& out)
{
    try {
        size_t idx = 0;
        long n = std::stol(s, &idx, 10);
        // Reject trailing junk, negatives, AND values that would overflow int
        // (std::stol caps at LONG_MAX; the cast below would wrap a huge value
        // to a bogus-but-positive cycles/frame or step count).
        if (idx != s.size() || n < 0 || n > INT_MAX) return false;
        out = static_cast<int>(n);
        return true;
    } catch (...) { return false; }
}

bool splitOnColon(const std::string& s, std::string& l, std::string& r)
{
    auto pos = s.find(':');
    if (pos == std::string::npos) return false;
    l = s.substr(0, pos);
    r = s.substr(pos + 1);
    return !l.empty() && !r.empty();
}

bool parsePresetName(const std::string& raw, CliPreset& out)
{
    std::string s = raw;
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s == "ii"  || s == "apple2"  || s == "appleii")  { out = CliPreset::AppleII;     return true; }
    if (s == "ii+" || s == "iiplus" || s == "apple2plus" ||
        s == "appleiiplus" || s == "ii-plus") { out = CliPreset::AppleIIPlus; return true; }
    if (s == "iie-u" || s == "iie-unenh" || s == "iie-unenhanced" ||
        s == "iieunenhanced" || s == "apple2e-1983" || s == "//e-u")
                                            { out = CliPreset::AppleIIeUnenhanced; return true; }
    if (s == "iie" || s == "apple2e" || s == "appleiie" ||
        s == "//e" || s == "iie-enhanced")  { out = CliPreset::AppleIIe;    return true; }
    if (s == "iic" || s == "apple2c" || s == "appleiic" ||
        s == "//c")                         { out = CliPreset::AppleIIc;    return true; }
    if (s == "iic+" || s == "iicplus" || s == "apple2cplus" ||
        s == "apple2cp" || s == "appleiicplus" ||
        s == "//c+")                        { out = CliPreset::AppleIIcPlus; return true; }
    if (s == "iie-u-pal" || s == "iieupal" || s == "iie-unenh-pal" ||
        s == "//e-u-pal" || s == "apple2e-1983-pal" ||
        s == "frenchtouch")                 { out = CliPreset::AppleIIeUnenhancedPAL; return true; }
    if (s == "iie-pal" || s == "iiepal" || s == "apple2e-pal" ||
        s == "//e-pal")                     { out = CliPreset::AppleIIePAL; return true; }
    if (s == "iic-pal" || s == "iicpal" || s == "apple2c-pal" ||
        s == "//c-pal" || s == "chatmauve") { out = CliPreset::AppleIIcPAL; return true; }
    return false;
}

void printUsage()
{
    std::fprintf(stderr,
        "Usage: POM2 [options] [disk-image]\n"
        "\n"
        "  disk-image                 Mount + boot a disk (.dsk/.do/.po/.nib/.nb2/\n"
        "                              .woz/.moof/.d13/.hdv/.2mg/.2img/.image). Slot is\n"
        "                              auto-picked from type. Boots under the saved profile.\n"
        "                              May be a TNFS URL — tnfs://host[:port]/\n"
        "                              path/image.po — which is fetched into a\n"
        "                              local cache and then booted like any\n"
        "                              other image. Cached by host+port+path,\n"
        "                              so a second run needs no network. Also an\n"
        "                              http(s) URL, a .zip, .7z or .gz holding\n"
        "                              an image, a ShrinkIt, DiskCopy 4.2,\n"
        "                              Applesauce .a2r or Trackstar .app\n"
        "                              image, or a .pom2rec recording.\n"
        "  --kiosk                    Full-screen, no menus/panels — just the\n"
        "                              screen. Implies booting [disk-image].\n"
        "                              Ctrl+Alt+F (or F10) or the in-kiosk\n"
        "                              menu exits to the windowed GUI;\n"
        "                              Alt-F4 quits.\n"
        "  --tnfs-open-legacy         Open a verified legacy TNFS cache image offline.\n"
        "  --prodos-folder <dir>      Serve a host directory as a ProDOS\n"
        "                              volume on an HDV card. Not bootable\n"
        "                              (no boot blocks): boot a ProDOS disk\n"
        "                              to reach /HOST/. With a .hdv/.2mg\n"
        "                              disk-image the folder is drive 2.\n"
        "  --fujinet[=PORT]           Plug a FujiNet relay card and listen on\n"
        "                             127.0.0.1:PORT (default 1985) for a\n"
        "                             FujiNet desktop build to connect.\n"
        "  --fujinet-serial[=DEV]     Same, over a serial device: a peer\n"
        "                             built as FujiNet-PC SLIP_PROTOCOL=COM on\n"
        "                             a crossed serial link (no FujiNet board\n"
        "                             firmware speaks this). DEV omitted =\n"
        "                             auto-pick when exactly one is present.\n"
        "  --fujinet-slot N           Which slot the card goes in. Without it,\n"
        "                             slot 7 is preferred and POM2 falls back\n"
        "                             to the first free slot if 7 is taken.\n"
        "  --slot N=KEY               Put card KEY (ssc, grappler, printer, …,\n"
        "                             or 'empty') in slot N, as Slot Config's\n"
        "                             Apply would. Repeatable.\n"
        "  --ezcolor[=N]              Put an E-Z Color (TMS9918A) in slot N\n"
        "                             (default 4): --slot N=ezcolor.\n"
        "  --printer-port N:K=V,...   Set the printer side of slot N. Super\n"
        "                             Serial: mode=comm|printer|sicp8|sicp8a,\n"
        "                             dsw1=0xNN, dsw2=0xNN, cable=auto|none|\n"
        "                             printer|printer-offline|modem|null-modem,\n"
        "                             tap=on|off. Grappler+: online=on|off,\n"
        "                             paper=ok|out, printer=connected|none,\n"
        "                             busy=on|off, type=0-7. Repeatable;\n"
        "                             see docs/printer-detection.md.\n"
        "\n"
        "Startup options:\n"
        "  -p, --preset <ii|ii+|iie-u|iie|iic|iic+|iie-u-pal|iie-pal|iic-pal>\n"
        "                             System profile to boot into\n"
        "  --config-profile NAME    Open a saved desktop configuration profile\n"
        "  --ii-plus, --ii+           Force II+ mode (ignore roms/apple2e.rom)\n"
        "  --speed <cycles/frame>     Host pacing of the whole machine, sound and printer included\n"
        "                             (1x = one video frame: NTSC 17030, PAL 20280)\n"
        "  --cpu-max                  Run the whole machine flat-out (speed depends on the host)\n"
        "  --ai-control[=PORT]        Start loopback control + screen capture server.\n"
        "                              Uses the token from the AI Control panel\n"
        "                              (`ai_control_token`) or $POM2_AI_CONTROL_TOKEN;\n"
        "                              without one it runs token-less on loopback,\n"
        "                              fenced against browser pages by Origin/Host.\n"
        "  --tape <path>              Preload + auto-play tape\n"
        "  --35-disk1 <path>          Mount 400/800K GCR image in //c+ internal drive\n"
        "  --35-disk2 <path>          Mount 400/800K GCR image in //c+ external drive 1\n"
        "  --35-disk3 <path>          Mount 400/800K GCR image in //c+ external drive 2\n"
        "                              Require the //c+ profile; mount without booting.\n"
        "                              After a --session-load, a swap in that drive.\n"
        "  --watch-disks              Restart when another program rewrites a mounted\n"
        "                              disk image: your assembler's next build\n"
        "  --mount sNdM:<path>        Put an image in slot N, drive M (s6d2 = Disk II\n"
        "                              drive 2; s5d1 = the first SmartPort unit) after\n"
        "                              the disk-image above booted. Repeatable. After\n"
        "                              a --session-load it is an action instead: the\n"
        "                              disk is swapped into the restored drive, its\n"
        "                              head, motor and phases kept.\n"
        "  --blank-disk [<drive>:]<path>\n"
        "                              Insert an UNFORMATTED 5.25\" diskette (no address\n"
        "                              fields) in Disk II drive 1 or 2 (default 2).\n"
        "                              Reads as I/O ERROR until the guest INITs it;\n"
        "                              <path> is created and must not already exist.\n"
        "  --save-tape <path>         Dump captured tape on shutdown\n"
        "  --save-tape-format <aci|wav>   Format hint; explicit .aci/.wav wins\n"
        "  --display <mode>           Hi-res render mode at boot. mode = ntsc | chatmauve\n"
        "                              | mono-white | mono-green | mono-amber\n"
        "  --rgb-card-invert-bit7[=on|off]\n"
        "                              Le Chat Mauve / Video-7 Dragon-Wars compat:\n"
        "                              XOR bit 7 of DHGR-Mixed bytes at decode.\n"
        "  --symbols <file>           Debugger labels: an ACME label file, AppleWin\n"
        "                              .sym, VICE/cc65 labels or a cc65 .dbg.\n"
        "  --source-map <file>        Debugger source map: an ACME report, a cc65\n"
        "                              .dbg or a .p2map (after --symbols, whose\n"
        "                              labels an ACME !pseudopc may name).\n"
        "\n"
        "Actions (submitted in command-line order after startup settles; from the\n"
        "first session/snapshot load or program load to the --run or --step after\n"
        "it, the machine is held still, so nothing runs in between):\n"
        "  --load <addr>:<path>       Load raw binary at addr (RAM below $C000 is\n"
        "                              always MAIN; $D000 up goes through the\n"
        "                              language card as banked)\n"
        "  --load <path>              The same, at the address the file name carries:\n"
        "                              NAME#06AAAA (ProDOS BIN, AAAA = load address)\n"
        "  --load <bank>:[addr:]<path> Into that bank's RAM whatever is mapped:\n"
        "                              main, auxN (below $C000), lc1/lc2 ($D000;\n"
        "                              $E000 up is the shared lc0), auxNlcN,\n"
        "                              e.g. lc2:D000:part.bin (docs/debugger-banks.md)\n"
        "  --run <addr>               Set the PC to addr and run (registers, stack\n"
        "                              and the rest of the machine are untouched)\n"
        "  --break <addr>             Debugger breakpoint at addr, any bank; opens\n"
        "                              the Debugger window\n"
        "  --stop                     End the sequence STOPPED, the Debugger open,\n"
        "                              instead of running: after a --session-load,\n"
        "                              at the session's PC; with --run <addr>, at\n"
        "                              <addr> before its first instruction (the PC\n"
        "                              is set, nothing runs, no breakpoint is left).\n"
        "                              Wherever it is written. Without it, a session\n"
        "                              saved stopped comes back stopped and one saved\n"
        "                              running comes back running; an older session\n"
        "                              leaves the machine as it was\n"
        "  --paste <file>             Feed file contents to keyboard (<=4096)\n"
        "  --step <N>                 Queue N single steps; does not wait before next action\n"
        "  --trace-brk                log CPU state + PC trace on every BRK\n"
        "  --beam-view                show the screen as the tube has it at this cycle (the frame in\n"
        "                             progress above the beam, the previous one below), for the\n"
        "                             debugger and slow motion; the Beam Inspector's \"Beam view\" box\n"
        "  --play / --rec / --rewind  Cassette transport\n"
        "  --snapshot-save <path>     Write snapshot\n"
        "  --snapshot-load <path>     Restore CPU/RAM on the matching machine\n"
        "  --session-save <path>      Bundle supported machine, media and tapes (.pom2session);\n"
        "                              records each drive's source file path, so it\n"
        "                              can be reopened (a host path: do not share it)\n"
        "  --session-save-no-paths <path>\n"
        "                              The same, recording no path\n"
        "  --session-load <path>      Rebuild machine and restore its session (its\n"
        "                              disks as embedded, never reopened by default)\n"
        "  --session-reopen-disks     After the --session-load before it: put each\n"
        "                              recorded source file back in its drive, as a\n"
        "                              disk swap; a missing one keeps the session's\n"
        "                              copy. A later --mount for a drive wins.\n"
        "                              A session also carries the debugger's breakpoints,\n"
        "                              watches and symbol/source-map paths: they are\n"
        "                              restored into a debugger that has none, and an\n"
        "                              occupied one is kept (and says so). After the\n"
        "                              --session-load, these decide instead:\n"
        "  --session-keep-debugger    Never touch the running debugger\n"
        "  --session-replace-debugger The session's breakpoints replace the current ones\n"
        "\n"
        "  -h, --help                 Show this and exit\n"
        "  -v, --version              Print the version and exit\n"
        "\n"
        "Environment (every POM2_* variable POM2 itself reads is listed here, and\n"
        "cli_kiosk checks that it stays so):\n"
        "  POM2_AI_CONTROL_TOKEN      Token --ai-control requires; wins over the\n"
        "                             ai_control_token setting\n"
        "  POM2_CONFIG_DIR           Alternative desktop configuration directory\n"
        "  POM2_LOG=debug|warn|error  What the console prints: debug adds the detail\n"
        "                             (ROMs found, audio buffers, resets); the default\n"
        "                             is the machine, the media and anything wrong\n"
        "  POM2_UI_OPEN_MENU=<a/b>    Development: open that menu after start-up (for\n"
        "                             a window capture), e.g. View/Layout\n"
        "  POM2_MEDIA_WRITE_DEFAULT   protected (or 0/no/false): every disk image\n"
        "                             mounts write-protected; ctest sets it\n"
        "  POM2_AUTO_BOOT_HDV=<s>     Boot the HDV in drive 1 <s> seconds after start\n"
        "  POM2_AUTO_QUIT=<s>         Close cleanly <s> seconds after start\n"
        "  POM2_HOST_LD_LIBRARY_PATH, POM2_HOST_LD_LIBRARY_PATH_SET  Set by the\n"
        "                             AppImage's AppRun: the caller's library path,\n"
        "                             given back to the browser POM2 opens\n"
        "  POM2_UNIDISK_ROM=<path>    Firmware image for the UniDisk drive processor\n"
        "  POM2_IWM_AUTHORITATIVE=0   //c+: the IWM in full shadow mode (diagnostic)\n"
        "  POM2_TRACE_PRINTER=1|<path>  Printer trace from launch\n"
        "  POM2_TRACE_PC=<path>       Every executed PC to <path> (POM2_TRACE_PC_MAX\n"
        "                             caps it, 3 000 000 by default)\n"
        "  POM2_DEBUG_DISK_STREAM=<path>  The Disk II's delivered bytes to <path>\n"
        "  Diagnostic switches (set = on), output on the log: POM2_TRACE_HANG,\n"
        "  POM2_TRACE_BANK, POM2_TRACE_ILLEGAL, POM2_TRACE_IIE_REBOOT, POM2_TRACE_LSS,\n"
        "  POM2_TRACE_WRITEFLUX, POM2_TRACE_IWM_SENSE, POM2_TRACE_SMARTPORT_BUS,\n"
        "  POM2_TRACE_HDV, POM2_TRACE_CFFA, POM2_TRACE_FUJINET, POM2_SP_TRACE,\n"
        "  POM2_MOUSE_TRACE, POM2_DEBUG_DISK, POM2_DEBUG_DISK_READS,\n"
        "  POM2_DUMP_SLOT_ROM.\n"
        "  POM2_WINDOW_SHOT=<file.png>: creating <file.png>.request makes POM2 save a\n"
        "  picture of its own window, panels included, to that file.\n"
        "  POM2_UI_COMMANDS=<id;id>: command-palette ids run once after start-up\n"
        "  (layout.debug, speed.slow.1, ...).\n");
}

} // namespace

std::string resolveSaveTapePath(const std::string& path, CliSaveTapeFormat hint)
{
    if (path.empty()) return path;
    const bool hasAci = endsWithIcase(path, ".aci");
    const bool hasWav = endsWithIcase(path, ".wav");
    if (hasAci || hasWav) return path;
    switch (hint) {
        case CliSaveTapeFormat::Aci: return path + ".aci";
        case CliSaveTapeFormat::Wav: return path + ".wav";
        case CliSaveTapeFormat::NoHint: default: return path + ".aci";
    }
}

void absolutizeCliPaths(CliPlan& plan)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path cwd = fs::current_path(ec);
    if (ec || cwd.empty()) return;
    // An output may not exist yet; an input is only anchored when it exists
    // here, so a name the resource search resolves later is left alone.
    auto anchor = [&](std::string& p, bool output) {
        if (p.empty() || p.find("://") != std::string::npos) return;
        const fs::path rel(pom2::fsPath(p));
        if (rel.is_absolute()) return;
        std::error_code e;
        if (!output && !fs::exists(cwd / rel, e)) return;
        p = pom2::utf8((cwd / rel).lexically_normal());
    };
    anchor(plan.bootDiskPath, false);
    anchor(plan.prodosFolderPath, false);
    anchor(plan.initialTapePath, false);
    anchor(plan.saveTapePath, true);
    anchor(plan.disk35Internal, false);
    anchor(plan.disk35External, false);
    anchor(plan.disk35ExternalSecond, false);
    anchor(plan.blankDiskPath, true);
    anchor(plan.symbolsPath, false);
    anchor(plan.sourceMapPath, false);
    for (CliPlan::Mount& m : plan.mounts) anchor(m.path, false);
    for (CliAction& a : plan.deferredActions) {
        switch (a.kind) {
        case CliAction::Kind::Load:
        case CliAction::Kind::Paste:
        case CliAction::Kind::SnapshotLoad:
        case CliAction::Kind::SessionLoad:
        case CliAction::Kind::Mount:        anchor(a.pathS, false); break;
        case CliAction::Kind::SnapshotSave:
        case CliAction::Kind::SessionSave:  anchor(a.pathS, true);  break;
        default: break;
        }
    }
}

std::optional<CliPlan> parseCli(int argc, char* argv[], bool& helpRequestedOut)
{
    helpRequestedOut = false;
    CliPlan plan;
    // A `--mount` after a `--session-load` is ordered with the actions.
    bool sawSessionLoad = false;

    auto needArg = [&](int& i, const char* flag) -> const char* {
        if (i + 1 >= argc) {
            pom2::log().error("CLI", std::string(flag) + " requires an argument");
            return nullptr;
        }
        return argv[++i];
    };

    // ── "--flag VALUE" for a flag that only takes "--flag=VALUE" ────────
    // `--ai-control`, `--fujinet`, `--fujinet-serial`, `--ezcolor` and
    // `--rgb-card-invert-bit7` carry their value after an `=`; written with a
    // space the value fell through to the POSITIONAL branch and became
    // `bootDiskPath`. `POM2 --ai-control 6503` therefore armed the server on
    // the DEFAULT port and then reported "unrecognised disk image: 6503" —
    // two wrong things from one plausible command line, neither of them an
    // error.
    //
    // The test is deliberately narrow rather than the general "next token
    // does not start with '-'": `POM2 --ai-control game.dsk` is a legitimate
    // invocation (bare flag + positional disk) and must keep working. So each
    // flag only rejects a next token that looks like ITS OWN value.
    auto looksLikePort = [](const char* s) {
        if (!s || !*s) return false;
        for (const char* p = s; *p; ++p)
            if (*p < '0' || *p > '9') return false;
        return true;
    };
    auto looksLikeOnOff = [](const char* s) {
        if (!s) return false;
        std::string v = s;
        for (char& c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return v == "on" || v == "off" || v == "true" || v == "false" ||
               v == "1"  || v == "0";
    };
    auto looksLikeSerialDevice = [](const char* s) {
        if (!s) return false;
        const std::string v = s;
        if (v.rfind("/dev/", 0) == 0) return true;
        if (v.size() >= 4 && (v[0] == 'C' || v[0] == 'c') &&
            (v[1] == 'O' || v[1] == 'o') && (v[2] == 'M' || v[2] == 'm')) {
            for (std::size_t k = 3; k < v.size(); ++k)
                if (v[k] < '0' || v[k] > '9') return false;
            return true;
        }
        return false;
    };
    // Returns true when the command line is bad and the caller must bail.
    auto rejectSpacedValue = [&](int i, const char* flag,
                                 bool (*looks)(const char*)) -> bool {
        if (i + 1 >= argc) return false;
        if (!looks(argv[i + 1])) return false;
        pom2::log().error("CLI", std::string(flag) + " takes its value as " +
                                 flag + "=VALUE, not \"" + flag + " " +
                                 argv[i + 1] + "\"");
        return true;
    };

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];

        // These set up the machine POM2 starts with, which the session has
        // replaced by the time they are reached: accepted, then lost.
        if (sawSessionLoad) {
            const std::string flag = a.substr(0, a.find('='));
            for (const char* startup : {"-p", "--preset", "--ii-plus", "--ii+",
                                        "--blank-disk", "--prodos-folder", "--tape", "--slot", "--ezcolor",
                                        "--fujinet", "--fujinet-serial", "--fujinet-slot"})
                if (flag == startup) {
                    pom2::log().error("CLI", flag + " sets up the start-up machine, which --session-load "
                                             "replaces: it cannot follow it");
                    return std::nullopt;
                }
        }

        // LaunchServices still hands `-psn_0_NNNN` to an app it opens from
        // Finder on some macOS releases (a quarantined first launch, which is
        // exactly how an unnotarised POM2.app is first opened). Rejected as an
        // unknown flag, it made that first launch quit with no window.
        // (Spelt without a quoted dash: the usage/parser symmetry test reads
        // every "-x literal here as a flag the usage text must document.)
        if (a.size() > 5 && a[0] == '-' && a.compare(1, 4, "psn_") == 0) continue;

        if (a == "-h" || a == "--help") {
            printUsage();
            helpRequestedOut = true;
            return std::nullopt;
        }
        // `pom2_headless --version` has always worked; `POM2 --version` was
        // rejected as an unknown flag, which is the one thing a user reaching
        // for it (attaching a version to a bug report) cannot work around.
        // Same exit path as --help: printed, and the caller exits 0.
        if (a == "--version" || a == "-v") {
            std::printf("POM2: %s\n", POM2_VERSION_STRING);
            helpRequestedOut = true;
            return std::nullopt;
        }
        if (a == "-p" || a == "--preset") {
            const char* v = needArg(i, "--preset"); if (!v) return std::nullopt;
            if (!parsePresetName(v, plan.preset)) {
                pom2::log().error("CLI", std::string("unknown preset: ") + v);
                return std::nullopt;
            }
        }
        else if (a == "--cpu-max") {
            plan.cpuMax = true;
        }
        else if (a == "--watch-disks") {
            plan.watchDisks = true;
        }
        else if (a == "--ai-control" || a.rfind("--ai-control=", 0) == 0) {
            plan.aiControl = true;
            const auto eq = a.find('=');
            if (eq == std::string::npos &&
                rejectSpacedValue(i, "--ai-control", looksLikePort))
                return std::nullopt;
            if (eq != std::string::npos) {
                // parseIntPositive, not atoi — the rule the rest of the parser
                // already applies (see --fujinet-slot). atoi has no error
                // channel: it stops at the first non-digit, so
                // `--ai-control=8080junk` armed 8080, and its out-of-range
                // result is a WRAPPED int, so `--ai-control=4294967376` came
                // back as a perfectly valid 80 and the control server bound
                // there. A port is either a port or a typo (bug hunt #10).
                int p = 0;
                if (!parseIntPositive(a.substr(eq + 1), p) ||
                    p <= 0 || p > 65535) {
                    pom2::log().error("CLI", "--ai-control port out of range: " +
                                                 a.substr(eq + 1));
                    return std::nullopt;
                }
                plan.aiControlPort = p;
            }
        }
        else if (a == "--ii-plus" || a == "--ii+") {
            plan.forceIIPlus = true;
        }
        else if (a == "--kiosk") {
            plan.kiosk = true;
        }
        else if (a == "--tnfs-open-legacy") plan.tnfsOpenLegacy = true;
        else if (a == "--prodos-folder") {
            const char* v = needArg(i, "--prodos-folder"); if (!v) return std::nullopt;
            plan.prodosFolderPath = v;
        }
        else if (a == "--fujinet" || a.rfind("--fujinet=", 0) == 0) {
            plan.fujiNet = CliPlan::FujiNetTransport::Tcp;
            const auto eq = a.find('=');
            if (eq == std::string::npos &&
                rejectSpacedValue(i, "--fujinet", looksLikePort))
                return std::nullopt;
            if (eq != std::string::npos) {
                // Same as --ai-control above: atoi truncated `--fujinet=1985x`
                // to 1985 and wrapped `--fujinet=4294968021` to 725.
                int p = 0;
                if (!parseIntPositive(a.substr(eq + 1), p) ||
                    p <= 0 || p > 65535) {
                    pom2::log().error("CLI", "--fujinet: port out of range: " +
                                                 a.substr(eq + 1));
                    return std::nullopt;
                }
                plan.fujiNetPort = p;
            }
        }
        else if (a == "--fujinet-serial" || a.rfind("--fujinet-serial=", 0) == 0) {
            plan.fujiNet = CliPlan::FujiNetTransport::Serial;
            const auto eq = a.find('=');
            if (eq == std::string::npos &&
                rejectSpacedValue(i, "--fujinet-serial", looksLikeSerialDevice))
                return std::nullopt;
            if (eq != std::string::npos) plan.fujiNetSerialPath = a.substr(eq + 1);
        }
        else if (a == "--fujinet-slot") {
            const char* v = needArg(i, "--fujinet-slot"); if (!v) return std::nullopt;
            // parseIntPositive, not atoi: the same rule the rest of the
            // parser applies. `--fujinet-slot 3junk` came back as a
            // perfectly good 3, which is the shape of a typo nobody notices.
            int s = 0;
            if (!parseIntPositive(v, s) || s < 1 || s > 7) {
                pom2::log().error("CLI", std::string("--fujinet-slot must be 1-7, got ") + v);
                return std::nullopt;
            }
            plan.fujiNetSlot         = s;
            plan.fujiNetSlotExplicit = true;
        }
        else if (a == "--slot") {
            const char* v = needArg(i, "--slot"); if (!v) return std::nullopt;
            const std::string spec = v;
            const auto eq = spec.find('=');
            if (eq != 1 || spec[0] < '1' || spec[0] > '7') {
                pom2::log().error("CLI", "--slot expects N=KEY with N 1-7, got " + spec);
                return std::nullopt;
            }
            std::string key = spec.substr(2);
            // `empty` is the spelling that empties a slot; a bare `N=` is a
            // missing key (`--slot 3=$CARD` with CARD unset), not a request
            // to unplug the card — it matched the catalogue's own "" row and
            // rebuilt the machine without it (bug hunt 2026-11-17).
            if (key.empty()) {
                pom2::log().error("CLI", "--slot " + spec + ": no card key (use N=empty to empty a slot)");
                return std::nullopt;
            }
            if (key == "empty") key.clear();
            plan.slotCards.emplace_back(spec[0] - '0', key);
        }
        else if (a == "--ezcolor" || a.rfind("--ezcolor=", 0) == 0) {
            // Shorthand for --slot N=ezcolor, the spelling a2shot uses too.
            int slot = 4;
            if (a.size() > 9) {
                const std::string v = a.substr(10);
                if (v.size() != 1 || v[0] < '1' || v[0] > '7') {
                    pom2::log().error("CLI", "--ezcolor expects a slot 1-7, got: " + v);
                    return std::nullopt;
                }
                slot = v[0] - '0';
            } else if (rejectSpacedValue(i, "--ezcolor", looksLikePort)) {
                return std::nullopt;
            }
            plan.slotCards.emplace_back(slot, "ezcolor");
        }
        else if (a == "--printer-port") {
            const char* v = needArg(i, "--printer-port"); if (!v) return std::nullopt;
            // Shape only (N:something); the options are checked against the
            // card once it exists (PrinterPortControl, in main).
            const std::string spec = v;
            if (spec.size() < 3 || spec[1] != ':' || spec[0] < '1' || spec[0] > '7') {
                pom2::log().error("CLI", "--printer-port expects N:key=value,... "
                                         "with N 1-7, got " + spec);
                return std::nullopt;
            }
            if (sawSessionLoad) {
                // After a --session-load: on the RESTORED card, in order — the
                // load rebuilds an SSC whose identity it changed, and a spec
                // applied before it was silently lost (bug hunt 2026-12-09).
                CliAction act{};
                act.kind = CliAction::Kind::PrinterPort;
                act.pathS = spec;
                plan.deferredActions.push_back(std::move(act));
            } else {
                plan.printerPortSpecs.emplace_back(spec);
            }
        }
        else if (a == "--display") {
            const char* v = needArg(i, "--display"); if (!v) return std::nullopt;
            const std::string s = v;
            if      (s == "ntsc"        || s == "color-ntsc")  plan.displayMode = CliDisplayMode::ColorNTSC;
            else if (s == "chatmauve"   || s == "chat-mauve"
                  || s == "rgb"         || s == "le-chat-mauve") plan.displayMode = CliDisplayMode::ChatMauveRGB;
            else if (s == "mono-white"  || s == "white")       plan.displayMode = CliDisplayMode::MonoWhite;
            else if (s == "mono-green"  || s == "green"
                  || s == "p31")                                plan.displayMode = CliDisplayMode::MonoGreen;
            else if (s == "mono-amber"  || s == "amber")       plan.displayMode = CliDisplayMode::MonoAmber;
            else {
                pom2::log().error("CLI", std::string("unknown --display mode: ") + v
                    + " (expected ntsc|chatmauve|mono-white|mono-green|mono-amber)");
                return std::nullopt;
            }
        }
        else if (a == "--config-profile") {
            const char* v = needArg(i, "--config-profile");
            if (!v || !*v || v[0] == '-') {
                pom2::log().error("CLI", "--config-profile requires a profile name");
                return std::nullopt;
            }
            plan.configProfile = v;
        }
        else if (a == "--speed") {
            const char* v = needArg(i, "--speed"); if (!v) return std::nullopt;
            int n; if (!parseIntPositive(v, n) || n <= 0) {
                pom2::log().error("CLI", std::string("invalid --speed: ") + v);
                return std::nullopt;
            }
            // Shared ceiling with the AI server's POST /speed —
            // POM2_MAX_CYCLES_PER_FRAME in CpuClock.h (rationale there).
            // Clamp + warn rather than reject so existing scripted
            // launches keep working.
            if (n > POM2_MAX_CYCLES_PER_FRAME) {
                pom2::log().warn("CLI",
                    "--speed " + std::to_string(n) + " exceeds the " +
                    std::to_string(POM2_MAX_CYCLES_PER_FRAME) +
                    " cycles/frame ceiling — clamped");
                n = POM2_MAX_CYCLES_PER_FRAME;
            }
            plan.executionSpeed = n;
        }
        else if (a == "--rgb-card-invert-bit7"
              || a.rfind("--rgb-card-invert-bit7=", 0) == 0) {
            // Bare flag = enable; `=on`/`=off`/`=true`/`=false`/`=1`/`=0` honoured.
            const auto eq = a.find('=');
            if (eq == std::string::npos) {
                if (rejectSpacedValue(i, "--rgb-card-invert-bit7", looksLikeOnOff))
                    return std::nullopt;
                plan.rgbCardInvertBit7 = true;
            } else {
                std::string v = a.substr(eq + 1);
                for (char& c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if      (v == "on"  || v == "true"  || v == "1") plan.rgbCardInvertBit7 = true;
                else if (v == "off" || v == "false" || v == "0") plan.rgbCardInvertBit7 = false;
                else {
                    pom2::log().error("CLI", "--rgb-card-invert-bit7 expects on|off, got: " + v);
                    return std::nullopt;
                }
            }
        }
        else if (a == "--35-disk1") {
            const char* v = needArg(i, "--35-disk1"); if (!v) return std::nullopt;
            if (sawSessionLoad) {
                // After a --session-load: a swap in the restored drive, in order.
                CliAction act{};
                act.kind = CliAction::Kind::Mount;
                act.slotI = 0; act.driveI = 1; act.pathS = v;
                plan.deferredActions.push_back(std::move(act));
            } else {
                plan.disk35Internal = v;
            }
        }
        else if (a == "--35-disk2") {
            const char* v = needArg(i, "--35-disk2"); if (!v) return std::nullopt;
            if (sawSessionLoad) {
                // After a --session-load: a swap in the restored drive, in order.
                CliAction act{};
                act.kind = CliAction::Kind::Mount;
                act.slotI = 0; act.driveI = 2; act.pathS = v;
                plan.deferredActions.push_back(std::move(act));
            } else {
                plan.disk35External = v;
            }
        }
        else if (a == "--35-disk3") {
            const char* v = needArg(i, "--35-disk3"); if (!v) return std::nullopt;
            if (sawSessionLoad) {
                // After a --session-load: a swap in the restored drive, in order.
                CliAction act{};
                act.kind = CliAction::Kind::Mount;
                act.slotI = 0; act.driveI = 3; act.pathS = v;
                plan.deferredActions.push_back(std::move(act));
            } else {
                plan.disk35ExternalSecond = v;
            }
        }
        else if (a == "--mount") {
            const char* v = needArg(i, "--mount"); if (!v) return std::nullopt;
            const std::string spec(v);
            const auto colon = spec.find(':');
            CliPlan::Mount m;
            int n = 0;
            const std::string key = colon == std::string::npos ? spec : spec.substr(0, colon);
            // Digits only after the d: sscanf alone took "s6d+1" and "s6d 1".
            const bool digits = key.size() >= 4 && key.size() <= 5 &&
                                key.find_first_not_of("0123456789", 3) == std::string::npos &&
                                key[3] != '0';
            const bool shaped = digits && (key[0] == 's' || key[0] == 'S') &&
                                key[1] >= '1' && key[1] <= '7' &&
                                (key[2] == 'd' || key[2] == 'D') &&
                                std::sscanf(key.c_str() + 3, "%d%n", &m.drive, &n) == 1 &&
                                static_cast<std::size_t>(3 + n) == key.size() &&
                                m.drive >= 1 && m.drive <= 14;
            if (!shaped || colon == std::string::npos || colon + 1 >= spec.size()) {
                pom2::log().error("CLI", "--mount expects sNdM:<path> (slot 1-7, drive 1-14), got: " + spec);
                return std::nullopt;
            }
            m.slot = key[1] - '0';
            m.path = spec.substr(colon + 1);
            if (sawSessionLoad) {
                // After a --session-load: the disk goes into the RESTORED
                // machine, in order — a swap under the drive's restored head,
                // run by the deferred runner (SessionFiles.h mountSessionDrive).
                CliAction act{};
                act.kind = CliAction::Kind::Mount;
                act.slotI = m.slot; act.driveI = m.drive; act.pathS = m.path;
                plan.deferredActions.push_back(std::move(act));
            } else {
                plan.mounts.push_back(std::move(m));
            }
        }
        else if (a == "--blank-disk") {
            const char* v = needArg(i, "--blank-disk"); if (!v) return std::nullopt;
            std::string spec(v);
            // Optional `<drive>:` prefix, the `--load addr:file` idiom. Only
            // a single leading digit followed by ':' counts, so a Windows
            // path ("C:\\disks\\new.dsk") is still a path.
            // `>= 2`, not `> 2`: "2:" must strip to an EMPTY path and be
            // refused below, not be taken as a file literally called "2:".
            if (spec.size() >= 2 && spec[1] == ':' &&
                (spec[0] == '1' || spec[0] == '2')) {
                plan.blankDiskDrive = (spec[0] == '2') ? 1 : 0;
                spec.erase(0, 2);
            }
            if (spec.empty()) {
                pom2::log().error("CLI", "--blank-disk needs a path");
                return std::nullopt;
            }
            plan.blankDiskPath = spec;
        }
        else if (a == "--tape") {
            const char* v = needArg(i, "--tape"); if (!v) return std::nullopt;
            plan.initialTapePath = v;
            plan.initialTapeAutoPlay = true;
        }
        else if (a == "--save-tape") {
            const char* v = needArg(i, "--save-tape"); if (!v) return std::nullopt;
            plan.saveTapePath = v;
        }
        else if (a == "--save-tape-format") {
            const char* v = needArg(i, "--save-tape-format"); if (!v) return std::nullopt;
            std::string s = v;
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if      (s == "aci") plan.saveTapeFormat = CliSaveTapeFormat::Aci;
            else if (s == "wav") plan.saveTapeFormat = CliSaveTapeFormat::Wav;
            else {
                pom2::log().error("CLI", std::string("--save-tape-format expects aci|wav, got: ") + v);
                return std::nullopt;
            }
        }
        else if (a == "--load") {
            const char* v = needArg(i, "--load"); if (!v) return std::nullopt;
            std::string spec = v;
            // An optional bank first, the debugger's syntax
            // (docs/debugger-banks.md): `lc2:D000:part.bin`, `aux0:2000:x`.
            // Only a word DebugBank::parse knows counts — a Windows drive
            // (`C:\x`, one letter) and a URL scheme (`http:`) are not banks,
            // so what was a path before stays one; then `[ADDR:]PATH` as
            // without a bank.
            pom2::DebugBank bank{};
            if (const auto first = spec.find(':'); first != std::string::npos && first > 1 &&
                pom2::DebugBank::parse(spec.substr(0, first), bank)) {
                if (bank.kind != pom2::DebugBank::Main && bank.kind != pom2::DebugBank::Aux &&
                    bank.kind != pom2::DebugBank::Language && bank.kind != pom2::DebugBank::AuxLanguage) {
                    pom2::log().error("CLI", "--load: bank " + spec.substr(0, first) +
                                             " cannot be loaded into (main, auxN, lcN or auxNlcN)");
                    return std::nullopt;
                }
                spec.erase(0, first + 1);
                if (spec.empty()) {
                    pom2::log().error("CLI", "--load: a bank needs [ADDR:]PATH after it");
                    return std::nullopt;
                }
            }
            const auto colon = spec.find(':');
            // `C:\demo\PART5#066000` is a Windows path with no address, not
            // $000C: one letter, a colon, then a separator. `6000:C:\x.bin`
            // still splits at its first colon.
            const bool drivePath = colon == 1 && spec.size() > 2 &&
                std::isalpha(static_cast<unsigned char>(spec[0])) &&
                (spec[2] == '\\' || spec[2] == '/');
            CliAction act{};
            act.kind = CliAction::Kind::Load;
            act.bank = bank;
            if (colon == std::string::npos || drivePath) {
                // No address: the file name's #06AAAA tag gives it, read when
                // the action runs (ProgramLoad.h, HostFileTag.h).
                act.addressI = -1;
                act.pathS = spec;
            } else {
                std::string addrStr, path;
                if (!splitOnColon(spec, addrStr, path)) {
                    pom2::log().error("CLI", "--load expects ADDR:PATH or PATH, got: " + spec);
                    return std::nullopt;
                }
                int addr;
                if (!parseAddr16(addrStr, addr)) {
                    pom2::log().error("CLI", std::string("--load address parse failed: ") + addrStr);
                    return std::nullopt;
                }
                act.addressI = addr;
                act.pathS = path;
            }
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--break") {
            const char* v = needArg(i, "--break"); if (!v) return std::nullopt;
            int addr;
            if (!parseAddr16(v, addr)) {
                pom2::log().error("CLI", std::string("--break address parse failed: ") + v);
                return std::nullopt;
            }
            CliAction act{}; act.kind = CliAction::Kind::Break; act.addressI = addr;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--symbols") {
            const char* v = needArg(i, "--symbols"); if (!v) return std::nullopt;
            plan.symbolsPath = v;
        }
        else if (a == "--source-map") {
            const char* v = needArg(i, "--source-map"); if (!v) return std::nullopt;
            plan.sourceMapPath = v;
        }
        else if (a == "--stop") {
            // Where it is written does not matter: it is about how the whole
            // sequence ends (CliRunner). Twice is once.
            const bool already = std::any_of(plan.deferredActions.begin(), plan.deferredActions.end(),
                [](const CliAction& act) { return act.kind == CliAction::Kind::Stop; });
            if (!already) {
                CliAction act{}; act.kind = CliAction::Kind::Stop;
                plan.deferredActions.push_back(std::move(act));
            }
        }
        else if (a == "--run") {
            const char* v = needArg(i, "--run"); if (!v) return std::nullopt;
            int addr;
            if (!parseAddr16(v, addr)) {
                pom2::log().error("CLI", std::string("--run address parse failed: ") + v);
                return std::nullopt;
            }
            CliAction act{}; act.kind = CliAction::Kind::Run; act.addressI = addr;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--paste") {
            const char* v = needArg(i, "--paste"); if (!v) return std::nullopt;
            CliAction act{}; act.kind = CliAction::Kind::Paste; act.pathS = v;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--step") {
            const char* v = needArg(i, "--step"); if (!v) return std::nullopt;
            int n;
            if (!parseIntPositive(v, n) || n <= 0) {
                pom2::log().error("CLI", std::string("--step expects positive int, got: ") + v);
                return std::nullopt;
            }
            CliAction act{}; act.kind = CliAction::Kind::Step; act.countI = n;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--trace-brk") {
            CliAction act{}; act.kind = CliAction::Kind::TraceBrk;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--beam-view") {
            CliAction act{}; act.kind = CliAction::Kind::BeamView;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--play") {
            CliAction act{}; act.kind = CliAction::Kind::PlayTape;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--rec") {
            CliAction act{}; act.kind = CliAction::Kind::RecTape;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--rewind") {
            CliAction act{}; act.kind = CliAction::Kind::RewindTape;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--snapshot-save") {
            const char* v = needArg(i, "--snapshot-save"); if (!v) return std::nullopt;
            CliAction act{}; act.kind = CliAction::Kind::SnapshotSave; act.pathS = v;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--snapshot-load") {
            const char* v = needArg(i, "--snapshot-load"); if (!v) return std::nullopt;
            CliAction act{}; act.kind = CliAction::Kind::SnapshotLoad; act.pathS = v;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--session-save" || a == "--session-save-no-paths" || a == "--session-load") {
            const char* v = needArg(i, a.c_str()); if (!v) return std::nullopt;
            CliAction act{};
            act.kind = a == "--session-load" ? CliAction::Kind::SessionLoad : CliAction::Kind::SessionSave;
            act.recordPaths = a != "--session-save-no-paths";
            act.pathS = v;
            if (act.kind == CliAction::Kind::SessionLoad) sawSessionLoad = true;
            plan.deferredActions.push_back(std::move(act));
        }
        else if (a == "--session-reopen-disks" || a == "--session-keep-debugger" ||
                 a == "--session-replace-debugger") {
            // Modifiers of the --session-load before them (the latest one).
            auto it = std::find_if(plan.deferredActions.rbegin(), plan.deferredActions.rend(),
                [](const CliAction& act) { return act.kind == CliAction::Kind::SessionLoad; });
            if (it == plan.deferredActions.rend()) {
                pom2::log().error("CLI", a + " applies to a --session-load written before it");
                return std::nullopt;
            }
            if (a == "--session-reopen-disks") it->reopenDisks = true;
            else if (it->debuggerMode != 0) {
                pom2::log().error("CLI", "--session-keep-debugger and --session-replace-debugger "
                                         "exclude each other");
                return std::nullopt;
            }
            else it->debuggerMode = a == "--session-keep-debugger" ? 1 : 2;
        }
        else if (!a.empty() && a[0] != '-') {
            // First non-flag argument = positional disk image to mount +
            // boot (5.25" / 3.5" / HDV, auto-routed). A second positional
            // is an error — we only boot one disk.
            if (!plan.bootDiskPath.empty()) {
                pom2::log().error("CLI",
                    "unexpected extra argument: " + a +
                    " (only one disk image may be given)");
                printUsage();
                return std::nullopt;
            }
            plan.bootDiskPath = a;
        }
        else {
            pom2::log().error("CLI", std::string("unknown flag: ") + a);
            printUsage();
            return std::nullopt;
        }
    }

    // `--fujinet-slot N` picks the slot of a card `--fujinet` or
    // `--fujinet-serial` plugs; alone it was validated, recorded and then
    // ignored by every consumer (bug hunt 2026-11-01 round 3, CLI-5) — the one
    // accepted-but-inert input in a parser that refuses every near-miss.
    if (plan.fujiNetSlotExplicit && plan.fujiNet == CliPlan::FujiNetTransport::None) {
        pom2::log().error("CLI", "--fujinet-slot needs --fujinet or --fujinet-serial "
                                 "(it chooses the slot of the card they plug)");
        return std::nullopt;
    }
    return plan;
}

} // namespace pom2
