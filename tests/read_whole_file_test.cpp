// POM2 — GPL-3.0-or-later
//
// A file whose read FAILS half-way is an error, never its first part
// (ReadWholeFile.h). Bug hunt 2026-12-23: on a Mac an std::ifstream reports a
// failed read as the end of the file, so state.cfg came back as its first
// 4 KB and the next save wrote those over the whole file, the print history
// deleted the sheets the missing rows named, and `pom2_dos33 put` stored a
// quarter of a program and exited 0.
//
// The failure: this executable's own fopen(), which every caller linked into
// it reaches, hands the file named by `faulty` back as a stream that gives
// 4096 bytes and then EIO. A reader that goes around this fopen (an
// ifstream on macOS, whose library calls its own) sees a whole file here, and
// fails the test for not reporting the error. Not checked with libstdc++.

#include "TestTempPath.h"
#include "HostToolFiles.h"
#include "MediaRescue.h"
#include "PrinterHistory.h"
#include "ProgramLoad.h"
#include "ReadWholeFile.h"
#include "Settings.h"

#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#  pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string faulty;      // the path that fails; empty: none
int  opened = 0;         // how often it was opened

struct Cut { std::FILE* real; std::size_t left; };

#ifdef __APPLE__
int cutRead(void* cookie, char* to, int n)
#else
ssize_t cutRead(void* cookie, char* to, std::size_t n)
#endif
{
    auto* c = static_cast<Cut*>(cookie);
    if (c->left == 0) { errno = EIO; return -1; }
    const std::size_t got = std::fread(to, 1, std::min<std::size_t>(c->left, std::size_t(n)), c->real);
    c->left -= got;
    return static_cast<decltype(cutRead(cookie, to, n))>(got);
}
int cutClose(void* cookie)
{
    auto* c = static_cast<Cut*>(cookie);
    const int r = std::fclose(c->real);
    delete c;
    return r;
}

int failures = 0;
void check(bool ok, const char* what)
{
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
}

std::string slurp(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
void spit(const fs::path& p, const std::string& s)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(s.data(), static_cast<std::streamsize>(s.size()));
}

} // namespace

extern "C" std::FILE* fopen(const char* path, const char* mode)
{
    using Open = std::FILE* (*)(const char*, const char*);
    static const Open real = reinterpret_cast<Open>(::dlsym(RTLD_NEXT, "fopen"));
    std::FILE* f = real(path, mode);
    if (!f || faulty.empty() || faulty != path) return f;
    ++opened;
    auto* cut = new Cut{f, 4096};
#ifdef __APPLE__
    return ::funopen(cut, cutRead, nullptr, nullptr, cutClose);
#else
    cookie_io_functions_t io{};
    io.read = cutRead;
    io.close = cutClose;
    return ::fopencookie(cut, "r", io);
#endif
}

