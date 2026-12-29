// POM2 — GPL-3.0-or-later
//
// media_file_lock — a mounted image's claim, seen from ANOTHER process
// (MediaFileLock.h). Two POM2 windows on one user data folder kept two
// tables of the files their drives hold, so opening an archive in one moved
// an older cache copy that sat in a drive of the other (open item of
// 2026-12-02). Each hold now carries an operating-system lock that the other
// process tests from `mediaFileIsMounted`.
//
// A second process holds the file the way a drive does
// (`MountedMediaFileHold`): fork() on POSIX, the test binary relaunched with
// `--hold` on Windows. Checked: this process sees the hold although its own
// table is empty; it sees it no more once the holder lets go — or is KILLED,
// which is what a marker file would get wrong; two holders of one image
// (one per process) keep it held until the last lets go; the last one
// removes the lock file. And in one process: a claim moves from phase 1 into
// the drive without a second one being taken, and one dropped while a
// `DeferMediaFileReleases` is alive (the machine lock held) keeps its lock
// until that ends. Nothing here sleeps for a fixed time to be right:
// the two processes hand over through files, waited for with a bound.

#include "TestTempPath.h"
#include "MediaAutosave.h"
#include "MediaFileLock.h"
#include "Utf8Args.h"
#include "Utf8Path.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <csignal>
#  include <sys/types.h>
#  include <sys/wait.h>
#  include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

int failures = 0;

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            ++failures;                                                         \
        }                                                                       \
    } while (0)

void touch(const fs::path& p)
{
    std::ofstream out(p, std::ios::binary);
    out << "x";
}

bool waitFor(const fs::path& p, std::chrono::seconds limit)
{
    const auto end = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < end) {
        std::error_code ec;
        if (fs::exists(p, ec)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

/// The other process: hold `image` as a drive does, say so, and let go when
/// told to (or when killed).
int childHold(const std::string& image, const fs::path& ready, const fs::path& release)
{
    pom2::MountedMediaFileHold hold;
    hold.hold(image);
    touch(ready);
    if (!waitFor(release, std::chrono::seconds(60))) return 3;
    hold.release();
    return 0;
}

class Child {
public:
    bool start(const std::string& image, const fs::path& ready, const fs::path& release)
    {
#ifdef _WIN32
        std::vector<wchar_t> exe(32768);
        const DWORD n = ::GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
        if (n == 0 || n >= exe.size()) return false;
        std::wstring cmd = L"\"" + std::wstring(exe.data(), n) + L"\" --hold \"" +
                           pom2::fsPath(image).native() + L"\" \"" + ready.native() +
                           L"\" \"" + release.native() + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        if (!::CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                              nullptr, &si, &pi))
            return false;
        ::CloseHandle(pi.hThread);
        process_ = pi.hProcess;
        return true;
#else
        std::fflush(stdout);
        pid_ = ::fork();
        if (pid_ < 0) return false;
        if (pid_ == 0) ::_exit(childHold(image, ready, release));
        return true;
#endif
    }

    void kill()
    {
#ifdef _WIN32
        ::TerminateProcess(process_, 9);
#else
        ::kill(pid_, SIGKILL);
#endif
    }

    /// The exit code; 128 + the signal for a killed POSIX child.
    int wait()
    {
#ifdef _WIN32
        if (::WaitForSingleObject(process_, 60000) != WAIT_OBJECT_0) return -1;
        DWORD code = 1;
        ::GetExitCodeProcess(process_, &code);
        ::CloseHandle(process_);
        return static_cast<int>(code);
#else
        int status = 0;
        if (::waitpid(pid_, &status, 0) != pid_) return -1;
        if (WIFEXITED(status)) return WEXITSTATUS(status);
        return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
#endif
    }

private:
#ifdef _WIN32
    HANDLE process_ = nullptr;
#else
    pid_t pid_ = -1;
#endif
};

bool mountedHere(const std::string& image)
{
    for (const std::string& p : pom2::mountedMediaFiles())
        if (p == image) return true;
    return false;
}

bool lockFileExists(const std::string& image)
{
    std::error_code ec;
    const fs::path f = pom2::detail::mediaLockFileFor(image);
    return !f.empty() && fs::exists(f, ec);
}

/// One process: the lock, its spellings, two holders, the file's removal.
void testInProcess(const fs::path& dir)
{
    const std::string a = pom2::utf8(dir / "a.dsk");
    const std::string b = pom2::utf8(dir / "b.dsk");
    touch(dir / "a.dsk");
    touch(dir / "b.dsk");
    CHECK(!pom2::mediaFileLockedElsewhere(a));
    {
        auto first = std::make_unique<pom2::MediaFileLock>(a);
        CHECK(first->locked());
        CHECK(lockFileExists(a));
        CHECK(pom2::mediaFileLockedElsewhere(a));   // any holder counts
        CHECK(pom2::mediaFileLockedElsewhere(pom2::utf8(dir / "sub" / ".." / "a.dsk")));
        CHECK(!pom2::mediaFileLockedElsewhere(b));
        // Two holders of one path: the first to go leaves the lock in place.
        auto second = std::make_unique<pom2::MediaFileLock>(a);
        CHECK(second->locked());
        first.reset();
        CHECK(pom2::mediaFileLockedElsewhere(a));
        CHECK(lockFileExists(a));
        second.reset();
        CHECK(!pom2::mediaFileLockedElsewhere(a));
        CHECK(!lockFileExists(a));   // the last holder takes the file away
    }
#ifndef _WIN32
    // Asked through a link to the folder: found by the canonical form, when
    // the holder named the file by its real path.
    {
        std::error_code ec;
        const fs::path real = fs::weakly_canonical(dir, ec);
        fs::create_directory_symlink(real, dir / "link", ec);
        if (!ec) {
            pom2::MediaFileLock held(pom2::utf8(real / "a.dsk"));
            CHECK(held.locked());
            CHECK(pom2::mediaFileLockedElsewhere(pom2::utf8(dir / "link" / "a.dsk")));
        }
    }
#endif
    // The cost of a hold (taken in phase 1, with no lock held).
    const int n = 200;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < n; ++i) pom2::MediaFileLock lock(a);
    const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - t0).count();
    std::printf("media_file_lock: hold + release %.1f us on average\n",
                static_cast<double>(us) / n);
}

