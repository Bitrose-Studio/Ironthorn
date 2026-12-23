#include "ith/editor_ui/Theme.h"

#include "ith/foundation/Assert.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace ith {
namespace {

// ImGui's style colours are sRGB-encoded channels in 0..1; the renderer decodes the vertex colours
// they become (ADR-0029 rule 11).
ImVec4 toImGui(ThemeColor color) {
    const std::array<float, 4> channels = srgbColor(color);
    return {channels[0], channels[1], channels[2], channels[3]};
}

ThemeColor withAlpha(ThemeColor color, std::uint8_t alpha) {
    color.alpha = alpha;
    return color;
}

void setColors(ImGuiStyle& style, const ThemeTokens& theme) {
    ImVec4* colors = style.Colors;
    const auto set = [colors](ImGuiCol slot, ThemeColor color) { colors[slot] = toImGui(color); };
    set(ImGuiCol_Text, theme.text);
    set(ImGuiCol_TextDisabled, theme.textDisabled);
    set(ImGuiCol_WindowBg, theme.panel);
    set(ImGuiCol_ChildBg, withAlpha(theme.panel, 0));
    set(ImGuiCol_PopupBg, theme.popup);
    set(ImGuiCol_Border, theme.border);
    set(ImGuiCol_BorderShadow, withAlpha(theme.border, 0));
    set(ImGuiCol_FrameBg, theme.background);
    set(ImGuiCol_FrameBgHovered, theme.control);
    set(ImGuiCol_FrameBgActive, theme.controlHovered);
    set(ImGuiCol_TitleBg, theme.popup);
    set(ImGuiCol_TitleBgActive, theme.popup);
    set(ImGuiCol_TitleBgCollapsed, theme.popup);
    set(ImGuiCol_MenuBarBg, theme.panel);
    set(ImGuiCol_ScrollbarBg, withAlpha(theme.background, 0));
    set(ImGuiCol_ScrollbarGrab, theme.control);
    set(ImGuiCol_ScrollbarGrabHovered, theme.controlHovered);
    set(ImGuiCol_ScrollbarGrabActive, theme.controlActive);
    set(ImGuiCol_CheckMark, theme.accent);
    set(ImGuiCol_CheckboxSelectedBg, theme.background);
    set(ImGuiCol_SliderGrab, theme.accent);
    set(ImGuiCol_SliderGrabActive, theme.accentHovered);
    set(ImGuiCol_Button, theme.control);
    set(ImGuiCol_ButtonHovered, theme.controlHovered);
    set(ImGuiCol_ButtonActive, theme.controlActive);
    // Header colours selected items (tree rows, list entries, combo choices) and, as intended, the
    // title of an open menu; a header that is not a selection (Details' component groups) pushes its
    // own.
    set(ImGuiCol_Header, theme.selection);
    set(ImGuiCol_HeaderHovered, theme.controlHovered);
    set(ImGuiCol_HeaderActive, theme.controlActive);
    set(ImGuiCol_Separator, theme.border);
    set(ImGuiCol_SeparatorHovered, theme.accentHovered);
    set(ImGuiCol_SeparatorActive, theme.accent);
    set(ImGuiCol_ResizeGrip, withAlpha(theme.border, 0));
    set(ImGuiCol_ResizeGripHovered, theme.accentHovered);
    set(ImGuiCol_ResizeGripActive, theme.accent);
    set(ImGuiCol_InputTextCursor, theme.text);
    set(ImGuiCol_Tab, theme.popup);
    set(ImGuiCol_TabHovered, theme.controlHovered);
    set(ImGuiCol_TabSelected, theme.panel);
    set(ImGuiCol_TabSelectedOverline, theme.accent);
    set(ImGuiCol_TabDimmed, theme.popup);
    set(ImGuiCol_TabDimmedSelected, theme.panel);
    // Every panel's selected tab carries the accent line, focused or not.
    set(ImGuiCol_TabDimmedSelectedOverline, theme.accent);
    set(ImGuiCol_DockingPreview, withAlpha(theme.accent, 160));
    set(ImGuiCol_DockingEmptyBg, theme.background);
    set(ImGuiCol_PlotHistogram, theme.warning); // the Content Browser's problem badge
    set(ImGuiCol_TableHeaderBg, theme.control);
    set(ImGuiCol_TableBorderStrong, theme.border);
    set(ImGuiCol_TableBorderLight, theme.border);
    set(ImGuiCol_TableRowBg, withAlpha(theme.panel, 0));
    set(ImGuiCol_TableRowBgAlt, withAlpha(theme.text, 8));
    set(ImGuiCol_TextLink, theme.accent);
    set(ImGuiCol_TextSelectedBg, theme.selection);
    set(ImGuiCol_DragDropTarget, theme.accent);
    set(ImGuiCol_NavCursor, theme.accent);
    set(ImGuiCol_NavWindowingHighlight, withAlpha(theme.text, 180));
    set(ImGuiCol_NavWindowingDimBg, withAlpha(theme.background, 128));
    set(ImGuiCol_ModalWindowDimBg, withAlpha(theme.background, 160));
}

} // namespace

