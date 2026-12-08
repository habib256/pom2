// POM2 — GPL-3.0-or-later
#include "sfxbeep/SfxAsmExport.h"
#include "sfxbeep/SfxBank.h"

#include <cassert>
#include <cstdio>

int main()
{
    using namespace sfxbeep;
    const std::string header = "sfx_ping:\n";
    const std::string end = ".byte 0,0\n";
    const std::string next = "sfx_next:\n.byte $FF,1\n" + end;
    const std::vector<Step> expected{{4,2}};
    int failures = 0;
    auto check = [&](const char* description, const std::string& table, bool valid) {
        const auto cues = parseSfxAsm(table + next);
        const bool recovered = !cues.empty() && cues.back().name == "next" &&
                               cues.back().steps == std::vector<Step>{{255,1}};
        if (!recovered || cues.size() != (valid ? 2u : 1u) ||
            (valid && (cues.front().name != "ping" || cues.front().steps != expected))) {
            std::fprintf(stderr, "FAIL: %s\n", description);
            ++failures;
        }
    };
    check("data beside its label", "sfx_ping: .byte 4,2\n" + end, true);
    check("uppercase directive", header + ".BYTE 4,2\n" + end, true);
    check("step and terminator on one line", header + ".byte 4,2,0,0\n", true);
    check("step split across directives", header + ".byte 4\n.byte 2\n" + end, true);
    check("unrelated data label", "palette:\n.byte 4,2\n" + end, false);
    check("missing terminator before next cue", header + ".byte 4,2\n", false);
    check("out-of-range byte inside cue", header + ".byte 4,2\n.byte 256,1\n" + end, false);
    check("directive prefix collision", header + ".byte4,2\n" + end, false);
    check("space inside hex literal", header + ".byte $ 4,2\n" + end, false);
    check("UTF-8 BOM on first label", "\xEF\xBB\xBF" + header + ".byte 4,2\n" + end, true);
    if (failures) return 1;

    const auto bank = parseSfxAsm(kSfxBank50);
    assert(bank.size() == 50);
    for (const auto& cue : bank) {
        assert(!cue.steps.empty());
        SfxModel model;
        model.setName(cue.name);
        for (auto step : cue.steps) model.addStep(step);
        const auto restored = parseSfxAsm(formatSfxAsm(model));
        assert(restored.size() == 1 && restored.front().name == cue.name &&
               restored.front().steps == cue.steps);
    }
}
