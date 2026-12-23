#include "ith/editor_ui/EditorShell.h"

#include "ith/editor_core/AddShape.h"
#include "ith/editor_core/CommandRegistry.h"
#include "ith/editor_core/EditorLayout.h"
#include "ith/editor_core/EditorLog.h"
#include "ith/editor_core/EditorSession.h"
#include "ith/editor_core/Keymap.h"
#include "ith/editor_core/LayoutSession.h"
#include "ith/editor_core/PanelRegistry.h"
#include "ith/editor_core/PlaySession.h"
#include "ith/editor_core/Viewports.h"
#include "ith/editor_ui/DockLayout.h"
#include "ith/editor_ui/FileDialogs.h"
#include "ith/editor_ui/Icons.h"
#include "ith/editor_ui/PlayIndicators.h"
#include "ith/editor_ui/ShellSupport.h"
#include "ith/editor_ui/ThirdPartyNotices.h"
#include "ith/file_system/Path.h"
#include "ith/foundation/Assert.h"
#include "ith/foundation/Log.h"
#include "ith/foundation/StringUtils.h"
#include "ith/foundation/Version.h"
#include "ith/rhi/Capabilities.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace ith {
namespace {

using detail::argsWith;
using detail::rectOfItem;

ITH_LOG_CATEGORY(Play);

// The title of the About dialog and of its item in the Help menu.
constexpr std::string_view kAboutTitle = "About Ironthorn";

// Where the built-in commands appear in their menus, as in Unreal's editor; other commands of a
// menu's category follow by id.
constexpr std::array<std::string_view, 12> kMenuOrder = {
    "ith.file.new_level", "ith.file.open_level", "ith.file.save",
    "ith.file.save_as",   "ith.edit.undo",       "ith.edit.redo",
    "ith.edit.duplicate", "ith.edit.delete",     "ith.edit.delete_with_children",
    "ith.edit.rename",    "ith.edit.select_all", "ith.edit.select_none",
};

// The command of the status bar's Content Drawer button.
constexpr std::string_view kContentDrawerCommand = "ith.content.toggle_drawer";

// Every control the toolbar can show, with its icon: the one place labels get their icons, and the
// set every button's width covers, so Stop lands where Play was.
struct ToolbarChoice {
    std::string_view label;
    Icon icon;
};

constexpr std::array<ToolbarChoice, 8> kToolbarChoices{{
    {"Play", icons::kPlay},
    {"Simulate", icons::kSimulate},
    {"Stop", icons::kStop},
    {"Pause", icons::kPause},
    {"Resume", icons::kPlay},
    {"Step", icons::kStep},
    {"Possess", icons::kPossess},
    {"Eject", icons::kEject},
}};

// The main toolbar's transform tools, left to right.
struct ToolChoice {
    std::string_view command;
    std::string_view label;
    Icon icon;
    ViewportTool tool;
};

constexpr std::array<ToolChoice, 3> kToolChoices{{
    {"ith.viewport.translate_tool", "Translate", icons::kTranslate, ViewportTool::Translate},
    {"ith.viewport.rotate_tool", "Rotate", icons::kRotate, ViewportTool::Rotate},
    {"ith.viewport.scale_tool", "Scale", icons::kScale, ViewportTool::Scale},
}};

std::size_t menuRank(std::string_view id) {
    return static_cast<std::size_t>(std::ranges::find(kMenuOrder, id) - kMenuOrder.begin());
}

ImVec4 toImGui(ThemeColor color) {
    const std::array<float, 4> channels = srgbColor(color);
    return {channels[0], channels[1], channels[2], channels[3]};
}

// A toolbar control's tooltip: `label` with the first chord the keymap binds to `command`, then the
// command's tooltip, or why it can't run now.
std::string controlTooltip(const CommandDesc& command, const Keymap& keymap, std::string_view label,
                           const Expected<void>& enabled) {
    std::string tooltip(label);
    const std::vector<Chord> chords = keymap.chordsOf(command.id);
    if (!chords.empty()) {
        tooltip += " (" + chordLabel(chords.front()) + ")";
    }
    return tooltip + "\n" + (enabled ? command.tooltip : commandReason(enabled.error().message, command.id));
}

// The named layouts, the default first, as the Window menu and the layout menu list them.
std::vector<LayoutListing> layoutsInMenuOrder(LayoutSession& layouts) {
    std::vector<LayoutListing> listings = layouts.list().valueOr(std::vector<LayoutListing>{});
    const std::string chosen = layouts.defaultName();
    std::ranges::stable_partition(
        listings, [&chosen](const LayoutListing& layout) { return equalsIgnoreCaseAscii(layout.name, chosen); });
    return listings;
}

// Begins one of the shell's bars (the main toolbar, the status bar): a window at `position`, as wide
// as the main window and exactly `height` tall, its content `paddingY` below its top. ImGui grows a
// window to style.WindowMinSize, which is taller than these bars, so the minimum is lowered for Begin
// alone; the bar would cover the top of the dock space otherwise. End it with endShellBar(),
// whatever this returns.
bool beginShellBar(const char* name, ImVec2 position, float height, float paddingY) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(position);
    ImGui::SetNextWindowSize({viewport->WorkSize.x, height});
    ImGui::SetNextWindowViewport(viewport->ID);
    // NOLINTBEGIN(bugprone-signed-bitwise): ImGui's flags are int enums
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    // NOLINTEND(bugprone-signed-bitwise)
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(style.WindowPadding.x, paddingY));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
    const bool open = ImGui::Begin(name, nullptr, kFlags);
    // Only Begin sizes the bar; the popups and combos it opens keep the usual minimum.
    ImGui::PopStyleVar();
    return open;
}

