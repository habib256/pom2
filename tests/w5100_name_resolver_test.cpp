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

// POM2 — W5100 virtual-DNS resolver.
//
// The lookup is injectable, so these cases run with no network and no
// waiting. All three were previously unreachable: the bounded wait could only
// be exercised against a genuinely slow resolver, and the in-flight cap only
// by a guest looping OPEN over hostnames faster than DNS could answer.

#include "W5100NameResolver.h"
#include "TestTimeScale.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

using namespace pom2;
using Status = W5100NameResolver::Status;

/// The wait for a lookup that does answer: only a hang reaches it.
constexpr int kAnswerMs = 10000;

/// Wait for `pred`, up to a bound only a hang reaches.
template <typename F>
bool waitUntil(F pred)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!pred()) {
        if (std::chrono::steady_clock::now() >= end) return pred();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// ── A cached answer costs no lookup at all ───────────────────────────────
void testCacheAvoidsSecondLookup()
{
    std::atomic<int> calls{ 0 };
    W5100NameResolver resolver([&calls](const std::string&) {
        ++calls;
        return 0x0100007Fu;   // 127.0.0.1, network byte order
    });

    auto first = resolver.resolve("example.test", kAnswerMs);
    assert(first.status == Status::Resolved);
    assert(first.address == 0x0100007Fu);
    assert(calls == 1);

    auto second = resolver.resolve("example.test", kAnswerMs);
    assert(second.status == Status::Resolved);
    assert(second.address == 0x0100007Fu);
    assert(calls == 1);   // answered from cache

    std::printf("  a cached answer costs no second lookup: OK\n");
}

// ── A name that does not resolve is remembered as "no" ───────────────────
//
// Negative caching matters here: a guest that keeps retrying a bad name would
// otherwise start a resolver thread every time.
void testFailureIsCachedToo()
{
    std::atomic<int> calls{ 0 };
    W5100NameResolver resolver([&calls](const std::string&) {
        ++calls;
        return 0u;
    });

    assert(resolver.resolve("nope.test", kAnswerMs).status == Status::Failed);
    assert(resolver.resolve("nope.test", kAnswerMs).status == Status::Failed);
    assert(calls == 1);

    std::printf("  a failed lookup is cached as a failure: OK\n");
}

// ── ...but not for the whole session ─────────────────────────────────────
//
// A name that failed while the host network was still coming up stayed
// unresolvable until a cold boot. Once the failure is older than its
// lifetime, the next OPEN asks again. A success lives longer (kPositiveTtl,
// see testSuccessExpires).
void testFailureExpires()
{
    std::atomic<int> calls{ 0 };
    std::atomic<uint32_t> answer{ 0 };
    W5100NameResolver resolver([&](const std::string&) {
        ++calls;
        return answer.load();
    });

    assert(resolver.resolve("late.test", kAnswerMs).status == Status::Failed);
    assert(resolver.resolve("late.test", kAnswerMs).status == Status::Failed);
    assert(calls == 1);                       // still inside the lifetime
    // Shortened only now: an entry's age is judged when it is read, so the
    // asserts above ran under the 30 s default however slow the host.
    resolver.setFailureTtl(std::chrono::milliseconds(20 * pom2test::timeScale()));
    answer = 0x0100000Au;
    std::this_thread::sleep_for(std::chrono::milliseconds(40 * pom2test::timeScale()));   // past the TTL
    const auto r = resolver.resolve("late.test", kAnswerMs);
    assert(r.status == Status::Resolved && r.address == 0x0100000Au);
    assert(calls == 2);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    assert(resolver.resolve("late.test", kAnswerMs).status == Status::Resolved);
    assert(calls == 2);                       // success is not re-queried

    std::printf("  a failed lookup expires and is asked again: OK\n");
}

// ── A success expires too, after the TTL the virtual DNS announces ───────
//
// Until 2026-12-02 a positive answer was kept for the whole session while the proxy
// told the guest to re-ask after 60 s, so a moved host stayed unreachable.
void testSuccessExpires()
{
    std::atomic<int> calls{ 0 };
    std::atomic<uint32_t> answer{ 0x0100000Au };
    W5100NameResolver resolver([&](const std::string&) {
        ++calls;
        return answer.load();
    });
    static_assert(W5100NameResolver::kPositiveTtl.count() == 60,
                  "kept equal to the TTL NatDns announces");

    assert(resolver.resolve("moved.test", kAnswerMs).address == 0x0100000Au);
    assert(resolver.peek("moved.test").status == Status::Resolved);
    assert(calls == 1);
    // Shortened only now, as in testFailureExpires.
    resolver.setPositiveTtl(std::chrono::milliseconds(20 * pom2test::timeScale()));
    answer = 0x0200000Au;
    std::this_thread::sleep_for(std::chrono::milliseconds(40 * pom2test::timeScale()));
    assert(resolver.peek("moved.test").status == Status::Pending);   // stale = unknown
    const auto r = resolver.resolve("moved.test", kAnswerMs);
    assert(r.status == Status::Resolved && r.address == 0x0200000Au);
    assert(calls == 2);

    std::printf("  a resolved address expires and is asked again: OK\n");
}

// ── A stale address is served while its refresh runs ─────────────────────
//
// The expired entry used to be erased before the refresh was asked: a host
// slower than the bounded wait, or the rate meter saying no, turned a name
// the guest had reached a minute ago into DIPR 0.0.0.0.
void testStaleAddressServedDuringSlowRefresh()
{
    std::atomic<int> calls{ 0 };
    std::atomic<uint32_t> answer{ 0x0100000Au };
    std::atomic<bool> slow{ false }, release{ false };
    // A slow lookup answers only once released, so the bounded wait below
    // times out however the threads are scheduled.
    W5100NameResolver resolver([&](const std::string&) {
        ++calls;
        if (slow)
            while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return answer.load();
    });
    resolver.setPositiveTtl(std::chrono::milliseconds(20 * pom2test::timeScale()));

    assert(resolver.resolve("cdn.test", kAnswerMs).address == 0x0100000Au);
    answer = 0x0200000Au;
    slow   = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(40 * pom2test::timeScale()));

    // The refresh cannot answer yet: the old address, not Pending.
    auto r = resolver.resolve("cdn.test", 5);
    assert(r.status == Status::Resolved && r.address == 0x0100000Au);
    // The refresh runs on its own thread, which a loaded machine may start
    // late: wait for it rather than for 5 ms of luck.
    assert(waitUntil([&] { return calls >= 2; }));
    assert(calls == 2);
    // Asked again while the refresh runs: the same, and no second lookup.
    r = resolver.resolve("cdn.test", 5);
    assert(r.status == Status::Resolved && r.address == 0x0100000Au);
    assert(resolver.peek("cdn.test").address == 0x0100000Au);
    assert(calls == 2);

    // The refresh lands through poll() and replaces it. A long lifetime from
    // here on, so the new answer cannot go stale while the test looks at it.
    resolver.setPositiveTtl(std::chrono::seconds(60));
    release = true;
    assert(waitUntil([&] {
        resolver.poll();
        return resolver.peek("cdn.test").address == 0x0200000Au;
    }));
    r = resolver.resolve("cdn.test", 0);
    assert(r.status == Status::Resolved && r.address == 0x0200000Au);
    assert(calls == 2);

    std::printf("  a stale address is served while a slow refresh runs: OK\n");
}

