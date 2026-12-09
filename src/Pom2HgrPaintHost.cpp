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

// Pom2HgrPaintHost — see Pom2HgrPaintHost.h.

#include "Pom2HgrPaintHost.h"
#include "Pom2Build.h"

#include "Apple2Display.h"
#include "AtomicFileReplace.h"
#include "CharRomCatalog.h"       // the Text editor's character sets
#include "EmulationController.h"
#include "HgrPaintModel.h"        // hgrpaint:: geometry constants
#include "LeChatMauveCard.h"
#include "MachineRestartEpoch.h"   // the editors' page hold lets go here
#include "Logger.h"
#include "Memory.h"
#include "NativeFileDialog.h"
#include "PalColourEncoder.h"     // the canvas's block colours on a PAL //e
#include "PinchZoom_ImGui.h"
#include "ResourcePaths.h"           // the bundled fonts
#include "textpaint/TextPageModel.h"   // the text page's cell layout

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>

#include "Pom2GL.h"

// The portable hgrpaint/ module only *declares* the stb entry points
// (HgrImageDecode.cpp calls stbi_load, savePng below calls stbi_write_png);
// the host app owns the single non-static implementation. MainWindow.cpp's
// copy is STB_IMAGE_STATIC (TU-internal, About-photo only), so this is the
// one that actually links against hgrpaint/.
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#  pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#  pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
// UTF-8 file names on Windows too (Utf8Path.h): stb converts them to UTF-16.
#define STBI_WINDOWS_UTF8
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
// UTF-8 file names on Windows too (Utf8Path.h): stb converts them to UTF-16.
#define STBIW_WINDOWS_UTF8
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include "Utf8Path.h"
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic pop
#endif

bool Pom2HgrPaintHost::nativeFilePickerAvailable() const
{
    return !nativePickerUnavailable_ && pom2::nativeFileDialogAvailable();
}

bool Pom2HgrPaintHost::pickFilePath(bool forSave, const std::string& title,
    const std::string& filterDesc, const std::string& extCsv,
    const std::string& defaultDir, const std::string& defaultName,
    std::string& outPath)
{
    (void)filterDesc;
    const auto result = pom2::nativeFileDialog(forSave, title, extCsv, defaultDir, defaultName, outPath);
    nativePickerUnavailable_ = result == pom2::FileDialogResult::Unavailable;
    return result == pom2::FileDialogResult::Selected;
}

namespace {

bool publishBytes(const std::string& path, const uint8_t* data, size_t size,
                  std::string& err)
{
    namespace fs = std::filesystem;
    // Unique per process AND per call. A fixed "<target>.pom2tmp" is the name
    // EVERY POM2 picks, and prepareTempPath lets a plain file there through on
    // purpose — so two instances saving one picture truncated each other's
    // temp and the later rename published the splice. See tempSiblingPath().
    const fs::path target(pom2::fsPath(path)), tmp = pom2::tempSiblingPath(target);
    std::error_code permEc;
    const auto perms = fs::status(target, permEc).permissions();
    const bool havePerms = !permEc;
    // The temp name is ours by construction; anything sitting on it is our own
    // debris or a plant that would redirect this write somewhere else (see
    // AtomicFileReplace.h). ofstream(trunc) follows a symlink like any open.
    std::error_code tmpEc;
    if (!pom2::prepareTempPath(tmp, tmpEc)) {
        err = "cannot use temp file " + pom2::utf8(tmp) + ": " + tmpEc.message();
        return false;
    }
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) { err = "cannot create " + pom2::utf8(tmp); return false; }
    out.write(reinterpret_cast<const char*>(data),
              static_cast<std::streamsize>(size));
    out.flush();
    out.close();
    if (!out) {
        err = "write failed (disk full?): " + pom2::utf8(tmp);
        fs::remove(tmp, permEc);
        return false;
    }
    std::error_code ec;
    if (havePerms) { fs::permissions(tmp, perms, ec); ec.clear(); }
    if (!pom2::replaceFileAtomic(tmp, target, ec)) {
        err = "cannot replace " + path + ": " + ec.message();
        fs::remove(tmp, permEc);
        return false;
    }
    return true;
}

// Opaque handle behind IHgrPaintHost's void* texture API.
struct GlTex {
    GLuint id = 0;
    int w = 0, h = 0;
    bool linear = false;
};

// Whether a batch writes any RAM byte at all ($C000 and up are dropped).
bool anyRamWrite(const PaintCardBatcher::Writes& w)
{
    for (const auto& aw : w)
        if (aw.first < 0xC000) return true;
    return false;
}

} // namespace

Pom2HgrPaintHost::Pom2HgrPaintHost(EmulationController* emu)
    : emu_(emu),
      // An empty batch (an editor action that changed nothing: a bracket
      // with no poke, an undo of nothing) is NOT a change by hand: it must
      // neither end an input recording nor add a replay barrier, so it
      // returns before the lock (bug hunt 2026-12-02, r5 textedit 7).
      writer_([this](const PaintCardBatcher::Writes& w) {
          if (!emu_ || !anyRamWrite(w)) return;
          auto st = emu_->lockState();
          emu_->noteChangedByHand();     // a Step Back must not silently undo the editor's write
          Memory& mem = st.memory();
          for (const auto& [addr, val] : w)
              if (addr < 0xC000) mem.writeRamUnchecked(addr, val);
      }),
      auxWriter_([this](const PaintCardBatcher::Writes& w) {
          if (!emu_ || !anyRamWrite(w)) return;
          auto st = emu_->lockState();
          emu_->noteChangedByHand();     // a Step Back must not silently undo the editor's write
          uint8_t* aux = st.memory().videoAuxDataMutable();  // the bank on screen, not the CPU's RamWorks bank
          for (const auto& [addr, val] : w)
              if (addr < 0xC000) aux[addr] = val;
      })
{
}

