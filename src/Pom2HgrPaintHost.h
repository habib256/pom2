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

// Pom2HgrPaintHost — POM2's implementation of the portable hgrpaint::
// IHgrPaintHost seam (see src/hgrpaint/, shared verbatim with POM1). Pokes
// route into main RAM under EmulationController::stateMutex(), the canvas
// render goes through a private scratch Memory + Apple2Display pair (the
// exact same NTSC pipeline as the live screen, so the editor canvas is
// pixel-identical to the emulator); files are read through fstream and
// written through the atomic commit (publishBytes / writeFileAtomic) or, for
// a PNG, pom2::writeRgbaPng (stb_image_write).
//
// The scratch Memory is never clocked, so its video-event log never
// publishes a frame — Apple2Display::render() on it always takes the fast
// single-state path, and the editor page bytes staged at $2000/$0400 are
// what gets painted.

#ifndef POM2_HGRPAINT_HOST_H
#define POM2_HGRPAINT_HOST_H

#include "IHgrPaintHost.h"      // hgrpaint/ on the include path

#include "PaintCardBatcher.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class Apple2Display;
class EmulationController;
class LeChatMauveCard;
class Memory;

class Pom2HgrPaintHost : public hgrpaint::IHgrPaintHost
{
public:
    explicit Pom2HgrPaintHost(EmulationController* emu);
    ~Pom2HgrPaintHost() override;
    bool nativeFilePickerAvailable() const override;
    bool pickFilePath(bool forSave, const std::string& title,
        const std::string& filterDesc, const std::string& extCsv,
        const std::string& defaultDir, const std::string& defaultName,
        std::string& outPath) override;

    void pokeByte(uint16_t addr, uint8_t value) override;
    void beginBatch() override;
    void endBatch() override;
    void setDisplayMode(bool grMode, bool page2) override;
    void renderHgrPage(const uint8_t* page8k, uint32_t* outRgba, bool mono,
                       bool grMode = false) override;
    bool loadImage(const std::string& path, uint16_t baseAddr, std::string& err) override;
    bool saveImage(const std::string& path, uint16_t baseAddr, int sizeBytes,
                   std::string& err) override;
    bool savePng(const std::string& path, const uint32_t* rgba,
                 int w, int h, std::string& err) override;
    // The sprite editor's raw/ASM exports, committed the way every other POM2
    // write-back commits (durable temp + rename) instead of the portable
    // default's plain rename.
    bool saveBytes(const std::string& path, const void* data, std::size_t size,
                   std::string& err) override;
    void* uploadTexture(void* tex, const void* rgba,
                        int w, int h, bool linear) override;
    void  destroyTexture(void* tex) override;
    ImTextureID textureToImTexture(void* tex) const override;

    // Canvas colour pipeline: MAME-NTSC / composite-medium / 4-bit / Chat Mauve.
    std::vector<std::string> canvasPipelines() const override;
    void setCanvasPipeline(int idx) override;
    int chatMauveCanvasPipeline() const override { return 3; }
    int  canvasPipeline() const override { return canvasPipe_; }
    // The PAL //e encoder's palette while the canvas is painted through it
    // and a palette pipeline (the three LUT ones); nullptr otherwise.
    const uint32_t* canvasBlockColours() const override;

    // File browser home: the ProDOS host folder (prodos_folder/) when present,
    // so a tagged save ("PIC#062000") lands straight in the synthesised ProDOS
    // volume — BLOAD-able by name at $2000 after a (re)mount.
    std::string browseDir() const override;
    // The Text tool's "With POM2" fonts: fonts/DejaVuSans(.Mono).ttf.
    std::vector<BundledFont> bundledFonts() const override;

    // ── DHGR extension (POM2-only, see IHgrPaintHost.h) ──────────────────────
    bool supportsDhgr() const override;
    void pokeAuxByte(uint16_t addr, uint8_t value) override;
    void setDisplayModeDhgr(bool page2) override;
    void renderDhgrPage(const uint8_t* aux8k, const uint8_t* main8k,
                        uint32_t* outRgba, bool mono) override;
    bool loadDhgrImage(const std::string& path, uint16_t baseAddr,
                       std::string& err) override;
    bool saveDhgrImage(const std::string& path, uint16_t baseAddr,
                       std::string& err) override;

    // ── DLGR extension ───────────────────────────────────────────────────────
    void renderDlgrPage(const uint8_t* aux1k, const uint8_t* main1k,
                        uint32_t* outRgba, bool mono) override;
    void setDisplayModeDlgr(bool page2) override;
    // Page Monitor: the video switches read under the state lock, and the
    // text pages through the scratch display with the machine's own font.
    bool liveVideo(LiveVideo& out) const override;
    bool takePinch(const ImVec2& min, const ImVec2& max, Pinch& out) override;
    bool supportsTextPages() const override { return true; }
    void renderTextPage(const uint8_t* main1k, const uint8_t* aux1k, bool col80,
                        bool altChar, uint32_t* outRgba, bool mono) override;
    bool saveDlgrImage(const std::string& path, uint16_t baseAddr,
                       std::string& err) override;

