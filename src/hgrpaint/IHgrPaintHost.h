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

// Pom1 Apple 1 Emulator
// Copyright (C) 2000-2026 Verhille Arnaud
//
// HGR Paint portable module — the seam between the emulator-agnostic editor
// (HgrPaintEditor) and a host emulator (POM1 / POM2). The host owns the video
// RAM, the NTSC renderer and the file I/O; HgrPaintEditor owns the canvas,
// tools, undo and clipboard. Mirrors bench/IBenchHost.
//
// To port the HGR Paint editor to a new emulator: copy hgrpaint/ verbatim and
// implement one IHgrPaintHost (poke a byte, render an 8 KB page to RGBA, and the
// three file ops). No HgrPaintEditor change needed.
//
// External deps the host must provide (beyond ImGui + GL):
//   - IconsFontAwesome6.h on the include path (toolbar glyphs).
//   - stb_image.h + stb_image_write.h on the include path, and the STB_IMAGE*
//     _IMPLEMENTATION compiled once in the host (HgrImageDecode.cpp/the PNG
//     export use stb for the image-import + Save-PNG features).

#ifndef HGRPAINT_IHGRPAINT_HOST_H
#define HGRPAINT_IHGRPAINT_HOST_H

#include <array>
#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "HgrPaintModel.h"   // PageHold, ShownPageLoss (stepPageHold)
#include "imgui.h"   // ImTextureID for textureToImTexture()
#include "Utf8Path.h"

namespace hgrpaint {

// A ready-made sprite from the host's built-in library (POM1 ships the GEN2 HGR
// SCROLL-O-SPRITES catalogue under dev/lib/gen2/sprites/). `bytes` is row-major
// HGR (hRows rows × wBytes bytes/row, bit 0 = leftmost pixel) — exactly the
// layout hgrsprite::stamp expects, so the sprite editor drops it straight into
// its scratch page. Empty for a host with no such library (the default).
struct DevSprite {
    std::string name;
    int wBytes = 3, hRows = 16;
    std::vector<uint8_t> bytes;      // wBytes*hRows
    // Regime tag for the browser badge. ×1 = mono/artifact master (the bundled
    // catalogue); ×2 = doubled chosen-colour sprite (colour baked in the bytes).
    bool x2 = false;
    std::string colour;              // ×2 hue name (e.g. "Violet"); empty for ×1 / unknown
};
struct DevSpriteCategory {
    std::string name;
    std::vector<DevSprite> sprites;
};

class IHgrPaintHost {
public:
    virtual ~IHgrPaintHost() = default;

    // Poke one byte into the host's video RAM so strokes appear on the live
    // screen in real time. `addr` is an absolute CPU address (page base + offset).
    virtual void pokeByte(uint16_t addr, uint8_t value) = 0;

    // Optional bulk-write batching. Between beginBatch()/endBatch() the host MAY
    // coalesce the intervening pokeByte() writes into a single transaction (one
    // lock + one screen/snapshot update) instead of one per byte. Default = no-op,
    // so a host without batching still works unchanged. The editor brackets bulk
    // edits (fill, clear, paste, undo/redo, image apply) with these; interactive
    // freehand stays unbatched so it still appears live. Calls are not nested.
    virtual void beginBatch() {}
    virtual void endBatch() {}

    // Sync the host's LIVE display to the page/mode the editor is now editing:
    // grMode selects lo-res GR vs HIRES, page2 selects page 2 vs page 1. A POM1/
    // POM2 host flips its graphics soft switches (GRAPHICS + full screen + the
    // page + HIRES/lo-res) so the on-screen card follows the editor's HGR/HGR2/
    // GR/GR2 selector. Default no-op keeps the portable editor + headless/test
    // hosts unaffected (their canvas is rendered from the page bytes regardless).
    virtual void setDisplayMode(bool grMode, bool page2) { (void)grMode; (void)page2; }

