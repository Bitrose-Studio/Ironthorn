// The File menu's dialogs (FileDialogs.h; ADR-0037 rule 15, ADR-0041 item 3): Open Level, Save
// Level As and the unsaved-changes question, opened through the File menu and the engine keymap's keys
// by the prompts registerFilePrompts sets, then running the commands with their arguments. And the
// gesture sweep: every File and Edit menu item, Keep Simulation Changes, every command the engine
// keymap binds, the main toolbar's buttons, the Content Drawer button and Reset Layout, run without
// arguments in three states (an entity and a content item selected; the same during Play; nothing
// selected), never fail for want of input (invalid_args, unsaved_changes, no_path), and are otherwise
// refused only for their state; with nothing selected, the commands that act on the selection are
// disabled.

#include "ith/asset_database/AssetDatabase.h"
#include "ith/asset_database/Importer.h"
#include "ith/config/Config.h"
#include "ith/editor_core/EditorSession.h"
#include "ith/editor_core/Keymap.h"
#include "ith/editor_ui/ContentBrowserPanel.h"
#include "ith/editor_ui/DockLayout.h"
#include "ith/editor_ui/EditorShell.h"
#include "ith/editor_ui/FileDialogs.h"
#include "ith/editor_ui/OutlinerPanel.h"
#include "ith/file_system/FileSystem.h"
#include "ith/file_system/Path.h"
#include "ith/reflection/TypeRegistry.h"
#include "ith/serialization/Json.h"

#include "../asset_database/AssetTestSupport.h"
#include "EditorUiTestSupport.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

ITH_DECLARE_REFLECTION_MODULE(ecs)
ITH_DECLARE_REFLECTION_MODULE(editor_core)

using namespace ith;
using namespace ith::test::ui;

namespace {

const TypeRegistry& types() {
    static const TypeRegistry kTypes = [] {
        TypeRegistry result;
        generated::registerReflection_ecs(result);
        generated::registerReflection_editor_core(result);
        return result;
    }();
    return kTypes;
}

serialization::Value json(std::string_view text) {
    auto parsed = serialization::parseJson(text);
    REQUIRE(parsed.hasValue());
    return std::move(*parsed);
}

// The engine's keymap, as the editor loads it.
Keymap engineKeymap(const EditorSession& session) {
    const Config config({{.name = "engine", .directory = "engine/config"}});
    std::vector<Error> warnings;
    return Keymap::load(config, session.commands(), warnings);
}

// A session as the editor sets it up: a project with an asset database holding the levels
// Levels/One and Levels/Two, and the prompts the editor's panels and shell set. The open level is
// untitled with unsaved changes: one entity, selected. Levels/One is selected in the Content Browser.
struct GestureRig {
    GestureRig()
        : assets(project.root(), importers),
          session(types(), {.projectDirectory = project.root(), .assets = &assets}),
          keymap(engineKeymap(session)),
          outliner(session),
          content(session),
          keep(registerKeepSimulationChanges(session, state)),
          files(registerFilePrompts(session, state)) {
        registerOutliner(session, outliner);
        registerContentBrowser(session, content);
        run("ith.content.rescan", "{}");
        run("ith.entity.create", "{}");
        run("ith.file.save_as", R"({"path": "Content/Levels/One.ithmap"})");
        run("ith.file.save_as", R"({"path": "Content/Levels/Two.ithmap"})");
        run("ith.file.new_level", R"({"unsaved": "discard"})");
        run("ith.entity.create", "{}");
        run("ith.content.navigate", R"({"folder": "Levels"})");
        run("ith.content.select", R"({"items": [{"path": "Levels/One.ithmap"}]})");
        outliner.model().update(); // as the Outliner does each frame
        REQUIRE(session.document().dirty());
        REQUIRE(session.document().path().empty());
        REQUIRE_FALSE(session.document().selection().entities().empty());
    }

    GestureRig(const GestureRig&) = delete;
    GestureRig& operator=(const GestureRig&) = delete;
    GestureRig(GestureRig&&) = delete;
    GestureRig& operator=(GestureRig&&) = delete;
    ~GestureRig() = default;

