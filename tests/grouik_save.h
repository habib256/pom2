// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "TestTempPath.h"
#include "Utf8Path.h"
#include <fstream>

inline int hgrpaint::HgrPaintEditorTestAccess::saveCases()
{
    // Use real directory entries for target resolution. Record host requests
    // without replacing anything, and inject failures after the picker closes.
    struct Host final : IHgrPaintHost {
        std::string picked, suggested, written;
        bool success = true;
        bool nativeFilePickerAvailable() const override { return true; }
        bool pickFilePath(bool, const std::string&, const std::string&, const std::string&,
                          const std::string&, const std::string& name, std::string& path) override {
            suggested = name;
            path = picked;
            return !path.empty();
        }
        void pokeByte(uint16_t, uint8_t) override {}
        void renderHgrPage(const uint8_t*, uint32_t*, bool, bool) override {}
        bool loadImage(const std::string&, uint16_t, std::string&) override { return false; }
        bool saveImage(const std::string& path, uint16_t, int, std::string&) override {
            written = path;
            return success;
        }
        bool saveDhgrImage(const std::string& path, uint16_t a, std::string& err) override {
            return saveImage(path, a, 16384, err);
        }
        bool saveDlgrImage(const std::string& path, uint16_t a, std::string& err) override {
            return saveImage(path, a, 2048, err);
        }
        bool savePng(const std::string& path, const uint32_t*, int, int, std::string&) override {
            written = path;
            return success;
        }
    };
    const auto dir = pom2test::tempDir() / "Paint #13";
    std::filesystem::create_directories(dir);
    const auto path = [&](const std::string& name) { return pom2::utf8(dir / pom2::fsPath(name)); };
    const char* tags[][2] = {{"#062000","#064000"}, {"#060400","#060800"},
                             {"#062000","#064000"}, {"#000400","#000800"}};
    int count = 0, failed = 0;
    for (int mode = 0; mode < 4; ++mode)
    for (int page = 0; page < 2; ++page) {
        const std::string tag = tags[mode][page];
        const auto check = [&](bool ok, const char* title) {
            std::printf("%03d %s mode=%d page=%d %s\n", ++count, ok ? "PASS" : "FAIL",
                        mode, page + 1, title);
            failed += !ok;
        };
        for (const std::string& name : {std::string("original"), std::string("original.HgR"), "collision" + tag}) {
            std::ofstream out(dir / name, std::ios::binary);
            if (!(out << "previous")) return 1;
        }
        const auto save = [&](const std::string& picked, const std::string& expected) {
            Host host;
            E e(&host);
            e.switchPage(mode, page);
            host.picked = path(picked);
            e.openFileBrowser(true);
            check(!e.nativeOverwriteOpen && host.written == path(expected), picked.c_str());
        };
        save("original", "original");
        save("original.HgR", "original.HgR");
        save("named#06aBcd", "named#06aBcd");
        save("trial#2", "trial#2" + tag);
        save("page#06X000", "page#06X000" + tag);
        save("legacy.HgR", "legacy" + tag);
        {
            Host host;
            E e(&host);
            e.switchPage(mode, page);
            host.picked = path("collision");
            e.openFileBrowser(true);
            check(e.nativeOverwriteOpen && e.browserOverwritePath == path("collision" + tag) &&
                  host.written.empty(), "confirm actual destination");
        }
        const auto nextRaw = [&](const char* title, const std::string& chosen, bool png,
                                 bool success, const std::string& expected) {
            Host host;
            E e(&host);
            e.switchPage(mode, page);
            if (!e.performFileAction(true, 0, false, path("previous" + tag))) return check(false, title);
            const auto before = e.shadow;
            const auto depth = e.undo.size();
            host.success = success;
            const bool result = e.performFileAction(true, png ? 1 : 0, false, chosen);
            e.openFileBrowser(true); // cancel after capturing the suggested name
            check(result == success && host.written == chosen && host.suggested == expected &&
                  (success || (e.shadow == before && e.undo.size() == depth)), title);
        };
        nextRaw("failed raw", path("failed" + tag), false, false, "previous" + tag);
        nextRaw("mixed-case PNG", path("summer.PnG"), true, true, "summer" + tag);
        std::string deep;
        for (int i = 0; i < 6; ++i) deep += std::string(90, 'a' + i) + "/";
        nextRaw("deep directory", path(deep + "finish" + tag), false, true, "finish" + tag);
        nextRaw("retag numbered drawing", path("draft#4#060100"), false, true, "draft#4" + tag);
        {
            Host host;
            E e(&host);
            e.switchPage(mode, page);
            e.openFileBrowser(true);
            check(!e.browserOpen && host.suggested == "IMAGE" + tag && host.written.empty(),
                  "cancel new drawing");
        }
        if (page) nextRaw("failed PNG", path("failed.png"), true, false, "previous" + tag);
    }
    return failed || count != 100;
}
