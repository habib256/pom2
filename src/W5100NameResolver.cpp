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

// Moved out of W5100Device, not rewritten. The bounded wait, the in-flight
// cap and the shared mailbox each exist because of a specific failure; the
// comments recording those moved with the code.

#include "W5100NameResolver.h"

#include "Logger.h"
#include "SocketCompat.h"
#include "ThreadGuard.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <exception>
#include <condition_variable>
#include <thread>

namespace pom2 {
namespace {

#if POM2_HAS_SOCKETS
uint32_t systemLookup(const std::string& name)
{
    addrinfo hints{};
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* result = nullptr;
    if (getaddrinfo(name.c_str(), nullptr, &hints, &result) != 0 || !result)
        return 0;

    uint32_t address = 0;
    for (addrinfo* p = result; p; p = p->ai_next) {
        if (p->ai_family != AF_INET || !p->ai_addr) continue;
        sockaddr_in sa{};
        std::memcpy(&sa, p->ai_addr,
                    std::min(sizeof(sa), static_cast<std::size_t>(p->ai_addrlen)));
        address = sa.sin_addr.s_addr;
        break;
    }
    freeaddrinfo(result);
    return address;
}
#endif

} // namespace

W5100NameResolver::W5100NameResolver(LookupFn lookup)
    : lookup_(std::move(lookup))
{
#if POM2_HAS_SOCKETS
    if (!lookup_) lookup_ = LookupFn(systemLookup);
#endif
}

// Token bucket — see kResolvesPerSecond in the header for why an in-flight
// cap is not enough on its own.
bool W5100NameResolver::takeRateToken()
{
    const auto now = rateClock_ ? rateClock_() : std::chrono::steady_clock::now();
    if (rateStamp_ == std::chrono::steady_clock::time_point{}) {
        rateStamp_ = now;
    } else {
        const double elapsed =
            std::chrono::duration<double>(now - rateStamp_).count();
        rateStamp_ = now;
        rateTokens_ = std::min<double>(kResolveBurst,
                                       rateTokens_ + elapsed * kResolvesPerSecond);
    }
    if (rateTokens_ < 1.0) return false;
    rateTokens_ -= 1.0;
    return true;
}

bool W5100NameResolver::fresh(const CacheEntry& e) const
{
    const auto age = std::chrono::steady_clock::now() - e.stored;
    return age < (e.address ? positiveTtl_ : failureTtl_);
}

bool W5100NameResolver::heldStale(const CacheEntry& e) const
{
    if (!e.address || !e.refreshing) return false;
    const auto now = std::chrono::steady_clock::now();
    return now - e.refreshSince < failureTtl_ &&
           now - e.stored < positiveTtl_ + maxStale_;
}

W5100Resolver::Result W5100NameResolver::peek(const std::string& name)
{
    Result out;
    out.status = Status::Pending;
    const auto cached = cache_.find(name);
    if (cached == cache_.end()) return out;
    const CacheEntry& e = cached->second;
    // An entry past its lifetime reads as "not known" — except an address
    // whose refresh is under way, which resolve() is serving meanwhile.
    if (!fresh(e) && !heldStale(e)) return out;
    out.status  = e.address ? Status::Resolved : Status::Failed;
    out.address = e.address;
    return out;
}

W5100Resolver::Result W5100NameResolver::resolve(const std::string& name,
                                                     int waitMs)
{
    Result out;

    // An address past its lifetime, kept until its refresh answers (see
    // kPositiveTtl): every way this lookup can fail to answer in time below
    // serves it instead of failing a name the guest reached a minute ago.
    uint32_t stale = 0;
    const auto cached = cache_.find(name);
    if (cached != cache_.end()) {
        CacheEntry& e = cached->second;
        if (fresh(e) || heldStale(e)) {
            out.status  = e.address ? Status::Resolved : Status::Failed;
            out.address = e.address;
            return out;
        }
        // Past kMaxStale an address is no longer worth serving: the name is
        // asked afresh, like a "no" past its lifetime.
        const bool servable = e.address &&
            std::chrono::steady_clock::now() - e.stored < positiveTtl_ + maxStale_;
        if (servable) { stale = e.address; e.refreshing = false; }
        else          cache_.erase(cached);
    }
    const auto serveStale = [&out, stale] {
        out.status  = Status::Resolved;
        out.address = stale;
        return out;
    };

    // A cache MISS is the only thing that puts a query on the wire, so the
    // meter sits here and nowhere else.
    if (!takeRateToken()) {
        // Said once (see rateWarned_): a guest looping OPEN over fresh names
        // hits this on every lap, on the CPU thread under stateMutex.
        if (!rateWarned_)
            log().warn("W5100", "virtual-DNS rate limit reached — lookup not "
                                "attempted (name of " + std::to_string(name.size()) +
                                " bytes; said once until the card is power-cycled)");
        rateWarned_ = true;
        if (stale) return serveStale();
        out.status = Status::Refused;
        return out;
    }

    if (!lookup_) {
        // No resolver at all — the WASM build, where there is no usable
        // host name service.
        log().warn("W5100", "virtual DNS is unavailable in this build");
        return out;
    }

    // Check the cap BEFORE a thread exists: a guest looping OPEN over random
    // hostnames must be stopped here rather than after the fact.
    auto mailbox = mailbox_;
    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lk(mailbox->mutex);
        if (mailbox->inFlight >= kMaxInFlight) {
            if (!inFlightWarned_)
                log().warn("W5100", "too many DNS lookups in flight — '" + name +
                                        "' not attempted (said once until the "
                                        "card is power-cycled)");
            inFlightWarned_ = true;
            if (stale) return serveStale();
            out.status = Status::Refused;
            return out;
        }
        ++mailbox->inFlight;     // released by the worker, or below if it never starts
        generation = mailbox->generation;
    }