Pom2HgrPaintHost::~Pom2HgrPaintHost() = default;

// Pokes bypass the IIe paging switches on purpose (writeRamUnchecked / the
// raw aux bank): the editor edits a specific plane of a specific page, and
// must keep doing so even while the live machine has 80STORE/RAMWRT active.
void Pom2HgrPaintHost::pokeByte(uint16_t addr, uint8_t value) { writer_.poke(addr, value); }
void Pom2HgrPaintHost::pokeAuxByte(uint16_t addr, uint8_t value) { auxWriter_.poke(addr, value); }
void Pom2HgrPaintHost::beginBatch() { writer_.begin(); auxWriter_.begin(); }
void Pom2HgrPaintHost::endBatch()   { auxWriter_.end(); writer_.end(); }

// PAGE2 to the page the editor shows — and, when 80STORE would turn that
// write into an aux/main memory switch instead, 80STORE off first, SAID in
// the note the editors put in their status line. The rule is the model's
// (hgrpaint::pagePickNeeds80StoreOff: [B] Sather Table 8.7, IIe Technical
// Reference 80STORE); page 1 never needs it, a ][ / ][+ has no 80STORE.
// Called with the state lock held and unattributed access on.
void Pom2HgrPaintHost::selectShownPage(Memory& mem, bool page2)
{
    if (hgrpaint::pagePickNeeds80StoreOff(page2, mem.getDisplayState().eightyStore, mem.isIIE())) {
        mem.memWrite(0xC000, 0);                   // 80STORE off ($C000 write)
        displayNote_ = "80STORE switched off to show page 2";
    }
    mem.memWrite(page2 ? 0xC055 : 0xC054, 0);
}

std::string Pom2HgrPaintHost::takeDisplayNote()
{
    std::string n;
    n.swap(displayNote_);
    return n;
}

bool Pom2HgrPaintHost::textFlashPhase() const
{
    if (!emu_) return false;
    auto st = emu_->lockState();
    return Apple2Display::textFlashPhase(st.memory());
}

bool Pom2HgrPaintHost::setAltCharSet(bool on)
{
    if (!emu_) return false;
    auto st = emu_->lockState();
    Memory& mem = st.memory();
    if (!mem.isIIE()) return false;               // a ][ / ][+ has one character set
    emu_->noteChangedByHand();     // a Step Back must not silently undo the editor's write
    mem.setUnattributedAccess(true);
    mem.memWrite(on ? 0xC00F : 0xC00E, 0);         // ALTCHARSET on / off
    mem.setUnattributedAccess(false);
    return true;
}

// Flip the live machine's video soft switches so the on-screen picture
// follows the page the editor is editing — the same $C05x writes a program
// would perform. IIe-only latches (80COL, AN3/DHIRES) are switched off so a
// previous DHGR selection doesn't linger; Memory ignores them on a II+.
// ONE function for every page row and for the "Keep this page on screen"
// hold (holdShownPage), so a held page is put back exactly as it was picked.
// `mode` as hgrpaint::VideoPage numbers it: 0 HGR, 1 GR, 2 DHGR, 3 DLGR,
// 4 TEXT (`col80` for TEXT only). State lock held; the caller has checked
// canShowMode.
namespace {
// A ][ / ][+ has no double modes: nothing to show, and nothing to write.
bool canShowMode(const Memory& mem, int mode) { return !((mode == 2 || mode == 3) && !mem.isIIE()); }
} // namespace

void Pom2HgrPaintHost::applyDisplayLocked(Memory& mem, int mode, bool page2, bool col80)
{
    const bool dbl = (mode == 2 || mode == 3);
    mem.setUnattributedAccess(true);       // the editor's switches name no instruction
    mem.memWrite(mode == 4 ? 0xC051 : 0xC050, 0);   // TEXT / GRAPHICS
    mem.memWrite(0xC052, 0);                        // full screen (MIXED off)
    selectShownPage(mem, page2);                    // page select (80STORE)
    if (mode != 4)
        mem.memWrite((mode == 1 || mode == 3) ? 0xC056 : 0xC057, 0);   // LORES / HIRES
    if (mem.isIIE()) {
        const bool c80 = dbl || (mode == 4 && col80);
        mem.memWrite(c80 ? 0xC00D : 0xC00C, 0);     // 80COL
        mem.memWrite(dbl ? 0xC05E : 0xC05F, 0);     // AN3: DHIRES on for the double modes only
    }
    mem.setUnattributedAccess(false);
}

bool Pom2HgrPaintHost::showPage(int mode, bool page2, bool col80)
{
    if (!emu_) return false;
    auto st = emu_->lockState();
    // Nothing written, nothing "changed by hand": a refused pick must not
    // end an input recording nor add a replay barrier (r5 paint 2).
    if (!canShowMode(st.memory(), mode)) {
        displayNote_ = "This machine has no double hi-res / lo-res: the screen was left as it is";
        return false;
    }
    // Already on screen, every switch as the pick would set it: nothing to
    // write, and so no change by hand either — re-clicking the page shown
    // ended an input recording (bug hunt round 6).
    const Memory::DisplayState d = st.memory().getDisplayState();
    if (hgrpaint::pickAlreadyShown(mode, page2, col80, d.textMode, d.mixedMode, d.hiRes, d.page2,
                                   d.eightyCol, d.dhgr, d.eightyStore, st.memory().isIIE()))
        return true;
    emu_->noteChangedByHand();     // a Step Back must not silently undo the editor's write
    applyDisplayLocked(st.memory(), mode, page2, col80);
    return true;
}

