// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace pom2
{

// Times are milliseconds on a monotonic clock. A negative delay is an
// interactive picture, which stays visible until the user steps forward.
struct AnimationPlayback {
    int frame = 0;
    bool playing = true;
    int64_t elapsed = 0, last = -1;
    int64_t completed = 0;

    // plays == 0 loops indefinitely. Keep the unspent part of each interval
    // even if the UI wakes up several pictures (or entire loops) late.
    void update(const std::vector<int>& delays, int plays, int64_t now)
    {
        if (delays.empty())
            return;
        if (playing && last >= 0)
            elapsed += std::max<int64_t>(0, now - last);
        last = now;
        if (!playing)
            return;
        while (true) {
            const int duration = delays[frame];
            if (duration < 0) {
                elapsed = 0;
                playing = false;
                return;
            }
            if (elapsed < duration)
                return;
            elapsed -= duration;
            advance(static_cast<int>(delays.size()), plays);
            if (!playing)
                return;
            if (frame != 0)
                continue;
            int64_t loop = 0;
            for (int d : delays) {
                if (d < 0) {
                    loop = -1;
                    break;
                }
                loop += d;
            }
            if (loop == 0) {
                if (plays > 0)
                    completed = plays;
                frame = static_cast<int>(delays.size()) - 1;
                playing = false;
                elapsed = 0;
                return;
            }
            if (loop > 0) {
                int64_t skip = elapsed / loop;
                if (plays > 0)
                    skip = std::min(skip, plays - completed - 1);
                elapsed -= skip * loop;
                completed += skip;
            }
        }
    }

    void nextPicture(const std::vector<int>& delays, int plays, int64_t now)
    {
        if (delays.empty() || delays[frame] >= 0 || (plays > 0 && completed >= plays))
            return;
        last = now;
        elapsed = 0;
        playing = true;
        advance(static_cast<int>(delays.size()), plays);
        if (delays[frame] < 0)
            playing = false;
    }

    void seek(int index, int64_t now)
    {
        frame = index;
        elapsed = completed = 0;
        last = now;
    }

private:
    void advance(int frames, int plays)
    {
        if (++frame < frames)
            return;
        if (plays > 0 && ++completed >= plays) {
            frame = frames - 1;
            elapsed = 0;
            playing = false;
        } else {
            frame = 0;
        }
    }
};
} // namespace pom2
