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

// AiControlJson — the query-string and JSON helpers the AI control server's
// endpoint files (AiControlServer*.cpp) and a few other writers share. A
// deliberately small, lenient reader for flat one-level request bodies (no
// nested objects or arrays), not a general JSON library: enough for this API,
// and it avoids a JSON dependency.

#ifndef POM2_AI_CONTROL_JSON_H
#define POM2_AI_CONTROL_JSON_H

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace pom2::aijson {

// ─── String / parsing helpers ────────────────────────────────────────────

inline std::string toLowerAscii(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool fromHex(char c, uint8_t& nib)
{
    if (c >= '0' && c <= '9') { nib = static_cast<uint8_t>(c - '0'); return true; }
    if (c >= 'a' && c <= 'f') { nib = static_cast<uint8_t>(c - 'a' + 10); return true; }
    if (c >= 'A' && c <= 'F') { nib = static_cast<uint8_t>(c - 'A' + 10); return true; }
    return false;
}

inline std::string decodeQueryPart(std::string text)
{
    size_t written = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        uint8_t high, low;
        if (text[i] == '%' && i + 2 < text.size() &&
            fromHex(text[i+1], high) && fromHex(text[i+2], low)) {
            text[written++] = static_cast<char>((high << 4) | low);
            i += 2;
        } else text[written++] = text[i];
    }
    text.resize(written);
    return text;
}

inline std::vector<std::pair<std::string,std::string>> parseQuery(const std::string& q)
{
    std::vector<std::pair<std::string,std::string>> out;
    size_t i = 0;
    while (i < q.size()) {
        size_t amp = q.find('&', i);
        if (amp == std::string::npos) amp = q.size();
        size_t eq = q.find('=', i);
        std::string key, val;
        if (eq == std::string::npos || eq > amp) {
            key = q.substr(i, amp - i);
        } else {
            key = q.substr(i, eq - i);
            val = q.substr(eq + 1, amp - eq - 1);
        }
        out.emplace_back(decodeQueryPart(std::move(key)), decodeQueryPart(std::move(val)));
        i = amp + 1;
    }
    return out;
}

inline std::string queryParam(const std::string& q, const std::string& key)
{
    for (const auto& kv : parseQuery(q)) {
        if (kv.first == key) return kv.second;
    }
    return {};
}

/// Read the four hex digits of a `\uXXXX` escape starting at `at`.
inline bool jsonHex4(const std::string& s, size_t at, uint32_t& cp)
{
    if (at > s.size() || s.size() - at < 4) return false;
    uint32_t v = 0;
    for (int k = 0; k < 4; ++k) {
        const char c = s[at + k];
        uint32_t d;
        if      (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') d = static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = static_cast<uint32_t>(c - 'A' + 10);
        else return false;
        v = (v << 4) | d;
    }
    cp = v;
    return true;
}

/// Append one code point as UTF-8 — the encoding the host filesystem and the
/// Apple paste queue both take bytes in.
inline void jsonAppendUtf8(std::string& out, uint32_t cp)
{
    if (cp < 0x80) { out.push_back(static_cast<char>(cp)); return; }
    if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        return;
    }
    if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        return;
    }
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
}

/// Parse a JSON value (quoted string with standard escapes, or a bare token:
/// number, true/false) that starts at body[pos] (pos just past the key's ':').
/// Returns unescaped text.
inline std::string jsonParseValueAt(const std::string& body, size_t pos)
{
    const size_t n = body.size();
    while (pos < n && std::isspace(static_cast<unsigned char>(body[pos]))) ++pos;
    if (pos >= n) return {};
    if (body[pos] == '"') {
        ++pos;
        std::string out;
        while (pos < n && body[pos] != '"') {
            if (body[pos] == '\\' && pos + 1 < n) {
                switch (body[pos + 1]) {
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case '"': out.push_back('"');  break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/');  break;
                    case 'u': {
                        // Required: RFC 8259 § 7 forbids a raw control byte
                        // inside a JSON string, so `\u0003` is the ONLY legal
                        // spelling of Ctrl-C for /keyboard, and `json.dumps`
                        // (ensure_ascii, its default) spells every non-ASCII
                        // character of a /disk path that way too.
                        uint32_t cp = 0;
                        if (!jsonHex4(body, pos + 2, cp)) return {};
                        size_t next = pos + 6;
                        // A code point above the BMP arrives as a surrogate
                        // PAIR; decoding the halves separately yields two
                        // invalid sequences instead of one character.
                        if (cp >= 0xD800 && cp <= 0xDBFF && next + 1 < n &&
                            body[next] == '\\' && body[next + 1] == 'u') {
                            uint32_t lo = 0;
                            if (jsonHex4(body, next + 2, lo) &&
                                lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000u + ((cp - 0xD800u) << 10) +
                                     (lo - 0xDC00u);
                                next += 6;
                            }
                        }
                        // A lone half is not a character; U+FFFD keeps the
                        // string well-formed instead of emitting a byte
                        // sequence no filesystem call can use.
                        if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
                        jsonAppendUtf8(out, cp);
                        pos = next;
                        continue;                      // pos already advanced
                    }
                    default: return {};
                }
                pos += 2;
            } else {
                if (static_cast<unsigned char>(body[pos]) < 0x20) return {};
                out.push_back(body[pos]); ++pos;
            }
        }
        if (pos == n) return {};
        return out;
    }
    std::string out;
    while (pos < n && body[pos] != ',' && body[pos] != '}' &&
           !std::isspace(static_cast<unsigned char>(body[pos]))) {
        out.push_back(body[pos]); ++pos;
    }
    return out;
}