    // Render an editor page into a kHiresWidth×kHiresHeight RGBA buffer through the
    // host's real video pipeline — the same renderer its screen uses, so the canvas
    // is pixel-identical to the emulator. `mono` selects a monochrome render for the
    // editor's mono preview; colour otherwise. `grMode=false` renders the bytes as an
    // 8 KB HIRES page ($2000-layout); `grMode=true` renders the first 1 KB as a
    // lo-res (GR) text page ($0400-layout, 40×48 16-colour blocks upscaled to the
    // same 280×192 canvas). `outRgba` holds at least kHiresWidth*kHiresHeight pixels
    // in GL_RGBA / GL_UNSIGNED_BYTE order.
    virtual void renderHgrPage(const uint8_t* page8k, uint32_t* outRgba, bool mono,
                               bool grMode = false) = 0;

    // Load a raw image dump from `path` into video RAM at absolute `baseAddr` (the
    // file's own length is loaded — an 8 KB HIRES page or a 1 KB lo-res page). Save
    // `sizeBytes` of video RAM at `baseAddr` to `path` (kHiresSize for HIRES, 0x400
    // for lo-res GR). Export the supplied RGBA image (w×h, top-down) to a PNG. Each
    // returns false + sets `err` on failure.
    virtual bool loadImage(const std::string& path, uint16_t baseAddr, std::string& err) = 0;
    virtual bool saveImage(const std::string& path, uint16_t baseAddr, int sizeBytes,
                           std::string& err) = 0;
    virtual bool savePng(const std::string& path, const uint32_t* rgba,
                         int w, int h, std::string& err) = 0;

    // Write an arbitrary byte blob the editors produce themselves (raw sprite
    // bytes, a generated .asm listing) through the host's own file-commit
    // policy. The default below is a portable sibling-temp + rename: the
    // previous contents of `path` survive a failed write, and the caller is
    // TOLD about it — a plain fopen("wb") truncated the user's file in place
    // and then reported "Saved" whatever fwrite/fclose returned (round-2 P2).
    // POM2 overrides it with its durable commit (fsync, then rename).
    virtual bool saveBytes(const std::string& path, const void* data,
                           std::size_t size, std::string& err)
    {
        namespace fs = std::filesystem;
        const fs::path target(pom2::fsPath(path)), tmp(pom2::fsPath(path + ".hgrtmp"));
        std::error_code ec;
        fs::remove(tmp, ec);            // our own name; clear any leftover
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            if (!f) { err = "cannot create " + pom2::utf8(tmp); return false; }
            if (size) f.write(static_cast<const char*>(data),
                              static_cast<std::streamsize>(size));
            f.close();
            if (!f) {
                err = "write failed (disk full?): " + pom2::utf8(tmp);
                fs::remove(tmp, ec);
                return false;
            }
        }
        fs::rename(tmp, target, ec);
        if (ec) {
            err = "cannot replace " + path + ": " + ec.message();
            std::error_code rm;
            fs::remove(tmp, rm);
            return false;
        }
        return true;
    }

    // Native OS file picker. Returns true and writes the chosen absolute path
    // into `outPath` when the host can show a native dialog (a desktop POM1/POM2
    // host wired to its OS picker); false -> the editor falls back to its own
    // built-in ImGui file browser (the default below, also taken on WASM or a
    // Linux box without zenity/kdialog). `extCsv` is a comma-separated extension
    // list WITHOUT dots, e.g. "png,jpg,bmp" or "hgr"; empty matches everything.
    // The default keeps the portable editor self-contained — it never names a
    // native dialog itself.
    virtual bool pickFilePath(bool forSave,
                              const std::string& title,
                              const std::string& filterDesc,
                              const std::string& extCsv,
                              const std::string& defaultDir,
                              const std::string& defaultName,
                              std::string& outPath)
    {
        (void)forSave; (void)title; (void)filterDesc; (void)extCsv;
        (void)defaultDir; (void)defaultName; (void)outPath;
        return false;
    }