void Pom2HgrPaintHost::setDisplayMode(bool grMode, bool page2) { showPage(grMode ? 1 : 0, page2, false); }
void Pom2HgrPaintHost::setDisplayModeDhgr(bool page2) { showPage(2, page2, true); }
void Pom2HgrPaintHost::setDisplayModeDlgr(bool page2) { showPage(3, page2, true); }

uint64_t Pom2HgrPaintHost::machineRestarts() const
{
    return pom2::machineRestartEpoch().load(std::memory_order_relaxed);
}

// The hold, under ONE lock: look, and write only on a loss. Its writes are
// the editor's like any other — a change by hand (noteChangedByHand,
// EmulationController.h:167): a replay barrier, so a Step Back does not
// cross them, and the end of an input recording or playback. So it does
// not act while one runs (it would end it behind the user's back), nor
// while the machine is stopped or a rewind scrub owns it — a stopped
// program flips nothing, and Step Back / Run Back run with the machine
// stopped (EmulationController.h:150-162) and restart the machine anyway
// (noteTimeJump → MachineRestartEpoch), which releases the hold.
hgrpaint::IHgrPaintHost::HoldResult Pom2HgrPaintHost::holdShownPage(int mode, bool page2, bool col80,
                                                                    uint64_t restartsAtArm,
                                                                    std::string& why)
{
    if (!emu_) { why = "no machine"; return HoldResult::Suspended; }
    auto st = emu_->lockState();
    Memory& mem = st.memory();
    // Every restart bumps the count under this same lock (the reset paths
    // and noteTimeJump all run with it held), so a restart between the
    // editor's check and this write cannot slip through (r5 paint 4).
    if (pom2::machineRestartEpoch().load(std::memory_order_relaxed) != restartsAtArm) {
        why = "the machine restarted";
        return HoldResult::Suspended;
    }
    if (!canShowMode(mem, mode)) {
        why = "this machine has no double hi-res / lo-res";
        return HoldResult::Suspended;
    }
    // Shown: not one write, whatever else holds (looked at first).
    const Memory::DisplayState d = mem.getDisplayState();
    if (hgrpaint::shownPageLoss(mode, page2, col80, d.textMode, d.hiRes, d.page2, d.eightyCol,
                                d.dhgr, d.eightyStore, mem.isIIE()) == hgrpaint::ShownPageLoss::None)
        return HoldResult::NotNeeded;
    if (emu_->rewindScrubbing()) { why = "a rewind scrub owns the machine"; return HoldResult::Suspended; }
    if (emu_->getMode() != EmulationController::Mode::Running) {
        why = "the machine is stopped";
        return HoldResult::Suspended;
    }
    if (emu_->inputJournalMode() != EmulationController::InputJournalMode::Off) {
        why = "an input recording or playback runs (a switch written by hand would end it)";
        return HoldResult::Suspended;
    }
    emu_->noteChangedByHand();
    applyDisplayLocked(mem, mode, page2, col80);
    displayNote_.clear();                         // the editor shows "Held on screen" instead
    return HoldResult::Applied;
}

bool Pom2HgrPaintHost::supportsDhgr() const
{
    // Read under the state lock like every other machine-state query here.
    // `isIIE()` is a profile-switch-time flag rather than live emulation
    // state, so the old unlocked read never misbehaved in practice — but it
    // was still a read racing `applyProfile`'s write, and the editors call
    // this from their per-frame paths (HgrPaintEditor.cpp:126, HgrPaintEditor_Layout.cpp:122 and :161), which
    // is exactly where an unsynchronised read is least visible. The cost is
    // one uncontended acquire: the worker only holds the lock for a
    // 4096-cycle slice at a time.
    //
    // Safe from the editors: MainWindow closes its own lock scope before
    // calling `render()` (MainWindow::render, MainWindow.cpp), so this never re-enters.
    if (!emu_) return false;
    auto st = emu_->lockState();
    return st.memory().isIIE();
}

// The ProDOS host-folder convention (`prodos_folder/`, same probe ladder as
// MainWindow's disk library): pictures saved there with their "#TTAAAA" tag
// appear in the synthesised ProDOS volume with the right type + load address
// on the next mount/boot of the host-folder HDV.
std::string Pom2HgrPaintHost::browseDir() const
{
    namespace fs = std::filesystem;
    std::error_code ec;
    for (const char* c : {"prodos_folder", "../prodos_folder", "../../prodos_folder"}) {
        if (!fs::is_directory(pom2::fsPath(c), ec)) continue;
        fs::path canon = fs::canonical(pom2::fsPath(c), ec);
        return ec ? std::string(c) : pom2::utf8(canon);
    }
    return {};
}

