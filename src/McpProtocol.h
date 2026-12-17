// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "AiControlJson.h"
#include <map>
#include <cstring>
#include <sstream>
#include <string_view>

namespace pom2::mcp {
using Fields = std::map<std::string,std::string>;
// Keep exact JSON slices for the id and arguments. Only the envelope needs
// nested objects. The HTTP verbs below continue to own their argument checks.
class Reader {
    const std::string& s;
    size_t i = 0;
    char peek() const { return i<s.size() ? s[i] : 0; }
    void space() { while (peek() && std::strchr(" \t\r\n",peek())) ++i; }
    bool take(char ch) { if (peek()!=ch) return false; ++i; return true; }
    bool string() {
        if (!take('"')) return false;
        while (peek()) {
            if (take('"')) return true;
            if (take('\\')) {
                if (take('u')) {
                    uint32_t cp;
                    if (!aijson::jsonHex4(s,i,cp)) return false;
                    i+=4;
                } else if (peek() && std::strchr("\"\\/bfnrt",peek())) ++i;
                else return false;
            } else if (static_cast<unsigned char>(peek())<32) return false;
            else ++i;
        }
        return false;
    }
    bool digits() {
        auto start=i;
        while (peek()>='0' && peek()<='9') ++i;
        return i>start;
    }
    bool value(unsigned depth, Fields* fields=nullptr) {
        if (depth>24) return false;
        if (peek()=='"') return string();
        if (peek()=='{' || peek()=='[') {
            const bool object = s[i++]=='{';
            const char end = object ? '}' : ']';
            space();
            if (take(end)) return true;
            do {
                space();
                std::string key;
                if (object) {
                    const auto k=i;
                    if (!string()) return false;
                    if (fields) key=aijson::jsonParseValueAt(s,k);
                    space();
                    if (!take(':')) return false;
                    space();
                }
                const auto start=i;
                if (!value(depth+1)) return false;
                if (fields && !fields->emplace(key,s.substr(start,i-start)).second) return false;
                space();
            } while (take(','));
            return take(end);
        }
        for (std::string_view word : {"null","true","false"})
            if (!s.compare(i,word.size(),word)) { i+=word.size(); return true; }
        take('-');
        if (!take('0') && !digits()) return false;
        if (take('.') && !digits()) return false;
        if (take('e') || take('E')) {
            if (!take('+')) take('-');
            if (!digits()) return false;
        }
        return true;
    }
public:
    explicit Reader(const std::string& body) : s(body) {}
    bool object(Fields& fields) {
        space();
        if (peek()!='{' || !value(0,&fields)) return false;
        space();
        return i==s.size();
    }
};

inline std::string str(const std::string& raw) {
    return !raw.empty() && raw[0]=='"' ? aijson::jsonParseValueAt(raw,0) : "";
}
struct Tool {
    const char* name;
    const char* verb;
    const char* path;
    const char* description;
    const char* args;
};
// ! required, # integer, ? boolean, otherwise string.
inline constexpr Tool tools[] = {
    {"status","GET","/status","Machine and mounted media",""},
    {"track_stack","POST","/debug/track_stack","Start or stop recording CPU calls, clearing the previous chain","!?enabled"},
    {"stack","GET","/debug/stack","Current PC followed by observed JSR sites in stack order",""},
    {"registers","GET","/cpu","Read 6502 registers and cycles",""},
    {"set_registers","POST","/cpu","Change the supplied registers","#pc #a #x #y #p #sp"},
    {"memory","GET","/mem","Read up to 4096 bytes. Bank main, aux or cpu","!#addr !#len bank"},
    {"write_memory","POST","/mem","Write hex bytes to main or aux RAM","!#addr !data bank"},
    {"screen","GET","/screen/text","Read Apple text memory",""},
    {"mouse","POST","/mouse","Move or click the Apple mouse","#dx #dy #x #y #btn"},
    {"speed","POST","/speed","Select speed preset or cycles per frame","preset #cycles_per_frame"},
    {"sync_disks","POST","/disk/sync","Flush pending writes to mounted images",""},
    {"printer_port","GET","/printer-port","Read printer port state","#slot"},
    {"printer_set","POST","/printer-port","Set printer port options","!#slot !set"},
    {"printer_spool","GET","/printer/spool","Read printer spool bytes","!#slot #from"},
    {"slot_log","GET","/slot-log","Read the slot activity log","!#slot #max"},
    {"slot_trace","POST","/slot-log","Enable or disable tracing for a slot","!#slot !#enable"},
    {"keyboard","POST","/keyboard","Type text on the Apple keyboard","!text"},
    {"disk","POST","/disk","Insert a Disk II image, then use reset with kind cold to boot","!path #drive #slot"},
    {"eject","POST","/eject","Eject a Disk II image","#drive #slot"},
    {"reset","POST","/reset","Reset the machine, kind soft, hard or cold","!kind"},
    {"program_load","POST","/program/load","Load an assembled program, optionally set entry address. Bank main, auxN, lcN or auxNlcN","!path #addr #run ?stopped session bank"},
    {"snapshot_save","POST","/snapshot/save","Save a machine snapshot","!path"},
    {"snapshot_load","POST","/snapshot/load","Load a machine snapshot","!path"},
    {"session_save","POST","/session/save","Save a session","!path"},
    {"session_load","POST","/session/load","Load a session","!path ?stopped"},
    {"pause","POST","/debug/pause","Pause execution",""},
    {"breakpoint","POST","/debug/breakpoint","Set or remove PC breakpoint. Banks include *, main, flat, aux0","!#addr bank ?remove condition"},
    {"watch","POST","/debug/watch","Set inclusive address range. Access read, write, both or none","!#addr #last bank !access"},
    {"step_back","POST","/debug/step_back","Step one instruction back in rewind history",""},
    {"run_back","POST","/debug/run_back","Run back through rewind history",""},
    {"step_out","POST","/debug/step_out","Run to subroutine return","#timeout_ms"},
    {"step","POST","/debug/step","Execute one instruction","#timeout_ms"},
    {"step_over","POST","/debug/step_over","Step over a subroutine call","#timeout_ms"},
    {"continue","POST","/debug/continue","Resume until stopped or timeout. Zero returns immediately","#timeout_ms"},
    {"run_until","POST","/debug/run_until","Run until PC reaches addr, breakpoint or timeout","!#addr bank #timeout_ms"},
    {"wait_text","POST","/debug/wait_text","Wait for text without changing execution mode","!text #timeout_ms"},
    {"symbol","POST","/debug/symbol","Look up a label in a symbol file or cc65 .dbg","!path !symbol"}
};

inline std::string schema(const Tool& tool, const Fields* args=nullptr) {
    std::istringstream input(tool.args);
    std::string field, properties, required;
    size_t supplied = 0;
    while (input>>field) {
        const bool need=field.front()=='!';
        if (need) field.erase(0,1);
        const char type=field.front();
        if (type=='#' || type=='?') field.erase(0,1);
        const auto key="\"" + field + "\"";
        if (!properties.empty()) properties+=',';
        properties+=key+":{\"type\":\""+(type=='#'?"integer":type=='?'?"boolean":"string")+"\"}";
        if (need) { if (!required.empty()) required+=','; required+=key; }
        if (!args) continue;
        auto at=args->find(field);
        if (at==args->end()) { if (need) return {}; continue; }
        ++supplied;
        const auto& raw=at->second;
        if (type=='#') {
            if (raw.empty() || raw.find_first_not_of("-0123456789")!=raw.npos) return {};
        } else if (type=='?') {
            if (raw!="true" && raw!="false") return {};
        } else if (raw.empty() || raw[0]!='"') return {};
    }
    if (args && supplied!=args->size()) return {};
    return "{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{"+properties+"},\"required\":["+required+"]}";
}
}