// ── A refresh that fails keeps the address, for a bounded time ───────────
//
// The host's resolver answers "no" for a network that is down as for a name
// that is gone. A failed refresh used to replace the address with that "no"
// for 30 s: a laptop waking lost every host the guest was talking to.
void testFailedRefreshKeepsTheAddress()
{
    std::atomic<int> calls{ 0 };
    std::atomic<uint32_t> answer{ 0x0100000Au };
    W5100NameResolver resolver([&](const std::string&) {
        ++calls;
        return answer.load();
    });
    resolver.setPositiveTtl(std::chrono::milliseconds(20 * pom2test::timeScale()));
    resolver.setFailureTtl(std::chrono::seconds(60));
    resolver.setMaxStale(std::chrono::seconds(60));

    assert(resolver.resolve("kept.test", kAnswerMs).address == 0x0100000Au);
    answer = 0;                                    // the network goes away
    std::this_thread::sleep_for(std::chrono::milliseconds(40 * pom2test::timeScale()));

    auto r = resolver.resolve("kept.test", kAnswerMs);  // the refresh says "no"
    assert(calls == 2);
    assert(r.status == Status::Resolved && r.address == 0x0100000Au);
    // Held: served again without another lookup while the failure is recent.
    r = resolver.resolve("kept.test", kAnswerMs);
    assert(r.status == Status::Resolved && r.address == 0x0100000Au);
    assert(resolver.peek("kept.test").address == 0x0100000Au);
    assert(calls == 2);

    // Past the bound the name is asked afresh, and a "no" is then a "no".
    resolver.setMaxStale(std::chrono::milliseconds(0));
    r = resolver.resolve("kept.test", kAnswerMs);
    assert(calls == 3);
    assert(r.status == Status::Failed);

    std::printf("  a failed refresh keeps the address, up to a bound: OK\n");
}

