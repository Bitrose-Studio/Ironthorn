#include "ith/editor_ui/Icons.h"

#include "ith/shapes/ShapeRenderer.h"

#include <array>
#include <string>
#include <string_view>
#include <utility>

namespace ith {
namespace {

// The icons of the built-in commands in the File and Edit menus and the main toolbar.
constexpr std::array<std::pair<std::string_view, const Icon*>, 19> kCommandIcons{{
    {"ith.play.keep_simulation_changes", &icons::kKeepChanges},
    {"ith.play.pause", &icons::kPause},
    {"ith.play.play", &icons::kPlay},
    {"ith.play.simulate", &icons::kSimulate},
    {"ith.play.step", &icons::kStep},
    {"ith.play.stop", &icons::kStop},
    {"ith.edit.delete", &icons::kTrash},
    {"ith.edit.delete_with_children", &icons::kDeleteWithChildren},
    {"ith.edit.duplicate", &icons::kCopy},
    {"ith.edit.redo", &icons::kRedo},
    {"ith.edit.rename", &icons::kPencil},
    {"ith.edit.select_all", &icons::kSelectAll},
    {"ith.edit.select_none", &icons::kCircleX},
    {"ith.edit.undo", &icons::kUndo},
    {"ith.file.new_level", &icons::kFilePlus},
    {"ith.file.open_level", &icons::kFolderOpen},
    {"ith.file.save", &icons::kSave},
    {"ith.file.save_as", &icons::kSaveAll},
    {"ith.viewport.snap_to_floor", &icons::kSnapToFloor},
}};

// The icons of the editor's panels.
constexpr std::array<std::pair<std::string_view, const Icon*>, 5> kPanelIcons{{
    {"ith.viewport", &icons::kViewport},
    {"ith.outliner", &icons::kOutliner},
    {"ith.details", &icons::kDetails},
    {"ith.content_browser", &icons::kContentBrowser},
    {"ith.output_log", &icons::kOutputLog},
}};

} // namespace

std::string iconText(const Icon& icon) {
    const char32_t code = icon.codepoint;
    std::string text;
    if (code < 0x80) {
        text += static_cast<char>(code);
    } else if (code < 0x800) {
        text += static_cast<char>(0xC0 | (code >> 6));
        text += static_cast<char>(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        text += static_cast<char>(0xE0 | (code >> 12));
        text += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        text += static_cast<char>(0x80 | (code & 0x3F));
    } else {
        text += static_cast<char>(0xF0 | (code >> 18));
        text += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        text += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        text += static_cast<char>(0x80 | (code & 0x3F));
    }
    return text;
}

std::string iconLabel(const Icon& icon, std::string_view label) {
    return iconText(icon) + "  " + std::string(label);
}

std::string dropdownLabel(const Icon* icon, std::string_view label) {
    return (icon != nullptr ? iconLabel(*icon, label) : std::string(label)) + "  " + iconText(icons::kChevronDown);
}

const Icon& shapeIcon(Shape shape) noexcept {
    switch (shape) {
        case Shape::Cube:
            return icons::kBox;
        case Shape::Sphere:
            return icons::kSphere;
        case Shape::Plane:
            return icons::kPlane;
        case Shape::Cylinder:
            return icons::kCylinder;
    }
    return icons::kEntity;
}

const Icon* commandIcon(std::string_view id) noexcept {
    for (const auto& [command, icon] : kCommandIcons) {
        if (command == id) {
            return icon;
        }
    }
    return nullptr;
}

const Icon* panelIcon(std::string_view panelId) noexcept {
    for (const auto& [panel, icon] : kPanelIcons) {
        if (panel == panelId) {
            return icon;
        }
    }
    return nullptr;
}

} // namespace ith
