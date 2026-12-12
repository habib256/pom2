// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "ExtendedPreview.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

namespace pom2
{
namespace
{
// Pointers, not references, so a reader can be value-initialized whole
// (readDocument): a nested aggregate initializer of these large readers
// crashed MSVC (C1001 on the Windows CI, 2026-12-12).
struct LegacyReader {
    const std::vector<uint8_t>* source = nullptr;
    DiskFilePreview* out = nullptr;
    struct Metadata {
        unsigned type, aux;
        const char* name;
    } metadata;
    std::size_t rt_off = 0;
    unsigned rt_col = 0, rt_pos = 0, rt_len = 0;
    bool rt_bad = false, rt_cancel = false, rt_dos = false;
    unsigned char rt_line[255]{};

    struct Services {
        Metadata* selected;
        unsigned char copy_buf[512]{};
        template <size_t N, class... Args> void sprintf(char (&buf)[N], const char* fmt, Args... args)
        {
            std::snprintf(buf, N, fmt, args...);
        }
        int fseek(LegacyReader* reader, long offset, int)
        {
            if (offset < 0 || size_t(offset) > reader->source->size())
                return -1;
            reader->rt_off = size_t(offset);
            return 0;
        }
        size_t fread(unsigned char* dst, size_t, size_t count, LegacyReader* reader)
        {
            count = std::min(count, reader->source->size() - reader->rt_off);
            std::copy_n(reader->source->begin() + reader->rt_off, count, dst);
            reader->rt_off += count;
            return count;
        }
    } rt_api{&metadata};
    LegacyReader* rt_file = this;
    int ferror(LegacyReader*) const
    {
        return 0;
    }
    int rt_get()
    {
        return rt_off < source->size() ? (*source)[rt_off++] : -1;
    }
    void rt_invalid()
    {
        rt_bad = true;
        rt_cancel = true;
    }
    void rt_put(unsigned char c)
    {
        if (out->text.size() >= 512 * 1024) {
            rt_cancel = true;
            return;
        }
        if (c == 13 || c == 10) {
            out->text += '\n';
            rt_col = 0;
        } else {
            out->text += c >= 32 && c < 127 ? char(c) : '?';
            ++rt_col;
        }
    }
    void rt_spaces(unsigned n)
    {
        while (n-- && !rt_cancel)
            rt_put(' ');
    }
};
// The readers are A2 File Cmd's own C (third_party/a2fc-readers), kept as
// that program builds them: their layout and names are not first-party, so
// the -Werror build does not judge them (GCC: misleading indentation,
// fallthrough, a local named like a member).
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wshadow"
#endif
#define RT_FORMAT 1
struct PascalText : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 2
struct ScAssembler : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 3
struct Merlin : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 4
struct Lisa2 : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 5
struct Gutenberg : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 6
struct Teach : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 7
struct NewsPanel : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 8
struct NewsPage : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 9
struct MultiScribe : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 10
struct AppleWriter : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 11
struct MagicWindow : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 12
struct Lisa3 : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 13
struct Lisa4 : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 14
struct PfsWrite : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 15
struct PfsFile : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 16
struct PfsPlan : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 17
struct WordPerfect : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 18
struct MouseWrite : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 19
struct BankStreetFiler : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#define RT_FORMAT 20
struct Multiplan : LegacyReader {
#include "../../third_party/a2fc-readers/retro_decode.h"
};
#undef RT_FORMAT
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

template <class Reader>
void readDocument(const std::vector<uint8_t>& bytes, unsigned type, unsigned aux, const std::string& name,
                  const char* label, DiskFilePreview& result)
{
    // Value-initialized: every scratch table zero, as each guest overlay is
    // on load. On the heap, as some readers' tables are large.
    const auto reader = std::make_unique<Reader>();
    reader->source = &bytes;
    reader->out = &result;
    reader->metadata = {type, aux, name.c_str()};
    result.format = label;
    reader->rt_decode();
    if (reader->rt_bad) {
        result.text.clear();
        result.message = "Invalid or incomplete document.";
    } else if (reader->rt_cancel)
        result.message = "Showing the first 512 KiB of text.";
}
} // namespace

bool previewLegacyDocument(const std::string& fs, unsigned type, unsigned aux, const std::string& name,
                           const std::vector<uint8_t>& b, DiskFilePreview& out)
{
    using Decoder = decltype(&readDocument<PascalText>);
    Decoder decode = nullptr;
    const char* label = nullptr;
    const auto select = [&](Decoder fn, const char* title) {
        decode = fn;
        label = title;
    };
    const auto ends = [&](const std::string& suffix) {
        return name.size() >= suffix.size() &&
               name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    const auto word = [&](size_t i) { return unsigned(b[i]) | (unsigned(b[i + 1]) << 8); };
    if (fs == "Gutenberg" && (type == ' ' || type == 'L'))
        select(readDocument<Gutenberg>, "Gutenberg");
    else if (fs == "Pascal" && type == 3)
        select(readDocument<PascalText>, "Apple Pascal TEXT");
    else if (fs != "ProDOS" && fs != "DOS")
        return false;
    else if (type == 3 && fs == "ProDOS")
        select(readDocument<PascalText>, "Apple Pascal TEXT");
    else if (type == 0x50 && aux == 0x5445)
        select(readDocument<Teach>, "Teach (data fork)");
    else if (type == 0x16 && aux == 1)
        select(readDocument<PfsFile>, "PFS:File");
    else if (type == 0x16 && aux == 2)
        select(readDocument<PfsWrite>, "PFS:Write");
    else if (type == 0x16 && aux == 4)
        select(readDocument<PfsPlan>, "PFS:Plan");
    else if (type == 0xa0 && !aux)
        select(readDocument<WordPerfect>, "WordPerfect");
    else if ((type == 0xf1 || type == 6) && !aux && b.size() >= 28 && b[0] == 'M' && b[1] == 'W')
        select(readDocument<MouseWrite>, "MouseWrite");
    else if ((type == 6 || type == 0xf4) && b.size() >= 8 && word(0) == 0xe708 && word(2) == 0 &&
             word(4) == 0x10d6 && word(6) == 1)
        select(readDocument<Multiplan>, "Multiplan 1.06");
    else if (type == 6 && b.size() >= 10 &&
             std::equal(b.begin(), b.begin() + 10, "AFILER 1.0",
                        [](uint8_t a, char c) { return a == (uint8_t(c) | 128); }))
        select(readDocument<BankStreetFiler>, "Bank Street Filer");
    else if (type == 6 && aux == 0x4000 && name.rfind("PN.", 0) == 0)
        select(readDocument<NewsPanel>, "Newsroom panel");
    else if (type == 6 && aux == 0x98a5 && name.rfind("PG.", 0) == 0)
        select(readDocument<NewsPage>, "Newsroom page");
    else if ((type == 4 || type == 0x0b || type == 6) && b.size() >= 9 && word(0) == 0x1980 && word(4) == 1)
        select(readDocument<MultiScribe>, "MultiScribe");
    else if (type == 6 && ends(".MW") && b.size() >= 256 && b[0] == 0x8d)
        select(readDocument<MagicWindow>, "Magic Window");
    else if (type == 4 && b.size() >= 4 && (b[0] & 127) == '.') {
        std::string command{char((b[1] & 127) | 32), char((b[2] & 127) | 32)};
        for (auto known : {"lm", "lj", "rm", "rj", "pm", "cj", "fj", "ff"})
            if (command == known)
                select(readDocument<AppleWriter>, "Apple Writer");
    } else if ((type == 4 || type == 6) && (ends(".S") || ends(".ASM")) && !b.empty() && b[0] >= 128)
        select(readDocument<Merlin>, "Merlin / ED-ASM");
    else if (type == 0xfa && aux >= 0x4000 && aux < 0x6000 && b.size() >= 16 && word(2) >= 16 &&
             word(2) < b.size())
        select(readDocument<Lisa4>, "LISA 8/16");
    else if ((type == 0xfa || type == 6) && aux >= 0x1000 && aux < 0x4000 && b.size() >= 4 &&
             !(word(2) & 7) && word(2) <= 4096 && word(0) && b.size() == 4 + word(0) + word(2))
        select(readDocument<Lisa3>, "LISA v3");
    else if ((type == 0xf4 || fs == "DOS") && b.size() >= 7 && word(0) == 0x1800)
        select(readDocument<Lisa2>, "LISA v2");
    else if ((type == 0xfa || type == 6) && b.size() >= 4 && b[0] >= 4 && b[0] <= b.size() && !b[b[0] - 1]) {
        readDocument<ScAssembler>(b, type, aux, name, "S-C Assembler", out);
        if (out.message.empty())
            return true;
        out = {};
    }
    if (!decode)
        return false;
    decode(b, type, aux, name, label, out);
    return true;
}
} // namespace pom2
