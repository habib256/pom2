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

// pom2_burst_predict — what POM2's monitor models predict a tester answers on
// the //e calibration disk's quick test (BurstPredict.h), and which values of
// their fitted constants would agree with a tester's answers.
//
//   pom2_burst_predict [--monitor jvc|philips|ntsc] [--tune NAME=VALUE]...
//                      [--fit] [--seed N] < screens
//   pom2_burst_predict --self-check
//
// stdin: one screen per line, `key=value` tokens — id, n, kept, g, t, e,
// entry_before, k, bottom, fringe (tools/calibration/patterns.py QUICK's
// keys) and, optionally, human (the tester's answer). `#` starts a comment.
// It reads no file and writes none: decode_burst.py drives it.
//
// Output, one line per screen: id, the model's answer, the human answer (or
// -), and agree / DISAGREE / - (not compared). Exit 0 no disagreement, 1
// disagreements, 2 bad input. --fit: a deterministic search (seeded) over the
// monitor's constants for a set that meets every human answer AND the facts
// tests/colour_burst_test.cpp pins (BurstPredict.h pinnedFactsHold); prints
// `change NAME old -> new` lines, or `no set ...` with `conflict ID: ...`
// lines. Exit 0 found, 1 not found.

#include "BurstPredict.h"
#include "Utf8Args.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace pom2;
using namespace pom2::calib;

namespace {

struct Screen {
    std::string id;
    BandScreen  s;
    int         human = -1;   ///< -1: none given
};

bool parseInt(const std::string& v, int& out)
{
    if (v.empty()) return false;
    char* end = nullptr;
    const long x = std::strtol(v.c_str(), &end, 10);
    if (*end != '\0' || x < -100000 || x > 100000) return false;
    out = static_cast<int>(x);
    return true;
}

bool parseBool(const std::string& v, bool& out)
{
    if (v == "1" || v == "true" || v == "True") { out = true; return true; }
    if (v == "0" || v == "false" || v == "False") { out = false; return true; }
    return false;
}

bool parseScreens(std::FILE* in, std::vector<Screen>& screens)
{
    char buf[1024];
    int lineNo = 0;
    while (std::fgets(buf, sizeof buf, in)) {
        ++lineNo;
        std::string line(buf);
        const auto hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        Screen sc;
        bool any = false;
        std::size_t p = 0;
        while (p < line.size()) {
            while (p < line.size() && std::strchr(" \t\r\n", line[p])) ++p;
            if (p >= line.size()) break;
            std::size_t q = p;
            while (q < line.size() && !std::strchr(" \t\r\n", line[q])) ++q;
            const std::string tok = line.substr(p, q - p);
            p = q;
            const auto eq = tok.find('=');
            if (eq == std::string::npos) {
                std::fprintf(stderr, "line %d: '%s' is not key=value\n", lineNo, tok.c_str());
                return false;
            }
            const std::string k = tok.substr(0, eq), v = tok.substr(eq + 1);
            bool ok = true;
            any = true;
            if (k == "id") sc.id = v;
            else if (k == "n") ok = parseInt(v, sc.s.n);
            else if (k == "kept") ok = parseBool(v, sc.s.kept);
            else if (k == "g") ok = parseInt(v, sc.s.g);
            else if (k == "t") ok = parseInt(v, sc.s.t);
            else if (k == "e") ok = parseInt(v, sc.s.e);
            else if (k == "entry_before") ok = parseBool(v, sc.s.entryBefore);
            else if (k == "k") ok = parseInt(v, sc.s.k);
            else if (k == "bottom") ok = parseInt(v, sc.s.bottom);
            else if (k == "fringe") ok = parseBool(v, sc.s.fringe);
            else if (k == "human") ok = v == "-" || parseInt(v, sc.human);
            else {
                std::fprintf(stderr, "line %d: unknown key '%s'\n", lineNo, k.c_str());
                return false;
            }
            if (!ok) {
                std::fprintf(stderr, "line %d: bad value '%s' for %s\n", lineNo, v.c_str(), k.c_str());
                return false;
            }
        }
        if (!any) continue;
        if (sc.id.empty()) sc.id = "S" + std::to_string(screens.size() + 1);
        if (!validScreen(sc.s)) {
            std::fprintf(stderr, "line %d: screen %s is not one the disk can make\n", lineNo, sc.id.c_str());
            return false;
        }
        const bool badHuman = sc.human >= 0 && (sc.s.fringe ? sc.human > kFringeSkipped
                                                             : whereOf(sc.human) == Where::Invalid);
        if (badHuman || sc.human < -1) {
            std::fprintf(stderr, "line %d: answer %d out of range for %s\n", lineNo, sc.human, sc.id.c_str());
            return false;
        }
        screens.push_back(sc);
    }
    return true;
}

bool comparable(const Screen& sc)
{
    if (sc.human < 0) return false;
    if (sc.s.fringe) return sc.human != kFringeNotSure && sc.human != kFringeSkipped;
    return sc.human != kAnsNotSure && sc.human != kAnsSkipped;
}

// ── The fit ───────────────────────────────────────────────────────────────

struct Rng {   // a fixed LCG: the same seed gives the same search everywhere
    std::uint64_t s;
    explicit Rng(std::uint64_t seed) : s(seed * 6364136223846793005ull + 1442695040888963407ull) {}
    double uniform()
    {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<double>(s >> 11) / 9007199254740992.0;
    }
    int below(int n) { return static_cast<int>(uniform() * n) % n; }
};

struct Fitter {
    Model model;
    std::vector<const Screen*> answers;   // the comparable ones
    std::vector<int> params;              // indices of the model's constants
    Tuning defaults{};