    void run(std::string_view id, std::string_view args) {
        const Expected<serialization::Value> result = session.execute(id, json(args));
        const std::string failure = result ? std::string() : std::string(id) + ": " + result.error().message;
        REQUIRE_MESSAGE(result.hasValue(), failure);
    }

    [[nodiscard]] bool exists(std::string_view path) const {
        const Expected<std::optional<fs::FileInfo>> info = fs::fileInfo(fs::joinPath(project.root(), path));
        return info && info->has_value();
    }

    test::TempProject project;
    ImporterRegistry importers;
    AssetDatabase assets;
    EditorSession session;
    Keymap keymap;
    EditorShellState state;
    OutlinerPanel outliner;
    ContentBrowserPanel content;
    KeepChangesPrompt keep;
    FilePrompts files;
};

// The rig with the shell drawn on the null device, the keymap's consumer under the UI, as in the
// editor. Mouse and key helpers act as a user does, a frame for each event.
struct ShellRig : GestureRig {
    ShellRig() : shortcuts(session, keymap), ui({}, &shortcuts), dock(session) {
        frames(3);
        REQUIRE(state.status == "Ready");
    }

    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            ui.frame([this] { drawEditorShell(session, keymap, state, dock); });
        }
    }

    void step(Event event) {
        ui.events({event});
        frames(1);
    }

    void click(UiRect rect) {
        const float x = rect.centerX();
        const float y = rect.centerY();
        step({.type = EventType::MouseMoved, .x = x, .y = y});
        step({.type = EventType::MouseButtonDown, .mouseButton = MouseButton::Left, .clicks = 1, .x = x, .y = y});
        step({.type = EventType::MouseButtonUp, .mouseButton = MouseButton::Left, .x = x, .y = y});
        frames(1);
    }

    void doubleClick(UiRect rect) {
        frames(30); // longer than ImGui's double-click time: no click before counts
        const float x = rect.centerX();
        const float y = rect.centerY();
        step({.type = EventType::MouseMoved, .x = x, .y = y});
        for (int i = 0; i < 2; ++i) {
            step({.type = EventType::MouseButtonDown, .mouseButton = MouseButton::Left, .clicks = 1, .x = x, .y = y});
            step({.type = EventType::MouseButtonUp, .mouseButton = MouseButton::Left, .x = x, .y = y});
        }
        frames(1);
    }

    void key(Key pressed, KeyModifiers modifiers = KeyModifiers::None, char32_t layoutKey = 0) {
        step({.type = EventType::KeyDown, .key = pressed, .layoutKey = layoutKey, .modifiers = modifiers});
        // The modifiers are let go with the key: ImGui types no text while Ctrl is held.
        step({.type = EventType::KeyUp, .key = pressed, .layoutKey = layoutKey});
        frames(1);
    }

    // Types `text` into the focused text field.
    void type(std::string_view text) { step({.type = EventType::TextInput, .text = text}); }

    // Replaces the focused text field's text with `text`.
    void retype(std::string_view text) {
        key(Key::A, KeyModifiers::Control, U'a');
        type(text);
    }

    // Opens the File menu with a click on its title and chooses the item of `command`.
    void chooseFromFileMenu(std::string_view command) {
        click({.x = 4.0f, .y = 2.0f, .width = 20.0f, .height = 12.0f});
        const MenuItemRect* item = nullptr;
        for (const MenuItemRect& drawn : state.menuItems) {
            if (drawn.command == command) {
                item = &drawn;
            }
        }
        REQUIRE_MESSAGE(item != nullptr, std::string(command));
        click(item->rect);
    }

    [[nodiscard]] UiRect row(std::string_view path) const {
        for (const OpenLevelRow& drawn : state.openLevel.rows) {
            if (drawn.path == path) {
                return drawn.rect;
            }
        }
        FAIL("no row for " << path);
        return {};
    }

    [[nodiscard]] std::string text() {
        return drawnText(ui, [this] { drawEditorShell(session, keymap, state, dock); });
    }

    KeymapConsumer shortcuts;
    UiFixture ui;
    DockLayout dock;
};