/// Neither end of a claim under `stateMutex` (2026-12-02): phase 1 takes
/// it, phase 2 only moves it in (`adopt`), and a claim dropped under the
/// lock waits in the thread's `DeferMediaFileReleases` until the lock is
/// let go. Nothing is lost: the deferral's end releases every one.
void testClaimsMoveAndDeferredReleases(const fs::path& dir)
{
    const std::string a = pom2::utf8(dir / "old.dsk");
    const std::string b = pom2::utf8(dir / "new.dsk");
    touch(dir / "old.dsk");
    touch(dir / "new.dsk");
    auto count = [](const std::string& path) {
        int n = 0;
        for (const std::string& p : pom2::mountedMediaFiles()) n += p == path;
        return n;
    };
    {
        pom2::MountedMediaFileHold drive;          // the drive, holding `a`
        drive.hold(a);
        pom2::MountedMediaFileHold phaseOne;       // phase 1, no lock: `b`
        phaseOne.hold(b);
        CHECK(phaseOne.holds(b) && pom2::mediaFileLockedElsewhere(b));
        // Phase 2 swaps: no second claim on `b`, the drive's goes back.
        drive.adopt(b, &phaseOne);
        CHECK(drive.holds(b) && phaseOne.holds(a));
        CHECK(count(b) == 1 && count(a) == 1);
        // Same claim already in place: kept, nothing retaken.
        pom2::MountedMediaFileHold none;
        drive.adopt(b, &none);
        CHECK(drive.holds(b) && !none.holds(b) && count(b) == 1);
        {
            pom2::DeferMediaFileReleases deferred;   // "the lock" is held here
            pom2::DeferMediaFileReleases nested;     // a no-op inside it
            std::vector<std::uint8_t> image(512, 42);
            pom2::DeferMediaFileReleases::retireImage(image);
            CHECK(image.empty() && deferred.pendingImages() == 1 && nested.pendingImages() == 0);
            phaseOne.release();                      // the outgoing claim
            CHECK(!mountedHere(a));                  // gone from the table at once
            CHECK(deferred.pending() == 1 && nested.pending() == 0);
            CHECK(pom2::mediaFileLockedElsewhere(a));   // its lock not yet let go
            CHECK(lockFileExists(a));
            // Handed over by a move (a StateAccess is returned by value).
            pom2::DeferMediaFileReleases moved(std::move(deferred));
            CHECK(moved.pending() == 1 && moved.pendingImages() == 1);
            drive.release();
            CHECK(moved.pending() == 2 && pom2::mediaFileLockedElsewhere(b));
        }
        // "The lock" released: both let go, both files gone.
        CHECK(!pom2::mediaFileLockedElsewhere(a) && !lockFileExists(a));
        CHECK(!pom2::mediaFileLockedElsewhere(b) && !lockFileExists(b));
        // With no deferral alive, a release happens at once, as before.
        drive.hold(a);
        drive.release();
        CHECK(!pom2::mediaFileLockedElsewhere(a) && !lockFileExists(a));
    }
    // A claim that is not the last copy releases nothing when dropped.
    {
        pom2::MountedMediaFileHold first;
        first.hold(a);
        pom2::MountedMediaFileHold copy = first;
        {
            pom2::DeferMediaFileReleases deferred;
            first.release();
            CHECK(deferred.pending() == 0 && mountedHere(a));
        }
        CHECK(pom2::mediaFileLockedElsewhere(a));
    }
    CHECK(!pom2::mediaFileLockedElsewhere(a));
}

