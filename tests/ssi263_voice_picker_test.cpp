// POM2 — GPL-3.0-or-later
#include "Ssi263Voice_ImGui.h"
#include "imgui_internal.h"
#include "TestTempPath.h"
#include "Sha256.h"

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>

namespace {
std::map<ImGuiID, ImRect> bounds;
std::map<std::string, ImGuiID> labels;
}

void ImGuiTestEngineHook_ItemAdd(ImGuiContext*, ImGuiID id, const ImRect& rect,
                                 const ImGuiLastItemData*)
{
    bounds[id] = rect;
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label, ImGuiItemStatusFlags)
{
    labels[label] = id;
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }

int main()
{
    const std::filesystem::path dir = pom2test::tempPath("pom2-voice-picker");
    std::filesystem::create_directories(dir);
#ifdef _WIN32
    assert(_wputenv_s(L"POM2_CONFIG_DIR", dir.c_str()) == 0);
#else
    assert(setenv("POM2_CONFIG_DIR", dir.c_str(), 1) == 0);
#endif
    pom2::Settings settings;
    auto* ctx = ImGui::CreateContext();
    ctx->TestEngineHookItems = true;
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(640, 480);
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    ImGuiID combo = 0;
    std::string rendered;
    auto frame = [&] {
        bounds.clear();
        labels.clear();
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(ImVec2(500, 300));
        ImGui::Begin("Audio Mixer");
        combo = ImGui::GetID("Speech chip voice");
        ImGui::LogToBuffer();
        pom2::drawSsi263VoiceCombo(settings);
        rendered = ctx->LogBuffer.c_str();
        ImGui::LogFinish();
        ImGui::End();
        ImGui::Render();
    };
    auto click = [&](ImGuiID id) {
        const auto pos = bounds.at(id).GetCenter();
        io.AddMousePosEvent(pos.x, pos.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        frame(); // Let a newly opened, auto-sized popup settle.
    };
    frame();
    frame();
    auto chooseAutomatic = [&](const char* automatic, pom2::Ssi263::Voice resolved) {
        click(combo);
        click(labels.at("Formant synthesis"));
        assert(settings.getString("ssi263_voice") == "formant");
        assert(pom2::Ssi263::effectiveVoice() == pom2::Ssi263::Voice::Formant);
        click(combo);
        click(labels.at(automatic));
        assert(settings.getString("ssi263_voice") == "auto");
        assert(pom2::Ssi263::effectiveVoice() == resolved);
    };
    settings.setString("ssi263_voice", "unknown");
    pom2::Ssi263::refreshVoice("", "unknown");
    frame();
    assert(rendered.find("Automatic (recorded phonemes)") != std::string::npos);
    settings.setString("ssi263_voice", "native");
    pom2::Ssi263::refreshVoice("", "native");
    frame();
    assert(rendered.find("Chip model (using recordings)") != std::string::npos);
    assert(settings.getString("ssi263_voice") == "native");
    assert(pom2::Ssi263::effectiveVoice() == pom2::Ssi263::Voice::Recorded);
    chooseAutomatic("Automatic (recorded phonemes)", pom2::Ssi263::Voice::Recorded);
    std::array<std::uint8_t, pom2::Ssi263NativeVoice::kImageBytes> image{};
    const auto digest = pom2::sha256Hex(image.data(), image.size());
    assert(pom2::Ssi263NativeVoice::installParameterRom(image.data(), image.size(), nullptr, digest.c_str()));
    chooseAutomatic("Automatic (chip model)", pom2::Ssi263::Voice::Native);
    assert(settings.save());
    pom2::Settings reopened;
    assert(reopened.load());
    assert(reopened.getString("ssi263_voice") == "auto");
    ImGui::DestroyContext();
    std::filesystem::remove_all(dir);
}
