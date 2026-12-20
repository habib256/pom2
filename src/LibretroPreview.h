// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#ifndef __EMSCRIPTEN__
#include "disklibrary/LibraryPicture.h"
#include "ChildProcess.h"
#include "disklibrary/PreviewPath.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"
#include "RomErrata.h"
#include "stb_image.h"
#include <atomic>
#include <charconv>
#include <cstring>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <thread>
#include <vector>

namespace pom2::thumbnail {
inline std::string title(const std::vector<unsigned char>& b)
{
    if (b.size() < 12 || std::memcmp(b.data(), "WOZ", 3)) return {};
    for (size_t i = 12; i + 8 <= b.size();) {
        const size_t n = b[i+4] | (b[i+5]<<8) | (b[i+6]<<16) | (size_t(b[i+7])<<24);
        if (n > b.size()-i-8) return {};
        if (!std::memcmp(b.data()+i,"META",4)) {
            std::string_view meta(reinterpret_cast<const char*>(b.data()+i+8),n);
            while (!meta.empty()) {
                auto end = meta.find('\n');
                if (meta.substr(0,6) == "title\t")
                    return std::string(meta.substr(6,meta.find_first_of("\r\n|",6)-6));
                if (end == meta.npos) break;
                meta.remove_prefix(end+1);
            }
        }
        i += n+8;
    }
    return {};
}

inline std::string lookup(std::istream& in, uint32_t crc)
{
    std::string line, name;
    while (std::getline(in,line)) {
        const auto start = line.find_first_not_of(" \t");
        if (start == line.npos) continue;
        if (line.compare(start,6,"name \"")==0)
            name = line.substr(start+6,line.find('"',start+6)-start-6);
        const auto p = line.rfind(" crc ");
        if (p == line.npos || p+13 > line.size()) continue;
        uint32_t code = 0;
        const auto* hex = line.data()+p+5;
        auto parsed = std::from_chars(hex,hex+8,code,16);
        if (parsed.ptr == hex+8 && code == crc) return name;
    }
    return {};
}

// `cancel`, when set, stops the download: the owner is going away and must
// not wait for curl's own time-out (bug hunt 2026-12-16: quitting POM2 after
// a hover waited up to 7 s per download on a slow network).
inline bool fetch(const std::filesystem::path& file, const std::string& url,
                  const std::atomic<bool>* cancel = nullptr)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(file,ec)) return true;
    if (cancel && cancel->load()) return false;
    fs::create_directories(file.parent_path(),ec);
    auto tmp = file;
    tmp += ".part" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    ChildProcess p;
    std::string error;
    const auto curl = ChildProcess::findOnPath("curl");
    if (curl.empty() || !p.start(curl, {"-q","-fsSg","--proto","=https",
                 "--max-time","6","--max-filesize","8388608","-o",utf8(tmp),url}, "", error)) return false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(7);
    while (p.isRunning()) {
        if (std::chrono::steady_clock::now() >= deadline || (cancel && cancel->load()) ||
            (fs::file_size(tmp,ec)>8388608 && !ec)) {
            p.stop(200);
            fs::remove(tmp,ec);
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    if (p.lastExitCode()==0) {
        fs::rename(tmp,file,ec);
        if (!ec) return true;
    }
    fs::remove(tmp,ec);
    return false;
}

inline Picture loadFrom(const std::string& path, bool online, const std::filesystem::path& root,
                        const std::atomic<bool>* cancel = nullptr)
{
    namespace fs = std::filesystem;
    Picture pic;
    pic.path = path;
    std::error_code ec;
    auto read = [&](const fs::path& f) {
        std::vector<unsigned char> bytes;
        auto n = fs::file_size(f,ec);
        if (!ec && n && n <= 8388608) {
            bytes.resize(n);
            if (!std::ifstream(f,std::ios::binary).read(reinterpret_cast<char*>(bytes.data()),n)) bytes.clear();
        }
        return bytes;
    };
    auto decode = [&](const std::vector<unsigned char>& png) {
        int channels;
        if (png.size()<8 || std::memcmp(png.data(),"\x89PNG\r\n\x1a\n",8) ||
            !stbi_info_from_memory(png.data(),int(png.size()),&pic.w,&pic.h,&channels) ||
            pic.w>2048 || pic.h>2048 || pic.w<=0 || pic.h<=0) return;
        if (auto* rgba = stbi_load_from_memory(png.data(),int(png.size()),&pic.w,&pic.h,&channels,4)) {
            pic.rgba.assign(rgba,rgba+pic.w*pic.h*4);
            stbi_image_free(rgba);
        }
    };
    decode(read(previewPath(root, path)));
    if (!pic.rgba.empty()) return pic;
    if (!online && !fs::is_directory(root/"Named_Titles",ec)) return pic;
    auto disk = read(fsPath(path));
    if (disk.empty()) return pic;
    auto dat = root / "Apple - II.dat";
    if (online) fetch(dat,"https://raw.githubusercontent.com/libretro/libretro-database/master/metadat/tosec/Apple%20-%20II.dat", cancel);
    uint32_t crc = romCrc32(disk.data(),disk.size());
    std::string name;
    for (auto file : {root/"woz-a-day.dat",dat}) {
        std::ifstream input(file);
        name = lookup(input,crc);
        if (!name.empty()) break;
    }
    if (name.empty()) name = title(disk);
    if (name.empty() || name.size() > 230 || name.find_first_of("\r\n\t") != name.npos ||
        name.find('\0') != name.npos) return pic;
    std::string encoded;
    for (char& ch : name) {
        if (std::strchr("&*/:`<>?\\|\"",ch)) ch = '_';
        unsigned char u = static_cast<unsigned char>(ch);
        if ((u>='A'&&u<='Z') || (u>='a'&&u<='z') || (u>='0'&&u<='9') || std::strchr("-_.",ch))
            encoded += ch;
        else {
            const char* hex = "0123456789ABCDEF";
            encoded += '%'; encoded += hex[u>>4]; encoded += hex[u&15];
        }
    }
    auto file = root/"Named_Titles"/fsPath(name+".png");
    if (online) fetch(file,"https://thumbnails.libretro.com/Apple%20-%20II/Named_Titles/"+encoded+".png", cancel);
    auto png = read(file);
    decode(png);
    return pic;
}
inline Picture load(const std::string& path, bool online,
                    std::shared_ptr<const std::atomic<bool>> cancel = {})
{
    try {
        return loadFrom(path, online, userDataDir() / "thumbnails" / "Apple - II", cancel.get());
    } catch (const std::exception&) {
        // A bad path or unreadable cache should leave a plain library row.
        return Picture{path,0,0,{}};
    }
}
}
#endif
