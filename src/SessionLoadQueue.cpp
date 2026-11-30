// POM2 — GPL-3.0-or-later
#include "SessionLoadQueue.h"
#include <exception>
#include <memory>
#include <utility>
namespace pom2 {
namespace {
// Same barrier on both paths: a bad_alloc on a big archive must be a failed
// request, not an exception thrown into the UI's frame loop.
bool runGuarded(const std::function<bool(std::string&)>& task, std::string& error)
{
    try { return task(error); }
    catch (const std::exception& e) { error = e.what(); }
    catch (...) { error = "session reconstruction failed"; }
    return false;
}
}
SessionLoadQueue::SessionLoadQueue(Loader loader, Mounter mounter)
    : owner_(std::this_thread::get_id()), loader_(std::move(loader)), mounter_(std::move(mounter)) {}
bool SessionLoadQueue::call(Task task, std::string& error)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (closed_) { error = "session loader is shutting down"; return false; }
    if (std::this_thread::get_id() == owner_) {
        lock.unlock();
        return runGuarded(task, error);
    }
    if (remoteSuspended_) { error = "session load cancelled"; return false; }
    auto request = std::make_shared<Request>(); request->task = std::move(task);
    pending_.push_back(request);
    cv_.wait(lock, [&] { return request->done || closed_; });
    if (!request->done) { error = "session loader is shutting down"; return false; }
    error = request->error; return request->ok;
}
bool SessionLoadQueue::load(const SessionArchive& session, std::string& error)
{
    // On the owner the task runs before call() returns, so a reference will
    // do; a posted one may outlive its caller (close), so it gets a copy.
    if (std::this_thread::get_id() == owner_)
        return call([this, &session](std::string& e) { return loader_(session, e); }, error);
    return call([loader = loader_, session](std::string& e) { return loader(session, e); }, error);
}
bool SessionLoadQueue::mount(int slot, int drive, const std::string& path, std::string& error)
{
    if (!mounter_) { error = "this host has no drive mount to run after a session load"; return false; }
    return call([mounter = mounter_, slot, drive, path](std::string& e) {
        return mounter(slot, drive, path, e);
    }, error);
}
// The Debugger window's state crosses threads by value: a posted task may
// run after its caller gave up (close), so it fills a shared box, read only
// when call() reports the task done.
bool SessionLoadQueue::captureDebuggerUi(bool withPaths, SessionDebuggerUi& out, std::string& error)
{
    if (!debuggerUi_.capture) { error = "no debugger window"; return false; }
    auto box = std::make_shared<SessionDebuggerUi>();
    if (!call([capture = debuggerUi_.capture, box, withPaths](std::string&) {
            *box = capture(withPaths); return true;
        }, error)) return false;
    out = *box;
    return true;
}
bool SessionLoadQueue::debuggerUiHoldsState(bool& holds, std::string& error)
{
    if (!debuggerUi_.holdsState) { error = "no debugger window"; return false; }
    auto box = std::make_shared<bool>(false);
    if (!call([test = debuggerUi_.holdsState, box](std::string&) { *box = test(); return true; }, error))
        return false;
    holds = *box;
    return true;
}
bool SessionLoadQueue::applyDebuggerUi(const SessionDebuggerUi& ui, bool replace,
                                       std::vector<std::string>& notes, std::string& error)
{
    if (!debuggerUi_.apply) { error = "no debugger window"; return false; }
    auto box = std::make_shared<std::vector<std::string>>();
    if (!call([apply = debuggerUi_.apply, ui, replace, box](std::string&) {
            apply(ui, replace, *box); return true;
        }, error)) return false;
    notes.insert(notes.end(), box->begin(), box->end());
    return true;
}
void SessionLoadQueue::process()
{
    std::deque<std::shared_ptr<Request>> work;
    { std::lock_guard<std::mutex> lock(mutex_); if (closed_) return; work.swap(pending_); }
    for (auto& request : work) {
        std::string error;
        const bool ok = runGuarded(request->task, error);
        { std::lock_guard<std::mutex> lock(mutex_);
          request->ok = ok; request->error = std::move(error); request->done = true; }
        cv_.notify_all();
    }
}
void SessionLoadQueue::suspendRemote(bool on)
{
    std::lock_guard<std::mutex> lock(mutex_);
    remoteSuspended_ = on;
    if (!on) return;
    for (auto& request : pending_) { request->error = "session load cancelled"; request->done = true; }
    pending_.clear(); cv_.notify_all();
}
void SessionLoadQueue::close()
{
    std::lock_guard<std::mutex> lock(mutex_); closed_ = true; pending_.clear(); cv_.notify_all();
}
}