void testStaleAddressServedWhenRateLimited()
{
    std::atomic<int> calls{ 0 };
    W5100NameResolver resolver([&](const std::string&) {
        ++calls;
        return 0x0100000Au;
    });
    // The meter's clock stands still: slow thread starts buy no token.
    std::chrono::steady_clock::time_point meter = std::chrono::steady_clock::now();
    resolver.setRateClock([&meter] { return meter; });
    resolver.setPositiveTtl(std::chrono::milliseconds(20 * pom2test::timeScale()));
    assert(resolver.resolve("known.test", kAnswerMs).status == Status::Resolved);
    std::this_thread::sleep_for(std::chrono::milliseconds(40 * pom2test::timeScale()));

    // Empty the bucket with new names.
    bool refused = false;
    for (int i = 0; i < 4 * W5100NameResolver::kResolveBurst && !refused; ++i)
        refused = resolver.resolve("drain" + std::to_string(i) + ".test", kAnswerMs).status ==
                  Status::Refused;
    assert(refused);
    const int before = calls;
    const auto r = resolver.resolve("known.test", kAnswerMs);
    assert(r.status == Status::Resolved && r.address == 0x0100000Au);
    assert(calls == before);                       // refused, not asked

    // A refused refresh is not "under way": once the bucket refills, the
    // next ask does reach the host.
    meter += std::chrono::milliseconds(600);
    assert(resolver.resolve("known.test", kAnswerMs).status == Status::Resolved);
    assert(calls > before);

    std::printf("  a stale address is served when the meter refuses its refresh: OK\n");
}

// ── A late answer keeps the time it was given, not the time it was read ──
//
// The mailbox entry was stamped when poll() folded it, so an answer that
// waited there came out fresh and was trusted for a whole lifetime.
//
// Nothing here rests on the scheduler. The lookup answers only once released,
// so resolve() returns Pending however late its thread runs. Stamped when
// folded, the entry can read as stale only if this thread stalls a whole
// lifetime between the fold and the peek; such a run proves nothing and is
// not counted. A run in which the worker itself stalled between its answer and
// its stamp shows a young entry, and is tried again.
void testLateAnswerKeepsItsAge()
{
    using Clock = std::chrono::steady_clock;
    const auto ttl = std::chrono::milliseconds(50 * pom2test::timeScale());
    bool shownStale = false;
    for (int attempt = 0; attempt < 5 && !shownStale; ++attempt) {
        std::atomic<bool> release{ false }, answered{ false };
        W5100NameResolver resolver([&](const std::string&) {
            while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            answered = true;
            return 0x0100000Au;
        });
        resolver.setPositiveTtl(ttl);

        assert(resolver.resolve("late.answer.test", 1).status == Status::Pending);
        release = true;
        assert(waitUntil([&] { return answered.load(); }));
        // A whole lifetime and more, all before anyone polls.
        std::this_thread::sleep_for(std::chrono::milliseconds(100 * pom2test::timeScale()) + ttl);
        // The mailbox write is waited for, not assumed.
        bool landed = false;
        waitUntil([&] {
            const auto folded = Clock::now();
            resolver.poll();
            landed = resolver.cacheSize() == 1;
            if (!landed) return false;
            const bool stale = resolver.peek("late.answer.test").status == Status::Pending;
            if (Clock::now() - folded < ttl) shownStale = stale;
            return true;
        });
        assert(landed);
    }
    assert(shownStale);   // already stale when it was folded in

    std::printf("  a late answer is as old as the lookup that gave it: OK\n");
}

// ── clearCache() also cuts off lookups still running ─────────────────────
//
// A NIC reset or a power cycle clears the cache; a lookup abandoned before it
// used to post its answer after it, and that answer came back into the clean
// cache (a failure pinned the name for another 30 s).
void testClearCacheDropsLookupsInFlight()
{
    std::atomic<bool> release{ false }, firstAnswered{ false };
    W5100NameResolver resolver([&](const std::string& name) -> uint32_t {
        if (name == "before.reset.test") {
            while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            firstAnswered = true;
        }
        return 0;
    });

    assert(resolver.resolve("before.reset.test", 1).status == Status::Pending);
    resolver.clearCache();
    release = true;
    assert(waitUntil([&] { return firstAnswered.load(); }));
    // A control lookup abandoned AFTER the reset must still land; it is
    // started once the first one has been released, and the two are drained
    // for a while afterwards so a slow post of the first would be seen.
    assert(resolver.resolve("after.reset.test", 0).status != Status::Refused);
    assert(waitUntil([&] {
        resolver.poll();
        return resolver.peek("after.reset.test").status == Status::Failed;
    }));
    for (int i = 0; i < 20; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        resolver.poll();
    }
    assert(resolver.peek("before.reset.test").status == Status::Pending);
    assert(resolver.cacheSize() == 1);

    std::printf("  clearCache() drops what lookups begun before it answer: OK\n");
}

