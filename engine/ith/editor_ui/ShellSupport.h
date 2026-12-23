#pragma once

// Helpers the shell's sources and the Content Browser share; internal to editor_ui. Main thread,
// inside a UI frame, except argsWith. No ImGui type appears here (ADR-0029 rule 2).

#include "ith/editor_ui/EditorUi.h"
#include "ith/serialization/Value.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace ith {

class EditorSession;
struct UnsavedButtons;

namespace detail {

// The rectangle of the last ImGui item.
[[nodiscard]] UiRect rectOfItem();

// Begins a dropdown `id` whose closed face is `face` (dropdownLabel: icon, label and chevron), as
// wide as the face plus the frame's padding, or `width` when above 0. End it with ImGui::EndCombo
// when this returns true; otherwise the closed face is the last item.
[[nodiscard]] bool beginDropdown(const char* id, const std::string& face, float width = 0.0f);

// A thin vertical line between groups of controls on a toolbar row, frame-high and in the border
// colour, with the item spacing on both sides. Call it after SameLine; it ends with SameLine.
void toolbarSeparator();

// The width toolbarSeparator() takes on its row: its line and the item spacing after it.
[[nodiscard]] float toolbarSeparatorWidth();

// A command's arguments with one string member: {"<key>": "<value>"}.
[[nodiscard]] serialization::Value argsWith(std::string_view key, std::string_view value);

// Begins the modal popup `popup` while `wanted`, opening it first and centring it in the main window
// when it appears; `width` and `height` (both above 0) set its first size, otherwise it fits its
// content. End it with ImGui::EndPopup when this returns true.
[[nodiscard]] bool beginShellModal(const char* popup, bool wanted, float width = 0.0f, float height = 0.0f);

// What the user chose in an unsaved-changes question this frame.
enum class UnsavedAnswer : std::uint8_t {
    None,
    Save,
    Discard,
    Cancel,
};

// Draws the body of an unsaved-changes question inside its popup: "The level has unsaved changes.
// Save them first?", then Save, Don't Save and Cancel, recording the buttons in `buttons`. Save is
// disabled, with the reason as its tooltip, while the open level has no file: "unsaved": "save"
// would fail with editor.document.no_path. Escape cancels. The caller closes the popup on an answer.
[[nodiscard]] UnsavedAnswer drawUnsavedChoice(const EditorSession& session, UnsavedButtons& buttons);

// The "unsaved" argument for `answer`: "save" or "discard"; empty for the others.
[[nodiscard]] std::string_view unsavedArgument(UnsavedAnswer answer) noexcept;

} // namespace detail
} // namespace ith
