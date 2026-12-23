#pragma once

// The editor's look as design tokens (ADR-0029 rules 8, 11 and 13): colours, spacing, radii and
// type sizes, which applyTheme() maps onto Dear ImGui's style. Layout, panel names and shortcuts
// are not the theme's business; ADR-0008 decides them.
//
// Colours are sRGB hex values (0xRRGGBB), as designers give them; the renderer decodes them to
// linear before blending. Sizes are in display-independent units: applyTheme() multiplies them by
// the window's display scale, so a 150% display gets 1.5 times larger spacing and text without
// rebuilding the font atlas.
//
// defaultDarkTheme() is the editor's theme: flat, dark grey surfaces with a lime accent. Lime marks
// primary actions and active states only, so no status, axis or play colour is close to it.

#include <array>
#include <cstdint>

namespace ith {

// The fonts of the editor (ADR-0029 rule 14), which EditorUi loads in this order. Text and Bold
// carry the icon font merged in.
enum class UiFont : std::uint8_t {
    Text,
    Bold,
    Mono,
};

// An sRGB colour, 0xRRGGBB, with an alpha of 0 to 255.
struct ThemeColor {
    std::uint32_t rgb = 0;
    std::uint8_t alpha = 255;

    friend bool operator==(const ThemeColor&, const ThemeColor&) = default;
};

struct ThemeTokens {
    // Surfaces: the window behind every panel, which also fills input fields and check boxes;
    // panels; raised controls (buttons, component headers), hovered and pressed; and popups, menus
    // and tab bars. Borders outline windows and controls.
    ThemeColor background{0x151719};
    ThemeColor panel{0x1C1F22};
    ThemeColor control{0x292E32};
    ThemeColor controlHovered{0x32383D};
    ThemeColor controlActive{0x3A4146};
    ThemeColor popup{0x222629};
    ThemeColor border{0x383E43};
    // Text, and secondary text: hints, notes, read-only values and disabled rows.
    ThemeColor text{0xD8DADD};
    ThemeColor textDisabled{0xA1A8AE};
    // The accent: primary buttons, the active tab, checks, sliders, drop targets and focus.
    // accentPressed is a pressed primary button, onAccent the text and icons on an accent fill.
    ThemeColor accent{0xB8E34A};
    ThemeColor accentHovered{0xC8F05A};
    ThemeColor accentPressed{0xA0CA36};
    ThemeColor onAccent{0x151719};
    // The background of selected rows, tiles, list entries and text.
    ThemeColor selection{0x34431F};
    // Status colours, for the Output Log and the status bar.
    ThemeColor warning{0xE6B85C};
    ThemeColor error{0xE36C6C};
    // The Viewport panel (ADR-0042 rules 18 and 20): the background behind the scene, the grid's
    // minor (1 m) and major (10 m) lines and its X (z = 0) and Z (x = 0) axis lines, and the tint of
    // selected shapes. The alphas of the grid colours are the lines' opacity.
    ThemeColor viewportBackground{0x222629};
    ThemeColor gridMinor{0x59636B, 110};
    ThemeColor gridMajor{0x747D84, 170};
    ThemeColor gridAxisX{0xE35D5D, 230};
    ThemeColor gridAxisZ{0x65A9DC, 230};
    ThemeColor viewportSelection{0xF0A030};
    // The axis colours: the gizmos' X, Y and Z handles (ADR-0042 rule 24; a plane square takes the
    // colour of the axis normal to it) and the bars on Details' X, Y and Z fields; and the gizmo
    // handle under the pointer or being dragged. The Y green leans to blue, away from the accent.
    ThemeColor gizmoAxisX{0xE35D5D};
    ThemeColor gizmoAxisY{0x3FBF6F};
    ThemeColor gizmoAxisZ{0x65A9DC};
    ThemeColor gizmoHovered{0xFFD94A};
    // Play In Editor (ADR-0053 decision 4, docs/specs/play-in-editor.md 3.13): the play viewport's
    // border and label and the status bar's chip while running possessed (Playing), running ejected
    // (Simulating) and paused (Paused).
    ThemeColor playActive{0xC678DD};
    ThemeColor playSimulate{0x65A9DC};
    ThemeColor playPaused{0xE6B85C};