// ── A slow lookup times out, then lands via poll() ───────────────────────
//
// This is the rule the whole class exists for: resolve() is called on the CPU
// thread under stateMutex, so it must NOT wait for a slow resolver. The
// answer is not thrown away — it arrives in the mailbox and poll() folds it
// into the cache on the CPU thread, which is what keeps the cache lock-free.
void testSlowLookupTimesOutThenArrives()
{
    // Held until released: the bounded wait below times out however late
    // this thread runs.
    std::atomic<bool> release{ false };
    W5100NameResolver resolver([&release](const std::string&) {
        while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return 0x0200007Fu;
    });

    const auto pending = resolver.resolve("slow.test", 10);
    assert(pending.status == Status::Pending);
    assert(pending.address == 0);

    // Nothing is in the cache yet — the answer has not been folded in.
    resolver.poll();
    assert(resolver.cacheSize() == 0);

    // Let the detached resolver park its answer, and drain it.
    release = true;
    assert(waitUntil([&] { resolver.poll(); return resolver.cacheSize() == 1; }));

    // Now it answers immediately, from the cache.
    const auto now = resolver.resolve("slow.test", 0);
    assert(now.status == Status::Resolved);
    assert(now.address == 0x0200007Fu);

    std::printf("  a slow lookup times out, then arrives via poll(): OK\n");
}

// ── The card goes away while a lookup is in flight (NETWORK-013) ─────────
// Unplugging the Uthernet II, a profile switch: the resolver dies with its
// device. Its destructor must not wait for the lookup, and the late answer
// must land in the mailbox the detached thread co-owns, not in freed memory
// (ASan in CI would see the write).
void testResolverDiesWithALookupInFlight()
{
    // The lookup is held until after the destructor. One that waited for it
    // would come back only at the hold's own bound, with the answer given.
    struct Flags { std::atomic<bool> release{ false }, answered{ false }; };
    auto flags = std::make_shared<Flags>();
    auto resolver = std::make_unique<W5100NameResolver>([flags](const std::string&) {
        waitUntil([&] { return flags->release.load(); });
        flags->answered = true;
        return 0x0300007Fu;
    });
    assert(resolver->resolve("gone.test", 5).status == Status::Pending);
    resolver.reset();
    assert(!flags->answered && "the destructor waited for the lookup");
    flags->release = true;
    assert(waitUntil([&] { return flags->answered.load(); }) &&
           "the lookup still ran to its end");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));   // its mailbox write
    std::printf("  the resolver dies mid-lookup, the late answer lands safely: OK\n");
}

// ── In-flight lookups are capped ─────────────────────────────────────────
//
// A guest looping OPEN over random hostnames must not pile up resolver
// threads without bound. The cap is checked BEFORE a worker is started.
void testInFlightLookupsAreCapped()
{
    std::atomic<bool> release{ false };
    W5100NameResolver resolver([&release](const std::string&) {
        while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return 0x0300007Fu;
    });

    int refused = 0;
    for (int i = 0; i < W5100NameResolver::kMaxInFlight + 4; ++i) {
        const auto r = resolver.resolve("host" + std::to_string(i) + ".test", 1);
        if (r.status == Status::Refused) ++refused;
    }
    assert(refused > 0);   // the cap engaged rather than spawning unbounded

    release = true;
    // Let the parked lookups finish so the threads exit before teardown.
    assert(waitUntil([&] {
        resolver.poll();
        return resolver.cacheSize() >= W5100NameResolver::kMaxInFlight;
    }));

    std::printf("  in-flight lookups are capped: OK\n");
}

