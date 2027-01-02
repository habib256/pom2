// SPDX-License-Identifier: GPL-3.0-or-later
// Included by disk_archive_test.cpp to reuse its independent fixture writers.
#pragma once
#include <cstdio>
#include "HostFileTag.h"
#include "ProDOSHostNameMap.h"

namespace {
struct BoundaryChecks {
    int count = 0, failed = 0;
    void operator()(bool ok, const char* name)
    {
        if (!ok) ++failed;
        std::printf("%03d %s %s\n", ++count, ok ? "PASS" : "FAIL", name);
    }
};

void syncBoundaries(BoundaryChecks& check)
{
    using namespace pom2;
    std::set<std::string> sticky;
    SyncedState state{true, UINT64_MAX, true, true, 0x1234, "A.txt"};
    writeSynced(&sticky, "root/A", state);
    const auto back = readSynced(&sticky, "root/A");
    check(back.known && back.hash == UINT64_MAX && back.locked, "maximum guest hash");
    check(back.hasHostHash && back.hostHash == 0x1234 && back.leaf == "A.txt", "host hash and leaf");
    check(!readSynced(&sticky, "root").known, "shorter key");
    check(!readSynced(nullptr, "root/A").known, "absent mount history");
    state.hasHostHash = false;
    state.locked = false;
    writeSynced(&sticky, "root/A", state);
    check(sticky.size() == 1 && !readSynced(&sticky, "root/A").hasHostHash, "replace host hash with dashes");
    writeSynced(&sticky, "root/AB", state);
    check(sticky.size() == 2 && !readSynced(&sticky,"root/AB").locked, "similar sibling key");
    writeSynced(&sticky, "root/A", {});
    check(!readSynced(&sticky, "root/A").known, "forget unknown state");
    check(readSynced(&sticky, "root/AB").known, "forget preserves sibling");
    const std::string prefix("\0id\0",4), hash(16,'a'), dash(16,'-');
    auto rejected = [&](std::string value) {
        const std::set<std::string> bad{prefix + value};
        try { return !readSynced(&bad, "id").known; }
        catch (const std::exception&) { return false; }
    };
    check(rejected(hash + "U" + dash.substr(1)), "short state");
    check(rejected(std::string(16,'g') + "U" + dash + "f"), "nonhex guest hash");
    check(rejected("1" + std::string(15,'z') + "L" + hash + "f"), "partial guest hash");
    check(rejected("-" + hash.substr(1) + "L" + hash + "f"), "signed guest hash");
    check(rejected(" " + hash.substr(1) + "L" + hash + "f"), "padded guest hash");
    check(rejected(hash + "?" + hash + "f"), "invalid lock marker");
    check(rejected(hash + "U" + std::string(16,'x') + "f"), "nonhex host hash");
    check(rejected(hash + "L" + hash.substr(1) + "Zf"), "partial host hash");
    check(rejected(hash + "U-" + hash.substr(1) + "f"), "mixed absent marker");
    check(rejected(hash + "U" + hash + std::string("f\0x",3)), "NUL in saved leaf");
    check(rejected(hash + "U" + hash + "d/f"), "subdirectory in saved leaf");
    check(rejected(hash + "U" + hash + ".."), "parent as leaf");
    check(hostNameMapKey("a/b/../c/") == "a/c", "lexical directory key");
#ifdef _WIN32
    check(hostNameMapKey("a\\b") == "a/b", "Windows separator");
#else
    check(hostNameMapKey("a\\b") != "a/b", "literal POSIX backslash");
#endif
    recordFolderScanStart("dir/./files");
    check(takeFolderScanStart("dir/files/").has_value(), "normalised scan timestamp");
    check(!takeFolderScanStart("dir/files"), "consume scan timestamp once");
    const auto map = std::make_shared<HostNameMap>();
    recordFolderNameMap("dir/files",map);
    check(takeFolderNameMap("dir/files/.") == map && !takeFolderNameMap("dir/files"), "consume name map once");
}

void nameBoundaries(BoundaryChecks& check)
{
    using namespace pom2;
    std::unordered_set<std::string> used, folded;
    auto reserve = [&](const std::string& n, bool own = false) {
        return reserveHostName(used,n,&folded,own);
    };
    check(reserve("GAME.bas") == "GAME.bas", "first spelling");
    check(reserve("game.BAS") == "game.1.BAS", "case collision keeps extension");
    check(reserve("Game.bas",true) == "Game.bas", "own exact spelling");
    reserve("PIC#062000.bin");
    check(reserve("PIC#062000.bin") == "PIC.1#062000", "NuLib tag stays last");
    reserve("A.foo#060000.foo");
    check(reserve("A.foo#060000.foo") == "A.foo.1#060000", "repeated extension disambiguation");
    for (int i = 0; i < 10000; ++i)
        used.insert(i ? "BIG." + std::to_string(i) + ".txt" : "BIG.txt");
    check(reserve("BIG.txt") == "BIG.10000.txt", "ten thousand occupied names");
    check(hostNameWouldBePath(""), "empty leaf");
    check(hostNameWouldBePath("."), "current directory");
    check(hostNameWouldBePath(".."), "parent directory");
    check(hostNameWouldBePath(std::string("ABC\0DEF",7)), "embedded NUL in leaf");
    check(!hostNameWouldBePath("a..b"), "interior dots");
    check(hostNameForGuestFile(".DATA",4,0) == "%2eDATA#040000", "leading dot escaped");
    check(hostNameForType("A#062000",6,0) == "A#062000#060000", "literal tag collision");
    check(hostFileTagLength("A#040000.TXT") == 11, "NuLib text type");
    check(hostFileTagLength("A#060001.txt") == 0, "unrelated extension");
}

void squeezeBoundaries(BoundaryChecks& check)
{
    using namespace pom2::squeeze;
    Bytes out;
    std::string error;
    auto body = [&](const Bytes& b, size_t limit = 100, size_t length = SIZE_MAX) {
        return expandBody(b.data(), b.size(), out, error, limit, length);
    };
    check(!body({1}), "half tree word");
    check(!body({1,1}), "257 nodes");
    check(!body({1,0,1,0}), "truncated node");
    error = "old";
    check(body({0,0},0,0) && error.empty(), "empty thread clears error");
    check(!body({0,0},1,1), "empty tree positive length");
    auto simple = squeezeBody({'A',kEnd},{'A',kEnd});
    error = "old";
    check(body(simple,1) && out == Bytes{'A'} && error.empty(), "single byte clears error");
    check(!body(simple,0), "zero output budget");
    check(!body(simple,2,2), "early end mark");
    check(body(simple,1,1) && out == Bytes{'A'}, "exact thread extent");
    simple.back() = 0;
    check(body(simple,8,8) && out == Bytes(8,'A'), "known length without end mark");
    check(!body(simple,9), "standalone requires end mark");
    // All choose the right leaf immediately. Invalid branches are still
    // part of the tree and must be checked before interpreting any bits.
    const auto tree = [](std::initializer_list<int> children) {
        Bytes b;
        put16(b, uint32_t(children.size()/2));
        for (int child : children) put16(b, uint16_t(child));
        b.push_back(1);
        return b;
    };
    check(!body(tree({0,-257})), "unused root loop");
    check(!body(tree({1,-257,1,-1})), "unused child loop");
    check(!body(tree({1,-257,2,-1,1,-2})), "two-node cycle");
    check(!body(tree({-1,-257,-2,-3})), "unreachable node");
    check(!body(tree({1,-257,2,2,-1,-2})), "shared internal node");
    check(!body(tree({1,-257,-1,-258})), "leaf outside alphabet");
    check(body(tree({1,-257,-1,-2})) && out.empty(), "valid early end");
    const auto run = squeezeBody(kAlphabet,{'A',kDle,5,kEnd});
    check(!body(run,4,5) && error.find("limit") != std::string::npos, "budget versus declared length");
    check(body(run,5,5) && out == Bytes(5,'A'), "run reaches exact limit");
}

void binaryBoundaries(BoundaryChecks& check)
{
    std::vector<pom2::binary2::Entry> out;
    std::string error;
    auto decode = [&](const Bytes& b, size_t limit = 128) {
        return pom2::binary2::readArchive(b,out,error,limit);
    };
    const B2File empty{"A",4,1,0,false,0,{}};
    auto pair = binary2({empty,empty});
    check(decode(pair,0) && out.size() == 2, "two empty members");
    pair[127] = 2;
    check(!decode(pair), "declared third member absent");
    pair[127] = 0;
    check(!decode(pair), "valid member hidden by premature end");
    auto head = binary2({empty});
    head[116] = 1;
    check(!decode(head), "high EOF byte");
    head[116] = 0;
    head[109] = 1;
    head[110] = 2;
    check(decode(head) && out.front().auxType == 0x02012000, "GS auxiliary word");
    head[23] = 65;
    check(!decode(head), "oversize name");
    head[23] = 1;
    head[24] = 0x80;
    check(!decode(head), "high-bit NUL");
    const auto sq = squeezeFile("A",'A',kAlphabet,{'A',kEnd});
    B2File item{"A.qq",6,1,0,false,uint32_t(sq.size()),sq};
    check(decode(binary2({item}),1) && out.front().data == Bytes{'A'}, "small expanded file fits output budget");
    check(decode(binary2({item})) && out.front().squeezed, "lowercase SQ suffix");
    item.flags = 0x81;
    check(decode(binary2({item})) && out.front().sparse && out.front().data == sq, "sparse payload stays packed");
    item.flags = 0xc0;
    check(decode(binary2({item})) && out.front().encrypted && !out.front().squeezed, "encrypted data untouched");
    item.phantom = true;
    check(decode(binary2({item,empty}),0) && out.size()==1, "phantom excluded from budget");
    item = {"X",4,1,0,false,1,{'X'},false};
    check(decode(binary2({item}),1) && out.front().data == Bytes{'X'}, "unpadded final byte");
    check(!decode(binary2({item,empty})), "missing interior padding");
    item.pad = true;
    check(!decode(binary2({item,item}),1), "shared data budget");
}

void appleBoundaries(BoundaryChecks& check)
{
    using namespace pom2::applesingle;
    File file, back;
    file.realName = "X";
    file.data = {1,2};
    file.resource = {3};
    file.hasProdosInfo = true;
    file.fileType = 0xff;
    file.auxType = 0x12345678;
    std::string error = "old";
    const auto full = encode(file);
    check(decode(full,back,error) && error.empty(), "successful decode clears diagnostic");
    check(back.auxType == file.auxType && back.fileType == file.fileType, "full metadata widths");
    check(back.resource == file.resource && back.data == file.data, "distinct forks");
    auto cut = full;
    cut.pop_back();
    check(!decode(cut,back,error) && back.data == file.data, "truncated data preserves prior result");
    auto bad = full;
    bad[29] = 0;
    check(!decode(bad,back,error), "entry ID zero");
    bad[29] = 1;
    check(!decode(bad,back,error), "duplicate fork descriptor");
    bad = full;
    bad[33] = 73;
    check(!decode(bad,back,error), "last table byte");
    bad[33] = 75;
    check(!decode(bad,back,error), "overlapping metadata");
    bad[30] = 255;
    check(!decode(bad,back,error), "large offset");
    pom2::ArchiveCatalog catalog;
    auto open = [&](std::string name, size_t limit = 4096) {
        file.realName = name;
        return catalog.open(encode(file),"Copy.as",error,true,limit);
    };
    check(open("File",2) && catalog.members.size()==1, "exact data fork budget");
    check(!open("TooBig",1) && !error.empty(), "oversized data fork");
    check(catalog.members.size() == 1 && catalog.members.front().path=="File", "failed open preserves catalog");
    check(open("A/B") && catalog.members.size() == 1 && catalog.members.front().path=="A_B", "HFS slash is literal");
    check(open("") && catalog.members.size() == 1 && catalog.members.front().path=="Copy", "absent name fallback");
    auto path = [&](const std::string& name) {
        return open(name) && !catalog.members.empty() ? catalog.members.front().path : std::string{};
    };
    check(path(u8"Café") == u8"Café", "UTF-8 accent");
    check(path("Caf\x8e") == u8"Café", "Mac Roman accent");
    check(path(u8"é\nX") == u8"é?X", "UTF-8 with newline");
    check(path(u8"é\x7f") == u8"é?", "UTF-8 with DEL");
    check(path(std::string(u8"é")+'\0'+"X") == u8"é?X", "UTF-8 with NUL");
    check(path("\xe0\x80\x80") != "\xe0\x80\x80", "overlong three-byte form");
    check(path("\xed\xa0\x80") != "\xed\xa0\x80", "surrogate form");
    check(path("\xf0\x80\x80\x80") != "\xf0\x80\x80\x80", "overlong four-byte form");
    check(path("\xf4\x90\x80\x80") != "\xf4\x90\x80\x80", "past Unicode maximum");
    check(path("\xf5\x80\x80\x80") != "\xf5\x80\x80\x80", "invalid leading byte");
    check(path(std::string(1025,'X')).empty() && !error.empty(), "catalog path length");
}

int archiveBoundaryCases()
{
    BoundaryChecks check;
    syncBoundaries(check);
    nameBoundaries(check);
    squeezeBoundaries(check);
    binaryBoundaries(check);
    appleBoundaries(check);
    std::printf("%d cases, %d failures\n",check.count,check.failed);
    return check.failed || check.count != 100;
}
} // namespace
