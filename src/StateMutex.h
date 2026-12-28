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

// StateMutex — EmulationController's state lock, with a way for the CPU
// worker to let the others in.
//
// The worker takes the lock for each slice of at most 4096 cycles and drops
// it between two slices, which was meant to give the UI its turn. A plain
// std::mutex promises no such thing: the thread that has just unlocked may
// lock again before the one it woke has run, and in practice it does. As long
// as the worker slept at the end of its tick nobody noticed. Under MAX, on a
// host that cannot burn the 1 000 000 cycles within a tick, it never sleeps:
// the UI then waited up to 0.6 s for EACH of its locks and the window could
// hardly be closed (2026-12-28; measured on a Mockingboard demo, same with
// the sound off).
//
// So a thread that finds the lock taken says it waits, and the worker, which
// holds nothing at that point, lets one waiter through before its next slice.
// Uncontended, lock() is the mutex's own try_lock; the worker's check is one
// relaxed load.

#ifndef POM2_STATE_MUTEX_H
#define POM2_STATE_MUTEX_H

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <thread>

namespace pom2 {

class StateMutex
{
public:
    StateMutex() = default;
    StateMutex(const StateMutex&) = delete;
    StateMutex& operator=(const StateMutex&) = delete;

    void lock()
    {
        if (m_.try_lock()) return;
        waiting_.fetch_add(1, std::memory_order_relaxed);
        m_.lock();
        waiting_.fetch_sub(1, std::memory_order_relaxed);
        served_.fetch_add(1, std::memory_order_relaxed);
    }
    bool try_lock() { return m_.try_lock(); }
    void unlock()   { m_.unlock(); }

    /// For the thread that takes this lock in a loop, called WITHOUT it: if
    /// others wait, returns once one of them has had it. Bounded, so that a
    /// waiter the host does not schedule cannot stop the machine.
    void letWaiterIn()
    {
        if (waiting_.load(std::memory_order_relaxed) == 0) return;
        const std::uint32_t before = served_.load(std::memory_order_relaxed);
        const auto limit = std::chrono::steady_clock::now() + kLongestHandOver;
        while (served_.load(std::memory_order_relaxed) == before &&
               waiting_.load(std::memory_order_relaxed) != 0 &&
               std::chrono::steady_clock::now() < limit)
            std::this_thread::yield();
    }

private:
    static constexpr std::chrono::milliseconds kLongestHandOver{2};

    std::mutex                 m_;
    std::atomic<int>           waiting_{0};
    std::atomic<std::uint32_t> served_{0};   ///< waiters that got the lock
};

} // namespace pom2

#endif // POM2_STATE_MUTEX_H
