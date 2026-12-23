#pragma once

// The editor's shell (ADR-0008 rule 2, ADR-0029, ADR-0040, ADR-0053): the main menu bar, the main
// toolbar, the dock space with its panels and the status bar. The File and Edit menus list the
// commands of those categories from the command registry, with the first chord the keymap binds to
// each; the Edit menu ends with Keep Simulation Changes. Choosing one runs it through the registry,
// as every action does (ADR-0037 rule 1). The Window menu lists the panels (checked when open) and
// the layout commands: Load Layout, Save Layout As (a dialog asks for the name and confirms an
// overwrite), Set as Default, Delete Layout (user layouts) and Reset Layout. The Help menu holds
// About Ironthorn, a dialog with the engine version and the third-party software with its versions
// and licenses (ThirdPartyNotices.h); opening it changes nothing, so it is not a command, like the
// Save Layout As dialog. A command that can't run now is shown disabled with its reason as the
// tooltip; one that fails reports its error in the status bar, both without the command id
// (commandReason), and logs the full error as a warning in the category "Editor".
//
// A menu item runs its command without arguments, as a user's gesture (CommandRegistry::invoke);
// a command that needs input gets it through its prompt. The File commands' prompts
// (registerFilePrompts, FileDialogs.h) open the shell's dialogs: Open Level, Save Level As, and the unsaved-changes
// question before New Level and Open Level; the dialogs then run the commands with arguments.
// Commands that only scripts can use (ith.selection.set) are in no menu.
//
// The main toolbar, a strip under the menu bar over the whole window, holds, left to right, the
// Place menu, the transform tool buttons (transformToolButtons), the Play In Editor controls
// (docs/specs/play-in-editor.md 3.2; playToolbarControls), and at its right end the layout menu.
// Place (ADR-0008 rule 2's place-actor menu) lists the shapes (kShapeChoices); choosing one runs
// ith.entity.create with addShapeArgs, as the Outliner's Add Shape does: one undo entry, the new
// entity selected. The menu is disabled, with the reason as its tooltip, while that command can't
// run (while playing, during an interaction or while a level is being opened). The tool buttons
// run ith.viewport.translate_tool, rotate_tool and scale_tool, as the viewport toolbar's do, and
// the current tool's button has the selection colour. The layout menu shows the layout last loaded
// and lists the named layouts, the default first, as Window > Load Layout does: choosing one runs
// ith.window.load_layout with its name, and Reset Layout at the end runs ith.window.reset_layout.
// It is disabled, with the reason as its tooltip, while Load Layout can't run.
//
// The toolbar and the status bar are exactly as tall as the shell reserves for them: ImGui would
// otherwise grow them to its minimum window size (style.WindowMinSize), over the dock space. The
// status bar starts with the
// Content Drawer button, which runs ith.content.toggle_drawer on the press
// (docs/specs/content-browser.md 3.16), then shows the level's title, while a play session exists a
// chip with its state and the game's elapsed time (spec 3.13, PlayIndicators.h), and the last
// command's result.
//
// Play In Editor plays in the selected viewport (ADR-0053 decision 5; EditorSession::startPlay plays
// in ith.viewport.1 when the selected one's panel is closed). When a session starts in a viewport
// whose panel is closed, the shell opens it, once per session.

#include "ith/editor_ui/EditorUi.h"
#include "ith/editor_ui/FileDialogs.h"
#include "ith/editor_ui/Icons.h"
#include "ith/editor_ui/Theme.h"
#include "ith/foundation/Expected.h"
#include "ith/serialization/Value.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ith {

class DockLayout;
class EditorSession;
class Keymap;
struct Chord;

namespace rhi {
struct Capabilities;
} // namespace rhi

// The menus of the main menu bar, in order; File and Edit list the commands of the category of their
// name, Window the panels and the layout commands, Help About Ironthorn.
inline constexpr std::array<std::string_view, 4> kShellMenus = {"File", "Edit", "Window", "Help"};

// What the About dialog says about the engine's own license, under its version.
inline constexpr std::string_view kEngineLicenseNote = "Licensed under the Apache License, Version 2.0.";

// One transform tool button of the main toolbar.
struct ToolButton {
    // The command it runs, without arguments, as a user's gesture: ith.viewport.translate_tool,
    // rotate_tool or scale_tool. This and `label` view static strings.
    std::string_view command;
    // "Translate", "Rotate" or "Scale"; the button shows only the icon.
    std::string_view label;
    Icon icon;
    // The tool is the current one (Viewports::tool()).
    bool active = false;
    // Whether a click can run the command now (CommandRegistry::canInvoke).
    bool enabled = false;
    // The label with the first chord the keymap binds ("Translate (W)"), then, on a second line, the
    // command's tooltip, or why it can't run now.
    std::string tooltip;
    // Where the shell drew it (EditorShellState::tools); empty from transformToolButtons.
    UiRect rect;
};

