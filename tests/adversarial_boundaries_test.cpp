// SPDX-License-Identifier: GPL-3.0-or-later
#include "AtomicFileReplace.h"
#include "BeamPosition.h"
#include "DebugExpression.h"
#include "HostPacing.h"
#include "InputRecording.h"
#include "Settings.h"

#include <clocale>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>

namespace {
using namespace pom2;
namespace fs = std::filesystem;
int cases = 0, failures = 0;
void check(bool ok, const char* name)
{
    ++cases;
    if (!ok) ++failures;
    std::printf("%03d %s %s\n", cases, ok ? "PASS" : "FAIL", name);
}

void recordings()
{
    using K = InputEvent::Kind;
    InputRecordingFile file, back;
    file.session = {1, 2};
    file.entries.resize(1);
    auto& e = file.entries.front().event;
    std::vector<uint8_t> bytes;
    std::string error;
    auto accepts = [&](K kind, int a, int b, int c = 0) {
        e = {};
        e.kind = kind;
        e.a = a;
        e.b = b;
        e.c = c;
        return encodeInputRecording(file, bytes) && decodeInputRecording(bytes, back, error);
    };
    check(!accepts(K::Key, -1, 0), "negative key byte");
    check(!accepts(K::Key, 256, 1), "key byte overflow");
    check(!accepts(K::Key, 65, 2), "unknown key source");
    check(accepts(K::Key, 255, 1), "injected high byte");
    check(!accepts(K::KeyHeld, -1, 1), "negative held token");
    check(!accepts(K::KeyHeld, 65536, 0), "held token overflow");
    check(!accepts(K::KeyHeld, 2, -1), "invalid held state");
    check(accepts(K::KeyHeld, 65535, 1), "maximum held token");
    check(!accepts(K::PasteStream, 0, 2), "unknown stream source");
    check(accepts(K::PasteStream, 0, 1), "serial stream source");
    check(!accepts(K::Paddle, -1, 10), "negative paddle index");
    check(!accepts(K::Paddle, 4, 10), "fifth paddle");
    check(!accepts(K::Paddle, 0, -1), "negative paddle level");
    check(!accepts(K::Paddle, 0, 256), "paddle level overflow");
    check(accepts(K::Paddle, 3, 255), "fourth paddle maximum");
    check(!accepts(K::PaddleButton, -1, 0), "negative paddle button");
    check(!accepts(K::PaddleButton, 3, 0), "fourth paddle button");
    check(!accepts(K::PaddleButton, 1, 2), "invalid paddle button state");
    check(accepts(K::PaddleButton, 2, 1), "third paddle button");
    check(!accepts(K::OpenApple, 0, 2), "invalid open Apple state");
    check(!accepts(K::SolidApple, 0, -1), "invalid solid Apple state");
    check(!accepts(K::Shift, 0, 256), "invalid shift state");
    check(!accepts(K::Control, 0, -2), "invalid control state");
    check(!accepts(K::Joyport, -1, 0), "negative joyport jack");
    check(!accepts(K::Joyport, 2, 0), "third joyport jack");
    check(!accepts(K::Joyport, 1, 256), "joyport byte overflow");
    check(accepts(K::Joyport, 1, 31), "second jack all contacts");
    check(!accepts(K::Mouse, -1, 0), "negative mouse X");
    check(!accepts(K::Mouse, 256, 0), "mouse X overflow");
    check(!accepts(K::Mouse, 0, -1), "negative mouse Y");
    check(!accepts(K::Mouse, 0, 256), "mouse Y overflow");
    check(!accepts(K::Mouse, 1, 1, 2), "invalid mouse button");
    check(accepts(K::Mouse, 255, 255, 1), "mouse counter boundary");
    bytes.push_back(1);
    check(!decodeInputRecording(bytes, back, error), "trailing recording data");
    bytes.pop_back();
    error = "old";
    check(decodeInputRecording(bytes, back, error) && error.empty(), "stale recording diagnostic");
    bytes.pop_back();
    check(!decodeInputRecording(bytes, back, error) && back.entries.empty() && back.session.empty(),
          "truncation exposes no partial session");
    e.kind = K::PasteRaw;
    e.text.assign(1u << 20, '\0');
    check(encodeInputRecording(file, bytes) && decodeInputRecording(bytes, back, error) &&
          back.entries.front().event.text == e.text, "maximum binary paste");
    e.text += 'x';
    check(!encodeInputRecording(file, bytes), "oversized text on write");
    e.text.clear();
    file.session.resize((32u << 20) + 1);
    check(!encodeInputRecording(file, bytes), "oversized session on write");
    file.session.clear();
    file.entries.front().cycle = UINT64_MAX;
    check(encodeInputRecording(file, bytes) && decodeInputRecording(bytes, back, error) &&
          back.entries.front().cycle == UINT64_MAX, "maximum cycle stamp");
}

struct Comma : std::numpunct<char> {
    char do_decimal_point() const override { return ','; }
};

void settings()
{
    Settings s;
    auto number = [&](std::string value) {
        s.setString("n", value);
        return s.getFloat("n", -9);
    };
    check(number("1.25e-2") == 0.0125f, "exponent");
    check(number("1.0x") == -9, "unit suffix");
    check(number("NaN") == -9, "non-finite preference");
    check(number(std::string("1\0z", 3)) == -9, "hidden suffix");
    check(number(" +0.25\t") == 0.25f, "padded positive preference");
    const auto old = std::locale::global(std::locale(std::locale::classic(), new Comma));
    s.setFloat("value", 1.25f);
    std::locale::global(old);
    check(s.getString("value", "") == "1.25", "locale independent write");
    const auto tiny = std::numeric_limits<float>::denorm_min();
    s.setFloat("tiny", tiny);
    check(s.getFloat("tiny", -9) == tiny, "subnormal round trip");
    check(number("1e-500") == -9, "underflow fallback");
    Settings held;
    held.holdUnresolvedPath("disk");
    const auto before = held.capture("disk");
    held.setString("disk", "new");
    held.restore("disk", before);
    check(!held.has("disk") && held.capture("disk").held, "restore absent held path");
    const auto path = tempSiblingPath(fs::temp_directory_path() / "pom2-list");
    std::error_code ec;
    bool failed = false;
    auto read = [&](std::string body) {
        std::ofstream(path, std::ios::binary) << body;
        return readPathListFile(path, &failed);
    };
    using Paths = std::vector<std::string>;
    check(read("/one\r/two\r") == Paths{"/one","/two"}, "CR list");
    check(read("\xef\xbb\xbf/one\n") == Paths{"/one"}, "UTF-8 BOM list");
    check(read(" a \r\n\n#b\n") == Paths{" a ","#b"}, "literal spaces and hash");
    check(read(std::string("/a\0b",4)).empty() && failed, "NUL in path list");
    check(writePathListFile(path, {"/keep"}, ec), "valid path list");
    check(!writePathListFile(path, {"/new","bad\nline"}, ec) && ec, "LF in path on write");
    check(readPathListFile(path) == Paths{"/keep"}, "failed write preserves old list");
    check(!writePathListFile(path, {"bad\rline"}, ec) && ec, "CR in path on write");
    check(!writePathListFile(path, {std::string("x\0y",3)}, ec) && ec, "NUL in path on write");
    check(writePathListFile(path, {"","/ok"}, ec) && !ec && readPathListFile(path) == Paths{"/ok"},
          "ignore empty path and clear error");
    fs::remove(path, ec);
    check(readPathListFile(path, &failed).empty() && !failed, "missing list is optional");
}

struct Probe {
    int getAccumulator() const { return 7; }
    int getXRegister() const { return 2; }
    int getYRegister() const { return 3; }
    int getStatusRegister() const { return 0x80; }
    int getStackPointer() const { return 0xff; }
    int getProgramCounter() const { return 0x800; }
    int peekCpuView(uint16_t address) const { return address == 0x802 ? 42 : 0; }
};

void expressions()
{
    DebuggerSymbols symbols;
    std::string error;
    check(symbols.load("0800 draw::loop\n0802 draw::inner::next\n0801 draw@skip\n0803 2nd\n", error),
          "import scoped symbols");
    const Probe cpu;
    auto eval = [&](std::string text) {
        auto expr = DebugExpression::compile(text, error, &symbols);
        if (!expr) return -1;
        return int(expr->evaluate(cpu, &cpu));
    };
    check(eval("PC==draw::loop") == 1, "scoped label");
    check(eval("[draw::inner::next]==42") == 1, "nested scoped peek");
    check(eval("draw@skip==PC+1") == 1, "cheap local");
    check(eval("2nd==PC+Y") == 1, "digit-leading label");
    check(eval("draw::missing") == -1, "unknown scoped label");
    check(eval("a==7 && x==2 && y==3") == 1, "lowercase registers");
    check(eval("P==$80 && SP==0xff") == 1, "flags and stack pointer");
    check(eval("[PC+X]==42") == 1, "computed peek");
    check(eval("$ffff+1==0") == 1, "16-bit overflow");
    check(eval("-1==$ffff") == 1, "16-bit negation");
    check(eval("1||0&&0") == 1, "logical precedence");
    check(eval("1+2-3") == 0, "left association");
    check(eval("~0==$ffff") == 1, "bit inversion");
    check(eval("0x10000") == -1, "wide literal");
    check(eval("[PC") == -1, "unclosed peek");
    check(eval(std::string(33, '!') + "1") == -1, "nesting limit");
    check(eval(std::string(513, ' ')) == -1, "source limit");
    check(eval(std::string("A\0==0",5)) == -1, "NUL in expression");
    auto bound = DebugExpression::compile("draw::loop==PC", error, &symbols);
    check(bound && DebugExpression::compile(bound->resolved(), error, nullptr), "reload resolved scoped condition");
}

void timing()
{
    const auto max = std::numeric_limits<double>::max();
    check(rescalePacingBudget(17030,17030,20280,18000) == 18000, "stock budget respects ceiling");
    check(rescalePacingBudget(0,17030,20280,18000) == 18000, "fallback respects ceiling");
    check(rescalePacingBudget(2000000,1,20280,2000000) == 2000000, "clamp before integer conversion");
    check(rescalePacingBudget(1000000,17030,20280,2000000) == 1000000, "MAX independent of standard");
    check(rescalePacingBudget(1,20280,17030,2000000) == 1, "one-cycle minimum");
    check(rescalePacingBudget(34060,17030,20280,2000000) == 40560, "double-speed PAL");
    check(hostPacing(max,0.5) == 1, "ratio overflow fallback");
    check(hostPacing(std::numeric_limits<double>::min(),max) == 1, "ratio underflow fallback");
    check(hostPacing(1,0) == 1, "unknown machine clock");
    check(hostPacing(1,2) == 0.5, "slow motion");
    check(!budgetIsUnpaced(16*17030,17030), "sound ceiling inclusive");
    check(budgetIsUnpaced(16*17030+1,17030), "above sound ceiling");
    check(pacedRenderRate(192000,1.0/20280) == 2147483648u, "render rate cap");
    check(pacedRenderRate(1,16) == 1, "render rate floor");
    check(pacedRenderRate(44101,2) == 22051, "half sample rounded up");
    const auto n = VideoStandard::NTSC;
    check(beamPositionAt(24,n).column == -1, "last HBL cycle");
    check(beamPositionAt(25,n).column == 0, "first display cycle");
    check(beamPositionAt(192*65-1,n).column == 39, "last visible byte");
    check(beamPositionAt(192*65+25,n).column == -1, "VBL overrides active column");
    check(beamPositionAt(UINT64_MAX,VideoStandard::PAL).frameCycle == UINT64_MAX % 20280,
          "PAL wrap at maximum counter");
}
} // namespace

int main()
{
    recordings();
    settings();
    expressions();
    timing();
    std::printf("%d cases, %d failures\n", cases, failures);
    return failures || cases != 100;
}
