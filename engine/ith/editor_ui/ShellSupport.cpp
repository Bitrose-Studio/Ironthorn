#include "ith/editor_ui/ShellSupport.h"

#include "ith/editor_core/EditorSession.h"
#include "ith/editor_ui/FileDialogs.h"

#include <imgui.h>

#include <string>

namespace ith::detail {

UiRect rectOfItem() {
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    return {.x = min.x, .y = min.y, .width = max.x - min.x, .height = max.y - min.y};
}

serialization::Value argsWith(std::string_view key, std::string_view value) {
    serialization::Value args = serialization::Value::object();
    args.set(std::string(key), serialization::Value::string(std::string(value)));
    return args;
}

bool beginShellModal(const char* popup, bool wanted, float width, float height) {
    if (!wanted) {
        return false;
    }
    if (!ImGui::IsPopupOpen(popup)) {
        ImGui::OpenPopup(popup);
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoSavedSettings;
    if (width > 0.0f && height > 0.0f) {
        ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Appearing);
    } else {
        flags |= ImGuiWindowFlags_AlwaysAutoResize; // NOLINT(bugprone-signed-bitwise): ImGui's flags are int enums
    }
    return ImGui::BeginPopupModal(popup, nullptr, flags);
}

UnsavedAnswer drawUnsavedChoice(const EditorSession& session, UnsavedButtons& buttons) {
    ImGui::TextUnformatted("The level has unsaved changes. Save them first?");
    UnsavedAnswer answer = UnsavedAnswer::None;
    const bool untitled = session.document().path().empty();
    ImGui::BeginDisabled(untitled);
    if (ImGui::Button("Save")) {
        answer = UnsavedAnswer::Save;
    }
    ImGui::EndDisabled();
    buttons.save = rectOfItem();
    if (untitled) {
        ImGui::SetItemTooltip("The level has no file yet: save it with Save Current Level As first");
    }
    ImGui::SameLine();
    if (ImGui::Button("Don't Save")) {
        answer = UnsavedAnswer::Discard;
    }
    buttons.discard = rectOfItem();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) {
        answer = UnsavedAnswer::Cancel;
    }
    buttons.cancel = rectOfItem();
    if (answer == UnsavedAnswer::None && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        answer = UnsavedAnswer::Cancel;
    }
    return answer;
}

std::string_view unsavedArgument(UnsavedAnswer answer) noexcept {
    switch (answer) {
        case UnsavedAnswer::Save:
            return "save";
        case UnsavedAnswer::Discard:
            return "discard";
        case UnsavedAnswer::None:
        case UnsavedAnswer::Cancel:
            break;
    }
    return {};
}

} // namespace ith::detail