// One item of the main toolbar's layout menu as the last frame drew it.
struct LayoutMenuItem {
    std::string label;
    UiRect rect;
};

// The main toolbar's layout menu as the last frame drew it.
struct LayoutMenu {
    // Whether it can be opened: ith.window.load_layout can run now.
    bool enabled = false;
    // Its button, while the menu is closed; empty while it is open.
    UiRect button;
    // While the menu is open: the named layouts in menu order, then "Reset Layout"; empty otherwise.
    std::vector<LayoutMenuItem> items;
};

// One control of the main toolbar.
struct PlayToolbarControl {
    // The command it runs, without arguments, as a user's gesture (CommandRegistry::invoke). This
    // and `label` view static strings.
    std::string_view command;
    // "Play", "Simulate", "Stop", "Pause", "Resume", "Step", "Possess" or "Eject".
    std::string_view label;
    // The icon before the label.
    Icon icon;
    // Whether a click can run the command now (CommandRegistry::canInvoke).
    bool enabled = false;
    // Drawn as the primary action (an accent fill): Play, while it can run.
    bool primary = false;
    // The label with the first chord the keymap binds ("Play (Alt+P)"), then, on a second line, the
    // command's tooltip, or why it can't run now.
    std::string tooltip;
    // Where the shell drew it (EditorShellState::toolbar); empty from playToolbarControls.
    UiRect rect;
};

// One command item of the File or Edit menu as the last frame drew it.
struct MenuItemRect {
    std::string command;
    UiRect rect;
    // Whether a click can run it (CommandRegistry::canInvoke); a disabled item is greyed out.
    bool enabled = false;
    // Its tooltip: the command's tooltip, or why it can't run now without the command id
    // (commandReason).
    std::string tooltip;
};

// The main toolbar's Place menu as the last frame drew it.
struct PlaceMenu {
    // Whether it can be opened: ith.entity.create can run now.
    bool enabled = false;
    // Its button, while the menu is closed; empty while it is open.
    UiRect button;
    // The shapes' items, in kShapeChoices order, while the menu is open; empty otherwise.
    std::array<UiRect, 4> items{};
};

// What the shell keeps between frames.
struct EditorShellState {
    // The status bar's message: the last command chosen from a menu or the toolbar, or why it failed
    // (without the command id; lastResult holds the full error).
    std::string status = "Ready";
    // The id of the last command chosen from a menu, and its result.
    std::string lastCommand;
    Expected<void> lastResult;
    // The icon the status bar showed before its message: icons::kWarning in the theme's warning
    // colour after a failure, icons::kInfo otherwise; nullptr while the message is empty.
    const Icon* statusIcon = nullptr;
    // The Save Layout As dialog: open it on the next frame, its name field, and whether it asks to
    // overwrite an existing layout.
    bool openSaveLayout = false;
    std::string layoutName;
    bool confirmOverwrite = false;
    // The colours of the status bar's play chip and the toolbar's primary button: the application
    // sets the UI's (EditorUi::theme()).
    ThemeTokens theme = defaultDarkTheme();
    // The identity of the play session whose viewport the shell last made sure is open; 0 for none.
    std::uint64_t playViewportShown = 0;
    // The main toolbar's controls as the last frame drew them, with their rectangles.
    std::vector<PlayToolbarControl> toolbar;
    // The main toolbar's Place menu as the last frame drew it.
    PlaceMenu place;
    // The main toolbar's transform tool buttons as the last frame drew them.
    std::array<ToolButton, 3> tools{};
    // The main toolbar's layout menu as the last frame drew it.
    LayoutMenu layout;
    // Open the About dialog on the next frame (Help > About Ironthorn).
    bool openAbout = false;
    // The File menu's dialogs (FileDialogs.h), opened by the prompts registerFilePrompts sets.
    OpenLevelDialog openLevel;
    SaveLevelDialog saveLevel;
    UnsavedQuestion unsaved;
    // The command items of the open File or Edit menu as the last frame drew them; empty while
    // neither is open.
    std::vector<MenuItemRect> menuItems;
    // The menu bar's titles, in kShellMenus order, as the last frame drew them.
    std::array<UiRect, kShellMenus.size()> menuTitles{};
};

// The transform tool buttons of the main toolbar, left to right: Translate, Rotate and Scale, the
// current tool's active. A button whose command isn't registered is disabled.
[[nodiscard]] std::array<ToolButton, 3> transformToolButtons(EditorSession& session, const Keymap& keymap);