    // True when the host can pop an OS-native picker right now. Lets the editor
    // tell the two false-returns of pickFilePath apart: when this is true a false
    // return means the user CANCELLED, so the editor must NOT fall back to the
    // built-in ImGui browser (jarring to switch UIs mid-pick). When this is false
    // (default: WASM, or Linux without zenity/kdialog) pickFilePath is never
    // available and the ImGui browser is the only path.
    virtual bool nativeFilePickerAvailable() const { return false; }

    // Initial directory the file browser (native picker AND the ImGui fallback)
    // should open in on first use. Empty (the default) = the portable editor
    // falls back to the process CWD, keeping it standalone for POM2. POM1's host
    // returns the writable sdcard/HGR/ folder so painted pages round-trip with
    // the microSD SD CARD OS. Mirrors IBenchHost::browseDir().
    virtual std::string browseDir() const { return {}; }

    // Fonts the host ships with itself, offered by the Paint editor's Text
    // tool under "With POM2" (name shown, path read). Empty (the default):
    // the section is not shown. POM2 lists its DejaVu Sans and Sans Mono,
    // never the icon font.
    struct BundledFont { std::string name; std::string path; };
    virtual std::vector<BundledFont> bundledFonts() const { return {}; }

    // The host's built-in HGR sprite library, grouped by category, or empty when
    // the host ships none (the default). POM1 parses dev/lib/gen2/sprites/*.asm;
    // the sprite editor shows a browser so you can drop a ready-made sprite into
    // the canvas. Called rarely (the editor caches the result), so a host MAY
    // parse files on demand here.
    virtual std::vector<DevSpriteCategory> devSprites() { return {}; }

    // Texture lifecycle — the HOST owns the graphics backend, so the portable
    // editor never names GL/GLFW/SDL/Metal. The editor hands over RGBA8 (w*h,
    // top-down) and draws the returned opaque handle via
    //   ImGui::Image(host->textureToImTexture(handle), ...);
    // so the host can translate the handle into whatever ImTextureID its
    // graphics backend expects (GLuint for OpenGL, id<MTLTexture> pointer for
    // Metal, etc. — see PomRenderer::asImTextureID).
    //
    // uploadTexture: pass tex==nullptr to create; reuse the returned handle
    // for follow-up uploads. The host MAY destroy + recreate internally when
    // the dimensions change (matches the historical glTexImage2D semantics).
    // `linear` selects bilinear filtering vs crisp nearest. Default no-op
    // impls let a headless/test host link without any graphics backend.
    virtual void* uploadTexture(void* tex, const void* rgba,
                                int w, int h, bool linear)
    { (void)tex; (void)rgba; (void)w; (void)h; (void)linear; return nullptr; }
    virtual void  destroyTexture(void* tex) { (void)tex; }

    // Translate an opaque texture handle into the ImTextureID accepted by
    // ImGui::Image / AddImage. Default: bit-cast the pointer through
    // uintptr_t (correct for backends whose ImTextureID *is* the texture
    // pointer, e.g. Metal's id<MTLTexture>); the GL implementation overrides
    // to return the underlying GLuint instead.
    virtual ImTextureID textureToImTexture(void* tex) const
    { return (ImTextureID)(uintptr_t)tex; }

    // ── Canvas colour pipeline — POM2 addition ──────────────────────────────
    // A host may offer several colour render pipelines for the canvas (POM2:
    // MAME-NTSC / composite-medium / 4-bit sharp / Le Chat Mauve RGB). The
    // editor shows a selector when more than one is offered; the mono preview
    // toggle is independent. Defaults keep single-pipeline hosts unchanged.
    virtual std::vector<std::string> canvasPipelines() const { return {"NTSC"}; }
    virtual void setCanvasPipeline(int idx) { (void)idx; }
    virtual int  canvasPipeline() const { return 0; }
    virtual int chatMauveCanvasPipeline() const { return -1; }
    // The 16 colours the last colour canvas painted a solid GR / DHGR block
    // with, when they are not the NTSC table (kGrPalette): POM2 on a PAL //e,
    // whose canvas takes the machine's own PAL encoder (PalColourEncoder.h).
    // ABGR like the canvas (R the lowest byte). nullptr: kGrPalette. The DHGR
    // fringing overlay compares the canvas against these — against
    // kGrPalette on a PAL //e it outlined every coloured pixel (bug hunt
    // round 6).
    virtual const uint32_t* canvasBlockColours() const { return nullptr; }

