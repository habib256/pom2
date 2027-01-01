// SPDX-License-Identifier: GPL-3.0-or-later
#include "AcmeReport.h"
#include "Cc65DebugInfo.h"
#include <cstdio>

int main()
{
    using namespace pom2;
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    };
    std::string error;
    cc65dbg::Conversion converted;
    const std::string header = "version major=2\nscope id=1,name=outer\n";
    const auto rejected = [&](const std::string& fields) {
        return !cc65dbg::toSymbols(header + "sym id=0,type=lab,val=1," + fields, converted, error);
    };
    check(rejected("name=local,scope=2"), "missing scope");
    check(rejected("name=a,val=2"), "duplicate attribute");
    check(rejected("name=a,parent=1x"), "malformed parent");
    check(rejected("name=\"\",scope=1"), "empty name becomes namespace");
    const auto line = header + "file id=0,name=x\nseg id=0,start=0\nspan id=0,seg=0,start=0,size=1\n"
                               "line file=0,line=3,span=";
    check(!cc65dbg::toSourceMap(line+"0+bad",converted,error), "partial span list");
    check(cc65dbg::toSourceMap(line+"0",converted,error), "valid span");

    DebuggerSourceMap map;
    check(map.load("0800 src.s 1",error), "valid map");
    check(!map.load("# regenerating",error) && map.lookup({0x800,{}}), "empty reload");
    check(!map.load("main:BFFF-C000 src.s 1",error), "unreachable bank suffix");
    check(!map.load("aux0a15:BFFF-E000 src.s 1",error), "unreachable internal piece");
    acme::Conversion report;
    const std::string banner = "; ******** Source: a.a";
    const std::string row = "     1  0800 ea                 nop";
    check(!acme::toSourceMap(banner+'\0'+"bad\n"+row,report,error), "null filename");
    const auto indented = " \t\n  "+banner+"\n"+row;
    check(acme::looksLikeReport(indented) && acme::toSourceMap(indented,report,error), "recognised indentation");
    check(acme::toSourceMap(banner+"\r"+row+"\r",report,error), "classic Mac report");
    return failures != 0;
}