// The main window's title: documentTitle, then the project's name (the last segment of the session's
// project directory, left out when that is empty or a root; a relative "." or ".." would show as
// it is, so the editor makes --project absolute), then "Ironthorn Editor", joined by " - ":
// "Main * - Sample - Ironthorn Editor". The application sets it on its window (Window::setTitle)
// when it changes.
[[nodiscard]] std::string editorWindowTitle(const EditorSession& session);

// The play controls the main toolbar shows now, left to right (spec 3.2): without a session Play and
// Simulate; with one Stop, Pause or Resume, Step and Eject or Possess, so Stop takes Play's place.
// Step is disabled unless the session is paused; every control is disabled while its command can't
// run.
[[nodiscard]] std::vector<PlayToolbarControl> playToolbarControls(EditorSession& session, const Keymap& keymap);

// The text a menu shows for a chord: "Ctrl+Z", "Ctrl+Alt+S", "Delete".
[[nodiscard]] std::string chordLabel(const Chord& chord);

// The document's title, as the status bar and the window title show it: the level's name
// (EditorDocument::name: "Main", or "Untitled" before it is saved), with " *" when it has unsaved
// changes.
[[nodiscard]] std::string documentTitle(const EditorSession& session);

// Logs the editor's start-up summary at Info in the category "Editor" (EditorLog.h); the Output
// Log shows it when its sink was installed before the call. It lives here, not in editor_core,
// because it names the RHI device the editor renders with and editor_core doesn't depend on
// rhi. The lines:
//   Ironthorn 0.3.0-dev editor
//   Project: <the session's project directory>
//   Rendering with Direct3D 12 on 'NVIDIA GeForce RTX 3060'   (Vulkan, or the null device;
//                                                             " (software)" for a software GPU)
//   Level: Untitled                                           (EditorDocument::name)
void logEditorStartup(const EditorSession& session, const rhi::Capabilities& capabilities);

// The commands a shell menu lists, in menu order: the built-in ones as in Unreal's editor, then
// the rest of the category by id. The Edit menu draws Keep Simulation Changes after them, unless the
// Edit category lists it already.
[[nodiscard]] std::vector<std::string> menuCommands(const EditorSession& session, std::string_view menu);

// Draws the shell inside a UI frame (between EditorUi::newFrame and endFrame); `dock` draws the dock
// space and the panels.
void drawEditorShell(EditorSession& session, const Keymap& keymap, EditorShellState& state, DockLayout& dock);

// Runs the command `id` with `args` as the shell's menus do, recording the result in `state`. Without
// `args` it is a user's gesture (CommandRegistry::invoke); when the command's prompt reports a result
// of its own in `state` (Keep Simulation Changes, registerKeepSimulationChanges), that one stays.
void runMenuCommand(EditorSession& session, std::string_view id, EditorShellState& state,
                    const serialization::Value& args = {});

// The notice for a result of ith.play.keep_simulation_changes ({kept, skipped, ignored, warnings};
// spec 3.12): "Kept 2 components of 1 entity", then ", 1 skipped", ", 1 ignored", ", 1 warning"
// for the lists that aren't empty; "Nothing to keep" when nothing was kept.
[[nodiscard]] std::string keptChangesNotice(const serialization::Value& result);

// The prompt registerKeepSimulationChanges set, for as long as it lives: its destructor removes the
// prompt from the session's registry. Neither copied nor moved; keep it where it is created.
class KeepChangesPrompt {
public:
    KeepChangesPrompt(const KeepChangesPrompt&) = delete;
    KeepChangesPrompt& operator=(const KeepChangesPrompt&) = delete;
    KeepChangesPrompt(KeepChangesPrompt&&) = delete;
    KeepChangesPrompt& operator=(KeepChangesPrompt&&) = delete;
    ~KeepChangesPrompt();

private:
    friend KeepChangesPrompt registerKeepSimulationChanges(EditorSession& session, EditorShellState& state);
    KeepChangesPrompt(EditorSession& session, EditorShellState& state);

    EditorSession* m_session;
};

// Makes the user's gesture for Keep Simulation Changes (the K key, the Edit menu, the Outliner's
// context menu) show its result while the returned registration lives: the command's prompt runs it
// on the play selection, logs the notice (keptChangesNotice) in the category "Play" and each
// warning, skipped and ignored entry as a warning, and puts the notice (or the error) in `state`'s
// status bar. `session` and `state` must outlive the registration; destroy it first.
[[nodiscard]] KeepChangesPrompt registerKeepSimulationChanges(EditorSession& session, EditorShellState& state);

} // namespace ith