// ── New lookups are rate limited ─────────────────────────────────────────
//
// The in-flight cap bounds resolver THREADS, not queries: an instant lookup
// frees its slot instantly, so a guest looping OPEN over
// `<payload>.attacker.example` had an unmetered channel out through the host's
// own resolver — a DNS exfiltration path with POM2 doing the transmitting.
// This is the meter on that, and it deliberately sits AFTER the cache lookup:
// a guest reconnecting to one host in a loop is ordinary and costs nothing.
void testNewLookupsAreRateLimited()
{
    std::atomic<int> calls{ 0 };
    W5100NameResolver resolver([&calls](const std::string&) {
        ++calls;
        return 0x0400007Fu;
    });
    // The meter's clock stands still, so sixteen slow thread starts cannot
    // refill the seventeenth token.
    std::chrono::steady_clock::time_point meter = std::chrono::steady_clock::now();
    resolver.setRateClock([&meter] { return meter; });

    // A burst is allowed — the bucket starts full.
    for (int i = 0; i < W5100NameResolver::kResolveBurst; ++i) {
        const auto r = resolver.resolve("burst" + std::to_string(i) + ".test", kAnswerMs);
        assert(r.status == Status::Resolved);
    }
    assert(calls == W5100NameResolver::kResolveBurst);

    // The next NEW name is refused rather than sent, and the lookup is not
    // even attempted — which is the property that matters.
    const auto refused = resolver.resolve("payload.attacker.test", kAnswerMs);
    assert(refused.status == Status::Refused);
    assert(calls == W5100NameResolver::kResolveBurst);

    // A name already in the cache still answers instantly: the limit meters
    // what leaves the machine, not what the guest asks for.
    const auto cached = resolver.resolve("burst0.test", kAnswerMs);
    assert(cached.status == Status::Resolved);
    assert(calls == W5100NameResolver::kResolveBurst);

    // And the bucket refills: a short wait buys another lookup.
    meter += std::chrono::milliseconds(400);
    const auto later = resolver.resolve("later.test", kAnswerMs);
    assert(later.status == Status::Resolved);

    std::printf("  new lookups are rate limited, cache hits are free: OK\n");
}

} // namespace

// ── A lookup that throws stays on its thread ─────────────────────────────
//
// With std::async the exception came back through future.get() — on the CPU
// thread, under stateMutex, out of resolve(). It is a failed lookup, and the
// worker gives its in-flight slot back (2026-11-11).
void testThrowingLookupIsAFailure()
{
    W5100NameResolver resolver([](const std::string&) -> uint32_t {
        throw std::runtime_error("resolver blew up");
    });
    for (int i = 0; i < W5100NameResolver::kMaxInFlight + 2; ++i) {
        const auto r = resolver.resolve("boom" + std::to_string(i) + ".test",
                                        kAnswerMs);
        assert(r.status == Status::Failed);
    }
    std::printf("  a throwing lookup is a failure, its slot is released: OK\n");
}

// A hosts file's 0.0.0.0 is a "no" that says who said it, from the cache and
// from a late answer alike, and it replaces an address held past its lifetime.
void testBlockedNameIsMarked()
{
    std::atomic<uint32_t> answer{W5100NameResolver::kHostBlocked};
    W5100NameResolver resolver([&](const std::string&) { return answer.load(); });
    for (int i = 0; i < 2; ++i) {
        const auto r = resolver.resolve("ads.test", kAnswerMs);
        assert(r.status == Status::Failed && r.blocked && r.address == 0);
    }
    assert(resolver.peek("ads.test").blocked);
    answer = 0;
    assert(!resolver.resolve("gone.test", kAnswerMs).blocked);
    answer = 0x01020304;
    resolver.setPositiveTtl(std::chrono::seconds(0));
    assert(resolver.resolve("was.test", kAnswerMs).address == 0x01020304);
    answer = W5100NameResolver::kHostBlocked;
    assert(resolver.resolve("was.test", kAnswerMs).blocked);
    std::printf("  a name the host blocks is marked as such: OK\n");
}

int main()
{
    testBlockedNameIsMarked();
    std::printf("W5100 virtual-DNS resolver\n");
    testCacheAvoidsSecondLookup();
    testFailureIsCachedToo();
    testFailureExpires();
    testSuccessExpires();
    testStaleAddressServedDuringSlowRefresh();
    testFailedRefreshKeepsTheAddress();
    testStaleAddressServedWhenRateLimited();
    testLateAnswerKeepsItsAge();
    testClearCacheDropsLookupsInFlight();
    testSlowLookupTimesOutThenArrives();
    testInFlightLookupsAreCapped();
    testNewLookupsAreRateLimited();
    testResolverDiesWithALookupInFlight();
    testThrowingLookupIsAFailure();
    std::printf("OK\n");
    return 0;
}