// Return the index just past the value at body[pos] (past ':'), so the key
// scan can skip a non-matching field's value without mistaking the value's
// contents for a key.
inline size_t jsonSkipValueAt(const std::string& body, size_t pos)
{
    const size_t n = body.size();
    while (pos < n && std::isspace(static_cast<unsigned char>(body[pos]))) ++pos;
    if (pos < n && (body[pos] == '"' || body[pos] == '{' || body[pos] == '[')) {
        size_t depth = 0;
        bool quoted = false;
        do {
            const char c = body[pos++];
            if (quoted) {
                if (c == '\\' && pos < n) ++pos;
                else if (c == '"') quoted = false;
            } else if (c == '"') quoted = true;
            else if (c == '{' || c == '[') ++depth;
            else if ((c == '}' || c == ']') && depth) --depth;
        } while (pos < n && (quoted || depth));
    } else {
        while (pos < n && body[pos] != ',' && body[pos] != '}' &&
               !std::isspace(static_cast<unsigned char>(body[pos]))) ++pos;
    }
    return pos;
}

/// Locate `key`'s value in flat one-level JSON. Walks the body skipping
/// over string VALUES so the key only matches at an object-key position
/// (immediately followed by ':'), never inside a value that contains another
/// field's name. Unknown key → npos, distinct
/// from a present key whose value is an empty string.
inline size_t jsonFindValueAt(const std::string& body, const std::string& key)
{
    const size_t n = body.size();
    size_t i = 0;
    while (i < n) {
        if (body[i] != '"') { ++i; continue; }
        // Read the string token at i (a key candidate).
        size_t j = i + 1;
        for (; j < n && body[j] != '"'; ++j) {
            if (body[j] == '\\' && j + 1 < n) ++j;
        }
        if (j >= n) break;                  // unterminated string
        size_t k = j + 1;
        while (k < n && std::isspace(static_cast<unsigned char>(body[k]))) ++k;
        if (k < n && body[k] == ':') {       // string token is an object key
            // Keys support exactly the same escapes as quoted values,
            // including Unicode escapes and surrogate pairs.
            if (jsonParseValueAt(body, i) == key) return k + 1;
            i = jsonSkipValueAt(body, k + 1);
        } else {
            i = j + 1;                       // token was a value string
        }
    }
    return std::string::npos;
}

/// Extract a value as text. Unknown keys and empty strings both return empty,
/// and so does a bare `null`, which a typed client sends for a text it leaves
/// out (/keyboard must not type the word). A number or a flag given as null
/// stays an error: jsonOptionalIntOk, jsonOptionalBoolOk.
inline std::string jsonGetString(const std::string& body, const std::string& key)
{
    size_t at = jsonFindValueAt(body, key);
    if (at == std::string::npos) return {};
    size_t v = at;
    while (v < body.size() && std::isspace(static_cast<unsigned char>(body[v]))) ++v;
    if (body.compare(v, 4, "null") == 0 &&
        (v + 4 >= body.size() || !std::isalnum(static_cast<unsigned char>(body[v + 4])))) return {};
    return jsonParseValueAt(body, at);
}

inline bool jsonGetInt(const std::string& body, const std::string& key, long& out);

/// An optional integer key: absent is fine (`out` untouched), present and
/// not a whole integer is an error the caller answers with a 400.
inline bool jsonOptionalIntOk(const std::string& body, const std::string& key, long& out)
{
    long v = 0;
    if (jsonFindValueAt(body, key) == std::string::npos) return true;
    if (!jsonGetInt(body, key, v)) return false;
    out = v;
    return true;
}

inline bool jsonValueEnds(const std::string& body, size_t at)
{
    auto end = jsonSkipValueAt(body, at);
    while (end < body.size() && std::isspace(static_cast<unsigned char>(body[end]))) ++end;
    return end == body.size() || body[end] == ',' || body[end] == '}';
}