void endShellBar() {
    ImGui::End();
    ImGui::PopStyleVar(2);
}

// One command as a menu item: its icon, display name and first chord, disabled with the reason as
// its tooltip while it can't run.
void drawMenuItem(EditorSession& session, const Keymap& keymap, EditorShellState& state, std::string_view id) {
    const CommandDesc* command = session.commands().find(id);
    if (command == nullptr) {
        return;
    }
    const Icon* icon = commandIcon(id);
    const std::string label =
        (icon != nullptr ? iconLabel(*icon, command->displayName) : command->displayName) + "###" + std::string(id);
    const std::vector<Chord> chords = keymap.chordsOf(id);
    const std::string shortcut = chords.empty() ? std::string() : chordLabel(chords.front());
    const Expected<void> enabled = session.commands().canInvoke(session, id);
    const bool chosen =
        ImGui::MenuItem(label.c_str(), shortcut.empty() ? nullptr : shortcut.c_str(), false, enabled.hasValue());
    const std::string tooltip = enabled ? command->tooltip : commandReason(enabled.error().message, id);
    state.menuItems.push_back(
        {.command = std::string(id), .rect = rectOfItem(), .enabled = enabled.hasValue(), .tooltip = tooltip});
    if (chosen) {
        runMenuCommand(session, id, state);
    }
    if (!tooltip.empty()) {
        ImGui::SetItemTooltip("%s", tooltip.c_str());
    }
}

void drawMenu(EditorSession& session, const Keymap& keymap, EditorShellState& state, std::string_view menu) {
    const std::vector<std::string> ids = menuCommands(session, menu);
    for (const std::string& id : ids) {
        drawMenuItem(session, keymap, state, id);
    }
    // Keep Simulation Changes belongs to Play, but the Edit menu is where it is looked for (spec 3.12);
    // once only, should a later registration put it in the Edit category.
    if (menu == "Edit" && session.commands().find(kKeepSimulationChanges) != nullptr &&
        std::ranges::find(ids, kKeepSimulationChanges) == ids.end()) {
        ImGui::Separator();
        drawMenuItem(session, keymap, state, kKeepSimulationChanges);
    }
}

static_assert(std::tuple_size_v<decltype(PlaceMenu::items)> == kShapeChoices.size(), "PlaceMenu holds every shape");