    // ONE detached worker per lookup, and nothing on this side that can
    // wait for it beyond `waitMs`. This was std::async plus a second
    // thread to collect a timed-out answer; when that second thread could
    // not be created, the std::async future died in this frame and its
    // destructor JOINED the lookup — getaddrinfo's whole timeout, on the
    // CPU thread, under stateMutex (audit of 2026-11-11). A lookup
    // that throws is a failed lookup; the barrier keeps it off this thread.
    auto job    = std::make_shared<Job>();
    auto lookup = lookup_;
    try {
        std::thread([name, lookup, job, mailbox, generation]() {
            uint32_t address = 0;
            runGuarded("W5100", [&] { address = lookup(name); });
            const auto answeredAt = std::chrono::steady_clock::now();
            bool abandoned;
            {
                std::lock_guard<std::mutex> lk(job->mutex);
                job->address = address;
                job->done    = true;
                abandoned    = job->abandoned;
            }
            job->ready.notify_one();
            std::lock_guard<std::mutex> lk(mailbox->mutex);
            // Timed out on the caller's side: poll() folds it into the
            // cache on the CPU thread, which keeps the cache lock-free.
            // Not if clearCache() ran since this lookup started: the answer
            // belongs to the machine as it was before the reset.
            if (abandoned && mailbox->generation == generation)
                mailbox->pending.push_back({ name, address, answeredAt });
            --mailbox->inFlight;
        }).detach();
    } catch (const std::exception&) {
        // Thread creation can throw (std::system_error) — on the CPU thread,
        // under stateMutex. One OPEN failing is the right outcome. The slot
        // was counted before the thread existed: give it back, or eight such
        // failures refuse virtual DNS for good.
        log().warn("W5100", "could not start a DNS lookup thread");
        std::lock_guard<std::mutex> lk(mailbox->mutex);
        --mailbox->inFlight;
        if (stale) return serveStale();
        out.status = Status::Refused;
        return out;
    }

    {
        std::unique_lock<std::mutex> lk(job->mutex);
        if (job->ready.wait_for(lk, std::chrono::milliseconds(std::max(waitMs, 0)),
                                [&] { return job->done; })) {
            const uint32_t address = job->address;
            lk.unlock();
            store(name, address, std::chrono::steady_clock::now());
            // A refresh that failed kept the address (see store()).
            if (!address && stale) return serveStale();
            out.status  = address ? Status::Resolved : Status::Failed;
            out.address = address;
            return out;
        }
        // Decided under the job's lock, so the answer goes to exactly one
        // place: here (done first) or the mailbox (abandoned first).
        job->abandoned = true;
    }

    if (stale) {
        // The refresh goes on in the mailbox; until it lands, every ask for
        // this name gets the old address and starts no second lookup.
        const auto entry = cache_.find(name);
        if (entry != cache_.end()) {
            entry->second.refreshing   = true;
            entry->second.refreshSince = std::chrono::steady_clock::now();
        }
        return serveStale();
    }
    log().info("W5100", "DNS lookup for '" + name +
                            "' still in flight — retry the connection");
    out.status = Status::Pending;
    return out;
}

void W5100NameResolver::poll()
{
    std::vector<Pending> ready;
    {
        std::lock_guard<std::mutex> lk(mailbox_->mutex);
        if (mailbox_->pending.empty()) return;
        ready.swap(mailbox_->pending);
    }
    for (const Pending& p : ready) store(p.name, p.address, p.answeredAt);
}

void W5100NameResolver::store(const std::string& name, uint32_t address,
                              std::chrono::steady_clock::time_point answeredAt)
{
    const auto existing = cache_.find(name);
    if (existing != cache_.end()) {
        // Two lookups of one name can overlap (a miss abandoned to the
        // mailbox, then another miss). The later answer wins whatever the
        // order they are folded in. (An older answer is never a pending
        // refresh's: a refresh starts after the entry it refreshes.)
        if (existing->second.stored > answeredAt) return;
        // A refresh that failed does not take a known address away: the
        // host's resolver says "no" for a network that is down as for a name
        // that is gone. The address is kept and served for kFailureTtl, then
        // asked again; kMaxStale ends it (see resolve()).
        if (!address && existing->second.address) {
            existing->second.refreshing   = true;
            existing->second.refreshSince = answeredAt;
            return;
        }
    } else if (cache_.size() >= kMaxCache) {
        cache_.clear();
    }
    cache_[name] = { address, answeredAt, false, {} };
}

void W5100NameResolver::clearCache()
{
    {
        // Lookups still running answer into the past: drop what they have
        // already posted, and what they will post (see Mailbox::generation).
        std::lock_guard<std::mutex> lk(mailbox_->mutex);
        ++mailbox_->generation;
        mailbox_->pending.clear();
    }
    cache_.clear();
    // The chip's power-cycle reset is the one call that reaches here, so it
    // re-arms the two refusal warnings as W5100Device::reset re-arms its own.
    rateWarned_     = false;
    inFlightWarned_ = false;
}

} // namespace pom2