// The two text fonts every package carries (packaging/bundle.manifest:
// fonts/), found the way the UI finds them (ResourcePaths.h). Not the icon
// font: its code points are pictures, not letters.
std::vector<hgrpaint::IHgrPaintHost::BundledFont> Pom2HgrPaintHost::bundledFonts() const
{
    std::vector<BundledFont> out;
    const std::pair<const char*, const char*> fonts[] = {
        {"DejaVu Sans", "fonts/DejaVuSans.ttf"},
        {"DejaVu Sans Mono", "fonts/DejaVuSansMono.ttf"},
    };
    for (const auto& [name, rel] : fonts) {
        const std::string path = pom2::findResource(rel);
        if (path.empty()) continue;
        // Absolute and canonical: the same file as a font loaded by hand.
        std::error_code ec;
        const std::filesystem::path canon = std::filesystem::weakly_canonical(pom2::fsPath(path), ec);
        out.push_back({name, ec ? path : pom2::utf8(canon)});
    }
    return out;
}

// ── Offscreen canvas render ──────────────────────────────────────────────────
// A private, never-clocked Memory (IIe mode, so one rig serves HGR, lo-res GR
// and DHGR) + Apple2Display pair. Its cycle counter never advances, so its
// video-event log never publishes a frame: render() always takes the fast
// single-state renderInternal path over exactly the bytes staged below.

void Pom2HgrPaintHost::ensureScratch()
{
    if (scratch_) return;
    scratch_ = std::make_unique<Memory>();
    scratch_->setIIEMode(true);
    gfx_ = std::make_unique<Apple2Display>();
    gfx_->setAuxMemory(scratch_->auxData());
    chatMauve_ = std::make_unique<LeChatMauveCard>();
    gfx_->setChatMauveCard(chatMauve_.get());
    // AppleWin canvas pipeline: Monitor sub-mode — Tv's 50% previous-frame
    // blend would smear while painting (and depends on frame pacing the
    // never-clocked scratch doesn't have).
    gfx_->setAppleWinSubMode(Apple2Display::AppleWinSubMode::Monitor);
}

std::vector<std::string> Pom2HgrPaintHost::canvasPipelines() const
{
    // The two composite pipelines demodulate the real 14.318 MHz waveform —
    // they are what shows the DHGR NTSC-8-px import's extended colours.
    return { "NTSC (MAME)", "Composite medium", "4-bit sharp",
             "Le Chat Mauve RGB", "AppleWin NTSC (composite)",
             "OE composite (CPU)" };
}

void Pom2HgrPaintHost::setCanvasPipeline(int idx)
{
    canvasPipe_ = std::clamp(idx, 0, 5);
}

const uint32_t* Pom2HgrPaintHost::canvasBlockColours() const
{
    // The three LUT pipelines paint a solid block straight from the display's
    // composite palette (Apple2Display::compositePalette): on a PAL //e, the
    // encoder's. The RGB, AppleWin and OE ones never matched kGrPalette and
    // are left as they were.
    return (canvasPalEnc_ && canvasPipe_ >= 0 && canvasPipe_ <= 2)
               ? pom2::palenc::palette().data() : nullptr;
}