// The commands a gesture runs without arguments: the File and Edit menus' items, Keep Simulation
// Changes, every command the engine keymap binds, the main toolbar's transform tool and play buttons
// (without a play session and during one), the status bar's Content Drawer button and the Window
// menu's Reset Layout.
std::set<std::string> gestureCommands() {
    GestureRig rig;
    std::set<std::string> ids;
    for (const std::string_view menu : {std::string_view("File"), std::string_view("Edit")}) {
        for (std::string& id : menuCommands(rig.session, menu)) {
            ids.insert(std::move(id));
        }
    }
    ids.insert(std::string(kKeepSimulationChanges));
    for (const CommandDesc* command : rig.session.commands().commands()) {
        if (!rig.keymap.chordsOf(command->id).empty()) {
            ids.insert(command->id);
        }
    }
    for (const ToolButton& button : transformToolButtons(rig.session, rig.keymap)) {
        ids.insert(std::string(button.command));
    }
    const auto addPlayControls = [&] {
        for (const PlayToolbarControl& control : playToolbarControls(rig.session, rig.keymap)) {
            ids.insert(std::string(control.command));
        }
    };
    addPlayControls();
    rig.run("ith.play.play", "{}");
    addPlayControls(); // Stop, Pause, Step, Possess or Eject
    for (const std::string_view id : {"ith.content.toggle_drawer", "ith.window.reset_layout"}) {
        ids.insert(std::string(id));
    }
    return ids;
}

// The states the gesture sweep runs each command in.
enum class SweepState : std::uint8_t {
    // An entity and a content item selected.
    Selected,
    // The same, during Play: the play commands get past their refusals.
    Playing,
    // No entity and no content item selected.
    NothingSelected,
};

} // namespace