std::array<float, 4> srgbColor(ThemeColor color) {
    constexpr float kScale = 1.0f / 255.0f;
    return {static_cast<float>((color.rgb >> 16) & 0xFFu) * kScale,
            static_cast<float>((color.rgb >> 8) & 0xFFu) * kScale, static_cast<float>(color.rgb & 0xFFu) * kScale,
            static_cast<float>(color.alpha) * kScale};
}

std::array<float, 4> linearColor(ThemeColor color) {
    const auto channel = [](std::uint32_t value) {
        const float encoded = static_cast<float>(value & 0xFFu) / 255.0f;
        return encoded <= 0.04045f ? encoded / 12.92f : std::pow((encoded + 0.055f) / 1.055f, 2.4f);
    };
    return {channel(color.rgb >> 16), channel(color.rgb >> 8), channel(color.rgb),
            static_cast<float>(color.alpha) / 255.0f};
}

std::array<float, 4> srgbFromLinear(const std::array<float, 3>& rgb) {
    const auto encode = [](float value) {
        // std::clamp keeps a NaN; the comparison turns it into 0.
        const float linear = value > 0.0f ? std::min(value, 1.0f) : 0.0f;
        return linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    };
    return {encode(rgb[0]), encode(rgb[1]), encode(rgb[2]), 1.0f};
}

void applyTheme(const ThemeTokens& theme, float displayScale) {
    ITH_ASSERT_MSG(ImGui::GetCurrentContext() != nullptr, "applyTheme needs the editor UI's ImGui context");
    ITH_ASSERT_MSG(displayScale > 0.0f, "the display scale is positive");
    if (ImGui::GetCurrentContext() == nullptr || !(displayScale > 0.0f)) {
        return;
    }
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle();
    setColors(style, theme);
    style.WindowPadding = {theme.windowPaddingX, theme.windowPaddingY};
    style.FramePadding = {theme.framePaddingX, theme.framePaddingY};
    style.ItemSpacing = {theme.itemSpacingX, theme.itemSpacingY};
    style.ItemInnerSpacing = {theme.innerSpacing, theme.innerSpacing};
    style.IndentSpacing = theme.indent;
    style.ScrollbarSize = theme.scrollbarSize;
    style.WindowRounding = theme.windowRounding;
    style.ChildRounding = theme.windowRounding;
    style.FrameRounding = theme.frameRounding;
    style.PopupRounding = theme.popupRounding;
    style.ScrollbarRounding = theme.frameRounding;
    style.GrabRounding = theme.frameRounding;
    style.TabRounding = theme.tabRounding;
    style.WindowBorderSize = theme.windowBorder;
    style.ChildBorderSize = theme.windowBorder;
    style.PopupBorderSize = theme.windowBorder;
    style.FrameBorderSize = theme.frameBorder;
    style.TabBarOverlineSize = theme.tabOverline;
    style.ScaleAllSizes(displayScale);
    style.FontSizeBase = theme.fontSize;
    style.FontScaleDpi = displayScale;
}

void pushFramePadding(float x, float y) {
    // As ScaleAllSizes scales the style's own sizes: by the display scale, down to whole pixels.
    const float scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(std::trunc(x * scale), std::trunc(y * scale)));
}

void popFramePadding() {
    ImGui::PopStyleVar();
}

void pushPrimaryButtonStyle(const ThemeTokens& theme) {
    ImGui::PushStyleColor(ImGuiCol_Button, toImGui(theme.accent));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, toImGui(theme.accentHovered));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, toImGui(theme.accentPressed));
    ImGui::PushStyleColor(ImGuiCol_Border, toImGui(theme.accent));
    ImGui::PushStyleColor(ImGuiCol_Text, toImGui(theme.onAccent));
    // SemiBold at the current size: dark text on the light fill blends thinner than light on dark.
    // EditorUi adds its fonts in UiFont's order.
    const ImVector<ImFont*>& fonts = ImGui::GetIO().Fonts->Fonts;
    const int bold = static_cast<int>(UiFont::Bold);
    ITH_ASSERT_MSG(bold < fonts.Size, "the primary button style needs the editor UI's fonts");
    ImGui::PushFont(fonts[bold], 0.0f);
}

void popPrimaryButtonStyle() {
    ImGui::PopFont();
    ImGui::PopStyleColor(5);
}

void pushActiveToolStyle(const ThemeTokens& theme) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Header));
    ImGui::PushStyleColor(ImGuiCol_Border, toImGui(theme.accent));
    ImGui::PushStyleColor(ImGuiCol_Text, toImGui(theme.accent));
}

void popActiveToolStyle() {
    ImGui::PopStyleColor(3);
}

void pushSelectableStyle(bool selected) {
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered,
                          ImGui::GetStyleColorVec4(selected ? ImGuiCol_Header : ImGuiCol_HeaderHovered));
}

void popSelectableStyle() {
    ImGui::PopStyleColor();
}

} // namespace ith
