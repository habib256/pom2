// POM2 — GPL-3.0-or-later
// The ECHO+'s speech low-pass: the op-amp stage between the TMS5220 and the
// two output mixers.
// [A] markadev schematic (EchoPlusTMS5220Card.h), page image: Sallen-Key, unity
// gain, R4 100k, R3 68k, C8 500 pF to the output, C9 500 pF to ground. So
// f0 = 1 / (2 pi sqrt(R3 R4 C8 C9)) = 3.86 kHz and
// Q = sqrt(R3 R4 C8 C9) / (C9 (R3 + R4)) = 0.49. C7 / R5 (10 uF, 10k) only
// block DC and are not modelled.
#pragma once
#include <algorithm>
#include <cmath>
namespace pom2 {
class EchoPlusSpeechFilter {
public:
    static constexpr double kCornerHz = 3860.0, kQ = 0.4909;
    /// `hz`: output samples per second of EMULATED time.
    void setRate(double hz) {
        if (hz == rate_ || !(hz > 0)) return;
        rate_ = hz;
        const double g = std::tan(3.14159265358979 * std::min(0.49, kCornerHz / hz));
        a1_ = 1 / (1 + g * (g + 1 / kQ)); a2_ = g * a1_; a3_ = g * a2_;
    }
    /// Trapezoidal state-variable form: stable while the rate moves.
    double process(double x) {
        const double v3 = x - s2_;
        const double v1 = a1_ * s1_ + a2_ * v3;
        const double v2 = s2_ + a2_ * s1_ + a3_ * v3;
        s1_ = flush(2 * v1 - s1_); s2_ = flush(2 * v2 - s2_);
        return v2;
    }
    void reset() { s1_ = s2_ = 0; }
    struct History { double s1 = 0, s2 = 0; };
    History history() const { return {s1_, s2_}; }
    void setHistory(const History& h) { s1_ = h.s1; s2_ = h.s2; }
private:
    /// A finished phrase decays to a true 0, not into the subnormals.
    static double flush(double v) { return std::fabs(v) < 1e-12 ? 0.0 : v; }
    double rate_ = 0, a1_ = 1, a2_ = 0, a3_ = 0, s1_ = 0, s2_ = 0;
};
}
