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

#include "adtpro/AdtAutoStart.h"

#include <utility>

namespace pom2 {

namespace {

AdtAutoStart::Step typeKeys(std::string keys, std::string say)
{
    AdtAutoStart::Step s;
    s.kind = AdtAutoStart::Step::Kind::Type;
    s.keys = std::move(keys);
    s.say = std::move(say);
    return s;
}

AdtAutoStart::Step settle(double seconds, std::string say)
{
    AdtAutoStart::Step s;
    s.kind = AdtAutoStart::Step::Kind::Settle;
    s.seconds = seconds;
    s.say = std::move(say);
    return s;
}

} // namespace

std::vector<AdtAutoStart::Step> AdtAutoStart::serial(int slot, int code, bool iic)
{
    // [B] ADTPro bootstrap.apt:69-81 @ v_2_1_0 = 31227fe4 (D. Schmidt):
    // IN#2, <ctrl-A>14B; "The Super Serial card will require you to hit the
    // Return key, but the IIgs or IIc will not". [B] Apple IIc Technical
    // Reference Manual ch. 8 (archive.org OCR): port 2's commands are
    // preceded by Control-A, no Return after them. Ctrl-A is the key, $01.
    const std::string in = "IN#" + std::to_string(slot);
    std::vector<Step> steps;
    steps.push_back(typeKeys(in + "\r" + "\x01" + std::to_string(code) + "B" + (iic ? "" : "\r"),
                             "Typing " + in + ", Ctrl-A " + std::to_string(code) + "B on the Apple II"));
    steps.push_back(settle(1.0, "Waiting for the Apple II to take the keys"));
    Step loader;
    loader.kind = Step::Kind::Loader;
    loader.say = "Sending the start-up program";
    steps.push_back(loader);
    return steps;
}

std::vector<AdtAutoStart::Step> AdtAutoStart::cassette(const AdtAudioBootFile& prodos,
                                                       const AdtAudioBootFile& client, AdtAudioBoot clientWhich)
{
    // [B] ADTPro bootstrapaudio.apt:129-215 @ 3580637b, "Starting from bare
    // metal" (2003G also messagesOrig.properties:147 @ v_2_1_0; the 2.1.0
    // page says 2000G, stale — AdtAudioBootstrap.h): CALL -151; the read
    // line and the file; 2003G; the client's
    // read line and file; its G. The file is queued first: it waits for the
    // Monitor's read (AdtCassetteLine::sendFile).
    std::vector<Step> steps;
    steps.push_back(typeKeys("CALL -151\r", "Typing CALL -151 (the Monitor)"));
    steps.push_back(settle(0.5, "Waiting for the Monitor's prompt"));
    const auto file = [&](const AdtAudioBootFile& f, AdtAudioBoot which) {
        Step play;
        play.kind = Step::Kind::Play;
        play.boot = which;
        play.say = "Playing " + f.title;
        steps.push_back(play);
        steps.push_back(typeKeys(f.readCommand() + "\r", "Playing " + f.title + " (" + f.readCommand() + ")"));
        Step played;
        played.kind = Step::Kind::Played;
        played.say = "The Apple II is reading " + f.title;
        steps.push_back(played);
        steps.push_back(settle(1.0, "The Apple II is reading " + f.title));
    };
    file(prodos, AdtAudioBoot::ProDOS);
    steps.push_back(typeKeys(prodos.runCommand() + "\r", "Starting ProDOS (" + prodos.runCommand() + ")"));
    steps.push_back(settle(8.0, "ProDOS is starting"));
    file(client, clientWhich);
    steps.push_back(typeKeys(client.runCommand() + "\r", "Starting ADTPro (" + client.runCommand() + ")"));
    steps.push_back(settle(1.0, "ADTPro is starting"));
    return steps;
}

void AdtAutoStart::begin(std::vector<Step> steps, double now)
{
    steps_ = std::move(steps);
    next_ = 0;
    stepStart_ = now;
    settledAt_ = -1.0;
    state_ = steps_.empty() ? std::string() : steps_.front().say;
    error_.clear();
    finished_ = false;
}

void AdtAutoStart::cancel()
{
    next_ = steps_.size();
    state_.clear();
    finished_ = false;
}

bool AdtAutoStart::advance(Driver& driver)
{
    while (running()) {
        const Step& s = steps_[next_];
        const double now = driver.now();
        state_ = s.say;
        if (now - stepStart_ > kStepLimitSeconds) {
            error_ = "Stopped: \"" + s.say + "\" did not finish. Look at the Apple II's screen, then try again.";
            cancel();
            return false;
        }
        bool done = false;
        switch (s.kind) {
        case Step::Kind::Type:
            if (!driver.type(s.keys)) {
                error_ = "The keys could not be typed on the Apple II.";
                cancel();
                return false;
            }
            done = true;
            break;
        case Step::Kind::Settle:
            if (driver.keysPending() > 0) { settledAt_ = -1.0; break; }
            if (settledAt_ < 0.0) settledAt_ = now;
            done = now - settledAt_ >= s.seconds;
            break;
        case Step::Kind::Loader: {
            std::string why;
            if (!driver.startLoader(why)) {
                error_ = why.empty() ? std::string("The start-up program could not be sent.") : why;
                cancel();
                return false;
            }
            done = true;
            break;
        }
        case Step::Kind::Play: {
            std::string why;
            if (!driver.play(s.boot, why)) {
                error_ = why.empty() ? std::string("The file could not be played.") : why;
                cancel();
                return false;
            }
            done = true;
            break;
        }
        case Step::Kind::Played:
            done = !driver.playing();
            break;
        }
        if (!done) return true;
        ++next_;
        stepStart_ = now;
        settledAt_ = -1.0;
        if (next_ == steps_.size()) finished_ = true;   // the last one done, not cancelled
    }
    state_.clear();
    return false;
}

} // namespace pom2
