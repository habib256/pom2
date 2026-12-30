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

// W5100NameResolver — the virtual-DNS half of the Uthernet II.
//
// The real W5100 has no name resolution; POM2 adds it so a guest can write a
// hostname into the socket's DNS registers and get an address back
// ([D] AppleWin `Uthernet2.cpp:1012-1037` @ d3c98bae). That is a HOST lookup, and those block:
// the whole design here exists to keep a slow or dead resolver from stalling
// the CPU thread, which calls this under stateMutex.
//
// Three rules, and each one is load-bearing:
//   * the lookup runs off-thread with a BOUNDED wait. A timed-out lookup is
//     not cancelled — it parks its answer in a mailbox that poll() drains on
//     the CPU thread, so the cache stays single-threaded.
//   * in-flight lookups are CAPPED. A guest looping OPEN over random
//     hostnames would otherwise pile up resolver threads without bound.
//   * the mailbox is shared by shared_ptr, so a lookup that outlives the card
//     (the user pulled it out of the slot mid-resolve) has nowhere unsafe to
//     write.
//
// The lookup itself is injectable so a test can resolve deterministically,
// with no network and no waiting.

#ifndef POM2_W5100_NAME_RESOLVER_H
#define POM2_W5100_NAME_RESOLVER_H

#include "W5100Resolver.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {

class W5100NameResolver final : public W5100Resolver
{
public:
    /// Blocking host lookup, returning an address in network byte order, 0, or
    /// kHostBlocked for a name the host resolves to 0.0.0.0 (a hosts file's block).
    /// Runs on a resolver thread, never on the caller's.
    using LookupFn = std::function<uint32_t(const std::string&)>;
    static constexpr uint32_t kHostBlocked = 0xFFFFFFFF;   // 255.255.255.255: no host has it

    /// An empty lookup selects the production getaddrinfo adapter.
    explicit W5100NameResolver(LookupFn lookup = {});

    W5100NameResolver(const W5100NameResolver&) = delete;
    W5100NameResolver& operator=(const W5100NameResolver&) = delete;

    // Status and Result are inherited from W5100Resolver: they are the
    // question's vocabulary, not this implementation's.

    /// Resolve within `waitMs`. Answers from the cache without waiting.
    Result resolve(const std::string& name, int waitMs) override;

    Result peek(const std::string& name) override;

    /// Fold any late answers into the cache. CPU thread only — that is what
    /// keeps the cache free of a lock.
    void poll() override;

    void clearCache() override;

    std::size_t cacheSize() const { return cache_.size(); }

    /// Bound on concurrent resolver threads, and on the cache.
    static constexpr int         kMaxInFlight = 8;
    static constexpr std::size_t kMaxCache    = 512;
    /// How long a FAILED lookup is remembered. Negative caching stops a guest
    /// retrying a bad name from starting a resolver thread per attempt, but
    /// kept for the whole session it also pinned a name that failed while
    /// the host network was still coming up: unresolvable until a cold boot.
    static constexpr std::chrono::seconds kFailureTtl{ 30 };
    void setFailureTtl(std::chrono::steady_clock::duration ttl) { failureTtl_ = ttl; }
    /// How long a RESOLVED address is trusted. It used to never expire
    /// (until 2026-12-02), while the virtual DNS tells the guest to
    /// re-ask after 60 s (NatDns kTtlSeconds): the re-query got the first
    /// answer for the whole session, so a host whose address moved (CDN
    /// rotation, network change) stayed unreachable until a cold boot. Keep
    /// this equal to the TTL the proxy announces.
    ///
    /// An address past this lifetime is not thrown away before its
    /// replacement exists: resolve() starts ONE refresh and, while that
    /// refresh is slow, refused by the meter or could not start, keeps
    /// answering the old address. Erasing it first made a name the guest
    /// had reached a minute ago fail outright whenever the host took longer
    /// than the bounded wait. An address from the refresh replaces the entry
    /// when it lands; a "no" does not take the old address away (kMaxStale).
    static constexpr std::chrono::seconds kPositiveTtl{ 60 };
    /// How long past its lifetime an address may still be served while its
    /// refresh fails or does not answer. The host's resolver cannot tell
    /// "no such name" from "no network" (every getaddrinfo error reads as a
    /// "no"), so a failed refresh keeps the last address — a laptop waking or
    /// a VPN coming up must not lose a host the guest was talking to — but
    /// only this long: a name really removed from DNS then reads as gone.
    /// [B] RFC 8767 § 5 recommends such a bound; its 1-3 days suits a
    /// recursive resolver, [F] ten minutes is this cache's own choice.
    static constexpr std::chrono::seconds kMaxStale{ 600 };
    void setMaxStale(std::chrono::steady_clock::duration d) { maxStale_ = d; }
    void setPositiveTtl(std::chrono::steady_clock::duration ttl) { positiveTtl_ = ttl; }

