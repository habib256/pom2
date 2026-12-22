// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "ExtendedPreview.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

namespace pom2
{
namespace
{
struct DocumentLimit {};
struct Services {
    const std::vector<uint8_t>* bytes = nullptr;
    unsigned budget = 4 * 1024 * 1024;
    size_t cursor = 0;
    unsigned char copy_buf[512]{};
    unsigned x = 0, y = 0;
    std::array<std::string, 21> lines;
    size_t fread(unsigned char* dst, size_t, size_t count, void*)
    {
        count = std::min(count, bytes->size() - cursor);
        std::copy_n(bytes->begin() + cursor, count, dst);
        cursor += count;
        return count;
    }
    int fseek(void*, long offset, int)
    {
        if (offset < 0 || size_t(offset) > bytes->size())
            return -1;
        cursor = size_t(offset);
        return 0;
    }
    static void memset(void* p, int c, size_t n)
    {
        std::memset(p, c, n);
    }
    static void memcpy(void* dst, const void* src, size_t n)
    {
        std::memmove(dst, src, n);
    }
    void gotoxy(unsigned col, unsigned row)
    {
        x = col;
        y = row;
    }
    void revers(unsigned) {}
    void cputc(char c)
    {
        if (!y || y > 21 || x >= 79)
            return;
        auto& line = lines[y - 1];
        if (line.size() <= x)
            line.resize(x + 1, ' ');
        line[x++] = c;
    }
};
// A2 File Cmd's own reader (third_party/a2fc-readers), as that program
// builds it: its fallthroughs are not judged by the -Werror build.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wshadow"
#endif
struct Document {
#include "../../third_party/a2fc-readers/docview_decode.h"
};
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
} // namespace
void previewWordProcessor(const std::vector<uint8_t>& b, const char* label, DiskFilePreview& out)
{
    out.format = label;
    if (b.size() >= 65536) {
        out.message = "This reader supports documents below 64 KiB.";
        return;
    }
    Document doc{};
    doc.a.bytes = &b;
    doc.sniff();
    doc.first_page();
    // Bank Street Writer is an American program: its @ is an @. The others
    // are French and store é, è, à, ù, ç in the places of { } @ | \\.
    doc.host_state.raw_ = std::strcmp(label, "Bank Street Writer") == 0;
    auto start = doc.host_starts[0];
    try {
        for (unsigned n = 0; n < 256; ++n) {
            doc.a.lines = {};
            doc.render_page(&start);
            unsigned last = 21;
            while (last && doc.a.lines[last - 1].empty())
                --last;
            // The reader passes a high-bit byte on as its low seven bits
            // (inverse text), so $81 arrives as a control byte and $FF as
            // DEL: keep only printable characters and tabs. A line break is
            // the adapter's own, never a byte inside a line.
            for (unsigned i = 0; i < last; ++i) {
                for (const char c : doc.a.lines[i])
                    if ((static_cast<unsigned char>(c) >= 0x20 && c != 0x7f) || c == '\t')
                        out.text += c;
                out.text += '\n';
            }
            if (doc.host_state.done_ & 2) {
                out.text.clear();
                out.message = "Invalid document offset.";
                return;
            }
            if (doc.host_state.done_ & 1)
                return;
            out.text += '\n';
            start = doc.host_state.next;
        }
    } catch (const DocumentLimit&) {
    }
    out.message = "Document preview limit reached.";
}
} // namespace pom2