void Pom2HgrPaintHost::renderScratch(ScratchMode m, const uint8_t* main8k,
                                     const uint8_t* aux8k, uint32_t* outRgba,
                                     bool mono)
{
    ensureScratch();

    if (!scratchStaged_ || scratchMode_ != m) {
        const bool text  = (m == ScratchMode::Text40 || m == ScratchMode::Text80);
        const bool dbl   = (m == ScratchMode::Dhgr || m == ScratchMode::Dlgr ||
                            m == ScratchMode::Text80);
        const bool hires = (m == ScratchMode::Hgr || m == ScratchMode::Dhgr);
        scratch_->memWrite(text ? 0xC051 : 0xC050, 0);   // TEXT / GRAPHICS
        scratch_->memWrite(0xC052, 0);             // full screen
        scratch_->memWrite(0xC054, 0);             // page 1 (pages share layout)
        scratch_->memWrite(hires ? 0xC057 : 0xC056, 0);
        scratch_->memWrite(dbl ? 0xC00D : 0xC00C, 0);   // 80COL
        scratch_->memWrite((dbl && !text) ? 0xC05E : 0xC05F, 0);   // AN3 / double-res
        scratchMode_   = m;
        scratchStaged_ = true;
    }

    switch (m) {
    case ScratchMode::Hgr:
        for (int i = 0; i < hgrpaint::kHiresSize; ++i)
            scratch_->writeRamUnchecked(static_cast<uint16_t>(0x2000 + i), main8k[i]);
        break;
    case ScratchMode::Gr:
        // Lo-res: the first 1 KB of the editor page is the text/lo-res page.
        for (int i = 0; i < 0x400; ++i)
            scratch_->writeRamUnchecked(static_cast<uint16_t>(0x0400 + i), main8k[i]);
        break;
    case ScratchMode::Dhgr:
        for (int i = 0; i < hgrpaint::kHiresSize; ++i)
            scratch_->writeRamUnchecked(static_cast<uint16_t>(0x2000 + i), main8k[i]);
        std::memcpy(scratch_->auxDataMutable() + 0x2000, aux8k, hgrpaint::kHiresSize);
        break;
    case ScratchMode::Dlgr:
    case ScratchMode::Text80:
        for (int i = 0; i < 0x400; ++i)
            scratch_->writeRamUnchecked(static_cast<uint16_t>(0x0400 + i), main8k[i]);
        if (aux8k) std::memcpy(scratch_->auxDataMutable() + 0x0400, aux8k, 0x400);
        else       std::memset(scratch_->auxDataMutable() + 0x0400, 0xA0, 0x400);
        break;
    case ScratchMode::Text40:
        for (int i = 0; i < 0x400; ++i)
            scratch_->writeRamUnchecked(static_cast<uint16_t>(0x0400 + i), main8k[i]);
        break;
    }

    // Canvas look: the selected colour pipeline / white-phosphor mono (decay
    // 0 — no afterglow ghosting on erase). Deliberately independent of the
    // user's on-screen HiResMode so the canvas stays deterministic.
    Apple2Display::HiResMode colorMode = Apple2Display::HiResMode::ColorNTSC;
    switch (canvasPipe_) {
    case 1: colorMode = Apple2Display::HiResMode::ColorCompMedium;     break;
    case 2: colorMode = Apple2Display::HiResMode::ColorComp4Bit;       break;
    case 3: colorMode = Apple2Display::HiResMode::ChatMauveRGB;        break;
    case 4: colorMode = Apple2Display::HiResMode::ColorAppleWin;       break;
    case 5: colorMode = Apple2Display::HiResMode::ColorCompositeOECpu; break;
    default: break;
    }
    gfx_->setHiResMode(mono ? Apple2Display::HiResMode::MonoWhite : colorMode);
    // A PAL //e's colours come out of its own encoder (PalColourEncoder.h).
    // The scratch Memory is NTSC and must stay so (its timing is not the
    // machine's), so it takes the LIVE machine's answer, by the display's
    // own rule (Apple2Display::palEncoderFor → palenc::fittedTo), read under
    // the lock: the canvases and the Page Inspector show the screen's
    // colours on a PAL //e (bug hunt r5 palenc 1).
    if (emu_) {
        auto st = emu_->lockState();
        canvasPalEnc_ = Apple2Display::palEncoderFor(st.memory());
        gfx_->setPalEncoderOverride(canvasPalEnc_ ? 1 : 0);
    }
    gfx_->render(*scratch_);

    // Width adaptation: the renderHgrPage contract is a 280-wide buffer, but
    // the Chat Mauve HGR path paints at its native 560 dots (frame80) —
    // average each dot pair down. DHGR is 560-wide by contract.
    const int wantW = (m == ScratchMode::Dhgr || m == ScratchMode::Dlgr ||
                       m == ScratchMode::Text80)
                          ? 2 * hgrpaint::kHiresWidth
                          : hgrpaint::kHiresWidth;
    const uint32_t* src = gfx_->pixels();
    if (gfx_->width() == wantW) {
        std::copy(src, src + static_cast<size_t>(wantW) * gfx_->height(), outRgba);
    } else if (gfx_->width() == 2 * wantW) {
        for (int y = 0; y < gfx_->height(); ++y) {
            const uint32_t* in = src + static_cast<size_t>(y) * 2 * wantW;
            uint32_t* out = outRgba + static_cast<size_t>(y) * wantW;
            for (int x = 0; x < wantW; ++x) {
                const uint32_t a = in[2 * x], b = in[2 * x + 1];
                const uint32_t r  = (((a      ) & 0xFF) + ((b      ) & 0xFF)) >> 1;
                const uint32_t g  = (((a >>  8) & 0xFF) + ((b >>  8) & 0xFF)) >> 1;
                const uint32_t bl = (((a >> 16) & 0xFF) + ((b >> 16) & 0xFF)) >> 1;
                out[x] = 0xFF000000u | (bl << 16) | (g << 8) | r;
            }
        }
    } else {
        // Neither the contract width nor the 2× Chat Mauve one: the caller's
        // buffer is sized for `wantW` and there is no safe way to fill it, so
        // leave it untouched (the editor keeps the previous frame) and say so
        // once per width rather than silently painting nothing forever.
        static int warnedWidth = 0;
        if (warnedWidth != gfx_->width()) {
            warnedWidth = gfx_->width();
            pom2::log().warn("HgrPaint",
                "renderScratch: unexpected renderer width " +
                std::to_string(gfx_->width()) + " (expected " +
                std::to_string(wantW) + " or " + std::to_string(2 * wantW) +
                ") — canvas not updated");
        }
    }
}

void Pom2HgrPaintHost::renderHgrPage(const uint8_t* page8k, uint32_t* outRgba,
                                     bool mono, bool grMode)
{
    renderScratch(grMode ? ScratchMode::Gr : ScratchMode::Hgr,
                  page8k, nullptr, outRgba, mono);
}

void Pom2HgrPaintHost::renderDhgrPage(const uint8_t* aux8k, const uint8_t* main8k,
                                      uint32_t* outRgba, bool mono)
{
    renderScratch(ScratchMode::Dhgr, main8k, aux8k, outRgba, mono);
}

void Pom2HgrPaintHost::renderDlgrPage(const uint8_t* aux1k, const uint8_t* main1k,
                                      uint32_t* outRgba, bool mono)
{
    renderScratch(ScratchMode::Dlgr, main1k, aux1k, outRgba, mono);
}

bool Pom2HgrPaintHost::takePinch(const ImVec2& min, const ImVec2& max, Pinch& out)
{
    pom2::pinch::Gesture g;
    if (!pom2::pinchZoomTake(min, max, g)) return false;
    out.logScale = g.logScale;
    out.focal    = ImVec2(g.focal.x, g.focal.y);
    out.fit      = g.fit;
    return true;
}

