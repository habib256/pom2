// POM2 — GPL-3.0-or-later
#pragma once
#include "SessionArchive.h"
#include "SessionDebugger.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
namespace pom2 {
// HTTP callers wait for the UI owner to replace its topology. Headless hosts
// reconstruct directly. Closing wakes all waiters before the server is joined.
//
// The queue is the UI owner's: what it runs, it runs on the thread that drew
// the machine's panels, and a caller on another thread (the command line's
// deferred actions, the AI server) blocks until it is done. Three kinds of work
// go through it, in the order they were asked for: a session load, and a
// drive's medium swapped after one (`--session-load s --mount s6d1:x.dsk`) —
// the host's own mount, with its write policy and its two-phase file read
// — and the Debugger window's half of a session (capture, holds-state, apply).
class SessionLoadQueue {
public:
    using Loader = std::function<bool(const SessionArchive&, std::string&)>;
    /// Put the image at `path` in `slot`, drive `drive` (0-based), replacing
    /// what is there. Desktop: MainWindow::mountIntoDrive.
    using Mounter = std::function<bool(int slot, int drive, const std::string& path,
                                       std::string& error)>;
    explicit SessionLoadQueue(Loader loader, Mounter mounter = {});
    bool load(const SessionArchive& session, std::string& error);
    /// False with an error when this host gave no mounter.
    bool mount(int slot, int drive, const std::string& path, std::string& error);

    /// The Debugger WINDOW's half of a session (SessionDebugger.h): its Watch
    /// list, cycle mark and symbol / source-map files live on the owner
    /// thread. Set once, on the owner, before the queue is published.
    struct DebuggerUi {
        std::function<SessionDebuggerUi(bool withPaths)> capture;
        std::function<bool()> holdsState;
        std::function<void(const SessionDebuggerUi&, bool replace,
                           std::vector<std::string>& notes)> apply;
    };
    void setDebuggerUi(DebuggerUi ui) { debuggerUi_ = std::move(ui); }
    /// Each false (and nothing done) when the host gave no debugger window.
    bool captureDebuggerUi(bool withPaths, SessionDebuggerUi& out, std::string& error);
    bool debuggerUiHoldsState(bool& holds, std::string& error);
    bool applyDebuggerUi(const SessionDebuggerUi& ui, bool replace,
                         std::vector<std::string>& notes, std::string& error);
    void process();
    void close();
    /// Fail every request still waiting and, while `on`, every new one from
    /// another thread — WITHOUT closing the queue. The thread that posted
    /// it is about to be joined from the owner's thread, the only one that
    /// would ever process it (AI server Stop); `false` again at its Start.
    void suspendRemote(bool on);
private:
    /// A request runs on the owner thread after its caller may have given up
    /// (close): it owns everything it touches — captures by value only.
    using Task = std::function<bool(std::string&)>;
    bool call(Task task, std::string& error);
    struct Request { Task task; std::string error; bool done = false, ok = false; };
    std::thread::id owner_;
    Loader loader_;
    Mounter mounter_;
    DebuggerUi debuggerUi_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::shared_ptr<Request>> pending_;
    bool closed_ = false;
    bool remoteSuspended_ = false;
};
}
