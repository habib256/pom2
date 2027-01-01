// SPDX-License-Identifier: GPL-3.0-or-later
#include "AcmeReport.h"
#include "RebuiltDiskWatch.h"
#include "TestTempPath.h"
#include "UserLayouts.h"
#include "memoryviewer/MemoryViewerPolicy.h"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <map>

namespace {
using namespace pom2;
using namespace std::string_literals;
int cases = 0, failed = 0;

void check(bool ok, const std::string& name)
{
    std::printf("%03d %s %s\n", ++cases, ok ? "PASS" : "FAIL", name.c_str());
    if (!ok) ++failed;
}

using Watch = RebuiltDiskWatch;
using Drives = std::vector<MountedImageLocation>;
struct Build {
    std::map<std::string, MediaFileStamp> files;
    bool locked = false, own = false;
    Drives drives{{6, 0, "demo"}};
    Watch watch{[this](const auto& p) { return files[p]; },
                [this](const auto&, const auto&) { return own; },
                [this](const auto&) { return !locked; }};
    Build()
    {
        auto& f = files["demo"];
        f.known = true;
        f.size = 143360;
        f.mtime = 1;
        watch.poll(drives);
        f.mtime = 2;
    }
    bool quiet(int n)
    {
        while (n-- > 0) if (!watch.poll(drives).empty()) return false;
        return true;
    }
};

void disks()
{
    for (bool empty : {false, true})
        for (int before : {1, 2, 3, 4, 39, 40}) {
            Build b;
            for (int i = 0; i < before; ++i) b.watch.poll(b.drives, false);
            auto& f = b.files["demo"];
            const auto back = f;
            if (empty) f.size = 0;
            else f.known = false;
            const bool waiting = b.quiet(1);
            f = back;
            check(waiting && b.quiet(3) && b.watch.poll(b.drives).size() == 1 && b.quiet(5),
                  (empty ? "truncate" : "unlink") + " after poll "s + std::to_string(before));
        }
    for (int gap : {1, 7, 8, 9}) {
        Build b;
        b.locked = true;
        b.quiet(Watch::kLockedPolls - 1);
        b.files["demo"].known = false;
        b.quiet(gap);
        b.files["demo"].known = true;
        check(b.quiet(Watch::kLockedPolls - 1) && b.watch.poll(b.drives).size() == 1,
              "locked after gap " + std::to_string(gap));
    }
    Build a;
    a.own = true;
    a.watch.poll(a.drives);
    a.own = false;
    check(a.quiet(10), "own save stays acknowledged");
    a.files["demo"].size++;
    check(a.quiet(3) && a.watch.poll(a.drives).size() == 1, "same date, size changed");
    a.files["demo"].mtime--;
    check(a.watch.changed(a.drives).size() == 1 && a.watch.changed(a.drives).size() == 1,
          "manual restart sees older file until mounted");
    a.watch.reset();
    check(a.quiet(10), "reset forgets pending restart");
    Build b;
    b.drives.push_back({6, 1, "side2"});
    b.files["side2"] = b.files["demo"];
    b.quiet(3);
    b.files["side2"].mtime++;
    check(b.quiet(3) && b.watch.poll(b.drives).size() == 2, "staggered sides restart once");
    b.files["side2"] = {};
    b.files["demo"].mtime++;
    check(b.quiet(Watch::kMissingPolls) && b.watch.poll(b.drives).size() == 1, "absent side timeout");
    b.drives[0] = {6, 0, "guest", "demo"};
    b.files["guest"] = b.files["demo"];
    check(b.quiet(8), "guest copy ignored");
    b.files["demo"].mtime++;
    const auto changed = b.watch.changed(b.drives);
    check(changed.size() == 1 && changed.front().path == "guest", "original followed after diversion");
    b.drives.erase(b.drives.begin());
    check(b.quiet(8), "eject drops pending build");
}

void layoutsOnLaptop()
{
    namespace l = layouts;
    const auto dir = pom2test::tempDir() / "portable";
    l::Store store(dir);
    l::Snapshot good;
    good.name = "PAL";
    good.imguiIni = "[Window][Debugger]\nPos=1,2\n";
    std::string slug, err;
    for (const std::string& body : {"["s, "[Window]"s, "[Window][Memory viewer"s,
                                   "; [Window][comment]"s, "Pos=[0,0]"s, "\0[Window][a]"s,
                                   "[Window][a]\n\0[Window][b]"s, "junk[Window][a]"s}) {
        l::Snapshot copy = good;
        copy.imguiIni = body;
        l::Snapshot result = good;
        check(!l::parse(l::serialize(copy), result, err) && result.imguiIni == good.imguiIni,
              "reject damaged layout body of " + std::to_string(body.size()) + " bytes");
    }
    for (const auto* body : {"", "[", "[Docking][Data]\nDockNode ID=0x1 Pos=0,0 Size=10,10 Split=X\n"}) {
        store.setDirectory(dir / std::to_string(std::string(body).size()));
        l::Snapshot bad = good, back;
        bad.imguiIni = body;
        check(store.save(good, slug, err) && !store.save(bad, slug, err) &&
              store.load("pal", back, err) && back.imguiIni == good.imguiIni,
              "preserve named layout on bad save " + std::to_string(bad.imguiIni.size()));
        check(store.saveUndo(good, err) && !store.saveUndo(bad, err) &&
              store.loadUndo(back) && back.imguiIni == good.imguiIni,
              "preserve previous layout on bad save " + std::to_string(bad.imguiIni.size()));
    }
    store.setDirectory(dir);
    for (const auto* body : {"[", "; [Window][a]", "[Window][cut"}) {
        std::ofstream(dir / "cut.pom2layout") << "pom2_layout=1\n[imgui.ini]\n" << body;
        check(store.list().empty(), "hide broken menu entry "s + body);
    }
    for (const auto* body : {"[Window][A]", "[Window][A]\r\n", "[Window][A]\rPos=0,0",
                             "[Docking][Data]\n", "[Window][Memory viewer 8]\nPos=0,0"}) {
        good.imguiIni = body;
        l::Snapshot back;
        check(l::parse(l::serialize(good), back, err) && back.imguiIni == body,
              "keep arrangement of " + std::to_string(good.imguiIni.size()) + " bytes");
    }
    check(l::sameName("Écran", "ecran"), "accent folding");
    check(l::sanitizeName("PAL###test") == "PAL#test", "visible ImGui name");
    check(l::sanitizeName("Slow\xC2\x85PAL") == "Slow PAL", "Unicode control in layout label");
}

void viewers()
{
    namespace m = memview;
    using B = DebugBank;
    for (B bank : {B{B::Main, 1}, B{B::Any, 0, 1}, B{B::Aux, 127, 2}, B{B::Slot, 6, 1},
                   B{B::Rom, 0, 1}, B{B::Language, 1, 2}, B{B::AuxLanguage, 128, 1},
                   B{B::Mixed, 5, 0}, B{B::Mixed, 0, 3}}) {
        check(!m::validSource(bank), "reject lossy bank " + bank.text() + "/" +
              std::to_string(bank.index) + "/" + std::to_string(bank.segment));
    }
    for (const auto* name : {"main+altzp127", "aux127+mainzp", "main+lc2", "aux0+lc1+altzp",
                             "aux127lc2", "slot7", "rom0", "*"}) {
        m::ViewerArray viewers{};
        auto& v = viewers.back();
        v.addr = 0xFFFF;
        v.follow = m::Follow::ZpPointer;
        v.zp = 255;
        check(m::parseSource(name, v.source) && m::parse(m::serialize(viewers)) == viewers,
              "restore viewer 8 "s + name);
    }
    for (const auto* name : {"io", "flat", "lc0", "rom1"}) {
        B bank{B::Main};
        check(!m::parseSource(name, bank) && bank == B{B::Main}, "retain source after "s + name);
    }
    using F = std::numeric_limits<float>;
    for (float wheel : {F::infinity(), -F::infinity(), F::quiet_NaN(), F::max()}) {
        float carry = .25f;
        check(m::wheelSteps(carry, wheel) == 0 && carry == .25f && m::wheelSteps(carry, -1) == 3,
              "recover trackpad after " + std::to_string(wheel));
    }
}

std::string row(int line, const char* address, const char* bytes, const std::string& code)
{
    char prefix[64];
    std::snprintf(prefix, sizeof prefix, "%6d  %-4s %-19s", line, address, bytes);
    return prefix + code + "\n";
}

void assembler()
{
    const std::string head = "; ******** Source: demo.a\n";
    acme::Conversion result;
    std::string err;
    for (const auto* jump : {"!skip 7", "!SKIP 7", "*=$2010", "* = $2010", "!sKiP\t7"}) {
        for (bool sameLine : {false, true}) {
            auto report = head + row(1, "2000", "0102030405060708...",
                                     "!fill 9,0"s + (sameLine ? " : "s + jump : ""));
            if (!sameLine) report += row(2, "", "", jump);
            report += row(3, "2010", "ea", "nop");
            check(acme::toSourceMap(report, result, err) &&
                  result.text.find("$2000-$2008 ") != std::string::npos,
                  (sameLine ? "inline "s : "separate "s) + jump);
        }
    }
    for (const auto* expr : {"$9000", "[$90 << 8]", "($9100-256)", "9*4096", "$8000|$1000",
                             "base", "$9001-1", "$4800*2", "0x9000", "$9000 + <256"}) {
        auto report = head + row(1, "", "", "base = $9000") +
                      row(2, "", "", "!pseudopc "s + expr + " {") +
                      row(3, "0800", "ea", "nop") + row(4, "", "", "}");
        check(acme::toSourceMap(report, result, err, "aux127") &&
              result.text.find("aux127:$9000-$9000 ") != std::string::npos,
              "relocate "s + expr);
    }
    for (const auto* code : {"!text \"!skip\"", "!text \"*=$3000\"", "; !skip 5", "; *= 1", "!skipLabel"}) {
        auto report = head + row(1, "2000", "0102030405060708...", "!fill 16,0") +
                      row(2, "", "", code) + row(3, "2010", "ea", "nop");
        check(acme::toSourceMap(report, result, err) && result.text.find("$2000-$200F ") != std::string::npos,
              "keep run-on across "s + code);
    }
}
} // namespace

int main()
{
    disks();
    layoutsOnLaptop();
    viewers();
    assembler();
    std::printf("%d cases, %d failed\n", cases, failed);
    return failed || cases != 100;
}