    // The base type size, and the monospace size, in units. Icons are drawn iconSize tall, a little
    // larger than the text they stand next to, and centred on it.
    float fontSize = 14.0f;
    float monoFontSize = 13.0f;
    float iconSize = 16.0f;
    // Padding inside windows, frames (controls) and between items, horizontal then vertical, and the
    // spacing between the parts of one control (a check box and its label, a vector's fields).
    float windowPaddingX = 10.0f;
    float windowPaddingY = 8.0f;
    float framePaddingX = 8.0f;
    float framePaddingY = 5.0f;
    float itemSpacingX = 8.0f;
    float itemSpacingY = 6.0f;
    float innerSpacing = 4.0f;
    float indent = 16.0f;
    float scrollbarSize = 12.0f;
    // The padding of the larger controls: the panels' tabs and the main toolbar's buttons and menus.
    float tabPaddingX = 10.0f;
    float tabPaddingY = 7.0f;
    float toolbarPaddingX = 10.0f;
    float toolbarPaddingY = 7.0f;
    // Corner radii: slight on controls, tabs and popups, none on the docked windows.
    float windowRounding = 0.0f;
    float frameRounding = 4.0f;
    float popupRounding = 4.0f;
    float tabRounding = 4.0f;
    // Border widths of windows and frames; 0 draws none. The accent line along the top of each
    // panel's selected tab.
    float windowBorder = 1.0f;
    float frameBorder = 1.0f;
    float tabOverline = 2.0f;

    friend bool operator==(const ThemeTokens&, const ThemeTokens&) = default;
};

// The dark theme the editor uses by default.
[[nodiscard]] inline ThemeTokens defaultDarkTheme() {
    return {};
}

// The colour as its sRGB-encoded channels and alpha in 0..1, as ImGui's style and vertex colours take
// them (the renderer decodes them, ADR-0029 rule 11).
[[nodiscard]] std::array<float, 4> srgbColor(ThemeColor color);

// The colour as linear RGB and alpha in 0..1: each sRGB channel decoded, the alpha scaled. For clear
// colours of sRGB targets and colours shaders blend in linear space.
[[nodiscard]] std::array<float, 4> linearColor(ThemeColor color);

// The linear colour `rgb`, each channel clamped to 0..1 (a NaN becomes 0), as sRGB-encoded channels
// and an alpha of 1, as ImGui's colours take them: for swatches of colours stored linear.
[[nodiscard]] std::array<float, 4> srgbFromLinear(const std::array<float, 3>& rgb);

// Applies `theme` to the current ImGui context's style, its sizes times `displayScale`: resets
// the style, sets its colour table from the tokens, scales every size, and sets the font size and
// the DPI font scale. Call it at start-up and on WindowDisplayScaleChanged.
// Preconditions (asserted): an ImGui context exists (EditorUi owns it); `displayScale` is positive.
void applyTheme(const ThemeTokens& theme, float displayScale);

// Sets the frame padding of the controls drawn until popFramePadding() to `x` and `y` units times the
// display scale applyTheme() last set, rounded down to whole pixels as applyTheme() rounds: the
// larger controls' padding (ThemeTokens::tabPaddingX, toolbarPaddingX and their Y). Preconditions:
// inside a UI frame; every push is popped.
void pushFramePadding(float x, float y);
void popFramePadding();

// Colours the buttons drawn until popPrimaryButtonStyle() as a primary action: an accent fill and
// outline with onAccent text in the SemiBold font. For enabled buttons only; a disabled one keeps
// the normal style.
// Preconditions: inside a UI frame of EditorUi, whose fonts are loaded (asserted); every push is
// popped in the same window.
void pushPrimaryButtonStyle(const ThemeTokens& theme);
void popPrimaryButtonStyle();

// Colours the buttons drawn until popActiveToolStyle() as the current tool of a set (the transform
// tools of the main and the viewport toolbars): the selection colour's fill with an accent outline
// and accent text and icon. Preconditions: inside a UI frame; every push is popped.
void pushActiveToolStyle(const ThemeTokens& theme);
void popActiveToolStyle();

// For the one tree node or Selectable drawn until popSelectableStyle(): when `selected`, it keeps
// the selection colour under the pointer instead of the hover colour. Preconditions: inside a UI
// frame; every push is popped in the same window.
void pushSelectableStyle(bool selected);
void popSelectableStyle();

} // namespace ith