    int disagreements(const Tuning& t, std::vector<const Screen*>* which = nullptr) const
    {
        int d = 0;
        for (const Screen* sc : answers) {
            int inv = 0;
            const int m = predictAnswer(sc->s, model, &t, &inv);
            if (!answersAgree(sc->s, sc->human, m, inv)) {
                ++d;
                if (which) which->push_back(sc);
            }
        }
        return d;
    }
    /// What the search minimises: the disagreements first, then — among
    /// agreeing colour-back answers — the lines between the tester's and the
    /// model's (so a fit centres on the answers, not on the tolerance's edge).
    int cost(const Tuning& t) const
    {
        int d = 0, r = 0;
        for (const Screen* sc : answers) {
            int inv = 0;
            const int m = predictAnswer(sc->s, model, &t, &inv);
            if (!answersAgree(sc->s, sc->human, m, inv)) ++d;
            else if (!sc->s.fringe && markerOf(sc->human) >= 0 && markerOf(m) >= 0)
                r += std::abs(markerOf(sc->human) - markerOf(m));
        }
        return d * 10000 + r;
    }
    bool pinned(const Tuning& t) const { return tuningConsistent(t) && pinnedFactsHold(t, model); }

    // A constant's position in its box: log where the box is positive.
    double norm(int p, double v) const
    {
        const TuningParam& tp = tuningParam(p);
        return tp.lo > 0.0 ? std::log(v) : v / (tp.hi - tp.lo);
    }
    double denorm(int p, double x) const
    {
        const TuningParam& tp = tuningParam(p);
        return tp.lo > 0.0 ? std::exp(x) : x * (tp.hi - tp.lo);
    }
    double distance(const Tuning& t) const
    {
        double s = 0.0;
        for (int p : params)
            s += std::fabs(norm(p, getTuningParam(t, p)) - norm(p, getTuningParam(defaults, p)));
        return s;
    }
    static bool same(double a, double b) { return std::fabs(a - b) <= 1e-7 * std::max(1.0, std::fabs(b)); }
    int changes(const Tuning& t) const
    {
        int c = 0;
        for (int p : params) c += !same(getTuningParam(t, p), getTuningParam(defaults, p));
        return c;
    }
    double gridValue(int p, int i, int n) const { return gridValueAt(p, static_cast<double>(i) / (n - 1)); }
    double gridValueAt(int p, double f) const
    {
        const TuningParam& tp = tuningParam(p);
        return tp.lo > 0.0 ? tp.lo * std::pow(tp.hi / tp.lo, f) : tp.lo + f * (tp.hi - tp.lo);
    }

    // Better: a lower cost, then fewer constants moved, then closer.
    bool better(int d, const Tuning& t, int bestD, const Tuning& best) const
    {
        if (d != bestD) return d < bestD;
        const int c = changes(t), bc = changes(best);
        if (c != bc) return c < bc;
        return distance(t) < distance(best) - 1e-9;
    }