bool Pom2HgrPaintHost::liveVideo(LiveVideo& out) const
{
    if (!emu_) return false;
    auto st = emu_->lockState();
    const Memory& mem = st.memory();
    const Memory::DisplayState d = mem.getDisplayState();
    out.text    = d.textMode;   out.mixed   = d.mixedMode;
    out.hires   = d.hiRes;      out.page2   = d.page2;
    out.col80   = d.eightyCol;  out.an3Off  = d.dhgr;
    out.store80 = d.eightyStore; out.altChar = d.altChar;
    out.iie     = mem.isIIE();
    // Read under the same lock its render() writes it under.
    out.cardPicture = liveDisplay_ && liveDisplay_->cardVideoOnScreen() != nullptr;
    return true;
}

void Pom2HgrPaintHost::renderTextPage(const uint8_t* main1k, const uint8_t* aux1k,
                                      bool col80, bool altChar, uint32_t* outRgba,
                                      bool mono)
{
    ensureScratch();
    // The machine's own character generator, so the monitor reads like the
    // screen (the scratch Memory never loads one). Copied under the lock:
    // a hot swap rewrites it in place.
    // The FLASH phase is the live machine's too: the scratch Memory is never
    // clocked, so left to its own clock it would never blink.
    bool phase = false;
    if (emu_) {
        auto st = emu_->lockState();
        scratch_->adoptCharRom(st.memory());
        scratch_->memWrite(st.memory().getDisplayState().an2 ? 0xC05D : 0xC05C, 0);   // its live bank
        phase = Apple2Display::textFlashPhase(st.memory());
    }
    gfx_->setFlashPhaseOverride(phase ? 1 : 0);
    scratch_->memWrite(altChar ? 0xC00F : 0xC00E, 0);
    renderScratch(col80 ? ScratchMode::Text80 : ScratchMode::Text40,
                  main1k, aux1k, outRgba, mono);
}

// ── Text editor ──────────────────────────────────────────────────────────────

void Pom2HgrPaintHost::setDisplayModeText(bool col80, bool page2) { showPage(4, page2, col80); }

namespace {
// The catalogue's real parts: every row but the two "Default (per profile)".
std::vector<const pom2::CharRomEntry*> charSetRows()
{
    std::vector<const pom2::CharRomEntry*> rows;
    for (const pom2::CharRomEntry& e : pom2::charRomCatalog())
        if (e.locale != pom2::CharRomLocale::ProfileDefault) rows.push_back(&e);
    return rows;
}
} // namespace

void Pom2HgrPaintHost::setRunningCharSet(const std::string& catalogName, const std::string& path)
{
    // Names only (the import dialog's rows): called before every draw.
    runningSetName_ = catalogName;
    runningSetPath_ = path;
}

std::vector<hgrpaint::IHgrPaintHost::CharSetInfo> Pom2HgrPaintHost::characterSets()
{
    failedSet_ = -1;   // a new list: every set may be tried again
    std::vector<CharSetInfo> out;
    CharSetInfo running;
    const std::string file = pom2::utf8(pom2::fsPath(runningSetPath_).filename());
    running.name = !runningSetName_.empty() ? runningSetName_
                 : file.empty() ? std::string("built-in glyphs") : file;
    running.file = runningSetPath_;
    running.present = running.running = true;
    if (emu_) {
        auto st = emu_->lockState();
        const Memory& mem = st.memory();
        running.altSet = mem.isIIE() && mem.charRom().size() >= 4096;
    }
    out.push_back(running);
    for (const pom2::CharRomEntry* e : charSetRows()) {
        CharSetInfo info;
        info.name = e->displayName;
        info.file = e->path;
        const std::string resolved = pom2::resolveCharRomPath(e->path);
        info.present = !resolved.empty();
        info.altSet = e->isIIeClass;
        info.running = !runningSetName_.empty()
            ? runningSetName_ == e->displayName
            : (info.present && e->bank == 0 && resolved == runningSetPath_);
        out.push_back(std::move(info));
    }
    return out;
}

bool Pom2HgrPaintHost::adoptCharSet(int set)
{
    ensureScratch();
    if (set <= 0) {
        if (!emu_) return false;
        auto st = emu_->lockState();
        scratch_->adoptCharRom(st.memory());
        // A dual-bank generator (an 8 KB international or French Touch part)
        // shows the bank AN2 selects: the live machine's (r5 textart 5).
        scratch_->memWrite(st.memory().getDisplayState().an2 ? 0xC05D : 0xC05C, 0);
        return true;
    }
    const auto rows = charSetRows();
    if (static_cast<std::size_t>(set) > rows.size()) return false;
    // A set that failed is not read again on every redraw (a flash phase
    // redraws the preview); characterSets() — a dialog opening — retries.
    if (set == failedSet_) return false;
    if (setRomLoaded_ != set) {
        const pom2::CharRomEntry& e = *rows[static_cast<std::size_t>(set - 1)];
        const std::string path = pom2::resolveCharRomPath(e.path);
        // A file read, but on a private Memory and with no lock held.
        auto m = std::make_unique<Memory>();
        m->setIIEMode(e.isIIeClass);
        if (path.empty() || !m->loadCharRom(path.c_str(), e.bank)) {
            failedSet_ = set;
            return false;
        }
        setRom_ = std::move(m);
        setRomLoaded_ = set;
    }
    scratch_->adoptCharRom(*setRom_);
    scratch_->memWrite(0xC05C, 0);   // a catalogue set: its first bank
    return true;
}