    // ── Text editor (textpaint/) ─────────────────────────────────────────────
    // The character sets are CharRomCatalog's rows (the toolbar's picker),
    // each read with Memory::loadCharRom — the decoders every other path uses
    // (CharRomDump.h) — into a private Memory, and its glyphs taken off the
    // scratch display's own text render: what the screen would draw.
    void setDisplayModeText(bool col80, bool page2) override;
    std::vector<CharSetInfo> characterSets() override;
    bool characterSetGlyphs(int set, bool altChar, CharSetGlyphs& out) override;
    void renderTextPageInSet(int set, const uint8_t* main1k, const uint8_t* aux1k,
                             bool col80, bool altChar, uint32_t* outRgba, bool mono) override;
    /// What the machine's generator is called: the catalogue name when the
    /// user picked one (empty otherwise) and the file it was read from — the
    /// import dialog's first row. MainWindow knows both; the Text editor's
    /// glue sets them before each draw. (Its national variant is read off its
    /// glyphs by the editor, never from these: a session load leaves them.)
    void setRunningCharSet(const std::string& catalogName, const std::string& path);
    /// The machine's screen, for liveVideo's `cardPicture` (whose picture its
    /// last render put on the monitor). Null: never a card picture.
    void setLiveDisplay(const Apple2Display* d) { liveDisplay_ = d; }
    bool textFlashPhase() const override;
    bool setAltCharSet(bool on) override;
    std::string takeDisplayNote() override;
    uint64_t machineRestarts() const override;
    HoldResult holdShownPage(int mode, bool page2, bool col80, uint64_t restartsAtArm,
                             std::string& why) override;
    // ONE hold for the whole host: the editor that armed it last owns it.
    const void* holdOwner() const override { return holdOwner_; }
    void setHoldOwner(const void* owner) override { holdOwner_ = owner; }

private:
    // PAGE2 for a page the editor wants SHOWN: 80STORE off first when it
    // would stop that (noted in displayNote_). State lock held.
    void selectShownPage(Memory& mem, bool page2);
    // Every page row's display switches, and the hold's: one function.
    void applyDisplayLocked(Memory& mem, int mode, bool page2, bool col80);
    bool showPage(int mode, bool page2, bool col80);   // lock + change by hand + apply; false = refused
    const void* holdOwner_ = nullptr;
    std::string displayNote_;
    // The scratch display takes set `set`'s glyphs (0 = the machine's).
    bool adoptCharSet(int set);
    std::unique_ptr<Memory> setRom_;       // the last catalogue set read, lazily
    int setRomLoaded_ = -1;
    int failedSet_ = -1;                   // the set that could not be read, until characterSets()
    std::string runningSetName_, runningSetPath_;
    const Apple2Display* liveDisplay_ = nullptr;   // setLiveDisplay

    // Stage the scratch soft switches for one of the three editor regimes and
    // render it. `page8k`/`aux8k` are page-relative editor bytes.
    enum class ScratchMode { Hgr, Gr, Dhgr, Dlgr, Text40, Text80 };
    void renderScratch(ScratchMode m, const uint8_t* main8k, const uint8_t* aux8k,
                       uint32_t* outRgba, bool mono);
    void ensureScratch();

    EmulationController* emu_;
    PaintCardBatcher writer_;              // begin/end/poke → one lock per batch
    PaintCardBatcher auxWriter_;           // same, for the DHGR aux plane

    // Offscreen render rig (lazy — built on first canvas render). IIe mode so
    // the same pair serves HGR, lo-res GR and DHGR.
    std::unique_ptr<Memory> scratch_;
    std::unique_ptr<Apple2Display> gfx_;
    // Standalone Chat Mauve card attached to the scratch display so the
    // "Le Chat Mauve RGB" canvas pipeline can decode (default COL140 mode);
    // inert for every other pipeline (the ChatMauve branches gate on the
    // HiResMode, not on the card's presence).
    std::unique_ptr<LeChatMauveCard> chatMauve_;
    ScratchMode scratchMode_ = ScratchMode::Hgr;
    bool scratchStaged_ = false;           // soft switches staged at least once
    bool nativePickerUnavailable_ = false; // distinguish failure from cancellation
    int canvasPipe_ = 0;                   // index into canvasPipelines()
    bool canvasPalEnc_ = false;            // the last canvas went through the PAL //e encoder
};

#endif // POM2_HGRPAINT_HOST_H