    // ── DHGR extension (Apple IIe double hi-res) — POM2 addition ────────────
    // DHGR interleaves TWO 8 KB planes: the AUX byte supplies the left 7 dots
    // of each 14-dot cell, the MAIN byte the right 7 (560 dots/line, 140
    // colour pixels of 4 dots each). A host with an auxiliary bank returns
    // true from supportsDhgr() and implements the five methods below; the
    // defaults keep aux-less hosts (POM1's Apple-1 GEN2 card) unchanged — the
    // editor then hides its DHGR page entries.
    virtual bool supportsDhgr() const { return false; }

    // Poke one byte into the AUX plane of video RAM (absolute CPU address,
    // same $2000-$5FFF window as main). Coalesced by begin/endBatch exactly
    // like pokeByte.
    virtual void pokeAuxByte(uint16_t addr, uint8_t value)
    { (void)addr; (void)value; }

    // Sync the live display to DHGR on the given page (GRAPHICS + full screen
    // + HIRES + 80COL + AN3/DHIRES on). The non-DHGR setDisplayMode is
    // expected to switch those two extra latches back off.
    virtual void setDisplayModeDhgr(bool page2) { (void)page2; }

    // Render an aux+main page pair through the host's real DHGR pipeline into
    // a 560×192 RGBA buffer (2*kHiresWidth × kHiresHeight pixels).
    virtual void renderDhgrPage(const uint8_t* aux8k, const uint8_t* main8k,
                                uint32_t* outRgba, bool mono)
    { (void)aux8k; (void)main8k; (void)outRgba; (void)mono; }

    // Load / save a DHGR image dump at `baseAddr` (main-plane base, $2000 or
    // $4000) in A2FC order: AUX 8 KB first, then MAIN 8 KB (16 KB total).
    // Each returns false + sets `err` on failure.
    virtual bool loadDhgrImage(const std::string& path, uint16_t baseAddr,
                               std::string& err)
    { (void)path; (void)baseAddr; err = "DHGR is not supported by this host"; return false; }
    virtual bool saveDhgrImage(const std::string& path, uint16_t baseAddr,
                               std::string& err)
    { (void)path; (void)baseAddr; err = "DHGR is not supported by this host"; return false; }

    // ── DLGR extension (Apple IIe double lo-res) — POM2 addition ────────────
    // 80×48 blocks over an aux+main text-page pair (aux 1 KB first). Render
    // paints 560×192 RGBA; save dumps the 2 KB pair. Loading goes through
    // pokeByte/pokeAuxByte (the editor skips the screen holes itself).
    virtual void renderDlgrPage(const uint8_t* aux1k, const uint8_t* main1k,
                                uint32_t* outRgba, bool mono)
    { (void)aux1k; (void)main1k; (void)outRgba; (void)mono; }
    virtual void setDisplayModeDlgr(bool page2) { (void)page2; }

    // ── Page Monitor (read-only, PageMonitorView) ─────────────────────────
    // The machine's video switches, read with no side effect, so a pane can
    // follow the page on screen or the page not displayed.
    struct LiveVideo {
        bool text = true, mixed = false, hires = false, page2 = false;
        bool col80 = false, an3Off = false, store80 = false, altChar = false;
        bool iie = false;
        // A card's own picture is on the monitor this frame (a Videoterm
        // under TEXT + AN0, an UltraTerm, a VidHD): the Apple's text page is
        // not shown whatever the switches say. False on a host with no such
        // card or that cannot tell.
        bool cardPicture = false;
    };
    virtual bool liveVideo(LiveVideo& out) const { (void)out; return false; }
    // Render a 1 KB text page (+ its aux half in 80 columns) through the
    // host's own text pipeline: 280 wide in 40 columns, 560 in 80.
    virtual bool supportsTextPages() const { return false; }
    virtual void renderTextPage(const uint8_t* main1k, const uint8_t* aux1k,
                                bool col80, bool altChar, uint32_t* outRgba, bool mono)
    { (void)main1k; (void)aux1k; (void)col80; (void)altChar; (void)outRgba; (void)mono; }
    virtual bool saveDlgrImage(const std::string& path, uint16_t baseAddr,
                               std::string& err)
    { (void)path; (void)baseAddr; err = "DLGR is not supported by this host"; return false; }