bool Pom2HgrPaintHost::characterSetGlyphs(int set, bool altChar, CharSetGlyphs& out)
{
    if (!adoptCharSet(set)) return false;
    // Codes 0-255 in the first 256 cells of a 40-column page, drawn in
    // monochrome by the scratch display: each cell's 7 x 8 dots are the
    // glyph exactly as the machine's screen paints it.
    std::array<uint8_t, textpaint::kPageBytes> page;
    page.fill(textpaint::kBlank);
    for (int code = 0; code < 256; ++code)
        page[static_cast<std::size_t>(textpaint::cellOffset(code % textpaint::kCols,
                                                            code / textpaint::kCols))] =
            static_cast<uint8_t>(code);
    scratch_->memWrite(altChar ? 0xC00F : 0xC00E, 0);
    gfx_->setFlashPhaseOverride(0);   // the FIRST phase: a stable shape for the table
    std::vector<uint32_t> rgba(static_cast<std::size_t>(hgrpaint::kHiresWidth) * hgrpaint::kHiresHeight, 0);
    renderScratch(ScratchMode::Text40, page.data(), nullptr, rgba.data(), /*mono=*/true);
    for (int code = 0; code < 256; ++code) {
        const int x0 = (code % textpaint::kCols) * textpaint::kCellW;
        const int y0 = (code / textpaint::kCols) * textpaint::kCellH;
        for (int r = 0; r < textpaint::kCellH; ++r) {
            uint8_t bits = 0;
            for (int c = 0; c < textpaint::kCellW; ++c) {
                const uint32_t px = rgba[static_cast<std::size_t>(y0 + r) * hgrpaint::kHiresWidth +
                                         static_cast<std::size_t>(x0 + c)];
                const uint32_t lum = std::max({px & 0xFFu, (px >> 8) & 0xFFu, (px >> 16) & 0xFFu});
                if (lum >= 0x80) bits = static_cast<uint8_t>(bits | (1u << c));
            }
            out.rows[static_cast<std::size_t>(code)][static_cast<std::size_t>(r)] = bits;
        }
    }
    out.lowercase = scratch_->charRomHasLowercase();
    out.altSet = scratch_->charRom().size() >= 4096;
    // The running machine's own set: an ALTCHARSET half only on a //e-class
    // machine (a //e dump on a ][+ has none to select).
    if (set == 0 && emu_) {
        auto st = emu_->lockState();
        out.altSet = out.altSet && st.memory().isIIE();
    }
    return true;
}

void Pom2HgrPaintHost::renderTextPageInSet(int set, const uint8_t* main1k, const uint8_t* aux1k,
                                           bool col80, bool altChar, uint32_t* outRgba, bool mono)
{
    if (!adoptCharSet(set)) {
        std::fill(outRgba, outRgba + static_cast<std::size_t>(col80 ? 2 : 1) * hgrpaint::kHiresWidth *
                               hgrpaint::kHiresHeight, 0xFF000000u);
        return;
    }
    gfx_->setFlashPhaseOverride(textFlashPhase() ? 1 : 0);   // in step with the screen
    scratch_->memWrite(altChar ? 0xC00F : 0xC00E, 0);
    renderScratch(col80 ? ScratchMode::Text80 : ScratchMode::Text40, main1k, aux1k, outRgba, mono);
}

bool Pom2HgrPaintHost::saveDlgrImage(const std::string& path, uint16_t baseAddr,
                                     std::string& err)
{
    if (!emu_) { err = "no emulator"; return false; }
    if (baseAddr > 0xC000 - 0x400) { err = "save address is not RAM"; return false; }
    std::vector<uint8_t> bytes(0x800);
    {
        auto st = emu_->lockState();
        const Memory& mem = st.memory();
        std::memcpy(bytes.data(),         mem.videoAuxData() + baseAddr, 0x400);
        std::memcpy(bytes.data() + 0x400, mem.data()    + baseAddr, 0x400);
    }
    return publishBytes(path, bytes.data(), bytes.size(), err);
}

// ── File I/O ─────────────────────────────────────────────────────────────────

bool Pom2HgrPaintHost::loadImage(const std::string& path, uint16_t baseAddr,
                                 std::string& err)
{
    if (!emu_) { err = "no emulator"; return false; }
    // `0xC000 - baseAddr` is unsigned: a base at or above the I/O page wraps to
    // a ~4 GB allocation instead of a rejection. No video page lives there.
    if (baseAddr >= 0xC000) { err = "load address is not RAM"; return false; }
    std::ifstream in(pom2::fsPath(path), std::ios::binary);
    if (!in) { err = "cannot open " + path; return false; }
    const size_t maxBytes = static_cast<size_t>(0xC000 - baseAddr);
    std::vector<char> bytes(maxBytes);
    in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<size_t>(in.gcount()));
    if (bytes.empty()) { err = "empty file"; return false; }
    const size_t n = bytes.size();
    auto st = emu_->lockState();
    emu_->noteChangedByHand();     // a Step Back must not silently undo the editor's write
    Memory& mem = st.memory();
    for (size_t i = 0; i < n; ++i)
        mem.writeRamUnchecked(static_cast<uint16_t>(baseAddr + i),
                              static_cast<uint8_t>(bytes[i]));
    return true;
}

bool Pom2HgrPaintHost::saveImage(const std::string& path, uint16_t baseAddr,
                                 int sizeBytes, std::string& err)
{
    if (!emu_) { err = "no emulator"; return false; }
    if (baseAddr >= 0xC000) { err = "save address is not RAM"; return false; }
    if (sizeBytes <= 0) sizeBytes = hgrpaint::kHiresSize;
    sizeBytes = std::min<int>(sizeBytes, 0xC000 - baseAddr);
    std::vector<uint8_t> bytes(static_cast<size_t>(sizeBytes));
    {
        auto st = emu_->lockState();
        std::memcpy(bytes.data(), st.memory().data() + baseAddr, bytes.size());
    }
    return publishBytes(path, bytes.data(), bytes.size(), err);
}

