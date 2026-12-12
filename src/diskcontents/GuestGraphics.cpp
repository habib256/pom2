// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "ExtendedPreview.h"
#include "M6502.h"
#include "hgrpaint/HgrConvert.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>

namespace pom2
{
namespace
{
namespace fanta
{
#include "../../third_party/a2fc-readers/fanta/image.inc"
}
namespace take
{
#include "../../third_party/a2fc-readers/take1/image.inc"
}
namespace magician
{
#include "../../third_party/a2fc-readers/gmagic/image.inc"
}
using Bytes = std::vector<uint8_t>;
struct Invalid {};
struct Limit {};
// The reader owns a private CPU, RAM and stack. Its file services only see the
// selected byte vector or a sibling resolved by the current catalog.
struct ReaderMachine final : Memory::ForeignBus {
    Memory memory;
    M6502 cpu{&memory};
    std::array<uint8_t, 65536> ram{};
    unsigned instructions = 40000000;
    ReaderMachine()
    {
        memory.setForeignBus(this);
        cpu.setDiagnostics(false);
        cpu.setCpuMode(M6502::CpuMode::NMOS);
        cpu.setStatusRegister(0x24);
    }
    uint8_t read(uint16_t a) override
    {
        return ram[a];
    }
    void write(uint16_t a, uint8_t v) override
    {
        ram[a] = v;
    }
    unsigned word(unsigned a) const
    {
        return ram.at(a) | (unsigned(ram.at(a + 1)) << 8);
    }
    unsigned longWord(unsigned a) const
    {
        return word(a) | (word(a + 2) << 16);
    }
    void putWord(unsigned a, unsigned v)
    {
        ram.at(a) = v;
        ram.at(a + 1) = v >> 8;
    }
    void copy(unsigned a, const uint8_t* src, size_t n)
    {
        if (a > ram.size() || n > ram.size() - a)
            throw Invalid{};
        if (n)
            std::copy_n(src, n, ram.begin() + a);
    }
    void ax(unsigned v)
    {
        cpu.setAccumulator(v);
        cpu.setXRegister(v >> 8);
    }
    void carry(bool set)
    {
        cpu.setStatusRegister((cpu.getStatusRegister() & ~1u) | unsigned(set));
    }
    template <class Hook> void call(unsigned entry, Hook hook)
    {
        cpu.setStackPointer(0xfd);
        putWord(0x1fe, 0xffef);
        cpu.setProgramCounter(entry);
        while (cpu.getProgramCounter() != 0xfff0) {
            if (!instructions--)
                throw Limit{};
            if (cpu.isHalted())
                throw Invalid{};
            hook(cpu.getProgramCounter());
            cpu.step();
        }
    }
    void call(unsigned entry)
    {
        call(entry, [](unsigned) {});
    }
    void frame(unsigned base, int ms, DiskFilePreview& out)
    {
        if (base != 0x2000 && base != 0x4000)
            throw Invalid{};
        if (out.frameDelayMs.size() >= 4096)
            throw Limit{};
        out.width = 280;
        out.height = 192;
        if (out.frameDelayMs.empty()) {
            out.animation.resize(280 * 192);
            hgrpaint::hgrRenderPageRgb(ram.data() + base, out.animation.data());
        } else {
            out.hgrFrames.insert(out.hgrFrames.end(), ram.begin() + base, ram.begin() + base + 8192);
        }
        out.frameDelayMs.push_back(ms);
    }
};
std::string nearby(const std::string& path, const std::string& leaf)
{
    if (leaf.empty() || leaf == "." || leaf == ".." || leaf.find_first_of("/\\") != leaf.npos ||
        leaf.find('\0') != leaf.npos)
        throw Invalid{};
    return path.substr(0, path.find_last_of('/') + 1) + leaf;
}
void fantavision(ReaderMachine& m, const Bytes& b, const std::string& path, const ReadPreviewSibling& sibling,
                 DiskFilePreview& out)
{
    if (b.size() <= 512 || b.size() > 9216)
        throw Invalid{};
    m.copy(fanta::origin, fanta::code, sizeof fanta::code);
    m.copy(0x8000, b.data(), b.size());
    m.putWord(fanta::fv_movie, 0x8000);
    m.putWord(fanta::fv_len, unsigned(b.size()));
    m.call(fanta::fv_check);
    if (m.cpu.getAccumulator())
        throw Invalid{};
    auto leaf = path.substr(path.find_last_of('/') + 1);
    auto comma = leaf.find(',');
    const auto backdrop = comma != leaf.npos                  ? leaf.substr(comma + 1)
                          : leaf.size() > 2 && leaf[1] == '.' ? leaf.substr(2)
                                                              : "";
    if (!backdrop.empty()) {
        Bytes data;
        if (sibling && sibling(nearby(path, backdrop), data)) {
            // [D] A2FileCmd v1.0 docs/FANTAVISION-FORMAT.md: 8192 or 8184
            // bytes; a same-name file that is no page is not the backdrop.
            if (data.size() == 8192 || data.size() == 8184) {
                m.copy(0x6000, data.data(), data.size());
                m.ram[fanta::fv_bdrop] = 1;
            } else if (comma != leaf.npos) {
                out.message = "Not a backdrop: " + backdrop;
                return;
            }
        } else if (comma != leaf.npos) {
            out.message = "Missing backdrop: " + backdrop;
            return;
        }
    }
    m.ram[fanta::fv_count] = 1;
    m.call(fanta::fv_begin);
    unsigned speed = b[0] & 7, steps = speed ? 1u << (speed - 1) : 8;
    unsigned count = std::max<unsigned>(1, m.ram[fanta::fv_frames]) * steps;
    const bool forever = (b[1] & 15) == 0;
    out.animationPlays = forever ? 0 : 1;
    m.call(fanta::fv_first);
    m.frame(unsigned(m.ram[fanta::fv_shown]) << 8, 0, out);
    uint64_t cumulativeCycles = 0;
    for (unsigned i = 1;; ++i) {
        m.call(fanta::fv_next);
        if (m.cpu.getAccumulator()) break;
        m.call(fanta::fv_timing);
        // A2FC waits before switching the screen page. The work to prepare
        // this picture is the time the previous picture remains visible.
        auto before = (cumulativeCycles + 511) / 1023;
        cumulativeCycles += m.longWord(fanta::fv_orig);
        out.frameDelayMs.back() = int((cumulativeCycles + 511) / 1023 - before);
        if (forever && i == count) break;
        m.frame(unsigned(m.ram[fanta::fv_shown]) << 8, 0, out);
    }
}
void takeOne(ReaderMachine& m, const Bytes& b, const std::string& path, const ReadPreviewSibling& sibling,
             DiskFilePreview& out)
{
    m.copy(take::origin, take::code, sizeof take::code);
    for (unsigned i = 0xfe00; i <= 0xfe06; ++i)
        m.ram[i] = 0x60; // RTS after each host service.
    m.ram[take::t1_front] = 0x20;
    const auto movie = path.substr(path.find_last_of('/') + 1);
    out.animationPlays = 1;
    m.putWord(take::t1_sound_seed, 0xace1);
    uint64_t serviceCycles = 0, lastShownMs = 0;
    const auto nowMs = [&] { return (m.memory.getCycleCounter() + serviceCycles + 511) / 1023; };
    const auto finishFrame = [&] {
        if (!out.frameDelayMs.empty() && out.frameDelayMs.back() >= 0)
            out.frameDelayMs.back() = int(nowMs() - lastShownMs);
    };
    const auto show = [&](unsigned base) {
        finishFrame();
        lastShownMs = nowMs();
        m.frame(base, 0, out);
    };
    const auto monitorWait = [](unsigned a) {
        unsigned n = a ? a : 256;
        return (5 * n * n + 27 * n + 26) / 2;
    };
    std::string missing;
    m.call(take::t1_play, [&](unsigned pc) {
        if (pc == take::t1_load || pc == take::t1_mload) {
            const Bytes* data = &b;
            Bytes other;
            if (pc == take::t1_mload) {
                if (movie.size() > 23)
                    throw Invalid{};
                m.ram[take::t1_name] = uint8_t(movie.size());
                m.copy(take::t1_name + 1, reinterpret_cast<const uint8_t*>(movie.data()), movie.size());
            } else {
                unsigned n = m.ram[take::t1_name];
                if (n > 23)
                    throw Invalid{};
                std::string leaf;
                for (unsigned i = 0; i < n; ++i)
                    leaf += char(m.ram[take::t1_name + 1 + i] & 127);
                if (!sibling || !sibling(nearby(path, leaf), other)) {
                    missing = leaf;
                    m.cpu.setAccumulator(1);
                    m.carry(true);
                    return;
                }
                data = &other;
            }
            unsigned dest = m.word(take::t1_dest);
            if (dest < 0x8000 || dest > 0xb000 || data->size() > 0xb000 - dest ||
                data->size() > m.word(take::t1_max))
                throw Invalid{};
            m.copy(dest, data->data(), data->size());
            m.putWord(take::t1_len, unsigned(data->size()));
            m.cpu.setAccumulator(0);
            m.carry(false);
        } else if (pc == take::t1_wait) {
            // The original player rounds the residual delay to 256-cycle units.
            serviceCycles += std::min<uint64_t>(65535, (uint64_t(m.longWord(take::t1_hold)) + 128) / 256) * 256;
        } else if (pc == take::t1_show) {
            show(unsigned(m.cpu.getAccumulator()) << 8);
        } else if (pc == take::t1_delay || pc == take::t1_tick) {
            show(unsigned(m.ram[take::t1_front]) << 8);
            if (pc == take::t1_delay) serviceCycles += monitorWait(m.cpu.getAccumulator());
        } else if (pc == take::t1_fc) {
            unsigned kind = m.cpu.getAccumulator(), parameter = m.cpu.getXRegister();
            if (kind == 0 && !out.frameDelayMs.empty()) out.frameDelayMs.back() = -1;
            if (kind == 1) serviceCycles += parameter * monitorWait(141);
            if (kind == 2) {
                m.cpu.setAccumulator((parameter & 31) % 18);
                m.cpu.setProgramCounter(take::t1_sound_cycles);
            }
        }
    });
    finishFrame();
    if (m.cpu.getStatusRegister() & 1) {
        if (!missing.empty())
            out.message = "Missing companion: " + missing;
        throw Invalid{};
    }
}
void graphicsMagician(ReaderMachine& m, const Bytes& b, unsigned pictures, DiskFilePreview& out)
{
    constexpr unsigned api = 0x1000, selected = 0x1080, path = 0x10a0, note = 0x1100, file = 0x1400;
    constexpr unsigned traps = 0xf800;
    m.copy(magician::origin, magician::code, sizeof magician::code);
    unsigned offsets[] = {46, 48, 54, 52, 74, 80, 100};
    for (unsigned i = 0; i < std::size(offsets); ++i) {
        m.putWord(api + offsets[i], traps + i);
        m.ram[traps + i] = 0x60;
    }
    m.putWord(api + 6, path);
    m.putWord(api + 12, 0x1200);
    m.putWord(api + 90, 0x1160);
    m.putWord(api + 92, note);
    m.putWord(api + 94, selected);
    m.ram[selected] = 'P';
    m.ram[selected + 17] = 6;
    m.ram[path] = 'P';
    m.putWord(magician::cstack, 0xbf00);
    m.ax(api);
    size_t pos = 0;
    const auto pop = [&](unsigned n) {
        unsigned a = m.word(magician::cstack);
        if (a + n > 65536)
            throw Invalid{};
        m.putWord(magician::cstack, a + n);
        return a;
    };
    m.call(magician::_plugin_entry, [&](unsigned pc) {
        if (pc < traps || pc >= traps + 7)
            return;
        unsigned ax = m.cpu.getAccumulator() | (m.cpu.getXRegister() << 8);
        switch (pc - traps) {
        case 0:
            pop(2);
            pos = 0;
            m.ax(file);
            break;
        case 1: {
            unsigned a = pop(6), n = m.word(a);
            if (ax != file || m.word(a + 2) != 1 || m.word(a + 4) != note || n > 80 || pos > b.size())
                throw Invalid{};
            n = unsigned(std::min<size_t>(n, b.size() - pos));
            if (n)
                m.copy(note, b.data() + pos, n);
            pos += n;
            m.ax(n);
            break;
        }
        case 2: {
            unsigned a = pop(6);
            pos = m.longWord(a);
            m.ax(pos > b.size() ? 65535 : 0);
            break;
        }
        case 3:
            m.ax(0);
            break;
        case 4:
            m.frame(0x2000, -1, out); // N advances the original picture collection.
            m.ax(out.frameDelayMs.size() < pictures ? 'N' : 27);
            break;
        case 5: {
            unsigned a = m.word(pop(2)), n = 0;
            while (ax + n < 65536 && m.ram[ax + n] && n < 80)
                ++n;
            if (n >= 80 || ax + n >= 65536 || a + n >= 65536)
                throw Invalid{};
            std::memmove(m.ram.data() + a, m.ram.data() + ax, n + 1);
            m.ax(a);
            break;
        }
        case 6:
            m.ax((ax & 127) == 27 || (ax & 127) == 8 || (ax & 127) == 21);
            break;
        }
    });
}
} // namespace
bool previewGuestGraphic(unsigned type, unsigned aux, const std::string& name, const Bytes& b,
                         const std::string& path, const ReadPreviewSibling& sibling, DiskFilePreview& out)
{
    if (type != 6 || b.empty() || b.size() > 65535)
        return false;
    bool take = name.rfind("MV.", 0) == 0 && (!aux || aux == 0x8029);
    bool fanta = aux == 0x8400 && b.size() > 512 && b.size() <= 9216;
    bool gm = name.size() > 7 && name.compare(name.size() - 7, 7, ".GMAGIC") == 0;
    // Walk the drawing commands to recognize unnamed BINs and count independent
    // pictures. This also lets the reader advance to every picture exactly once.
    unsigned pictures = 0;
    if (!take && !fanta && (aux == 0x4000 || gm)) {
        size_t at = 0;
        while (at < b.size() && pictures < 255) {
            unsigned first = b[at] >> 4;
            if (first != 2 && first != 4 && first != 6 && first != 8 && first != 10)
                break;
            bool start = false, line = false, draw = false;
            while (at < b.size() && b[at]) {
                unsigned c = b[at++], op = c >> 4, arg = c & 15;
                if ((op == 2 || op == 4) && arg < 8)
                    continue;
                if ((op == 3 || op == 5 || op == 6) && !arg && at < b.size()) {
                    ++at;
                    continue;
                }
                if ((op == 1 || op == 8 || op == 10 || op == 12 || op == 14) && arg < 2 &&
                    at + 2 <= b.size() && b[at] + 256 * arg < 280 && b[at + 1] < 192) {
                    start |= op == 8;
                    line |= op == 10;
                    draw |= op == 10 || op == 12 || op == 14;
                    at += 2;
                    continue;
                }
                at = b.size();
                break;
            }
            if (at >= b.size() || !draw || (line && !start))
                break;
            ++pictures;
            ++at;
        }
    }
    gm |= pictures > 0;
    if (!take && !fanta && !gm)
        return false;
    out.format = take ? "Take 1" : fanta ? "Fantavision" : "Graphics Magician";
    auto m = std::make_unique<ReaderMachine>();
    try {
        if (take)
            takeOne(*m, b, path, sibling, out);
        else if (fanta)
            fantavision(*m, b, path, sibling, out);
        else
            graphicsMagician(*m, b, pictures, out);
        if (out.frameDelayMs.empty() && out.message.empty())
            throw Invalid{};
    } catch (const Invalid&) {
        out.animation.clear();
        out.hgrFrames.clear();
        out.frameDelayMs.clear();
        if (out.message.empty())
            out.message = "Invalid or incomplete picture.";
    } catch (const Limit&) {
        out.message = "Preview limit reached.";
        out.animationPlays = 1;
    }
    if (out.frameDelayMs.size() == 1) {
        out.rgba = std::move(out.animation);
        out.frameDelayMs.clear();
    }
    return true;
}
} // namespace pom2