/// An optional boolean key: absent is fine (`out` untouched); present, it
/// must be the JSON literal true or false — anything else is a 400.
inline bool jsonOptionalBoolOk(const std::string& body, const std::string& key, bool& out)
{
    const auto at = jsonFindValueAt(body, key);
    if (at == std::string::npos) return true;
    const auto start = body.find_first_not_of(" \t\r\n", at);
    if (start == std::string::npos || body[start] == '"' || !jsonValueEnds(body, at)) return false;
    const std::string v = jsonGetString(body, key);
    if (v == "true")  { out = true;  return true; }
    if (v == "false") { out = false; return true; }
    return false;
}

/// A query-string number: decimal, or hex with `0x`. The whole token, no
/// sign, no whitespace. Never `std::stol(..., 0)`: it reads a leading 0 as
/// OCTAL and drops trailing garbage, so `/mem?addr=0800` would read $0000 and
/// `addr=0300` $C0. Returns -1 when absent or malformed.
inline long parseQueryNumber(const std::string& s)
{
    const bool hex = s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
    const std::string digits = hex ? s.substr(2) : s;
    if (digits.empty() || digits.size() > 10) return -1;
    for (char c : digits)
        if (!(hex ? std::isxdigit(static_cast<unsigned char>(c))
                  : std::isdigit(static_cast<unsigned char>(c)))) return -1;
    try { return std::stol(digits, nullptr, hex ? 16 : 10); } catch (...) { return -1; }
}

inline bool jsonGetInt(const std::string& body, const std::string& key, long& out)
{
    const auto at = jsonFindValueAt(body, key);
    if (at == std::string::npos || !jsonValueEnds(body, at)) return false;
    const std::string s = jsonParseValueAt(body, at);
    if (s.empty()) return false;
    try {
        size_t pos = 0;
        // Accept decimal or 0x… hex for convenience.
        const int base = (s.size() > 2 && s[0] == '0' && (s[1]=='x'||s[1]=='X'))
                       ? 16 : 10;
        const long v = std::stol(s, &pos, base);
        // The WHOLE token has to be a number: a partial parse passes the range
        // checks downstream with a wrong value (`{"cycles_per_frame":2.5e6}`,
        // legal JSON, would be 2, ~120 cycles a second; `{"pc":1e3}` $0001;
        // `{"drive":"1x"}` 1).
        // `out` is written only on success: some callers ignore the return
        // value (`/disk`'s drive and slot).
        if (pos != s.size() || !(std::isdigit(static_cast<unsigned char>(s[0])) || s[0] == '-'))
            return false;
        out = v;
        return true;
    } catch (...) {
        return false;
    }
}

inline bool hexToBytes(const std::string& hex, std::vector<uint8_t>& out)
{
    if (hex.size() % 2) return false;
    std::vector<uint8_t> decoded;
    decoded.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        uint8_t hi, lo;
        if (!fromHex(hex[i], hi) || !fromHex(hex[i + 1], lo)) return false;
        decoded.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    out = std::move(decoded);
    return true;
}

inline std::string bytesToHex(const uint8_t* data, size_t n)
{
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0xF]);
        out.push_back(kHex[data[i] & 0xF]);
    }
    return out;
}

inline std::string jsonEscape(const std::string& in)
{
    std::string out;
    out.reserve(in.size() + 8);
    for (size_t i = 0; i < in.size(); ++i) {
        const auto c = static_cast<unsigned char>(in[i]);
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04X", c);
                    out += buf;
                } else if (c < 0x80) {
                    out.push_back(static_cast<char>(c));
                } else {
                    // Preserve valid UTF-8: escaping each byte as \u00XX
                    // changes the character (e.g. UTF-8 é becomes Ã©), so
                    // returned filenames no longer name the mounted file.
                    // Invalid filesystem bytes still need escaping to keep
                    // the whole response decodable.
                    const size_t len = c >= 0xC2 && c <= 0xDF ? 2 :
                                       c >= 0xE0 && c <= 0xEF ? 3 :
                                       c >= 0xF0 && c <= 0xF4 ? 4 : 0;
                    bool valid = len != 0 && len <= in.size() - i;
                    uint32_t cp = c & (len == 2 ? 0x1Fu : len == 3 ? 0x0Fu : 0x07u);
                    for (size_t k = 1; valid && k < len; ++k) {
                        const auto next = static_cast<unsigned char>(in[i + k]);
                        if ((next & 0xC0u) != 0x80u) valid = false;
                        else cp = (cp << 6) | (next & 0x3Fu);
                    }
                    const uint32_t minCp = len == 2 ? 0x80u : len == 3 ? 0x800u : 0x10000u;
                    valid = valid && cp >= minCp && cp <= 0x10FFFFu &&
                            !(cp >= 0xD800u && cp <= 0xDFFFu);
                    if (valid) {
                        out.append(in, i, len);
                        i += len - 1;
                        break;
                    }
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04X", c);
                    out += buf;
                }
        }
    }
    return out;
}

}  // namespace pom2::aijson

#endif  // POM2_AI_CONTROL_JSON_H