    /// The search. Returns the disagreements left; `best` holds the set.
    int search(const Tuning& start, Tuning& best, std::uint64_t seed, int randomBudget) const
    {
        best = start;
        int bestC = pinned(start) ? cost(start) : 1 << 30;
        if (bestC >= (1 << 30)) {   // a planted start that breaks a fact: from the defaults
            best = defaults;
            bestC = cost(best);
        }
        // 1. Coordinate scans: one constant at a time over its box.
        constexpr int kGrid = 48;
        for (int round = 0; round < 6 && bestC > 0; ++round) {
            Tuning roundBest = best;
            int roundC = bestC;
            for (int p : params) {
                const TuningParam& tp = tuningParam(p);
                const int n = tp.integer ? std::min(kGrid, static_cast<int>(tp.hi - tp.lo) + 1) : kGrid;
                for (int i = 0; i < n; ++i) {
                    Tuning c = best;
                    setTuningParam(c, p, gridValue(p, i, n));
                    const int d = cost(c);
                    if (better(d, c, roundC, roundBest) && d < bestC && pinned(c)) {
                        roundBest = c;
                        roundC = d;
                    }
                }
            }
            if (roundC >= bestC) break;
            best = roundBest;
            bestC = roundC;
        }
        // 2. Random moves of one to three constants, from the best or from the
        //    defaults (alternately), seeded.
        Rng rng(seed);
        for (int it = 0; it < randomBudget && bestC > 0; ++it) {
            Tuning c = (it & 1) ? best : defaults;
            const int moves = 1 + rng.below(std::min(3, static_cast<int>(params.size())));
            for (int m = 0; m < moves; ++m) {
                const int p = params[static_cast<std::size_t>(rng.below(static_cast<int>(params.size())))];
                setTuningParam(c, p, gridValueAt(p, rng.uniform()));
            }
            const int d = cost(c);
            if (d < bestC && pinned(c)) {
                best = c;
                bestC = d;
            }
        }
        // 3. The smallest change that keeps the result: put back what is not
        //    needed, then bring each moved constant as close to its fitted
        //    value as the answers allow (bisection), then round it.
        for (int p : params) {
            if (same(getTuningParam(best, p), getTuningParam(defaults, p))) continue;
            Tuning c = best;
            setTuningParam(c, p, getTuningParam(defaults, p));
            if (cost(c) <= bestC && pinned(c)) best = c;
        }
        for (int p : params) {
            const double v0 = getTuningParam(defaults, p), v1 = getTuningParam(best, p);
            if (same(v1, v0)) continue;
            double lo = 0.0, hi = 1.0;   // fraction of the way from v0 to v1 (in norm space)
            const double a = norm(p, v0), b = norm(p, v1);
            for (int step = 0; step < 16; ++step) {
                const double mid = 0.5 * (lo + hi);
                Tuning c = best;
                setTuningParam(c, p, denorm(p, a + mid * (b - a)));
                if (cost(c) <= bestC && pinned(c)) hi = mid;
                else lo = mid;
            }
            Tuning c = best;
            setTuningParam(c, p, denorm(p, a + hi * (b - a)));
            if (cost(c) <= bestC && pinned(c)) best = c;
            // Three significant digits, when they keep it.
            const double v = getTuningParam(best, p);
            if (!tuningParam(p).integer && v != 0.0) {
                const double mag = std::pow(10.0, std::floor(std::log10(std::fabs(v))) - 2.0);
                Tuning r = best;
                setTuningParam(r, p, std::round(v / mag) * mag);
                if (cost(r) <= bestC && pinned(r)) best = r;
            }
        }
        return disagreements(best);
    }
};

void printValue(double v, bool integer)
{
    if (integer) std::printf("%d", static_cast<int>(std::lround(v)));
    else         std::printf("%.6g", v);
}

int runFit(Model model, const std::vector<Screen>& screens, const Tuning& start, std::uint64_t seed)
{
    Fitter f;
    f.model = model;
    for (const Screen& sc : screens)
        if (comparable(sc)) f.answers.push_back(&sc);
    for (int i = 0; i < tuningParamCount(); ++i)
        if (tuningParam(i).model == model) f.params.push_back(i);
    if (f.params.empty()) {
        std::printf("fit: no tunable constant for this model (the NTSC killer's are not in the seam)\n");
        return 1;
    }
    std::vector<const Screen*> wrong;
    const int d0 = f.disagreements(f.defaults, &wrong);
    std::printf("fit: %zu answers compared; the fitted constants disagree on %d", f.answers.size(), d0);
    for (const Screen* sc : wrong) std::printf(" %s", sc->id.c_str());
    std::printf("\n");
    if (d0 == 0) {
        std::printf("fit: the constants as they are agree with every answer\n");
        return 0;
    }
    Tuning best;
    const int d = f.search(start, best, seed, 4000);
    if (d == 0) {
        std::printf("fit: a consistent set (every answer met, the pinned facts hold):\n");
        for (int p : f.params) {
            const double v0 = getTuningParam(f.defaults, p), v = getTuningParam(best, p);
            if (Fitter::same(v, v0)) continue;
            std::printf("change %s ", tuningParam(p).name);
            printValue(v0, tuningParam(p).integer);
            std::printf(" -> ");
            printValue(v, tuningParam(p).integer);
            std::printf("\n");
        }
        return 0;
    }
    std::printf("fit: no set of these constants satisfies all answers: a mechanism is missing\n");
    std::vector<const Screen*> left;
    f.disagreements(best, &left);
    std::printf("fit: the closest set found still disagrees on %d:\n", d);
    for (int p : f.params) {
        const double v0 = getTuningParam(f.defaults, p), v = getTuningParam(best, p);
        if (Fitter::same(v, v0)) continue;
        std::printf("closest %s ", tuningParam(p).name);
        printValue(v0, tuningParam(p).integer);
        std::printf(" -> ");
        printValue(v, tuningParam(p).integer);
        std::printf("\n");
    }
    // Which answers conflict: each one still wrong, fitted alone.
    for (const Screen* sc : left) {
        Fitter alone = f;
        alone.answers = {sc};
        Tuning t;
        const bool met = alone.search(f.defaults, t, seed, 800) == 0;
        if (met) std::printf("conflict %s: met alone, not together with the other answers\n", sc->id.c_str());
        else     std::printf("conflict %s: not met by any set found even alone (with the pinned facts)\n",
                             sc->id.c_str());
    }
    return 1;
}

int selfCheck()
{
    int bad = 0;
    const Tuning defaults{};
    for (Model m : {Model::Jvc, Model::Philips}) {
        const char* why = nullptr;
        if (!pinnedFactsHold(defaults, m, &why)) {
            std::printf("self-check: the pinned facts fail at the fitted constants: %s\n", why ? why : "?");
            ++bad;
        }
    }
    // A default tuning predicts what nullptr does, on a spread of screens.
    for (int n = 0; n <= 60; n += 3)
        for (int g : {-2, 2, 6, 10, 12})
            for (int t : {15, 16, 19}) {
                if (t < g + 4) continue;
                for (int flags = 0; flags < 8; ++flags) {
                    BandScreen s;
                    s.n = n; s.g = g; s.t = t; s.e = 2;
                    s.kept = flags & 1; s.entryBefore = flags & 2; s.fringe = flags & 4;
                    s.bottom = (n % 2) ? 96 : 192;
                    for (Model m : {Model::Jvc, Model::Philips, Model::Ntsc})
                        if (predictAnswer(s, m, nullptr) != predictAnswer(s, m, &defaults)) {
                            std::printf("self-check: a default tuning differs from none (n %d g %d t %d)\n", n, g, t);
                            ++bad;
                        }
                }
            }
    // The agreement rules on packed answers (BurstPredict.h answersAgree).
    {
        const BandScreen c;   // a colour screen
        const struct { int human, model, inv; bool agree; } cases[] = {
            {10 * 4 + kWhatGrey, 12 * 4 + kWhatGrey, 0, true},     // markers 2 lines apart
            {10 * 4 + kWhatGrey, 15 * 4 + kWhatGrey, 0, false},    // 5 lines apart
            {kAnsAllColour, 3 * 4 + kWhatGrey, 0, true},           // a marker near the top
            {kAnsAllColour, 5 * 4 + kWhatGrey, 0, false},
            {kAnsBelow + kWhatGrey, kAnsWhole + kWhatGrey, 0, false},   // WHERE differs
            {10 * 4 + kWhatHues, 10 * 4 + kWhatGrey, 0, false},    // WHAT differs
            {10 * 4 + kWhatNotSure, 10 * 4 + kWhatBoth, 3, true},  // WHAT not sure
            {10 * 4 + kWhatGrey, 10 * 4 + kWhatBoth, 1, true},     // one inverted line missed
            {10 * 4 + kWhatGrey, 10 * 4 + kWhatBoth, 2, false},
            {10 * 4 + kWhatGrey, 10 * 4 + kWhatBoth, -1, false},   // not known: strict
            {kAnsNotSure, kAnsAllColour, 0, true},
            {kAnsSkipped, kAnsBelow, 0, true},
        };
        for (const auto& k : cases)
            if (answersAgree(c, k.human, k.model, k.inv) != k.agree) {
                std::printf("self-check: answersAgree(%d, %d, %d) is not %s\n", k.human, k.model,
                            k.inv, k.agree ? "true" : "false");
                ++bad;
            }
    }
    // The seam reaches every constant: each one, moved to an edge of its
    // box, changes the answer to some pinned fact.
    for (int i = 0; i < tuningParamCount(); ++i) {
        bool moved = false;
        for (double edge : {tuningParam(i).lo, tuningParam(i).hi}) {
            Tuning t{};
            setTuningParam(t, i, edge);
            if (!tuningConsistent(t)) continue;
            moved = moved || !pinnedFactsHold(t, tuningParam(i).model);
        }
        if (!moved) {
            std::printf("self-check: %s moved to either edge of its box breaks no pinned fact\n",
                        tuningParam(i).name);
            ++bad;
        }
    }
    std::printf(bad ? "self-check: FAILED\n" : "self-check: ok\n");
    return bad ? 1 : 0;
}

void usage()
{
    std::fprintf(stderr,
        "usage: pom2_burst_predict [--monitor jvc|philips|ntsc] [--tune NAME=VALUE]...\n"
        "                          [--fit] [--seed N] < screens\n"
        "       pom2_burst_predict --self-check | --list-constants\n"
        "stdin: one screen a line, key=value: id n kept g t e entry_before k bottom fringe [human]\n");
}

} // namespace