    // ── Text editor (textpaint/) — POM2 addition ───────────────────────────
    // The live display to the TEXT page the Text editor edits: TEXT on,
    // the page, 80COL as asked (IIe-only latches; a ][+ host ignores them).
    virtual void setDisplayModeText(bool col80, bool page2) { (void)col80; (void)page2; }
    // The character generators a picture can be converted for. Entry 0 is
    // the one the running machine shows now; the others are the dumps the
    // host knows of, present or not (an absent one is listed so the user
    // sees what could be there). Empty: the host offers no choice.
    struct CharSetInfo {
        std::string name;          // the catalogue's name
        std::string file;          // where it is looked for (roms/...)
        bool present = false;      // the dump was found
        bool running = false;      // this is what the machine shows now
        bool altSet  = false;      // a //e-class part: it has an ALTCHARSET half
    };
    virtual std::vector<CharSetInfo> characterSets() { return {}; }
    // Set `set`'s 256 glyphs as the screen draws them with ALTCHARSET
    // `altChar` (8 rows a code, dot c in bit c, 1 = lit; inverse codes
    // dark-on-lit, flashing ones in their first phase), and whether it has
    // lower case. False when the set cannot be read.
    struct CharSetGlyphs {
        std::array<std::array<uint8_t, 8>, 256> rows{};
        bool lowercase = false;
        bool altSet = false;
    };
    // Set 0's glyphs are also how the Text editor learns the NATIONAL
    // variant the machine draws (the accented letters a French, German or
    // UK generator puts at up to nine ASCII positions): it fingerprints them
    // (textpaint/TextPageModel.h nationalSetFromGlyphs), so a host owes no
    // name for its generator. An unknown generator is None: an accented key
    // is refused by name, and an ASCII key is typed at its own code — which
    // shows whatever the generator draws there (a redrawn position shows its
    // letter, not the key).
    virtual bool characterSetGlyphs(int set, bool altChar, CharSetGlyphs& out)
    { (void)set; (void)altChar; (void)out; return false; }
    // The machine's FLASH phase now (true = flashing codes shown inverted
    // from their first phase), so a page drawn here blinks in step with the
    // screen. A host whose renderTextPage already draws its own phase, or
    // has none, keeps the default.
    virtual bool textFlashPhase() const { return false; }
    // Set (or clear) the //e's ALTCHARSET switch ($C00F / $C00E). False when
    // the machine has no alternate set (a ][ / ][+) or the host cannot.
    virtual bool setAltCharSet(bool on) { (void)on; return false; }
    // What the last setDisplayMode* call had to change beyond the page the
    // editor asked for (today: "80STORE switched off to show page 2"), once;
    // empty when nothing. The editors put it in their status line.
    virtual std::string takeDisplayNote() { return {}; }
    // The editors' "Keep this page on screen" (hgrpaint::PageHold). A count
    // that moves when the machine is reset or jumps in time (a profile
    // switch, a session or snapshot load, a rewind, Step Back): the hold
    // lets go then. A host that cannot tell keeps 0 — and cannot hold.
    virtual uint64_t machineRestarts() const { return 0; }
    // Under ONE lock: if page `mode` (VideoPage numbering; `col80` for TEXT)
    // is not on screen AND the machine runs free, redo its pick. Never a
    // write when it is shown (NotNeeded). Suspended + `why` when the
    // machine is stopped, scrubbed, recording or replaying host input.
    enum class HoldResult : uint8_t { NotNeeded, Applied, Suspended };
    // `restartsAtArm` = machineRestarts() when the hold was armed: compared
    // under the host's lock, so a restart racing the editor's check is
    // never overridden.
    virtual HoldResult holdShownPage(int mode, bool page2, bool col80, uint64_t restartsAtArm,
                                     std::string& why)
    {
        (void)mode; (void)page2; (void)col80; (void)restartsAtArm;
        why = "this host cannot hold a page";
        return HoldResult::Suspended;
    }
    // ONE hold per host (two editors holding two pages would flip the
    // screen every frame between them): the editor that arms it takes it,
    // and the other's hold lets go, visibly (stepPageHold).
    virtual const void* holdOwner() const { return nullptr; }
    virtual void setHoldOwner(const void* owner) { (void)owner; }
    // renderTextPage, drawn with set `set`'s glyphs instead of the machine's.
    virtual void renderTextPageInSet(int set, const uint8_t* main1k, const uint8_t* aux1k,
                                     bool col80, bool altChar, uint32_t* outRgba, bool mono)
    {
        if (set == 0) renderTextPage(main1k, aux1k, col80, altChar, outRgba, mono);
    }