/// Another process holds, then lets go.
void testOtherProcessReleases(const fs::path& dir)
{
    const std::string image = pom2::utf8(dir / "game.dsk");
    touch(dir / "game.dsk");
    const fs::path ready = dir / "ready1", release = dir / "release1";
    Child child;
    CHECK(child.start(image, ready, release));
    CHECK(waitFor(ready, std::chrono::seconds(30)));
    CHECK(!mountedHere(image));                       // not in this table...
    CHECK(pom2::mediaFileIsMounted(image));           // ...yet held
    CHECK(pom2::mediaFileIsMounted(pom2::utf8(dir / "." / "game.dsk")));
    CHECK(!pom2::mediaFileIsMounted(pom2::utf8(dir / "other.dsk")));
    touch(release);
    CHECK(child.wait() == 0);
    CHECK(!pom2::mediaFileIsMounted(image));
    CHECK(!lockFileExists(image));
}

/// Another process holds and is killed: the claim dies with it.
void testOtherProcessKilled(const fs::path& dir)
{
    const std::string image = pom2::utf8(dir / "crash.dsk");
    touch(dir / "crash.dsk");
    const fs::path ready = dir / "ready2", release = dir / "release2";
    Child child;
    CHECK(child.start(image, ready, release));
    CHECK(waitFor(ready, std::chrono::seconds(30)));
    CHECK(pom2::mediaFileIsMounted(image));
    child.kill();
    CHECK(child.wait() != 0);
    CHECK(!pom2::mediaFileIsMounted(image));
    // The file a crash left behind is taken up by the next holder.
    {
        pom2::MountedMediaFileHold hold;
        hold.hold(image);
        CHECK(pom2::mediaFileLockedElsewhere(image));
    }
    CHECK(!pom2::mediaFileLockedElsewhere(image));
    CHECK(!lockFileExists(image));
}

/// One image in a drive of each process: held until both let go. The child
/// is started first — a fork made while this process holds a lock would
/// share it.
void testBothProcessesHold(const fs::path& dir)
{
    const std::string image = pom2::utf8(dir / "shared.dsk");
    touch(dir / "shared.dsk");
    const fs::path ready = dir / "ready3", release = dir / "release3";
    Child child;
    CHECK(child.start(image, ready, release));
    CHECK(waitFor(ready, std::chrono::seconds(30)));
    {
        pom2::MountedMediaFileHold mine;
        mine.hold(image);
        CHECK(mountedHere(image));
        mine.release();
    }
    CHECK(!mountedHere(image));
    CHECK(pom2::mediaFileIsMounted(image));   // the other drive still has it
    CHECK(lockFileExists(image));
    touch(release);
    CHECK(child.wait() == 0);
    CHECK(!pom2::mediaFileIsMounted(image));
    CHECK(!lockFileExists(image));
}