int main(int argc, char** argv)
{
    pom2::Utf8Args utf8Args(argc, argv);   // UTF-8 on Windows too (Utf8Args.h)
    Model model = Model::Jvc;
    Tuning tuning{};
    bool fit = false;
    std::uint64_t seed = 1;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : nullptr; };
        if (a == "--monitor") {
            const char* v = next();
            const std::string m = v ? v : "";
            if (m == "jvc") model = Model::Jvc;
            else if (m == "philips") model = Model::Philips;
            else if (m == "ntsc") model = Model::Ntsc;
            else { usage(); return 2; }
        } else if (a == "--tune") {
            const char* v = next();
            const std::string kv = v ? v : "";
            const auto eq = kv.find('=');
            const int p = eq == std::string::npos ? -1 : findTuningParam(kv.substr(0, eq).c_str());
            char* end = nullptr;
            const double x = p < 0 ? 0.0 : std::strtod(kv.c_str() + eq + 1, &end);
            if (p < 0 || !end || *end != '\0' || end == kv.c_str() + eq + 1) {
                std::fprintf(stderr, "--tune: '%s' is not NAME=VALUE with a known constant\n", kv.c_str());
                return 2;
            }
            setTuningParam(tuning, p, x);
        } else if (a == "--fit") {
            fit = true;
        } else if (a == "--seed") {
            const char* v = next();
            if (!v) { usage(); return 2; }
            seed = std::strtoull(v, nullptr, 10);
        } else if (a == "--self-check") {
            return selfCheck();
        } else if (a == "--list-constants") {
            const Tuning d{};
            for (int p = 0; p < tuningParamCount(); ++p) {
                const TuningParam& tp = tuningParam(p);
                std::printf("%s\t%s\t", tp.name, tp.model == Model::Jvc ? "jvc" : "philips");
                printValue(getTuningParam(d, p), tp.integer);
                std::printf("\t[%g, %g]\n", tp.lo, tp.hi);
            }
            return 0;
        } else if (a == "-h" || a == "--help") {
            usage();
            return 0;
        } else {
            usage();
            return 2;
        }
    }
    std::vector<Screen> screens;
    if (!parseScreens(stdin, screens)) return 2;
    if (fit) return runFit(model, screens, tuning, seed);

    const Tuning defaults{};
    for (int p = 0; p < tuningParamCount(); ++p) {
        if (Fitter::same(getTuningParam(tuning, p), getTuningParam(defaults, p))) continue;
        std::printf("# tune %s = ", tuningParam(p).name);
        printValue(getTuningParam(tuning, p), tuningParam(p).integer);
        std::printf("\n");
    }
    if (model != Model::Ntsc) {
        const char* why = nullptr;
        if (!tuningConsistent(tuning)) std::printf("# pinned facts: the tuning is inconsistent (kOff above kOn?)\n");
        else if (pinnedFactsHold(tuning, model, &why)) std::printf("# pinned facts: hold\n");
        else std::printf("# pinned facts: FAIL: %s\n", why ? why : "?");
    }
    int disagree = 0;
    for (const Screen& sc : screens) {
        int inv = 0;
        const int m = predictAnswer(sc.s, model, &tuning, &inv);
        const char* verdict = "-";
        if (comparable(sc)) {
            const bool ok = answersAgree(sc.s, sc.human, m, inv);
            verdict = ok ? "agree" : "DISAGREE";
            disagree += !ok;
        }
        if (sc.human >= 0) std::printf("%s\t%d\t%d\t%s\n", sc.id.c_str(), m, sc.human, verdict);
        else               std::printf("%s\t%d\t-\t%s\n", sc.id.c_str(), m, verdict);
    }
    return disagree ? 1 : 0;
}