TEST_SUITE("editor_ui.file_dialogs") {
    TEST_CASE("menu items, toolbar buttons and default keys don't fail for want of input, in three states; with "
              "nothing selected the selection's commands are disabled") {
        // The codes of a command run without the input it needs: arguments, the unsaved-changes
        // answer, or a path for a level without a file.
        const std::set<std::string> missingInput = {"editor.command.invalid_args", "editor.document.unsaved_changes",
                                                    "editor.document.no_path"};
        // The commands that act on the selection when run without arguments: disabled with nothing
        // selected (their canInvoke), so their menu items are greyed out and their keys do nothing.
        const std::set<std::string> needSelection = {
            "ith.edit.delete", "ith.edit.delete_with_children", "ith.edit.duplicate",
            "ith.edit.rename", "ith.viewport.snap_to_floor",    "ith.content.rename"};
        // Every other refusal is a state the command can't run in: disabled (Immersive Mode, Step
        // while not paused, the commands above with nothing selected), the play-state rules and the
        // editor commands refused while playing.
        const std::set<std::string> stateRefusals = {"editor.command.disabled", "editor.command.playing",
                                                     "editor.play.not_running", "editor.play.not_paused",
                                                     "editor.play.running"};
        const std::set<std::string> ids = gestureCommands();
        CHECK(ids.contains("ith.file.open_level"));
        CHECK(ids.contains("ith.play.step"));           // from the toolbar during Play
        CHECK_FALSE(ids.contains("ith.selection.set")); // scripts and clicks only
        for (const SweepState sweep : {SweepState::Selected, SweepState::Playing, SweepState::NothingSelected}) {
            CAPTURE(static_cast<int>(sweep));
            std::set<std::string> failing;
            std::set<std::string> disabled;
            for (const std::string& id : ids) {
                CAPTURE(id);
                GestureRig rig;
                if (sweep == SweepState::Playing) {
                    rig.run("ith.play.play", "{}");
                } else if (sweep == SweepState::NothingSelected) {
                    rig.run("ith.edit.select_none", "{}");
                    rig.run("ith.content.select", R"({"items": []})");
                }
                REQUIRE(rig.session.commands().find(id) != nullptr);
                rig.state.lastResult = {};
                Expected<void> outcome;
                if (const Expected<serialization::Value> result = rig.session.commands().invoke(rig.session, id);
                    !result) {
                    outcome = makeUnexpected(result.error());
                } else if (!rig.state.lastResult) {
                    outcome = rig.state.lastResult; // a prompt that ran the command (Keep Simulation Changes)
                }
                if (outcome) {
                    continue;
                }
                const std::string& code = outcome.error().code;
                CAPTURE(code);
                if (missingInput.contains(code)) {
                    failing.insert(id);
                } else {
                    CHECK(stateRefusals.contains(code));
                }
                if (code == "editor.command.disabled") {
                    disabled.insert(id);
                }
            }
            CHECK(failing.empty());
            if (sweep == SweepState::NothingSelected) {
                for (const std::string& id : needSelection) {
                    CAPTURE(id);
                    CHECK(ids.contains(id));
                    CHECK(disabled.contains(id));
                }
            }
        }
    }

    TEST_CASE("the File prompts open the dialogs; automation runs the commands without them") {
        GestureRig rig;
        CommandRegistry& commands = rig.session.commands();
        EditorShellState& state = rig.state;

        CHECK(commands.invoke(rig.session, "ith.file.open_level").hasValue());
        CHECK(state.openLevel.open);
        // A gesture while a dialog is open does nothing.
        CHECK(commands.invoke(rig.session, "ith.file.save_as").hasValue());
        CHECK_FALSE(state.saveLevel.open);
        state.openLevel.open = false;

        // Save As of a level without a file: an empty name in Content/Levels; so does Save.
        CHECK(commands.invoke(rig.session, "ith.file.save_as").hasValue());
        CHECK(state.saveLevel.open);
        CHECK(state.saveLevel.name.empty());
        CHECK(state.saveLevel.folder == "Content/Levels");
        state.saveLevel.open = false;
        CHECK(commands.invoke(rig.session, "ith.file.save").hasValue());
        CHECK(state.saveLevel.open);
        state.saveLevel.open = false;

        // New Level asks about the unsaved changes.
        CHECK(commands.invoke(rig.session, "ith.file.new_level").hasValue());
        CHECK(state.unsaved.open);
        CHECK(state.unsaved.command == "ith.file.new_level");
        CHECK(rig.session.document().dirty());
        state.unsaved.open = false;

        // Automation passes the arguments: no dialog.
        rig.run("ith.file.open_level", R"({"path": "Content/Levels/Two.ithmap", "unsaved": "discard"})");
        CHECK(rig.session.document().path() == "Content/Levels/Two.ithmap");
        CHECK_FALSE((state.openLevel.open || state.saveLevel.open || state.unsaved.open));

        // A level with a file: Save saves, Save As offers its name and folder, a clean New Level runs.
        rig.run("ith.entity.create", "{}");
        CHECK(commands.invoke(rig.session, "ith.file.save").hasValue());
        CHECK_FALSE(state.saveLevel.open);
        CHECK_FALSE(rig.session.document().dirty());
        CHECK(commands.invoke(rig.session, "ith.file.save_as").hasValue());
        CHECK(state.saveLevel.name == "Two");
        CHECK(state.saveLevel.folder == "Content/Levels");
        state.saveLevel.open = false;
        CHECK(commands.invoke(rig.session, "ith.file.new_level").hasValue());
        CHECK_FALSE(state.unsaved.open);
        CHECK(rig.session.document().path().empty());
    }

    TEST_CASE("the Edit menu greys out Delete while nothing is selected, and enables it with a selection") {
        ShellRig rig;
        const std::string entity = rig.session.document().selection().entities().front().toString();
        rig.run("ith.edit.select_none", "{}");
        rig.click(rig.state.menuTitles[1]); // Edit
        const auto deleteItem = [&rig]() -> const MenuItemRect* {
            for (const MenuItemRect& drawn : rig.state.menuItems) {
                if (drawn.command == "ith.edit.delete") {
                    return &drawn;
                }
            }
            return nullptr;
        };
        REQUIRE(deleteItem() != nullptr);
        CHECK_FALSE(deleteItem()->enabled);
        // The reason without the command id, which only scripts and the log carry.
        CHECK(deleteItem()->tooltip == "Select an entity first");
        rig.run("ith.selection.set", R"({"entities": [")" + entity + R"("]})");
        rig.frames(1);
        REQUIRE(deleteItem() != nullptr);
        CHECK(deleteItem()->enabled);
        CHECK(deleteItem()->tooltip == rig.session.commands().find("ith.edit.delete")->tooltip);
    }

    TEST_CASE("File > Open Level lists the project's levels; a double-click opens one") {
        ShellRig rig;
        rig.run("ith.file.new_level", R"({"unsaved": "discard"})");
        rig.chooseFromFileMenu("ith.file.open_level");
        REQUIRE(rig.state.openLevel.open);
        REQUIRE(rig.state.openLevel.rows.size() == 2);
        CHECK(rig.state.openLevel.rows[0].path == "Levels/One.ithmap");
        CHECK(rig.state.openLevel.rows[1].path == "Levels/Two.ithmap");
        const std::string text = rig.text();
        CHECK(text.find("Content/Levels/Two.ithmap") != std::string::npos);
        CHECK(rig.state.openLevel.selected.empty()); // Open is disabled until a row is chosen

        rig.doubleClick(rig.row("Levels/Two.ithmap"));
        CHECK_FALSE(rig.state.openLevel.open);
        CHECK(rig.state.status == "Open Level"); // set only by the command run with its arguments
        CHECK(rig.state.lastResult.hasValue());
        CHECK(rig.session.document().path() == "Content/Levels/Two.ithmap");
    }

    TEST_CASE("Ctrl + O opens the dialog; search, Open, then the unsaved-changes question") {
        ShellRig rig;
        rig.key(Key::O, KeyModifiers::Control, U'o');
        REQUIRE(rig.state.openLevel.open);
        // Escape cancels: nothing ran.
        rig.key(Key::Escape);
        CHECK_FALSE(rig.state.openLevel.open);
        CHECK(rig.session.document().path().empty());

        rig.key(Key::O, KeyModifiers::Control, U'o');
        REQUIRE(rig.state.openLevel.open);
        CHECK(rig.ui.ui->wantsTextInput()); // the search field has the focus
        rig.type("TWO");
        REQUIRE(rig.state.openLevel.rows.size() == 1);
        rig.click(rig.row("Levels/Two.ithmap"));
        CHECK(rig.state.openLevel.selected == rig.state.openLevel.rows[0].id);
        rig.click(rig.state.openLevel.openButton);
        CHECK_FALSE(rig.state.openLevel.open);
        // The level has unsaved changes: the question, then Cancel keeps it.
        REQUIRE(rig.state.unsaved.open);
        CHECK(rig.state.unsaved.command == "ith.file.open_level");
        CHECK(rig.text().find("The level has unsaved changes") != std::string::npos);
        rig.click(rig.state.unsaved.buttons.cancel);
        CHECK_FALSE(rig.state.unsaved.open);
        CHECK(rig.session.document().path().empty());
        CHECK(rig.session.document().dirty());

        // Again, then Don't Save opens the level by id.
        rig.key(Key::O, KeyModifiers::Control, U'o');
        rig.doubleClick(rig.row("Levels/One.ithmap"));
        REQUIRE(rig.state.unsaved.open);
        // Save is disabled: the level has no file.
        rig.click(rig.state.unsaved.buttons.save);
        CHECK(rig.state.unsaved.open);
        rig.click(rig.state.unsaved.buttons.discard);
        CHECK_FALSE(rig.state.unsaved.open);
        CHECK(rig.state.status == "Open Level"); // set only by the command run with its arguments
        CHECK(rig.session.document().path() == "Content/Levels/One.ithmap");
        CHECK_FALSE(rig.session.document().dirty());
    }

    TEST_CASE("Open Level in a project without levels says so") {
        ShellRig rig;
        for (const std::string_view level : {"Content/Levels/One.ithmap", "Content/Levels/Two.ithmap"}) {
            REQUIRE(fs::remove(fs::joinPath(rig.project.root(), level)).hasValue());
        }
        rig.run("ith.content.rescan", "{}");
        rig.key(Key::O, KeyModifiers::Control, U'o');
        REQUIRE(rig.state.openLevel.open);
        CHECK(rig.state.openLevel.rows.empty());
        CHECK(rig.text().find("This project has no levels yet") != std::string::npos);
        rig.type("x");
        CHECK(rig.text().find("No level matches the search") != std::string::npos);
        rig.click(rig.state.openLevel.cancelButton);
        CHECK_FALSE(rig.state.openLevel.open);
    }

    TEST_CASE("File > Save Current Level As and Ctrl + Alt + S save under a checked name, asking before an "
              "overwrite") {
        ShellRig rig;
        rig.chooseFromFileMenu("ith.file.save_as");
        REQUIRE(rig.state.saveLevel.open);
        rig.click(rig.state.saveLevel.cancelButton);
        CHECK_FALSE(rig.state.saveLevel.open);

        rig.key(Key::S, KeyModifiers::Control | KeyModifiers::Alt, U's');
        REQUIRE(rig.state.saveLevel.open);
        CHECK(rig.text().find("Enter a name for the level") != std::string::npos);
        // A refused name is shown, and Save is disabled.
        rig.type("Bad:Name"); // the name field has the focus
        CHECK(rig.text().find("holds one of") != std::string::npos);
        rig.click(rig.state.saveLevel.saveButton);
        CHECK(rig.state.saveLevel.open);
        CHECK_FALSE(rig.exists("Content/Levels/Bad:Name.ithmap"));
        rig.key(Key::Escape);
        CHECK_FALSE(rig.state.saveLevel.open);

        // A new folder is made for the file.
        rig.key(Key::S, KeyModifiers::Control | KeyModifiers::Alt, U's');
        REQUIRE(rig.state.saveLevel.open);
        CHECK(rig.state.saveLevel.name.empty()); // a new dialog
        rig.type("Three");
        rig.key(Key::Tab); // to the folder field
        rig.retype("Content/Maps/Coast");
        rig.click(rig.state.saveLevel.saveButton);
        CHECK_FALSE(rig.state.saveLevel.open);
        CHECK(rig.state.status == "Save Current Level As"); // set only by the command run with its arguments
        CHECK(rig.exists("Content/Maps/Coast/Three.ithmap"));
        CHECK(rig.session.document().path() == "Content/Maps/Coast/Three.ithmap");

        // Over an existing level: Overwrite first.
        rig.key(Key::S, KeyModifiers::Control | KeyModifiers::Alt, U's');
        REQUIRE(rig.state.saveLevel.open);
        CHECK(rig.state.saveLevel.name == "Three");
        CHECK(rig.state.saveLevel.folder == "Content/Maps/Coast");
        rig.retype("One");
        rig.key(Key::Tab);
        rig.retype("Content/Levels");
        rig.click(rig.state.saveLevel.saveButton);
        CHECK(rig.state.saveLevel.open);
        CHECK(rig.state.saveLevel.confirmOverwrite);
        CHECK(rig.text().find("Content/Levels/One.ithmap exists. Overwrite it?") != std::string::npos);
        CHECK(rig.session.document().path() == "Content/Maps/Coast/Three.ithmap");
        rig.click(rig.state.saveLevel.saveButton);
        CHECK_FALSE(rig.state.saveLevel.open);
        CHECK(rig.session.document().path() == "Content/Levels/One.ithmap");
    }

    TEST_CASE("Ctrl + S on a level without a file opens Save Level As; File > New Level asks first") {
        ShellRig rig;
        rig.key(Key::S, KeyModifiers::Control, U's');
        REQUIRE(rig.state.saveLevel.open);
        rig.key(Key::Escape);
        CHECK_FALSE(rig.state.saveLevel.open);

        rig.chooseFromFileMenu("ith.file.new_level");
        REQUIRE(rig.state.unsaved.open);
        rig.key(Key::Escape);
        CHECK_FALSE(rig.state.unsaved.open);
        CHECK(rig.session.document().dirty());
        rig.chooseFromFileMenu("ith.file.new_level");
        rig.click(rig.state.unsaved.buttons.discard);
        CHECK(rig.state.status == "New Level"); // set only by the command run with its arguments
        CHECK_FALSE(rig.session.document().dirty());
        CHECK(rig.session.document().world().entityCount() == 0);
    }
}
