#include "ith/editor_ui/ShellSupport.h"

#include "ith/editor_core/EditorSession.h"
#include "ith/editor_ui/FileDialogs.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace ith::detail {

UiRect rectOfItem() {
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    return {.x = min.x, .y = min.y, .width = max.x - min.x, .height = max.y - min.y};
}

bool beginDropdown(const char* id, const std::string& face, float width) {
    // The chevron is part of the face: no arrow button.
    // NOLINTNEXTLINE(bugprone-signed-bitwise): ImGui's flags are int enums
    ImGuiComboFlags flags = ImGuiComboFlags_NoArrowButton;
    if (width > 0.0f) {
        ImGui::SetNextItemWidth(width);
    } else {
        flags |= ImGuiComboFlags_WidthFitPreview; // NOLINT(bugprone-signed-bitwise): ImGui's flags are int enums
    }
    return ImGui::BeginCombo(id, face.c_str(), flags);
}

namespace {

// The separator's line width: one pixel at display scale 1.
float separatorLineWidth() {
    return std::max(1.0f, std::trunc(ImGui::GetStyle().FontScaleDpi));
}

} // namespace

float toolbarSeparatorWidth() {
    return separatorLineWidth() + ImGui::GetStyle().ItemSpacing.x;
}

void toolbarSeparator() {
    const float height = ImGui::GetFrameHeight();
    const float width = separatorLineWidth();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float x = std::trunc(at.x);
    const float inset = std::trunc(height * 0.2f);
    ImGui::GetWindowDrawList()->AddRectFilled({x, at.y + inset}, {x + width, at.y + height - inset},
                                              ImGui::GetColorU32(ImGuiCol_Separator));
    ImGui::Dummy({width, height});
    ImGui::SameLine();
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