#ifndef _WIN32
/// A mount that lasts for days against a temporary-folder cleaner (macOS's
/// tmp_cleaner deletes what has not been touched for three days, open or
/// locked; MediaFileLock.h): the refresh sets the held file's times to now
/// and makes a removed file again, and a removed folder is made again by the
/// next claim. Windows refuses those deletes outright, so POSIX only.
void testCleanerAndRefresh(const fs::path& dir)
{
    const std::string image = pom2::utf8(dir / "days.dsk");
    touch(dir / "days.dsk");
    pom2::MountedMediaFileHold hold;
    hold.hold(image);
    const fs::path lockFile = pom2::detail::mediaLockFileFor(image);
    CHECK(!lockFile.empty() && lockFileExists(image));
    // Three days and more untouched: the refresh brings the times to now.
    const auto old = fs::file_time_type::clock::now() - std::chrono::hours(24 * 5);
    std::error_code ec;
    fs::last_write_time(lockFile, old, ec);
    CHECK(!ec);
    CHECK(pom2::refreshMountedMediaFiles(std::chrono::steady_clock::duration::zero()) >= 1);
    const auto age = fs::file_time_type::clock::now() - fs::last_write_time(lockFile, ec);
    CHECK(!ec && age < std::chrono::hours(1));
    // Deleted under the holder, as the cleaner does: unseen until the
    // refresh makes it again.
    fs::remove(lockFile, ec);
    CHECK(!pom2::mediaFileLockedElsewhere(image));
    (void)pom2::refreshMountedMediaFiles(std::chrono::steady_clock::duration::zero());
    CHECK(lockFileExists(image) && pom2::mediaFileLockedElsewhere(image));
    // The FOLDER removed too (the cleaner takes an empty one): the refresh
    // makes both again. Only when nothing else is in it — another POM2 of
    // this user may be running, and its files are not this test's to take.
    fs::remove(lockFile, ec);
    const fs::path folder = lockFile.parent_path();
    if (fs::remove(folder, ec) && !ec) {   // rmdir: refused when not empty
        CHECK(!pom2::mediaFileLockedElsewhere(image));
        (void)pom2::refreshMountedMediaFiles(std::chrono::steady_clock::duration::zero());
        CHECK(fs::is_directory(folder, ec) && lockFileExists(image));
        CHECK(pom2::mediaFileLockedElsewhere(image));
        // And a NEW claim after the folder went: made again at the acquire.
        hold.release();
        CHECK(!lockFileExists(image));
        if (fs::remove(folder, ec) && !ec) {
            pom2::MediaFileLock fresh(image);
            CHECK(fresh.locked() && lockFileExists(image));
        }
    } else {
        std::printf("media_file_lock: lock folder in use by another POM2 — folder "
                    "removal not exercised\n");
    }
    hold.release();
    CHECK(!pom2::mediaFileLockedElsewhere(image));
}
#endif

