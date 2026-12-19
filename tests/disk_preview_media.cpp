// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "diskcommander/DiskFilePreview.h"
#include "ProDOSDiskFs.h"
#include "Dos33DiskFs.h"
#include "ProDOSImageFile.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

void checkPreviewMedia(const char* path)
{
    using namespace pom2;
    std::ifstream input(path, std::ios::binary);
    std::vector<uint8_t> image((std::istreambuf_iterator<char>(input)), {});
    prodosfs::ImageFile layout;
    prodosfs::ProDOSDisk disk;
    std::vector<uint8_t> blocks;
    std::string error;
    if (!prodosfs::readImageFile(image, ".2mg", layout, blocks, error) ||
        !disk.open(std::move(blocks), error, true))
        throw std::runtime_error(error);
    const auto preview = [&](const std::string& member) {
        prodosfs::Entry entry;
        std::vector<uint8_t> bytes;
        if (!disk.readFile("DEMO/" + member, bytes, &entry, error))
            throw std::runtime_error(member + " " + error);
        auto p = previewCatalogFile("ProDOS", entry.fileType, entry.auxType, member, bytes,
                                    [&](const std::string& sibling, std::vector<uint8_t>& data) {
                                        return disk.readFile("DEMO/" + sibling, data, nullptr, error);
                                    });
        if (!p.message.empty() || (p.text.empty() && p.rgba.empty() && p.animation.empty()))
            throw std::runtime_error(member + " " + p.format + " " + p.message);
        return p;
    };
    const auto picture = [&](const char* file, int w, int h) {
        auto p = preview(file);
        if (p.width != w || p.height != h || p.rgba.size() != size_t(w * h))
            throw std::runtime_error(std::string(file) + " dimensions " + std::to_string(p.width) + "x" +
                                     std::to_string(p.height));
        return p;
    };
    const auto text = [&](const char* file, const char* expected) {
        if (preview(file).text.find(expected) == std::string::npos)
            throw std::runtime_error(std::string(file) + " missing " + expected);
    };
    text("PROGRAMS/HELLO.BA3", "LISTED BY BASLIST");
    picture("PICTURES/CARDS/LORES.DGR", 40, 48);
    picture("PICTURES/CARDS/DLORES.DGR", 80, 48);
    picture("PICTURES/CARDS/HGR.RLE", 280, 192);
    picture("PICTURES/CARDS/MOVIEMAKER.SHP", 280, 192);
    picture("PICTURES/ESCHERWATER.MAC", 576, 720);
    picture("PICTURES/APPLE.PRINTSHOP", 88, 52);
    picture("FONTS.SHAPES/BOLD.SET", 128, 54);
    preview("FONTS.SHAPES/MGTK.FONT");
    preview("FONTS.SHAPES/SC.SHIP2.SHAPE");
    const auto raw = picture("PICTURES/CARDS/DHGR.RAW", 560, 192);
    const auto packed = picture("PICTURES/CARDS/PAINT816", 560, 192);
    if (raw.rgba != packed.rgba)
        throw std::runtime_error("816/Paint differs from DHGR.RAW");
    const auto hires = picture("PICTURES/CARDS/HGR.RLE", 280, 192);
    for (const char* file : {"LZ4FH", "PACKFOT"}) {
        auto p = preview(std::string("PICTURES/CARDS/") + file);
        if (p.rgba != hires.rgba)
            throw std::runtime_error(std::string(file) + " differs from HGR.RLE");
    }
    // A2FileCmd XL 1.0 gmagic_ref.render / fantavision_ref.Player.play
    // generated the independent 8192-byte pages, normalized through POM2's
    // HGR renderer. FNV-1a over RGBA words covers every visible pixel.
    const auto fingerprint = [](const uint32_t* pixels, unsigned count = 280 * 192) {
        uint64_t hash = 14695981039346656037ull;
        for (unsigned i = 0; i < count; ++i) {
            hash ^= pixels[i];
            hash *= 1099511628211ull;
        }
        return hash;
    };
    auto house = preview("PICTURES/HOUSE.GMAGIC");
    if (house.width != 280 || house.height != 192 ||
        fingerprint(house.animation.empty() ? house.rgba.data() : house.animation.data()) !=
            0xbc0d66b58cc2a1c5ull)
        throw std::runtime_error("Graphics Magician frame differs from reference");
    picture("PICTURES/PH.SUNSET", 140, 72);
    text("DOCUMENTS/LETTER", "A2 FILE CMD");
    text("DOCUMENTS/MEMO.BANKSTREET", "BANK STREET WRITER");
    text("DOCUMENTS/LETTRE.EPISTOLE", "Seconde page.");
    text("DOCUMENTS/NOTE.PAPYRUS", "Page deux.");
    text("DOCUMENTS/BUDGET.VC", "2+3*4  =  20");
    const auto budget = preview("DOCUMENTS/BUDGET.VC");
    const auto& b15 = budget.cells.at({15, 1});
    if (b15.value != "20" || b15.formula != "2+3*4" || budget.cells.at({15, 0}).value != "2+3*4" ||
        budget.tableRows < 15 || budget.worksheetColumns < 2 || budget.cells.at({6, 1}).value != "32.10" ||
        budget.cells.at({2, 0}).value != "=========" || budget.cells.at({4, 3}).value != "1300.00")
        throw std::runtime_error("VisiCalc grid coordinates or formula/value mismatch");
    // A2FileCmd XL 1.0, tools/visicalc_ref.py: cell_text(load(BUDGET.VC), c, r).
    // Compare visible contents without alignment padding, which the UI supplies.
    struct ExpectedCell { unsigned row, column; const char* text; };
    const ExpectedCell reference[] = {
        {1, 0, "A2 FILE C"},
        {1, 1, "MD VISICA"},
        {1, 2, "LC DEMO"},
        {2, 0, "========="},
        {2, 1, "========="},
        {2, 2, "========="},
        {2, 3, "========="},
        {3, 0, "ITEM"},
        {3, 1, "JAN"},
        {3, 2, "FEB"},
        {3, 3, "TOTAL"},
        {4, 0, "RENT"},
        {4, 1, "650.00"},
        {4, 2, "650.00"},
        {4, 3, "1300.00"},
        {5, 0, "FOOD"},
        {5, 1, "231.50"},
        {5, 2, "198.25"},
        {5, 3, "429.75"},
        {6, 0, "PHONE"},
        {6, 1, "32.10"},
        {6, 2, "41.00"},
        {6, 3, "73.10"},
        {7, 0, "---------"},
        {7, 1, "---------"},
        {7, 2, "---------"},
        {7, 3, "---------"},
        {8, 0, "TOTAL"},
        {8, 1, "913.60"},
        {8, 2, "889.25"},
        {8, 3, "1802.85"},
        {9, 0, "AVERAGE"},
        {9, 1, "304.5333"},
        {9, 2, "296.4167"},
        {10, 0, "SHARE %"},
        {10, 1, "51"},
        {10, 2, "49"},
        {11, 0, "JAN MORE?"},
        {11, 1, "TRUE"},
        {12, 0, "ROOT"},
        {12, 1, "42.45998"},
        {13, 0, "PHONE"},
        {13, 1, "***"},
        {14, 0, "1/3*3"},
        {14, 1, "1."},
        {15, 0, "2+3*4"},
        {15, 1, "20"},
    };
    if (budget.cells.size() != std::size(reference))
        throw std::runtime_error("Unexpected BUDGET.VC cell count");
    for (const auto& cell : reference) {
        const auto& actual = budget.cells.at({cell.row, cell.column}).value;
        // A2FC shows "1." for 1/3*3 with its decimal arithmetic; doubles give "1".
        if (cell.row == 14 && cell.column == 1 && actual == "1")
            continue;
        if (actual != cell.text)
            throw std::runtime_error("BUDGET.VC display differs at row " + std::to_string(cell.row) +
                                     ", column " + std::to_string(cell.column + 1));
    }
    const auto presidents = preview("DOCUMENTS/PRESIDENTS");
    if (presidents.fieldNames.empty() || presidents.cells.empty() || presidents.tableRows == 0)
        throw std::runtime_error("Missing AppleWorks database fields or records");
    text("PROGRAMS/FLOWER.LOGO", "TO FLOWER");
    // A2FileCmd test_extasie.unrle followed by the independent AppleWin
    // mixed-mode dot oracle from chatmauve_dot_rules_test, both banks, all rows.
    const auto extasie = picture("PICTURES/CARDS/EXTASIE", 560, 192);
    if (fingerprint(extasie.rgba.data(), 560 * 192) != 0x30aa459de88f1745ull)
        throw std::runtime_error("Extasie mixed-mode raster differs from reference");
    picture("PICTURES/CARDS/ARLEQUIN", 560, 192);
    auto purple = picture("PICTURES/CARDS/PURPLE.FOTO1", 560, 192);
    if (purple.rgba != preview("PICTURES/CARDS/PURPLE.FOTO2").rgba)
        throw std::runtime_error("FOTO pair differs");
    for (const char* film : {"MOVIES/M.BOUNCE", "MOVIES/M.CURTAIN"}) {
        auto p = preview(film);
        uint64_t expected =
            std::string(film) == "MOVIES/M.BOUNCE" ? 0xd056493069960424ull : 0xa1677523864174beull;
        if (!p.animation.empty() && fingerprint(p.animation.data()) != expected)
            throw std::runtime_error(std::string(film) + " first frame differs");
        // A2FileCmd XL 1.0 fantavision_ref.Player.play(): intervals from
        // successive page flips, using its original-player cycle model at 1.023 MHz.
        const bool bounce = std::string(film) == "MOVIES/M.BOUNCE";
        const std::vector<int> referenceDelays = bounce ? std::vector<int>{
            150,148,147,146,146,148,149,150,151,149,148,146,147,148,149,150,
            150,149,149,148,148,148,149,151,149,140,137,133,132,135,140,146} : std::vector<int>{
            590,613,637,660,679,703,715,739,764,787,812,837,827,747,677,
            622,590,613,638,659,680,703,714,740,764,787,811,838,0};
        if (p.frameDelayMs != referenceDelays || p.animationPlays != (bounce ? 0 : 1))
            throw std::runtime_error(std::string(film) + " page-flip timeline differs from A2FileCmd");
        std::vector<uint32_t> scratch;
        if (!previewFramePixels(p, p.frameDelayMs.size() - 1, scratch))
            throw std::runtime_error(std::string(film) + " missing final picture");
        if (p.frameDelayMs.size() < 2)
            throw std::runtime_error(std::string(film) + " missing animation");

        // The same film read in slices, as the window does: the same result.
        prodosfs::Entry entry;
        std::vector<uint8_t> bytes;
        if (!disk.readFile(std::string("DEMO/") + film, bytes, &entry, error))
            throw std::runtime_error(error);
        auto sliced = previewCatalogFile("ProDOS", entry.fileType, entry.auxType, film, bytes,
                                         [&](const std::string& sibling, std::vector<uint8_t>& data) {
                                             return disk.readFile("DEMO/" + sibling, data, nullptr, error);
                                         }, true);
        int slices = 1;
        if (!sliced.work || !sliced.frameDelayMs.empty())
            throw std::runtime_error(std::string(film) + " was read whole at once");
        while (continuePreview(sliced, std::chrono::milliseconds(0))) ++slices;
        if (slices < 10 || sliced.work || sliced.animation != p.animation || sliced.hgrFrames != p.hgrFrames ||
            sliced.frameDelayMs != p.frameDelayMs || sliced.animationPlays != p.animationPlays ||
            sliced.message != p.message)
            throw std::runtime_error(std::string(film) + " differs when read in slices");
    }

    // This is a separate, directly opened DOS volume. Companions are resolved
    // through its catalog just as when the extracted disk is opened in the UI.
    if (!disk.readFile("DEMO/MOVIES/TAKE1.DSK", blocks, nullptr, error))
        throw std::runtime_error(error);
    dos33fs::Dos33Disk dos;
    if (!dos.open(std::move(blocks), dos33fs::SectorOrder::Dos, error))
        throw std::runtime_error(error);
    const auto member = [&](const std::string& name, std::vector<uint8_t>& data) {
        dos33fs::FileInfo file;
        if (!dos.readFile(name, data, error, &file))
            return false;
        data = dos33fs::Dos33Disk::payload(file.type, data);
        return true;
    };
    if (!member("MV.DEMO", blocks))
        throw std::runtime_error(error);
    const auto movie = previewCatalogFile("DOS", 4, 0x8029, "MV.DEMO", blocks, member);
    // A2FileCmd take1_ref.Player: 20 shows plus 258 fade delay events.
    if (movie.frameDelayMs.size() != 278 || movie.animationPlays != 1 || !movie.message.empty())
        throw std::runtime_error("MV.DEMO: " + movie.message);
    const auto absent = previewCatalogFile("DOS", 4, 0x8029, "MV.DEMO", blocks);
    if (absent.message.find("Missing companion") == std::string::npos)
        throw std::runtime_error("Take 1 missing companion");
}
