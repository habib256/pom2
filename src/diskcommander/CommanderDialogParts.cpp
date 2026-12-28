// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "CommanderDialogParts.h"

#include "AtomicFileReplace.h"
#include "CommanderFilter.h"
#include "MediaAutosave.h"
#include "Utf8Path.h"
#include "imgui.h"

#include <algorithm>
#include <system_error>

namespace pom2::commander {

bool exportBytes(const DiskCommanderHost& services,const std::string& name,const std::vector<uint8_t>& bytes,std::string& message)
{
    std::string path;
    if (services.pick(DiskCommanderHost::Dialog::Save, "Save new file", {},name,path)!=DiskCommanderHost::Choice::Selected) return false;
    std::error_code ec;
    const auto suffix=upper(utf8(fsPath(name).extension()));
    if ((suffix==".PO" || suffix==".DSK" || suffix==".DO" || suffix==".2MG" || suffix==".WOZ" || suffix==".NIB") && upper(utf8(fsPath(path).extension()))!=suffix) {
        message="Keep the "+suffix+" extension for this disk layout.";
        return false;
    }
    if (!writeFileAtomic(fsPath(path),bytes.data(),bytes.size(),ec,false)) {
        message="Use a new name. "+ec.message();return false;
    }
    const auto saved=stampMediaFile(path,true);
    if (!saved.known || saved.size!=bytes.size() || saved.hash!=hashMediaBytes(bytes.data(),bytes.size())) {
        message="Could not verify "+path;return false;
    }
    message="Saved "+path;
    return true;
}

bool hexInput(const char* label,int& value,int size)
{
    ImGui::SetNextItemWidth(ImGui::GetFontSize()*6);
    auto n=uint32_t(value);
    const bool changed=ImGui::InputScalar(label,ImGuiDataType_U32,&n,nullptr,nullptr,
        size==2?"%02X":"%04X",ImGuiInputTextFlags_CharsHexadecimal);
    if (changed) value=int(std::min(n,size==2?255u:65535u));
    return changed;
}

} // namespace pom2::commander
