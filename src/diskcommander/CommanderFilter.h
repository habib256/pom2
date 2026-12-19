// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "DiskCatalog.h"
#include "HostFileTag.h"
#include <cstdlib>

namespace pom2::commander {
inline std::string upper(std::string s)
{
    for (auto& ch:s) if (ch>='a' && ch<='z') ch-=32;
    return s;
}

inline bool glob(const std::string& value,const std::string& pattern)
{
    size_t i=0, p=0, star=std::string::npos, back=0;
    while (i<value.size()) {
        if (p<pattern.size() && (pattern[p]=='?' || value[i]==pattern[p])) {++i;++p;}
        else if (p<pattern.size() && pattern[p]=='*') {star=p++;back=i;}
        else if (star!=std::string::npos) {p=star+1;i=++back;}
        else return false;
    }
    return pattern.find_first_not_of('*',p)==std::string::npos;
}

inline bool criterion(const DiskCatalog& cat,const DiskCatalog::File& f,const std::string& pattern,bool host)
{
    const auto p=upper(pattern);
    const bool dos=!host && cat.usesDosTypes(f);
    if (p=="LOCKED") return !host && (dos ? f.access!=0 : !(f.access&2));
    if (p.rfind("SIZE>",0)==0 || p.rfind("SIZE<",0)==0) {
        char* end=nullptr;
        const auto size=std::strtoull(p.c_str()+5,&end,10);
        return p.size()>5 && !*end && (p[4]=='>' ? f.size>size : f.size<size);
    }
    if (p.rfind("TYPE=",0)==0 || p.rfind("AUX=",0)==0) {
        if (host) return false;
        const bool type=p[0]=='T';
        auto key=p.substr(type?5:4);
        const auto id=dos ? prodosTypeFromDos33(f.type) : f.type;
        if (type) {
            if (key=="BIN") return id==6;
            if (key=="TXT") return id==4;
            if (key=="BAS") return id==252;
            if (key=="INT") return id==250;
            if (key=="SYS") return id==255;
            if (key=="DIR") return f.directory;
        }
        if (!key.empty() && key.front()=='$') key.erase(0,1);
        char* end=nullptr;
        const auto n=std::strtoul(key.c_str(),&end,16);
        return !key.empty() && !*end && n==unsigned(type?id:f.aux);
    }
    return glob(upper(f.path.substr(f.path.rfind('/')+1)),p);
}

inline bool isPattern(const std::string& value)
{
    const auto p=upper(value);
    return p.find_first_of("*?")!=std::string::npos || p=="LOCKED" ||
        p.rfind("TYPE=",0)==0 || p.rfind("AUX=",0)==0 ||
        p.rfind("SIZE>",0)==0 || p.rfind("SIZE<",0)==0;
}
} // namespace pom2::commander
