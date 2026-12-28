// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ApplesoftListing.h"
#include "ApplesoftTokenizer.h"
#include "IntegerBasicListing.h"
#include "ProDOSImageFile.h"
#include "CommanderFilter.h"
#include <algorithm>
#include <cstring>

namespace pom2::commander {
using Bytes=std::vector<uint8_t>;

inline Bytes twoImg(const Bytes& blocks,bool locked=false)
{
    if (blocks.empty() || blocks.size()%512 || blocks.size()>(64u<<20)) return {};
    Bytes out(64);
    std::memcpy(out.data(),"2IMGPOM2",8);
    const auto put=[&](size_t pos,size_t n) {
        for (int i=0;i<4;++i) out[pos+i]=uint8_t(n>>(8*i));
    };
    out[8]=64;
    out[10]=1;
    out[12]=1;
    if (locked) out[19]=128;
    put(20,blocks.size()/512);
    put(24,64);
    put(28,blocks.size());
    out.insert(out.end(),blocks.begin(),blocks.end());
    return out;
}

// Use the order actually recognized by the catalog, including mislabeled disks.
inline Bytes blocksOf(const DiskCatalog& cat)
{
    if (cat.missingSectors()) return {};
    if (auto* p=cat.proDisk()) return p->image();
    if (auto* d=cat.dosDisk(); d && d->image().size()==143360)
        return d->order()==dos33fs::SectorOrder::Dos ? prodosfs::dosOrderToBlockOrder(d->image()) : d->image();
    if (auto* c=cat.cpmDisk()) return c->imageInOrder(cpmfs::SectorOrder::Prodos);
    if (auto* l=cat.legacyDisk(); l && l->format=="Pascal") return l->data;
    return {};
}

// A boot template supplies its own loader and runtime. Never synthesize
// executable code from a blank volume or from a file name alone.
inline bool installSystem(const prodosfs::ProDOSDisk& source,Bytes& blocks,std::string& error)
{
    if (blocks.size()<1024 || source.image().size()<1024 ||
        std::all_of(source.image().begin(),source.image().begin()+512,[](uint8_t b){return !b;})) {
        error="Select a bootable ProDOS template";return false;
    }
    prodosfs::ProDOSDisk target;
    if (!target.open(blocks,error)) return false;
    for (const auto* name:{"PRODOS","BASIC.SYSTEM"}) {
        prodosfs::Entry entry;
        Bytes data,check;
        if (!source.readFile(name,data,&entry,error)) return false;
        if (entry.fileType!=0xff || data.empty()) {error="Expected SYS files on the template";return false;}
        if (!target.writeFile(name,entry.fileType,entry.auxType,data,error) ||
            !target.readFile(name,check,nullptr,error) || data!=check) return false;
    }
    if (!target.verify(error)) return false;
    blocks=target.image();
    std::copy_n(source.image().begin(),1024,blocks.begin());
    return true;
}

inline bool basicListing(const Bytes& bytes,uint16_t base,std::string& text)
{
    if (bytes.size()<2 || bytes.size()>65536u-base) return false;
    applesoft::ListReport report;
    auto listing=applesoft::list(base,[&](uint16_t address) {
        const auto n=size_t(address-base);
        return n<bytes.size()?bytes[n]:uint8_t(0);
    },bytes.size(),&report);
    Bytes check;
    std::vector<applesoft::TokenizeError> errors;
    if (report.untypable || !applesoft::tokenize(listing,check,errors,base) || check!=bytes) return false;
    text=std::move(listing);
    return true;
}

struct Suggestion {
    int type=-1, aux=0;
    std::string format;
};

inline Suggestion identify(const Bytes& bytes,uint16_t aux)
{
    std::string text;
    if (bytes.size()>6 && basicListing(bytes,aux?aux:0x801,text))
        return {0xfc,aux?aux:0x801,"Applesoft BASIC (verified round trip)"};
    if (bytes.size()>6 && aux && basicListing(bytes,0x801,text))
        return {0xfc,0x801,"Applesoft BASIC (verified round trip)"};
    if (bytes.size()>=5 && bytes.size()<65536 && integerbasic::looksLikeProgram(0,
        [&](uint16_t n){return n<bytes.size()?bytes[n]:uint8_t(0);},bytes.size())) return {0xfa,0,"Integer BASIC records"};
    if (bytes.size()>=6 &&
        std::memcmp(bytes.data(),"\x4e\xf5\x46\xe9\x6c\xe5",6)==0) return {0xe0,0x8002,"NuFX archive"};
    if (bytes.size()>=128 && bytes[0]==10 && bytes[1]==71 && bytes[2]==76)
        return {0xe0,0x8000,"Binary II signature"};
    if (!bytes.empty() && std::all_of(bytes.begin(),bytes.end(),[](uint8_t b) {
        b&=127; return (b>=32 && b<127) || b==9 || b==10 || b==13;
    })) return {4,0,"Probable text"};
    if (bytes.size()==8184 || bytes.size()==8192)
        return {6,aux==0x4000?0x4000:0x2000,"Possible HGR page (size only)"};
    if (bytes.size()==16384) return {6,0x2000,"Possible DHGR page (size only)"};
    if (bytes.size()==32768) return {0xc1,0,"Possible IIgs SHR page (size only)"};
    return {-1,0,"Unknown. Keep current attributes."};
}

inline Bytes convertText(const Bytes& bytes,int ending,bool high,bool tabs,bool accents)
{
    Bytes result;
    size_t col=0;
    const auto emit=[&](uint8_t ch){result.push_back(ch|(high?128:0));};
    for (size_t i=0;i<bytes.size();++i) {
        uint8_t c=bytes[i]&127;
        if (accents && bytes[i]==0xc3 && i+1<bytes.size() && (bytes[i+1]&0xc0)==0x80) {
            constexpr char latin[]="AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
            c=latin[bytes[++i]&63];
        }
        if (c==13 || c==10) {
            if (c==13 && i+1<bytes.size() && (bytes[i+1]&127)==10) ++i;
            if (ending!=1) emit(13);
            if (ending!=0) emit(10);
            col=0;
        } else if (tabs && c==9) {
            do {emit(32);} while (++col%4);
        } else { emit(c); ++col; }
    }
    return result;
}

inline bool validDate(int year,int month,int day,int hour,int minute)
{
    const int days[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
    return year>=1940 && year<=2039 && month>=1 && month<=12 && day>=1 &&
        day<=days[month]+int(month==2 && year%4==0) && hour>=0 && hour<24 && minute>=0 && minute<60;
}

inline std::string batchName(const std::string& pattern,const std::string& path,size_t n)
{
    std::string out;
    for (char c:pattern) {
        if (c=='*') out+=path.substr(path.rfind('/')+1);
        else if (c=='#') out+=std::to_string(n);
        else out+=c;
        if (out.size()>30) break;
    }
    return upper(out);
}
} // namespace pom2::commander