/// One process, two commit paths on one image file: a hard disk's
/// (Block512Backing.cpp: the commit lock, then `mediaFileIsOurs`, which takes
/// the commit-order mutex) and a floppy's (`commitMediaInOrder`). The two
/// took the same two locks in opposite orders: the floppy's held the
/// commit-order mutex while it waited for the file lock the hard disk's
/// held, and the hard disk's waited for that mutex — until the floppy gave
/// up after `MediaCommitLock::kWait` (10 s), logged that "another POM2" was
/// saving, and wrote without the lock (bug hunt 2026-12-16, pass 2). Both
/// now take the file lock first.
void testCommitLockOrder(const fs::path& dir)
{
    const std::string image = pom2::utf8(dir / "shared.po");
    touch(dir / "shared.po");
    const pom2::MediaFileStamp mounted = pom2::stampMediaFile(image, /*withHash=*/true);
    CHECK(mounted.known);

    // The hard disk's commit, at its first step: the file lock is held.
    auto blockTurn = std::make_unique<pom2::MediaCommitLock>(pom2::mediaPathKey(image));
    CHECK(blockTurn->locked());

    std::atomic<bool> floppyDone{false};
    bool floppyOk = false;
    std::string floppyError;
    std::thread floppy([&] {
        floppyOk = pom2::commitMediaInOrder(
            image, /*lineage=*/0xC0FFEE, /*seq=*/0, pom2::MediaFileStamp{}, floppyError,
            nullptr, [](const std::string&, bool, std::string&) { return true; });
        floppyDone = true;
    });
    // Let the floppy's commit reach its wait (the race this pins; the checks
    // below hold whichever side gets there first once fixed).
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // The hard disk's commit, at its second step: the external-change check.
    const auto t0 = std::chrono::steady_clock::now();
    const bool ours = pom2::mediaFileIsOurs(image, mounted);
    const auto waited = std::chrono::steady_clock::now() - t0;
    CHECK(ours);
    CHECK(waited < std::chrono::seconds(5));   // the defect costs kWait, 10 s
    CHECK(!floppyDone.load());   // still behind the hard disk's turn
    blockTurn.reset();
    floppy.join();
    CHECK(floppyOk);
    std::printf("media_file_lock: the hard disk's check waited %lld ms behind a floppy commit\n",
                static_cast<long long>(
                    std::chrono::duration_cast<std::chrono::milliseconds>(waited).count()));
}

/// The lock folder removed (a cleaner takes an empty one) between two saves of
/// one process: the next save makes it again and holds its lock. It used to go
/// ahead without one, and without a word.
void testCommitLockAfterFolderRemoved(const fs::path& dir)
{
    const std::string key = pom2::mediaPathKey(pom2::utf8(dir / "saved.po"));
    {
        pom2::MediaCommitLock before(key);
        CHECK(before.locked());
    }
    // Only when nothing else is in it: another POM2 of this user may be
    // running, and its files are not this test's to take.
    const fs::path& folder = pom2::detail::mediaLockDirPath();
    std::error_code ec;
    if (!fs::remove(folder, ec) || ec) {   // rmdir: refused when not empty
        std::printf("media_file_lock: lock folder in use by another POM2 — a commit "
                    "after its removal not exercised\n");
        return;
    }
    pom2::MediaCommitLock after(key);
    CHECK(after.locked());
    CHECK(fs::is_directory(folder, ec));
}

}  // namespace

int main(int argc, char** argv)
{
    pom2::Utf8Args utf8Args(argc, argv);
    if (argc == 5 && std::string(argv[1]) == "--hold")
        return childHold(argv[2], pom2::fsPath(argv[3]), pom2::fsPath(argv[4]));

#ifdef __EMSCRIPTEN__
    std::printf("media_file_lock: no processes to share a lock with in a browser\n");
    return 0;
#else
    if (pom2::detail::mediaLockDir().empty()) {
        std::printf("FAIL: no lock folder on this host\n");
        return 1;
    }
    std::error_code ec;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path dir = pom2test::tempDir() /
                         pom2::fsPath("pom2_media_file_lock_test_" + std::to_string(stamp));
    fs::create_directories(dir, ec);
    if (ec) {
        std::printf("FAIL: cannot create %s\n", pom2::utf8(dir).c_str());
        return 1;
    }

    testInProcess(dir);
    testClaimsMoveAndDeferredReleases(dir);
    testOtherProcessReleases(dir);
    testOtherProcessKilled(dir);
    testBothProcessesHold(dir);
    testCommitLockOrder(dir);
    testCommitLockAfterFolderRemoved(dir);
#ifndef _WIN32
    testCleanerAndRefresh(dir);
#endif

    fs::remove_all(dir, ec);
    if (failures) {
        std::printf("media_file_lock: %d check(s) failed\n", failures);
        return 1;
    }
    std::printf("media_file_lock: all checks passed\n");
    return 0;
#endif
}
