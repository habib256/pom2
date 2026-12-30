// POM2 — GPL-3.0-or-later
//
// The host's local time as the emulated machine reads it: the No-Slot
// Clock, the ThunderClock card, the Vs drive protocol's ProDOS date. One
// function, so that a recording or a playback of host input
// (EmulationController_Input.cpp) can put a clock of its own in its place —
// the recorded start instant and its UTC offset, plus the EMULATED time
// elapsed since — and a program that reads the date replays the same
// bytes, on another day and in another time zone.
#pragma once

#include <atomic>
#include <chrono>
#include <ctime>

namespace pom2 {

using HostTimeFn = std::tm (*)(void* context);
using HostCentiFn = int (*)(void* context);   ///< the same instant's hundredths, 0-99

struct HostTimeOverride {
    std::atomic<HostTimeFn> fn{nullptr};
    std::atomic<HostCentiFn> centi{nullptr};
    std::atomic<void*>      context{nullptr};
    std::atomic<long>       zone{0};      ///< seconds its fields are ahead of UTC
};

inline HostTimeOverride& hostTimeOverride()
{
    static HostTimeOverride o;
    return o;
}

/// Set (context first, then the function) or clear (function first).
inline void setHostTimeOverride(HostTimeFn fn, void* context, HostCentiFn centi = nullptr,
                                long zone = 0)
{
    HostTimeOverride& o = hostTimeOverride();
    if (fn) o.zone.store(zone, std::memory_order_release);
    if (fn) o.centi.store(centi, std::memory_order_release);
    if (fn) { o.context.store(context, std::memory_order_release); o.fn.store(fn, std::memory_order_release); }
    else    { o.fn.store(nullptr, std::memory_order_release); o.context.store(nullptr, std::memory_order_release); }
}

inline std::tm utcTime(std::time_t t)
{
    std::tm out{};
#if defined(_WIN32)
    gmtime_s(&out, &t);
#else
    gmtime_r(&t, &out);
#endif
    return out;
}

/// utcTime's inverse: the fields taken as they are, no zone.
inline std::time_t utcToTime(std::tm& t)
{
#if defined(_WIN32)
    return _mkgmtime(&t);
#else
    return timegm(&t);
#endif
}

inline std::tm localTimeOf(std::time_t t)
{
    std::tm out{};
#if defined(_WIN32)
    localtime_s(&out, &t);
#else
    localtime_r(&t, &out);
#endif
    return out;
}

/// The local time now — or the override's, while one is set.
inline std::tm hostLocalTimeNow()
{
    HostTimeOverride& o = hostTimeOverride();
    // The pair is two atomics: a clear landing between the two loads handed
    // the function a null context. No context, no override.
    if (const HostTimeFn fn = o.fn.load(std::memory_order_acquire))
        if (void* context = o.context.load(std::memory_order_acquire)) return fn(context);
    return localTimeOf(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
}

/// The hundredths of the second hostLocalTimeNow() gives (0 for an override without).
inline int hostCentisecondsNow()
{
    HostTimeOverride& o = hostTimeOverride();
    if (o.fn.load(std::memory_order_acquire))
        if (void* context = o.context.load(std::memory_order_acquire)) {
            const HostCentiFn centi = o.centi.load(std::memory_order_acquire);
            return centi ? centi(context) : 0;
        }
    const auto t = std::chrono::system_clock::now();
    const auto whole = std::chrono::system_clock::from_time_t(std::chrono::system_clock::to_time_t(t));
    const auto cs = std::chrono::duration_cast<std::chrono::milliseconds>(t - whole).count() / 10;
    return static_cast<int>(cs < 0 ? 0 : cs > 99 ? 99 : cs);
}

/// True while a recording's (or a playback's) own clock stands in for the host's.
inline bool hostTimeOverridden()
{
    return hostTimeOverride().fn.load(std::memory_order_acquire) != nullptr;
}

/// The clocks' arithmetic on the time hostLocalTimeNow() hands out — a set
/// clock kept as an offset (No-Slot Clock, ThunderClock). On the host's
/// own clock that is local time: std::mktime / localtime. While a
/// recording's clock is in place, its fields are that recording's local
/// time carried as UTC (tm_isdst 0): converted through the host's zone,
/// the offset would come out differently on a host in another zone, or
/// across a daylight-saving change, and the replay would read another
/// date. So the zone is left out: timegm / gmtime.
inline std::time_t hostClockToTime(std::tm& t)
{
    return hostTimeOverridden() ? utcToTime(t) : std::mktime(&t);
}

/// The instant itself, whichever clock is in place: what a clock set by the
/// guest is kept against, so that starting or stopping a recording does not
/// move it by the host's zone (bug hunt 2026-12-30).
inline std::time_t hostClockInstant(std::tm& t)
{
    const std::time_t v = hostClockToTime(t);
    if (v == static_cast<std::time_t>(-1) || !hostTimeOverridden()) return v;
    return v - static_cast<std::time_t>(hostTimeOverride().zone.load(std::memory_order_acquire));
}

inline std::tm hostClockFromTime(std::time_t t)
{
    return hostTimeOverridden() ? utcTime(t) : localTimeOf(t);
}

/// Seconds the local time is ahead of UTC at `t` (UTC+4 → 14400).
inline long utcOffsetSeconds(std::time_t t)
{
    std::tm local = localTimeOf(t), utc = utcTime(t);
    local.tm_isdst = 0; utc.tm_isdst = 0;
    // Both read as if local: the difference is the offset, DST included.
    return static_cast<long>(std::difftime(std::mktime(&local), std::mktime(&utc)));
}

} // namespace pom2