// The main toolbar's Place menu: the shapes, placed as the Outliner's Add Shape places them.
void drawPlaceMenu(EditorSession& session, EditorShellState& state) {
    constexpr std::string_view kCreate = "ith.entity.create";
    const Expected<void> enabled = session.commands().canExecute(session, kCreate);
    state.place = {.enabled = enabled.hasValue()};
    ImGui::BeginDisabled(!state.place.enabled);
    const bool open = detail::beginDropdown("##place", dropdownLabel(&icons::kPlus, "Place"));
    if (open) {
        for (std::size_t index = 0; index < kShapeChoices.size(); ++index) {
            const ShapeChoice& choice = kShapeChoices[index];
            const std::string name = iconLabel(shapeIcon(choice.shape), choice.name);
            if (ImGui::MenuItem(name.c_str())) {
                runMenuCommand(session, kCreate, state, addShapeArgs(choice.shape, session.viewports()));
            }
            const ImVec2 min = ImGui::GetItemRectMin();
            const ImVec2 max = ImGui::GetItemRectMax();
            state.place.items[index] = {.x = min.x, .y = min.y, .width = max.x - min.x, .height = max.y - min.y};
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (!open) {
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        state.place.button = {.x = min.x, .y = min.y, .width = max.x - min.x, .height = max.y - min.y};
        const std::string tooltip = enabled ? std::string("Add a shape in front of Viewport 1's camera")
                                            : commandReason(enabled.error().message, kCreate);
        ImGui::SetItemTooltip("%s", tooltip.c_str());
    }
}

// The transform tool buttons: square icons, the current tool's in the selection colour with an accent
// outline and icon.
void drawToolButtons(EditorSession& session, const Keymap& keymap, EditorShellState& state) {
    const float side = ImGui::GetFrameHeight();
    // A click runs once every button is drawn, so each shows the same tool.
    state.tools = transformToolButtons(session, keymap);
    std::string_view clicked;
    for (ToolButton& button : state.tools) {
        if (&button != &state.tools.front()) {
            ImGui::SameLine();
        }
        const std::string label = iconText(button.icon) + "###" + std::string(button.command);
        ImGui::BeginDisabled(!button.enabled);
        if (button.active) {
            pushActiveToolStyle(state.theme);
        }
        if (ImGui::Button(label.c_str(), ImVec2(side, side))) {
            clicked = button.command;
        }
        if (button.active) {
            popActiveToolStyle();
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", button.tooltip.c_str());
        button.rect = rectOfItem();
    }
    if (!clicked.empty()) {
        runMenuCommand(session, clicked, state);
    }
}

// The layout menu at the right end of the toolbar: the layout last loaded, and the named layouts.
void drawLayoutDropdown(EditorSession& session, EditorShellState& state) {
    constexpr std::string_view kLoad = "ith.window.load_layout";
    LayoutSession& layouts = session.layouts();
    const Expected<void> enabled = session.commands().canExecute(session, kLoad);
    state.layout = {.enabled = enabled.hasValue()};
    const std::string face =
        dropdownLabel(&icons::kLayout, layouts.name().empty() ? std::string("Layout") : layouts.name());
    // The dropdown's width: the face and the frame's padding.
    const float width = ImGui::CalcTextSize(face.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SameLine();
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - width;
    if (right > ImGui::GetCursorPosX()) {
        ImGui::SetCursorPosX(right);
    }
    ImGui::BeginDisabled(!state.layout.enabled);
    const bool open = detail::beginDropdown("##layout", face);
    if (open) {
        // The name is read before a choice changes it, so the frame checks one item.
        const std::string current = layouts.name();
        for (const LayoutListing& layout : layoutsInMenuOrder(layouts)) {
            if (ImGui::MenuItem(layout.name.c_str(), nullptr, equalsIgnoreCaseAscii(layout.name, current))) {
                runMenuCommand(session, kLoad, state, argsWith("name", layout.name));
            }
            state.layout.items.push_back({.label = layout.name, .rect = rectOfItem()});
        }
        ImGui::Separator();
        constexpr const char* kReset = "Reset Layout";
        if (ImGui::MenuItem(kReset)) {
            runMenuCommand(session, "ith.window.reset_layout", state);
        }
        state.layout.items.push_back({.label = kReset, .rect = rectOfItem()});
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (!open) {
        state.layout.button = rectOfItem();
        const std::string tooltip =
            enabled ? std::string("Load a saved layout of the panels") : commandReason(enabled.error().message, kLoad);
        ImGui::SetItemTooltip("%s", tooltip.c_str());
    }
}

// The main toolbar, `height` tall under the menu bar, its controls `paddingY` below its top and with
// the theme's toolbar padding: the Place menu, the transform tools, the play controls (spec 3.2), each
// a button of one width, so the controls that replace Play and Simulate keep their places, and the
// layout menu at the right end.
void drawToolbar(EditorSession& session, const Keymap& keymap, EditorShellState& state, float height, float paddingY) {
    const ImGuiStyle& style = ImGui::GetStyle();
    pushFramePadding(state.theme.toolbarPaddingX, state.theme.toolbarPaddingY);
    if (beginShellBar("Main toolbar###ith.main_toolbar", ImGui::GetMainViewport()->WorkPos, height, paddingY)) {
        float width = 0.0f;
        for (const ToolbarChoice& choice : kToolbarChoices) {
            const std::string text = iconLabel(choice.icon, choice.label);
            width = std::max(width, ImGui::CalcTextSize(text.c_str()).x);
        }
        width += style.FramePadding.x * 2.0f;
        const auto separator = [] {
            ImGui::SameLine();
            detail::toolbarSeparator();
        };
        drawPlaceMenu(session, state);
        separator();
        drawToolButtons(session, keymap, state);
        separator();
        // A click runs once every control is drawn: it changes the session, and so the controls.
        state.toolbar = playToolbarControls(session, keymap);
        std::string_view clicked;
        for (PlayToolbarControl& control : state.toolbar) {
            if (&control != &state.toolbar.front()) {
                ImGui::SameLine();
            }
            const std::string label = iconLabel(control.icon, control.label) + "###" + std::string(control.command);
            ImGui::BeginDisabled(!control.enabled);
            if (control.primary) {
                pushPrimaryButtonStyle(state.theme);
            }
            if (ImGui::Button(label.c_str(), ImVec2(width, 0.0f))) {
                clicked = control.command;
            }
            if (control.primary) {
                popPrimaryButtonStyle();
            }
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("%s", control.tooltip.c_str());
            control.rect = rectOfItem();
        }
        if (!clicked.empty()) {
            runMenuCommand(session, clicked, state);
        }
        drawLayoutDropdown(session, state);
    }
    endShellBar();
    popFramePadding();
}

// The status bar: the Content Drawer button (spec 3.16), the level's title, the play chip while a
// session exists (play spec 3.13) and the last command's result.
void drawStatusBar(EditorSession& session, const Keymap& keymap, EditorShellState& state, float height,
                   float paddingY) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    if (beginShellBar("Status bar###ith.status_bar",
                      {viewport->WorkPos.x, viewport->WorkPos.y + viewport->WorkSize.y - height}, height, paddingY)) {
        // Toggled on the press, as Ctrl + Space is: a release would first close the drawer as a click
        // outside it, then open it again.
        const std::string drawer = iconLabel(icons::kFolders, "Content Drawer");
        ImGui::Button(drawer.c_str());
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            runMenuCommand(session, kContentDrawerCommand, state);
        }
        const std::vector<Chord> chords = keymap.chordsOf(kContentDrawerCommand);
        const std::string tooltip = "Show or hide the content drawer" +
                                    (chords.empty() ? std::string() : " (" + chordLabel(chords.front()) + ")");
        ImGui::SetItemTooltip("%s", tooltip.c_str());
        ImGui::SameLine();
        detail::toolbarSeparator();
        const std::string title = documentTitle(session);
        ImGui::TextUnformatted(title.c_str());
        if (const PlayIndicator indicator = playIndicator(session); indicator != PlayIndicator::None) {
            const std::string chip =
                std::string(playIndicatorLabel(indicator)) + " " + formatPlayTime(session.play()->elapsedSeconds());
            ImGui::SameLine();
            ImGui::TextColored(toImGui(playIndicatorColor(indicator, state.theme)), "%s", chip.c_str());
        }
        ImGui::SameLine();
        detail::toolbarSeparator();
        state.statusIcon = nullptr;
        if (!state.status.empty()) {
            // A failure has the warning icon in the theme's warning colour; anything else the info icon.
            const bool failed = !state.lastResult;
            const std::string icon = iconText(failed ? icons::kWarning : icons::kInfo);
            if (failed) {
                ImGui::TextColored(toImGui(state.theme.warning), "%s", icon.c_str());
            } else {
                ImGui::TextUnformatted(icon.c_str());
            }
            state.statusIcon = failed ? &icons::kWarning : &icons::kInfo;
            ImGui::SameLine(0.0f, ImGui::CalcTextSize("  ").x);
            if (failed) {
                ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), "%s", state.status.c_str());
            } else {
                ImGui::TextUnformatted(state.status.c_str());
            }
        }
    }
    endShellBar();
}

// A session's play viewport (ADR-0053 decision 5) is opened once when its panel is closed; closed
// again during the session, it stays closed. EditorSession::startPlay chose it.
void showPlayViewport(EditorSession& session, EditorShellState& state) {
    const PlaySession* play = session.play();
    if (play == nullptr) {
        state.playViewportShown = 0;
        return;
    }
    if (state.playViewportShown == play->identity()) {
        return;
    }
    state.playViewportShown = play->identity();
    const std::string instance = Viewports::instanceId(play->viewport());
    if (session.panels().find(kViewportPanel) != nullptr && !isPanelOpen(session.layouts().current(), instance)) {
        if (const Expected<serialization::Value> opened =
                session.execute("ith.window.open_panel", argsWith("panel", instance));
            !opened) {
            ITH_LOG_WARNING(Play, "{}", opened.error().message);
        }
    }
}

// A submenu of the named layouts that runs `command` with the chosen name; `userOnly` lists only the
// user's own layouts, `checked` marks one.
void drawLayoutMenu(EditorSession& session, EditorShellState& state, const char* label, std::string_view command,
                    const std::vector<LayoutListing>& layouts, bool userOnly, std::string_view checked = {}) {
    const bool any =
        std::ranges::any_of(layouts, [userOnly](const LayoutListing& layout) { return layout.user || !userOnly; });
    if (!ImGui::BeginMenu(label, any)) {
        return;
    }
    for (const LayoutListing& layout : layouts) {
        if (userOnly && !layout.user) {
            continue;
        }
        if (ImGui::MenuItem(layout.name.c_str(), nullptr, equalsIgnoreCaseAscii(layout.name, checked))) {
            runMenuCommand(session, command, state, argsWith("name", layout.name));
        }
    }
    ImGui::EndMenu();
}

// The Window menu (ADR-0040 rule 14): the panels, checked when open, then the layout commands.
void drawWindowMenu(EditorSession& session, EditorShellState& state) {
    LayoutSession& layouts = session.layouts();
    const PanelRegistry& panels = session.panels();
    for (const std::string& instance : panels.instanceIds()) {
        const std::string label = panelWindowName(panels, instance);
        if (ImGui::MenuItem(label.c_str(), nullptr, isPanelOpen(layouts.current(), instance))) {
            runMenuCommand(session, "ith.window.open_panel", state, argsWith("panel", instance));
        }
    }
    if (!panels.instanceIds().empty()) {
        ImGui::Separator();
    }
    const std::vector<LayoutListing> listings = layoutsInMenuOrder(layouts);
    const std::string chosen = layouts.defaultName();
    drawLayoutMenu(session, state, "Load Layout", "ith.window.load_layout", listings, false);
    if (ImGui::MenuItem("Save Layout As...")) {
        state.openSaveLayout = true;
        state.layoutName = layouts.name();
    }
    drawLayoutMenu(session, state, "Set as Default", "ith.window.set_default_layout", listings, false, chosen);
    drawLayoutMenu(session, state, "Delete Layout", "ith.window.delete_layout", listings, true);
    ImGui::Separator();
    if (ImGui::MenuItem("Reset Layout")) {
        runMenuCommand(session, "ith.window.reset_layout", state);
    }
}

// The Save Layout As dialog: a name, then Save; an existing user layout asks to overwrite it.
void drawSaveLayoutDialog(EditorSession& session, EditorShellState& state) {
    constexpr const char* kPopup = "Save Layout As###ith.save_layout";
    if (state.openSaveLayout) {
        ImGui::OpenPopup(kPopup);
        state.openSaveLayout = false;
        state.confirmOverwrite = false;
    }
    if (!ImGui::BeginPopupModal(kPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    std::array<char, 65> name{};
    state.layoutName.copy(name.data(), name.size() - 1);
    if (ImGui::IsWindowAppearing()) {
        ImGui::SetKeyboardFocusHere();
    }
    if (ImGui::InputText("Name", name.data(), name.size())) {
        state.layoutName = name.data();
        state.confirmOverwrite = false;
    }
    if (state.confirmOverwrite) {
        ImGui::Text("A layout called '%s' exists. Overwrite it?", state.layoutName.c_str());
    }
    if (ImGui::Button(state.confirmOverwrite ? "Overwrite" : "Save")) {
        serialization::Value args = argsWith("name", state.layoutName);
        args.set("overwrite", serialization::Value::boolean(state.confirmOverwrite));
        runMenuCommand(session, "ith.window.save_layout_as", state, args);
        if (state.lastResult) {
            ImGui::CloseCurrentPopup();
        } else if (state.lastResult.error().code == "editor.layout.exists") {
            state.confirmOverwrite = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) {
        ImGui::CloseCurrentPopup();
    }
    if (!state.lastResult && state.lastCommand == "ith.window.save_layout_as" && !state.confirmOverwrite) {
        ImGui::TextUnformatted(state.status.c_str());
    }
    ImGui::EndPopup();
}

// The Help menu: About Ironthorn.
void drawHelpMenu(EditorShellState& state) {
    const std::string label = iconLabel(icons::kInfo, kAboutTitle);
    if (ImGui::MenuItem(label.c_str())) {
        state.openAbout = true;
    }
}

// The About dialog: the engine version and license, then the third-party software with its versions
// and licenses, and where the full license texts are.
void drawAboutDialog(EditorShellState& state) {
    const std::string popup = std::string(kAboutTitle) + "###ith.about";
    if (state.openAbout) {
        ImGui::OpenPopup(popup.c_str());
        state.openAbout = false;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize({std::min(em * 60.0f, viewport->WorkSize.x), std::min(em * 40.0f, viewport->WorkSize.y)},
                             ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(popup.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings)) {
        return;
    }
    ImGui::Text("Ironthorn %.*s", static_cast<int>(kEngineVersionString.size()), kEngineVersionString.data());
    ImGui::TextUnformatted(kEngineLicenseNote.data(), kEngineLicenseNote.data() + kEngineLicenseNote.size());
    ImGui::Separator();
    ImGui::TextUnformatted("Third-party software used by Ironthorn and its tools");
    const ImGuiStyle& style = ImGui::GetStyle();
    // The table scrolls; the note and Close stay under it.
    const float below =
        ImGui::GetTextLineHeightWithSpacing() * 3.0f + ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y;
    // NOLINTBEGIN(bugprone-signed-bitwise): ImGui's flags are int enums
    constexpr ImGuiTableFlags kTable = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                       ImGuiTableFlags_SizingStretchProp;
    // NOLINTEND(bugprone-signed-bitwise)
    if (ImGui::BeginTable(
            "##notices", 3, kTable,
            ImVec2(0.0f, std::max(ImGui::GetContentRegionAvail().y - below, ImGui::GetFrameHeight() * 4.0f)))) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 0.35f);
        ImGui::TableSetupColumn("Version", ImGuiTableColumnFlags_WidthStretch, 0.2f);
        ImGui::TableSetupColumn("License", ImGuiTableColumnFlags_WidthStretch, 0.45f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        for (const ThirdPartyNotice& notice : thirdPartyNotices()) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextWrapped("%s", notice.name.c_str());
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", notice.url.c_str());
            ImGui::PopStyleColor();
            ImGui::TableSetColumnIndex(1);
            ImGui::TextWrapped("%s", notice.version.c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextWrapped("%s", notice.license.c_str());
        }
        ImGui::EndTable();
    }
    ImGui::TextWrapped("%.*s", static_cast<int>(kLicenseTextsNote.size()), kLicenseTextsNote.data());
    if (ImGui::Button("Close")) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// The size of the array member `key` of `result`; 0 when it is missing.
std::size_t countOf(const serialization::Value& result, std::string_view key) {
    const serialization::Value* list = result.kind() == serialization::Value::Kind::Object ? result.find(key) : nullptr;
    return list != nullptr && list->kind() == serialization::Value::Kind::Array ? list->elements().size() : 0;
}

// "<n> <singular>", or "<n> <plural>" unless n is 1.
std::string counted(std::size_t count, std::string_view singular, std::string_view plural) {
    return std::to_string(count) + " " + std::string(count == 1 ? singular : plural);
}

// The string member `key` of an object; empty when missing.
std::string memberText(const serialization::Value& value, std::string_view key) {
    const serialization::Value* member = value.kind() == serialization::Value::Kind::Object ? value.find(key) : nullptr;
    return member != nullptr && member->kind() == serialization::Value::Kind::String ? member->asString()
                                                                                     : std::string();
}

// Logs each warning, skipped and ignored entry of a Keep Simulation Changes result.
void logKeepDetails(const serialization::Value& result) {
    for (const std::string_view key : {std::string_view("skipped"), std::string_view("ignored")}) {
        const serialization::Value* list = result.find(key);
        if (list == nullptr || list->kind() != serialization::Value::Kind::Array) {
            continue;
        }
        for (const serialization::Value& entry : list->elements()) {
            const std::string component = memberText(entry, "component");
            ITH_LOG_WARNING(Play, "Keep Simulation Changes: {} {}{}{}: {}", key, memberText(entry, "id"),
                            component.empty() ? "" : " ", component, memberText(entry, "reason"));
        }
    }
    if (const serialization::Value* warnings = result.find("warnings");
        warnings != nullptr && warnings->kind() == serialization::Value::Kind::Array) {
        for (const serialization::Value& warning : warnings->elements()) {
            ITH_LOG_WARNING(Play, "Keep Simulation Changes: {}", memberText(warning, "message"));
        }
    }
}

} // namespace

std::vector<PlayToolbarControl> playToolbarControls(EditorSession& session, const Keymap& keymap) {
    std::vector<PlayToolbarControl> controls;
    const auto add = [&](std::string_view command, std::string_view label) {
        const CommandDesc* desc = session.commands().find(command);
        if (desc == nullptr) {
            return;
        }
        const Expected<void> enabled = session.commands().canInvoke(session, command);
        std::string tooltip = controlTooltip(*desc, keymap, label, enabled);
        const auto choice = std::ranges::find(kToolbarChoices, label, &ToolbarChoice::label);
        ITH_ASSERT_MSG(choice != kToolbarChoices.end(), "every toolbar label is in kToolbarChoices");
        if (choice == kToolbarChoices.end()) {
            return;
        }
        controls.push_back({.command = command,
                            .label = label,
                            .icon = choice->icon,
                            .enabled = enabled.hasValue(),
                            .primary = enabled.hasValue() && command == "ith.play.play",
                            .tooltip = std::move(tooltip)});
    };
    const PlaySession* play = session.play();
    if (play == nullptr) {
        add("ith.play.play", "Play");
        add("ith.play.simulate", "Simulate");
        return controls;
    }
    add("ith.play.stop", "Stop");
    add("ith.play.pause", play->paused() ? "Resume" : "Pause");
    add("ith.play.step", "Step");
    add("ith.play.possess_or_eject", play->possessed() ? "Eject" : "Possess");
    return controls;
}

std::array<ToolButton, 3> transformToolButtons(EditorSession& session, const Keymap& keymap) {
    std::array<ToolButton, 3> buttons{};
    const ViewportTool current = session.viewports().tool();
    for (std::size_t index = 0; index < kToolChoices.size(); ++index) {
        const ToolChoice& choice = kToolChoices[index];
        ToolButton& button = buttons[index];
        button = {.command = choice.command,
                  .label = choice.label,
                  .icon = choice.icon,
                  .active = choice.tool == current,
                  .tooltip = std::string(choice.label)};
        if (const CommandDesc* desc = session.commands().find(choice.command); desc != nullptr) {
            const Expected<void> enabled = session.commands().canInvoke(session, choice.command);
            button.enabled = enabled.hasValue();
            button.tooltip = controlTooltip(*desc, keymap, choice.label, enabled);
        }
    }
    return buttons;
}

std::string editorWindowTitle(const EditorSession& session) {
    std::string title = documentTitle(session);
    const std::string directory = fs::normalizePath(session.options().projectDirectory);
    if (const std::string_view project = fs::fileName(directory); !project.empty()) {
        title += " - " + std::string(project);
    }
    return title + " - Ironthorn Editor";
}

std::vector<std::string> menuCommands(const EditorSession& session, std::string_view menu) {
    std::vector<const CommandDesc*> commands;
    for (const CommandDesc* command : session.commands().commands()) {
        if (command->category == menu) {
            commands.push_back(command);
        }
    }
    // commands() is ordered by id, so a stable sort keeps that order among the unranked ones.
    std::ranges::stable_sort(
        commands, [](const CommandDesc* a, const CommandDesc* b) { return menuRank(a->id) < menuRank(b->id); });
    std::vector<std::string> ids;
    ids.reserve(commands.size());
    for (const CommandDesc* command : commands) {
        ids.push_back(command->id);
    }
    return ids;
}

std::string chordLabel(const Chord& chord) {
    std::string text = toString(chord);
    // The stable control name of a key starts with its device ("Keyboard.Z"); menus show the key.
    constexpr std::string_view kDevice = "Keyboard.";
    if (const std::size_t at = text.find(kDevice); at != std::string::npos) {
        text.erase(at, kDevice.size());
    }
    return text;
}

std::string documentTitle(const EditorSession& session) {
    const EditorDocument& document = session.document();
    std::string title = document.name();
    if (document.dirty()) {
        title += " *";
    }
    return title;
}

void logEditorStartup(const EditorSession& session, const rhi::Capabilities& capabilities) {
    ITH_LOG_INFO(Editor, "Ironthorn {} editor", kEngineVersionString);
    ITH_LOG_INFO(Editor, "Project: {}", session.options().projectDirectory);
    const rhi::AdapterInfo& adapter = capabilities.adapter;
    switch (capabilities.backend) {
        case rhi::Backend::D3D12:
        case rhi::Backend::Vulkan:
            ITH_LOG_INFO(Editor, "Rendering with {} on '{}'{}",
                         capabilities.backend == rhi::Backend::D3D12 ? "Direct3D 12" : "Vulkan", adapter.name,
                         adapter.software ? " (software)" : "");
            break;
        case rhi::Backend::Null:
            ITH_LOG_INFO(Editor, "Rendering on the null device: nothing is drawn");
            break;
    }
    ITH_LOG_INFO(Editor, "Level: {}", session.document().name());
}

void runMenuCommand(EditorSession& session, std::string_view id, EditorShellState& state,
                    const serialization::Value& args) {
    const CommandDesc* command = session.commands().find(id);
    // A prompt that reports its own result sets lastCommand (registerKeepSimulationChanges).
    state.lastCommand.clear();
    // A menu item without arguments is a user's gesture: a prompt may ask for the input (Rename).
    const Expected<serialization::Value> result = args.kind() == serialization::Value::Kind::Null
                                                      ? session.commands().invoke(session, id)
                                                      : session.execute(id, args);
    if (result && state.lastCommand == id) {
        return;
    }
    state.lastCommand = std::string(id);
    if (result) {
        state.lastResult = {};
        state.status = command != nullptr ? command->displayName : std::string(id);
    } else {
        // The log keeps the command id for the Output Log; the status bar shows the reason alone.
        ITH_LOG_WARNING(Editor, "{}", result.error().message);
        state.lastResult = makeUnexpected(result.error());
        state.status = commandReason(result.error().message, id);
    }
}

std::string keptChangesNotice(const serialization::Value& result) {
    const serialization::Value* kept =
        result.kind() == serialization::Value::Kind::Object ? result.find("kept") : nullptr;
    std::size_t components = 0;
    std::size_t entities = 0;
    if (kept != nullptr && kept->kind() == serialization::Value::Kind::Array) {
        for (const serialization::Value& entry : kept->elements()) {
            ++entities;
            components += countOf(entry, "components");
        }
    }
    std::string notice = entities == 0 ? std::string("Nothing to keep")
                                       : "Kept " + counted(components, "component", "components") + " of " +
                                             counted(entities, "entity", "entities");
    if (const std::size_t skipped = countOf(result, "skipped"); skipped > 0) {
        notice += ", " + std::to_string(skipped) + " skipped";
    }
    if (const std::size_t ignored = countOf(result, "ignored"); ignored > 0) {
        notice += ", " + std::to_string(ignored) + " ignored";
    }
    if (const std::size_t warnings = countOf(result, "warnings"); warnings > 0) {
        notice += ", " + counted(warnings, "warning", "warnings");
    }
    return notice;
}

KeepChangesPrompt registerKeepSimulationChanges(EditorSession& session, EditorShellState& state) {
    return {session, state};
}

KeepChangesPrompt::~KeepChangesPrompt() {
    m_session->commands().setPrompt(kKeepSimulationChanges, {});
}

KeepChangesPrompt::KeepChangesPrompt(EditorSession& session, EditorShellState& state) : m_session(&session) {
    session.commands().setPrompt(kKeepSimulationChanges, [&state](EditorSession& running) {
        const Expected<serialization::Value> result =
            running.execute(kKeepSimulationChanges, serialization::Value::object());
        state.lastCommand = std::string(kKeepSimulationChanges);
        if (!result) {
            ITH_LOG_WARNING(Play, "{}", result.error().message);
            state.lastResult = makeUnexpected(result.error());
            state.status = commandReason(result.error().message, kKeepSimulationChanges);
            return true;
        }
        const std::string notice = keptChangesNotice(*result);
        ITH_LOG_INFO(Play, "Keep Simulation Changes: {}", notice);
        logKeepDetails(*result);
        state.lastResult = {};
        state.status = notice;
        return true;
    });
}

void drawEditorShell(EditorSession& session, const Keymap& keymap, EditorShellState& state, DockLayout& dock) {
    showPlayViewport(session, state);
    state.menuItems.clear();
    if (ImGui::BeginMainMenuBar()) {
        for (std::size_t index = 0; index < kShellMenus.size(); ++index) {
            const std::string_view menu = kShellMenus[index];
            const std::string name(menu);
            const bool open = ImGui::BeginMenu(name.c_str());
            state.menuTitles[index] = rectOfItem();
            if (open) {
                if (menu == "Window") {
                    drawWindowMenu(session, state);
                } else if (menu == "Help") {
                    drawHelpMenu(state);
                } else {
                    drawMenu(session, keymap, state, menu);
                }
                ImGui::EndMenu();
            }
        }
        ImGui::EndMainMenuBar();
    }
    drawSaveLayoutDialog(session, state);
    drawFileDialogs(session, state);
    drawAboutDialog(state);
    // The bars' controls sit half the window padding from their edges; the toolbar's are larger.
    const float barPadding = ImGui::GetStyle().WindowPadding.y * 0.5f;
    const float statusHeight = ImGui::GetFrameHeight() + barPadding * 2.0f;
    pushFramePadding(state.theme.toolbarPaddingX, state.theme.toolbarPaddingY);
    const float toolbarHeight = ImGui::GetFrameHeight() + barPadding * 2.0f;
    popFramePadding();
    drawToolbar(session, keymap, state, toolbarHeight, barPadding);
    dock.draw(statusHeight, toolbarHeight);
    drawStatusBar(session, keymap, state, statusHeight, barPadding);
}

} // namespace ith