    /// New lookups per second, as a token bucket.
    ///
    /// The in-flight cap bounds how many resolver THREADS exist at once; it
    /// does not bound how many queries leave the machine, because a lookup
    /// that answers instantly frees its slot instantly. A guest looping OPEN
    /// over `<payload>.attacker.example` therefore had an unmetered channel
    /// out through the host's resolver. Four per second is far above anything
    /// a period network client does (a name is resolved once per connection
    /// and then cached here) and far below a useful data rate.
    ///
    /// CACHE HITS DO NOT SPEND A TOKEN: a guest reconnecting to the same host
    /// in a loop is ordinary behaviour and never touches the network.
    static constexpr int kResolvesPerSecond = 4;
    /// Bucket capacity, i.e. how many lookups a burst may contain. Above
    /// kMaxInFlight on purpose: the in-flight cap is a bound on resolver
    /// THREADS and has to stay reachable — a burst ceiling below it would hide
    /// it, and the two answer different failures (too many at once vs too many
    /// over time). Sustained rate is still kResolvesPerSecond.
    static constexpr int kResolveBurst = 2 * kMaxInFlight;
    /// The meter's clock, injectable like the lookup so a test can stop it.
    /// Empty = steady_clock.
    using ClockFn = std::function<std::chrono::steady_clock::time_point()>;
    void setRateClock(ClockFn now) { rateClock_ = std::move(now); }

private:
    /// Take one token, refilling at kResolvesPerSecond. False = refused.
    bool takeRateToken();

    /// A late answer, stamped when the WORKER had it. Stamped when poll()
    /// folded it instead, an answer that sat in the mailbox for hours came
    /// out as new and was trusted for a whole lifetime.
    struct Pending {
        std::string                           name;
        uint32_t                              address = 0;
        std::chrono::steady_clock::time_point answeredAt;
    };

    struct CacheEntry {
        uint32_t                              address = 0;
        std::chrono::steady_clock::time_point stored;
        /// A refresh of this stale address is in flight (abandoned to the
        /// mailbox): further asks are served the old address and start no
        /// second lookup.
        bool                                  refreshing = false;
        /// When that refresh started — or when one last failed. The old
        /// address is served without a new lookup only for kFailureTtl from
        /// here: a lookup that never returns, or a resolver that is down,
        /// is asked again after that instead of pinning the name.
        std::chrono::steady_clock::time_point refreshSince;
        /// `address` is 0 because the lookup gave kHostBlocked.
        bool                                  blocked = false;
    };
    static Result resultOf(uint32_t address, bool blocked)
    { return { address ? Status::Resolved : Status::Failed, address, blocked }; }
    /// `answeredAt`: when the lookup finished. An entry answered later than
    /// that is kept — an older answer never overwrites a newer one.
    void store(const std::string& name, uint32_t address,
               std::chrono::steady_clock::time_point answeredAt);

    /// One lookup's answer, shared by the caller's bounded wait and the
    /// worker. `abandoned`: the caller stopped waiting, so the worker posts
    /// to the mailbox instead.
    struct Job {
        std::mutex              mutex;
        std::condition_variable ready;
        bool                    done = false, abandoned = false;
        uint32_t                address = 0;
    };

    /// Written by detached resolver threads, drained by poll().
    /// `generation` is bumped by clearCache(): a worker posts its answer only
    /// if the generation it started under is still current, so a lookup
    /// begun before a NIC reset or a power cycle cannot land after it.
    /// `inFlight` is not reset — those workers still give their slot back.
    struct Mailbox {
        std::mutex           mutex;
        std::vector<Pending> pending;
        int                  inFlight = 0;
        uint64_t             generation = 0;
    };

    LookupFn                        lookup_;
    std::map<std::string, CacheEntry> cache_;
    std::chrono::steady_clock::duration failureTtl_ = kFailureTtl;
    std::chrono::steady_clock::duration positiveTtl_ = kPositiveTtl;
    std::chrono::steady_clock::duration maxStale_ = kMaxStale;
    /// An address whose refresh is under way (or just failed) and may still
    /// be served without asking again.
    bool heldStale(const CacheEntry& e) const;
    /// Still within its lifetime (positive or negative).
    bool fresh(const CacheEntry& e) const;
    std::shared_ptr<Mailbox>        mailbox_ = std::make_shared<Mailbox>();

    /// Token bucket. CPU thread only, like the cache — resolve() is called
    /// from the device under the emulator's stateMutex.
    double                                 rateTokens_ = kResolveBurst;
    std::chrono::steady_clock::time_point  rateStamp_{};
    ClockFn                                rateClock_;

    /// The rate-limit and in-flight refusals have been logged. A guest looping
    /// OPEN over fresh names meets them on every lap, and each lap used to
    /// cost a log write on the CPU thread under stateMutex: said once, then
    /// silent, re-armed by clearCache() (the chip's power-cycle reset — the
    /// W5100Resolver interface has no other reset). CPU thread only, like the
    /// cache; never in a session record.
    bool                                   rateWarned_     = false;
    bool                                   inFlightWarned_ = false;
};

} // namespace pom2

#endif // POM2_W5100_NAME_RESOLVER_H