bool Pom2HgrPaintHost::loadDhgrImage(const std::string& path, uint16_t baseAddr,
                                     std::string& err)
{
    if (!emu_) { err = "no emulator"; return false; }
    if (baseAddr > 0xC000 - hgrpaint::kHiresSize) {
        err = "load address is not RAM"; return false;
    }
    std::ifstream in(pom2::fsPath(path), std::ios::binary);
    if (!in) { err = "cannot open " + path; return false; }
    const size_t required = 2 * static_cast<size_t>(hgrpaint::kHiresSize);
    std::vector<char> bytes(required);
    in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (static_cast<size_t>(in.gcount()) < required) {
        err = "not a 16 KB DHGR (A2FC) dump: " + path;
        return false;
    }
    auto st = emu_->lockState();
    emu_->noteChangedByHand();     // a Step Back must not silently undo the editor's write
    Memory& mem = st.memory();
    std::memcpy(mem.videoAuxDataMutable() + baseAddr, bytes.data(), hgrpaint::kHiresSize);
    for (int i = 0; i < hgrpaint::kHiresSize; ++i)
        mem.writeRamUnchecked(static_cast<uint16_t>(baseAddr + i),
                              static_cast<uint8_t>(bytes[hgrpaint::kHiresSize + i]));
    return true;
}

bool Pom2HgrPaintHost::saveDhgrImage(const std::string& path, uint16_t baseAddr,
                                     std::string& err)
{
    if (!emu_) { err = "no emulator"; return false; }
    if (baseAddr > 0xC000 - hgrpaint::kHiresSize) {
        err = "save address is not RAM"; return false;
    }
    std::vector<uint8_t> bytes(2 * static_cast<size_t>(hgrpaint::kHiresSize));
    {
        auto st = emu_->lockState();
        const Memory& mem = st.memory();
        std::memcpy(bytes.data(), mem.videoAuxData() + baseAddr, hgrpaint::kHiresSize);
        std::memcpy(bytes.data() + hgrpaint::kHiresSize, mem.data() + baseAddr,
                    hgrpaint::kHiresSize);
    }
    return publishBytes(path, bytes.data(), bytes.size(), err);
}

bool Pom2HgrPaintHost::savePng(const std::string& path, const uint32_t* rgba,
                               int w, int h, std::string& err)
{
    // rgba is top-down RGBA8, exactly what stbi_write_png expects with
    // stride = w*4.
    namespace fs = std::filesystem;
    const fs::path tmp = pom2::tempSiblingPath(pom2::fsPath(path));   // see publishBytes
    // Same rule as publishBytes: clear the temp name before writing through it.
    std::error_code tmpEc;
    if (!pom2::prepareTempPath(tmp, tmpEc)) {
        err = "cannot use temp file " + pom2::utf8(tmp) + ": " + tmpEc.message();
        return false;
    }
    if (stbi_write_png(pom2::utf8(tmp).c_str(), w, h, 4, rgba, w * 4) == 0) {
        err = "stbi_write_png failed (directory writable?)";
        std::error_code removeEc;
        fs::remove(tmp, removeEc);
        return false;
    }
    std::error_code ec;
    std::error_code permEc;
    const auto perms = fs::status(pom2::fsPath(path), permEc).permissions();
    if (!permEc) fs::permissions(tmp, perms, ec);
    ec.clear();
    if (!pom2::replaceFileAtomic(tmp, pom2::fsPath(path), ec)) {
        err = "cannot replace " + path + ": " + ec.message();
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool Pom2HgrPaintHost::saveBytes(const std::string& path, const void* data,
                                 std::size_t size, std::string& err)
{
    std::error_code ec;
    if (!pom2::writeFileAtomic(pom2::fsPath(path), data, size, ec)) {
        err = ec.message().empty() ? std::string("write failed") : ec.message();
        return false;
    }
    return true;
}

// ── GL texture plumbing ──────────────────────────────────────────────────────
// Same-size repeat uploads (the steady state at ~60 Hz while painting)
// sub-update the existing texture; only a dimension/filter change
// destroys-and-recreates.

void* Pom2HgrPaintHost::uploadTexture(void* tex, const void* rgba,
                                      int w, int h, bool linear)
{
    auto* t = static_cast<GlTex*>(tex);
    if (t && t->w == w && t->h == h && t->linear == linear) {
        glBindTexture(GL_TEXTURE_2D, t->id);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h,
                        GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        return t;
    }
    if (t) destroyTexture(t);
    t = new GlTex{0, w, h, linear};
    glGenTextures(1, &t->id);
    glBindTexture(GL_TEXTURE_2D, t->id);
    const GLint filt = linear ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filt);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filt);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    return t;
}

void Pom2HgrPaintHost::destroyTexture(void* tex)
{
    auto* t = static_cast<GlTex*>(tex);
    if (!t) return;
    if (t->id) glDeleteTextures(1, &t->id);
    delete t;
}

ImTextureID Pom2HgrPaintHost::textureToImTexture(void* tex) const
{
    auto* t = static_cast<GlTex*>(tex);
    return t ? (ImTextureID)(uintptr_t)t->id : (ImTextureID)0;
}