    // Two-finger pinch zoom (touchpad, touch screen; POM2 also maps Ctrl+wheel
    // to it). Asked once a frame by a zoomable canvas, from inside the ImGui
    // window it draws in, with its rect in screen coordinates: true hands it
    // this frame's gesture — `logScale` = ln(factor), > 0 zooms in; `focal`
    // = the point to zoom about; `fit` = back to fit (macOS two-finger double
    // tap). A host with no pinch source keeps the default.
    struct Pinch {
        float  logScale = 0.0f;
        ImVec2 focal{0.0f, 0.0f};
        bool   fit = false;
    };
    virtual bool takePinch(const ImVec2& min, const ImVec2& max, Pinch& out)
    { (void)min; (void)max; (void)out; return false; }
};

// The editors' "Keep this page on screen" — armPageHold, releasePageHold
// and stepPageHold — live in HgrPaintModel.h as templates over the host, so
// page_monitor_policy pins them with a fake host and no ImGui.

// The tick's tooltip, one wording for both editors.
inline constexpr const char* kKeepOnScreenTip =
    "Keep this page on screen: POM2 re-applies the display switches each frame\n"
    "while this is ticked; the program's own page flips are overridden.\n"
    "Only when the page has left the screen (no write while it is shown), and\n"
    "only while the machine runs freely (not stopped, not rewinding, no input\n"
    "recording or playback). One page at a time: ticking it in the other\n"
    "editor releases this one. Off at every launch, and released at once by a\n"
    "reset, a profile switch, a session or snapshot load, a rewind or Step\n"
    "Back, or by closing or HIDING the window (a tab behind another, collapsed,\n"
    "kiosk): it lives with the visible window.";

// A pinch over the current ImGui window, as rungs of a discrete zoom ladder:
// one rung per ×1.25 of gesture, the remainder kept in `acc` (reset when the
// direction turns). `steps` = rungs to climb (< 0: down), `at` = the point to
// zoom about; `fit` = the host asked for "back to fit". False: no pinch here.
inline bool pinchLadder(IHgrPaintHost* host, float& acc, int& steps, ImVec2& at, bool& fit)
{
    steps = 0;
    fit = false;
    IHgrPaintHost::Pinch pg;
    const ImVec2 wmin = ImGui::GetWindowPos();
    const ImVec2 wmax(wmin.x + ImGui::GetWindowSize().x, wmin.y + ImGui::GetWindowSize().y);
    if (!host || !host->takePinch(wmin, wmax, pg)) return false;
    fit = pg.fit;
    at = pg.focal;
    constexpr float kStepLog = 0.22314355f;                     // ln(1.25)
    if ((pg.logScale > 0.0f) != (acc > 0.0f)) acc = 0.0f;
    acc += pg.logScale;
    steps = static_cast<int>(acc / kStepLog);                   // toward zero
    acc -= static_cast<float>(steps) * kStepLog;
    return true;
}

} // namespace hgrpaint

#endif // HGRPAINT_IHGRPAINT_HOST_H