int main()
{
    const fs::path dir = pom2test::tempDir() / ("pom2_read_whole_" + std::to_string(::getpid()));
    fs::remove_all(dir);
    fs::create_directories(dir);
    std::string big;
    for (int i = 0; i < 20000; ++i) big += static_cast<char>(i * 7);

    // ── The reader itself ───────────────────────────────────────────────────
    const fs::path f = dir / "f.bin";
    spit(f, big);
    std::string s;
    std::vector<std::uint8_t> v;
    check(pom2::readWholeFile(f, s) == pom2::FileRead::Ok && s == big, "a whole file, every byte value");
    check(pom2::readWholeFile(f, s, big.size()) == pom2::FileRead::Ok, "exactly the cap");
    check(pom2::readWholeFile(f, s, big.size() - 1) == pom2::FileRead::TooLarge && s.empty(), "one past the cap");
    check(pom2::readWholeFile(dir / "none", s) == pom2::FileRead::CannotOpen, "an absent file");
    // A failed read(2) that needs no trick: EISDIR.
    check(pom2::readWholeFile(dir, s) == pom2::FileRead::Failed, "a folder");
    faulty = f.string();
    check(pom2::readWholeFile(f, s) == pom2::FileRead::Failed && s.empty(), "a read that fails half-way");
    check(opened == 2, "the failing file was opened, and once more before giving up");
    check(!pom2::hosttool::readInput(f.string(), v), "a tool's `put` source that fails half-way");
    std::string error;
    pom2::ProgramImage program;
    check(!pom2::readProgramImage(f.string(), 0x2000, program, error) && error.find("cannot read") == 0,
          "a --load file that fails half-way");
    faulty.clear();
    check(!pom2::hosttool::readInput(dir.string(), v), "a folder is no `put` source");
    // A pipe has no size and is read once.
    const fs::path pipe = dir / "pipe";
    check(::mkfifo(pipe.c_str(), 0600) == 0, "mkfifo");
    std::thread writer([&] { spit(pipe, big); });
    check(pom2::hosttool::readInput(pipe.string(), v) && std::string(v.begin(), v.end()) == big, "a pipe");
    writer.join();

    // ── state.cfg ───────────────────────────────────────────────────────────
    // POM2_CONFIG_DIR comes before HOME: exported, it names the developer's own settings.
    ::unsetenv("POM2_CONFIG_DIR");
    ::setenv("HOME", dir.c_str(), 1);
    ::setenv("XDG_CONFIG_HOME", (dir / "config").c_str(), 1);
    ::setenv("XDG_DATA_HOME", (dir / "data").c_str(), 1);
    {
        pom2::Settings out;
        for (int i = 0; i < 400; ++i) out.setString("key_" + std::to_string(i), "value value value");
        check(out.save(), "the settings are saved");
        const fs::path store = out.getStorePath();
        const std::string whole = slurp(store);
        check(whole.size() > 8192, "a settings file longer than the failure");
        opened = 0;
        faulty = store.string();
        pom2::Settings in;
        check(!in.load() && opened > 0, "settings that cannot be read whole are not loaded");
        check(in.getString("key_0", "absent") == "absent", "and no part of them is kept");
        faulty.clear();
        in.setString("changed", "1");
        (void)in.save();
        bool kept = false;
        for (const auto& e : fs::directory_iterator(store.parent_path()))
            if (e.is_regular_file() && slurp(e.path()) == whole) kept = true;
        check(kept, "the user's settings survive the next save");
    }

    // ── The print history ───────────────────────────────────────────────────
    {
        const fs::path hist = dir / "history";
        fs::create_directories(hist);
        std::string index = "pom2-printer-history\t1\n";
        for (int i = 1; i <= 150; ++i) {
            char name[32];
            std::snprintf(name, sizeof name, "p%06d.png", i);
            spit(hist / name, "x");
            index += std::string(name) + "\t2026-12-23 00:00:00\t" + std::to_string(i) +
                     "\t0\t0\t8.5\t11\t100\t100\t72\n";
        }
        spit(hist / "index.txt", index);
        const auto sheets = [&] {
            return std::count_if(fs::directory_iterator(hist), fs::directory_iterator(),
                                 [](const fs::directory_entry& e) { return e.path().extension() == ".png"; });
        };
        opened = 0;
        faulty = (hist / "index.txt").string();
        { pom2::PrinterHistory h; std::string err; (void)h.open(hist.string(), err); }
        faulty.clear();
        check(opened > 0, "the index was read");
        check(sheets() == 150, "no sheet is deleted for a row that could not be read");
    }

    // ── The rescue notices ──────────────────────────────────────────────────
    {
        const fs::path notes = dir / "notices.txt";
        pom2::setMediaRescueNoticeFile(notes.string());
        for (int i = 0; i < 200; ++i)
            check(pom2::recordMediaRescueNotice({"/disks/rescued-" + std::to_string(i) + ".dsk", "/disks/a.dsk"}),
                  "a notice is recorded");
        std::vector<pom2::MediaRescueEntry> got;
        faulty = notes.string();
        check(!pom2::detail::readMediaRescueNotices(notes, got) && got.empty(),
              "notices that cannot be read whole stay for the next launch");
        faulty.clear();
        check(pom2::detail::readMediaRescueNotices(notes, got) && got.size() == 200, "and are all there then");
        pom2::setMediaRescueNoticeFile({});
    }

    fs::remove_all(dir);
    if (failures) return 1;
    std::puts("OK: a read that fails half-way is an error everywhere it would be kept");
    return 0;
}
