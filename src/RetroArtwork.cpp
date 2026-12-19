#include "RetroArtwork.h"

#include "Logger.h"
#include "PanelTexture.h"
#include "ToolGraphics.h"

namespace pom2 {

RetroArtwork::~RetroArtwork()
{
    for (auto& tex : textures_) toolgraphics::release(tex);
}

unsigned int RetroArtwork::load(int index, const char* relative)
{
    if (tried_[index]) return textures_[index];
    tried_[index] = true;
    int width = 0, height = 0;
    auto& tex = textures_[index];
    tex = loadPanelTexture(relative, width, height);
    if (!tex) log().warn("Artwork", std::string("Cannot load ") + relative);
    return tex;
}

unsigned int RetroArtwork::monitor()
{
    return load(0, "pic/retro/monitor/monitor2.png");
}

unsigned int RetroArtwork::drive35(bool busy)
{
    return load(busy ? 10 : 9, busy
        ? "pic/retro/drives/apple35running.png"
        : "pic/retro/drives/apple35.png");
}

unsigned int RetroArtwork::driveIIc(bool loaded, bool busy)
{
    static constexpr const char* paths[] = {
        "pic/retro/drives/diskiicopen.png",
        "pic/retro/drives/diskiicopenrunning.png",
        "pic/retro/drives/diskiicclosed.png",
        "pic/retro/drives/diskiicrunning.png"
    };
    const int variant = (loaded ? 2 : 0) + (busy ? 1 : 0);
    return load(11 + variant, paths[variant]);
}

unsigned int RetroArtwork::hardDisk(bool busy)
{
    return load(busy ? 16 : 15, busy
        ? "pic/retro/drives/applehdrunning.png"
        : "pic/retro/drives/applehd.png");
}

unsigned int RetroArtwork::drive(int index, bool loaded, bool motorOn)
{
    if (index < 0 || index > 1) return 0;
    static constexpr const char* paths[] = {
        "pic/retro/drives/driveopen.png",
        "pic/retro/drives/driveopenrunning.png",
        "pic/retro/drives/driveclosed.png",
        "pic/retro/drives/driverunning.png",
        "pic/retro/drives/drive2open.png",
        "pic/retro/drives/drive2openrunning.png",
        "pic/retro/drives/drive2closed.png",
        "pic/retro/drives/drive2running.png"
    };
    // Upstream calls drive 1's open/motor-on image "driveopenrunning".
    const int variant = index * 4 + (loaded ? 2 : 0) + (motorOn ? 1 : 0);
    return load(1 + variant, paths[variant]);
}

} // namespace pom2
