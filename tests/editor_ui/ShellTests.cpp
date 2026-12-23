// The editor shell (menus from the command registry with keymap chords, the toolbar's Place menu,
// transform tool buttons and layout menu, the toolbar ending where the dock space starts, Help >
// About with the third-party notices, the window title,
// dock space, status bar, start-up summary), the icons checked against the pinned Lucide font and the
// panels' icons, the UI shader source and the idle policy.

#include "ith/config/Config.h"
#include "ith/ecs/Hierarchy.h"
#include "ith/ecs/World.h"
#include "ith/editor_core/AddShape.h"
#include "ith/editor_core/EditorLayout.h"
#include "ith/editor_core/EditorSession.h"
#include "ith/editor_core/Keymap.h"
#include "ith/editor_core/LayoutSession.h"
#include "ith/editor_core/PanelRegistry.h"
#include "ith/editor_core/Viewports.h"
#include "ith/editor_ui/DockLayout.h"
#include "ith/editor_ui/EditorShell.h"
#include "ith/editor_ui/EditorUiShader.h"
#include "ith/editor_ui/Icons.h"
#include "ith/editor_ui/IdlePolicy.h"
#include "ith/editor_ui/ThirdPartyNotices.h"
#include "ith/file_system/FileSystem.h"
#include "ith/file_system/Path.h"
#include "ith/foundation/Log.h"
#include "ith/foundation/LogRingBuffer.h"
#include "ith/foundation/Uuid.h"
#include "ith/foundation/Version.h"
#include "ith/reflection/TypeRegistry.h"
#include "ith/rhi/Capabilities.h"
#include "ith/serialization/Json.h"
#include "ith/shapes/ShapeRenderer.h"

#include "EditorUiTestSupport.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

ITH_DECLARE_REFLECTION_MODULE(ecs)
ITH_DECLARE_REFLECTION_MODULE(editor_core)
ITH_DECLARE_REFLECTION_MODULE(shapes)

using namespace ith;
using namespace ith::test::ui;

namespace {

const TypeRegistry& types() {
    static const TypeRegistry kTypes = [] {
        TypeRegistry result;
        generated::registerReflection_ecs(result);
        generated::registerReflection_editor_core(result);
        generated::registerReflection_shapes(result);
        return result;
    }();
    return kTypes;
}

// The engine's keymap, as the editor loads it.
Keymap engineKeymap(const EditorSession& session) {
    const Config config({{.name = "engine", .directory = "engine/config"}});
    std::vector<Error> warnings;
    return Keymap::load(config, session.commands(), warnings);
}

void removeTree(const std::string& path) {
    const Expected<std::optional<fs::FileInfo>> info = fs::fileInfo(path);
    if (!info || !info->has_value()) {
        return;
    }
    if ((*info)->kind == fs::FileKind::Directory) {
        if (Expected<std::vector<fs::DirectoryEntry>> entries = fs::listDirectory(path)) {
            for (const fs::DirectoryEntry& entry : *entries) {
                removeTree(fs::joinPath(path, entry.name));
            }
        }
    }
    static_cast<void>(fs::remove(path));
}

serialization::Value json(std::string_view text) {
    auto parsed = serialization::parseJson(text);
    REQUIRE(parsed.hasValue());
    return std::move(*parsed);
}

// The whole shell over a project folder in the temporary folder ("ith-shell-test-<uuid>", with a
// Content folder) with the engine configuration and a writable user layer, the P2 panels registered
// with a line of text each, and the engine's Default layout. Mouse helpers click as a user does.
struct ShellFixture {
    ShellFixture() {
        std::error_code error;
        const std::u8string base = std::filesystem::temp_directory_path(error).generic_u8string();
        REQUIRE_FALSE(error);
        root = fs::joinPath(std::string(base.begin(), base.end()), "ith-shell-test-" + Uuid::generate().toString());
        REQUIRE(fs::createDirectories(fs::joinPath(root, "Content")).hasValue());
        config.emplace(
            std::vector<ConfigLayer>{{.name = "engine", .directory = "engine/config"},
                                     {.name = "user", .directory = fs::joinPath(root, "User"), .writable = true}});
        session.emplace(types(), EditorSessionOptions{.projectDirectory = root, .config = &*config});
        keymap.emplace(engineKeymap(*session));
        const auto panel = [this](std::string id, std::string name, DockPlace place, std::uint32_t instances = 1) {
            session->panels().add({.id = std::move(id),
                                   .displayName = std::move(name),
                                   .defaultDock = place,
                                   .maxInstances = instances,
                                   .draw = [](std::string_view instance) {
                                       ImGui::TextUnformatted(instance.data(), instance.data() + instance.size());
                                   }});
        };
        panel("ith.viewport", "Viewport", DockPlace::Center, 4);
        panel("ith.outliner", "Outliner", DockPlace::Right);
        panel("ith.details", "Details", DockPlace::Right);
        panel("ith.content_browser", "Content Browser", DockPlace::Bottom);
        panel("ith.output_log", "Output Log", DockPlace::Bottom);
        dock.emplace(*session);
        REQUIRE(session->layouts().reset().name == "Default");
        frames(3);
    }

    ShellFixture(const ShellFixture&) = delete;
    ShellFixture& operator=(const ShellFixture&) = delete;
    ShellFixture(ShellFixture&&) = delete;
    ShellFixture& operator=(ShellFixture&&) = delete;

    ~ShellFixture() {
        dock.reset();
        session.reset();
        config.reset();
        removeTree(root);
    }

    void draw() { drawEditorShell(*session, *keymap, state, *dock); }

    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            ui.frame([this] { draw(); });
        }
    }

    // A left click at the centre of `rect`, one frame per event, then a frame to settle.
    void click(UiRect rect) {
        const float x = rect.centerX();
        const float y = rect.centerY();
        ui.events({{.type = EventType::MouseMoved, .x = x, .y = y}});
        frames(1);
        ui.events(
            {{.type = EventType::MouseButtonDown, .mouseButton = MouseButton::Left, .clicks = 1, .x = x, .y = y}});
        frames(1);
        ui.events({{.type = EventType::MouseButtonUp, .mouseButton = MouseButton::Left, .x = x, .y = y}});
        frames(2);
    }

    UiFixture ui;
    std::string root;
    std::optional<Config> config;
    std::optional<EditorSession> session;
    std::optional<Keymap> keymap;
    std::optional<DockLayout> dock;
    EditorShellState state;
};

// The ImGui window called `name` (its full name, with the "###" id), which must exist. A pointer,
// not a reference: GCC 13's -Wdangling-reference would flag a reference returned from a call with a
// temporary string.
const ImGuiWindow* windowNamed(const std::string& name) {
    const ImGuiWindow* window = ImGui::FindWindowByName(name.c_str());
    REQUIRE_MESSAGE(window != nullptr, name);
    return window;
}

} // namespace

TEST_SUITE("editor_ui.shell") {
    TEST_CASE("the start-up summary goes through the log: version, project, renderer and level") {
        EditorSession session(types(), {.projectDirectory = "Projects/Sample"});
        rhi::Capabilities gpu;
        gpu.backend = rhi::Backend::D3D12;
        gpu.adapter.name = "Test GPU";
        rhi::Capabilities software;
        software.backend = rhi::Backend::Vulkan;
        software.adapter.name = "llvmpipe";
        software.adapter.software = true;
        const rhi::Capabilities none; // the null device

        LogRingBuffer history(32);
        REQUIRE(addLogSink(history.sink()).hasValue());
        logEditorStartup(session, gpu);
        logEditorStartup(session, software);
        logEditorStartup(session, none);
        CHECK(removeLogSink(history.sink()));

        std::vector<LogEntry> entries;
        static_cast<void>(history.read(0, entries));
        std::vector<std::string> lines;
        for (const LogEntry& entry : entries) {
            CHECK(entry.level == LogLevel::Info);
            CHECK(std::string_view(entry.category->name()) == "Editor");
            lines.push_back(entry.message);
        }
        const std::string version = "Ironthorn " + std::string(kEngineVersionString) + " editor";
        CHECK(lines == std::vector<std::string>{version, "Project: Projects/Sample",
                                                "Rendering with Direct3D 12 on 'Test GPU'", "Level: Untitled", version,
                                                "Project: Projects/Sample",
                                                "Rendering with Vulkan on 'llvmpipe' (software)", "Level: Untitled",
                                                version, "Project: Projects/Sample",
                                                "Rendering on the null device: nothing is drawn", "Level: Untitled"});
    }

    TEST_CASE("the File and Edit menus list their commands in menu order") {
        EditorSession session(types());
        const std::vector<std::string> file = menuCommands(session, "File");
        REQUIRE(file.size() >= 4);
        CHECK(file[0] == "ith.file.new_level");
        CHECK(file[1] == "ith.file.open_level");
        CHECK(file[2] == "ith.file.save");
        CHECK(file[3] == "ith.file.save_as");
        const std::vector<std::string> edit = menuCommands(session, "Edit");
        REQUIRE(edit.size() >= 2);
        CHECK(edit[0] == "ith.edit.undo");
        CHECK(edit[1] == "ith.edit.redo");
        for (const std::string& id : edit) {
            CHECK(session.commands().find(id)->category == "Edit");
        }
    }

    TEST_CASE("menus show the keymap's chords as keys") {
        EditorSession session(types());
        const Keymap keymap = engineKeymap(session);
        const std::vector<Chord> undo = keymap.chordsOf("ith.edit.undo");
        REQUIRE_FALSE(undo.empty());
        CHECK(chordLabel(undo.front()) == "Ctrl+Z");
        CHECK(chordLabel(keymap.chordsOf("ith.file.save_as").front()) == "Ctrl+Alt+S");
        CHECK(chordLabel(keymap.chordsOf("ith.edit.delete").front()) == "Delete");
    }

    TEST_CASE("the status bar names the level and marks unsaved changes") {
        EditorSession session(types());
        CHECK(documentTitle(session) == "Untitled");
        EditorShellState state;
        runMenuCommand(session, "ith.entity.create", state);
        CHECK(state.lastResult.hasValue());
        CHECK(state.status == "Create Entity");
        CHECK(documentTitle(session) == "Untitled *");
        runMenuCommand(session, "ith.edit.undo", state);
        CHECK(documentTitle(session) == "Untitled");
        // A command that can't run reports why: the reason alone in the status bar, the full
        // message with the command id in the result and as a warning in the log.
        runMenuCommand(session, "ith.edit.redo", state);
        LogRingBuffer log(16);
        REQUIRE(addLogSink(log.sink()).hasValue());
        runMenuCommand(session, "ith.edit.redo", state);
        removeLogSink(log.sink());
        REQUIRE_FALSE(state.lastResult.hasValue());
        const std::string& full = state.lastResult.error().message;
        CHECK(full.starts_with("ith.edit.redo: "));
        CHECK_FALSE(state.status.empty());
        CHECK(state.status == full.substr(std::string_view("ith.edit.redo: ").size()));
        CHECK(state.lastCommand == "ith.edit.redo");
        std::vector<LogEntry> entries;
        static_cast<void>(log.read(0, entries));
        REQUIRE(entries.size() == 1);
        CHECK(entries.front().level == LogLevel::Warning);
        CHECK(entries.front().message == full);
    }

    TEST_CASE("the status bar's message has the info icon, and a failure the warning icon in the warning colour") {
        ShellFixture fixture;
        EditorShellState& state = fixture.state;
        // The status bar: the bottom frame height and padding of the window.
        const auto statusBar = [] {
            const float height = ImGui::GetFrameHeight() + ImGui::GetStyle().WindowPadding.y;
            return UiRect{.x = 0.0f,
                          .y = static_cast<float>(kHeight) - height,
                          .width = static_cast<float>(kWidth),
                          .height = height};
        };
        CHECK(state.statusIcon == &icons::kInfo); // "Ready"
        CHECK_FALSE(drewColorIn(statusBar(), state.theme.warning));
        runMenuCommand(*fixture.session, "ith.edit.redo", state); // nothing to redo
        REQUIRE_FALSE(state.lastResult.hasValue());
        fixture.frames(1);
        CHECK(state.statusIcon == &icons::kWarning);
        CHECK(drewColorIn(statusBar(), state.theme.warning));
        const std::string text = drawnText(fixture.ui, [&fixture] { fixture.draw(); });
        CHECK(text.find(iconText(icons::kWarning)) != std::string::npos);
        CHECK(text.find(state.status) != std::string::npos);
        // A command that runs brings the info icon back.
        runMenuCommand(*fixture.session, "ith.entity.create", state);
        fixture.frames(1);
        CHECK(state.statusIcon == &icons::kInfo);
        CHECK_FALSE(drewColorIn(statusBar(), state.theme.warning));
        // No message, no icon.
        state.status.clear();
        fixture.frames(1);
        CHECK(state.statusIcon == nullptr);
    }

    TEST_CASE("the shell draws a main menu bar, the dock space and the status bar") {
        UiFixture fixture;
        EditorSession session(types());
        const Keymap keymap = engineKeymap(session);
        EditorShellState state;
        DockLayout dock(session);
        for (int i = 0; i < 3; ++i) {
            fixture.frame([&] { drawEditorShell(session, keymap, state, dock); });
        }
        CHECK(fixture.ui->renderStats().draws > 0);
        // The menu bar takes the top of the window, so the work area starts below it.
        CHECK(ImGui::GetMainViewport()->WorkPos.y > 0.0f);

        // Open the File menu with a click on its title, then draw it open.
        fixture.events({{.type = EventType::MouseMoved, .x = 14.0f, .y = 8.0f}});
        fixture.frame([&] { drawEditorShell(session, keymap, state, dock); });
        fixture.events({{.type = EventType::MouseButtonDown,
                         .mouseButton = MouseButton::Left,
                         .clicks = 1,
                         .x = 14.0f,
                         .y = 8.0f}});
        fixture.frame([&] { drawEditorShell(session, keymap, state, dock); });
        fixture.events({{.type = EventType::MouseButtonUp, .mouseButton = MouseButton::Left, .x = 14.0f, .y = 8.0f}});
        fixture.frame([&] { drawEditorShell(session, keymap, state, dock); });
        fixture.frame([&] { drawEditorShell(session, keymap, state, dock); });
        CHECK(ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId));
    }
}

TEST_SUITE("editor_ui.place") {
    TEST_CASE("the toolbar's Place menu adds each shape in front of the viewport as one undo entry") {
        UiFixture fixture;
        EditorSession session(types());
        const Keymap keymap = engineKeymap(session);
        EditorShellState state;
        DockLayout dock(session);
        const auto frame = [&] { fixture.frame([&] { drawEditorShell(session, keymap, state, dock); }); };
        const auto click = [&](UiRect rect) {
            const float x = rect.centerX();
            const float y = rect.centerY();
            fixture.events({{.type = EventType::MouseMoved, .x = x, .y = y}});
            frame();
            fixture.events(
                {{.type = EventType::MouseButtonDown, .mouseButton = MouseButton::Left, .clicks = 1, .x = x, .y = y}});
            frame();
            fixture.events({{.type = EventType::MouseButtonUp, .mouseButton = MouseButton::Left, .x = x, .y = y}});
            frame();
            frame();
        };
        for (int i = 0; i < 3; ++i) {
            frame();
        }
        EditorCamera& camera = session.viewports().find(kDefaultViewport)->camera;
        camera.yaw = 0.0f;
        camera.pitch = 0.0f;
        camera.position = Vec3{3.0f, 1.0f, 5.0f};
        CHECK(state.place.enabled);
        REQUIRE(state.place.button.width > 0.0f);
        // Left of the play controls.
        REQUIRE_FALSE(state.toolbar.empty());
        CHECK(state.place.button.x + state.place.button.width < state.toolbar.front().rect.x);

        for (std::size_t index = 0; index < kShapeChoices.size(); ++index) {
            CAPTURE(index);
            click(state.place.button);
            REQUIRE(state.place.items[index].width > 0.0f);
            CHECK_FALSE(session.document().history().canUndo()); // opening the menu changes nothing
            click(state.place.items[index]);
            CHECK(state.place.items[index].width == 0.0f); // the menu closed
            CHECK(state.lastCommand == "ith.entity.create");
            CHECK(state.status == "Create Entity");
            REQUIRE(session.document().selection().primary().has_value());
            World& world = session.document().mutableWorld();
            const Entity entity = world.findByStableId(*session.document().selection().primary());
            REQUIRE_FALSE(entity.isNull());
            const auto* renderer = world.get<const ShapeRenderer>(entity);
            REQUIRE(renderer != nullptr);
            CHECK(renderer->shape == kShapeChoices[index].shape);
            const Vec3 position = world.get<const LocalTransform>(entity)->value.translation;
            CHECK(position.x == doctest::Approx(3.0f));
            CHECK(position.z == doctest::Approx(5.0f - kAddShapeDistance));
            // One undo entry takes it away.
            REQUIRE(session.execute("ith.edit.undo").hasValue());
            CHECK_FALSE(world.isAlive(entity));
            CHECK_FALSE(session.document().history().canUndo());
            frame();
        }
    }

    TEST_CASE("the Place menu is disabled while playing") {
        UiFixture fixture;
        EditorSession session(types());
        const Keymap keymap = engineKeymap(session);
        EditorShellState state;
        DockLayout dock(session);
        const auto frame = [&] { fixture.frame([&] { drawEditorShell(session, keymap, state, dock); }); };
        for (int i = 0; i < 3; ++i) {
            frame();
        }
        const UiRect button = state.place.button;
        REQUIRE(session.execute("ith.play.simulate").hasValue());
        frame();
        CHECK_FALSE(state.place.enabled);
        const float x = button.centerX();
        const float y = button.centerY();
        fixture.events({{.type = EventType::MouseMoved, .x = x, .y = y}});
        frame();
        fixture.events(
            {{.type = EventType::MouseButtonDown, .mouseButton = MouseButton::Left, .clicks = 1, .x = x, .y = y}});
        frame();
        fixture.events({{.type = EventType::MouseButtonUp, .mouseButton = MouseButton::Left, .x = x, .y = y}});
        frame();
        frame();
        CHECK_FALSE(ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel));
        CHECK(state.place.items[0].width == 0.0f);
        session.stopPlay();
        frame();
        CHECK(state.place.enabled);
    }
}

TEST_SUITE("editor_ui.icons") {
    TEST_CASE("every icon name exists in the pinned font's codepoints.json with its codepoint") {
        const Expected<std::string> text = fs::readFile(ITH_LUCIDE_CODEPOINTS, std::size_t{4} << 20);
        REQUIRE(text.hasValue());
        for (const Icon& icon : icons::kAll) {
            CAPTURE(icon.name);
            const std::string key = "\"" + std::string(icon.name) + "\":";
            const std::size_t at = text->find(key);
            REQUIRE(at != std::string::npos);
            const std::size_t digits = text->find_first_of("0123456789", at + key.size());
            REQUIRE(digits != std::string::npos);
            CHECK(std::stoul(text->substr(digits, 8)) == icon.codepoint);
        }
    }

    TEST_CASE("icons are UTF-8 text, and built-in menu commands have one") {
        CHECK(iconText(icons::kSave) == "\xEE\x85\x8D");
        CHECK(iconText({.name = "a", .codepoint = U'a'}) == "a");
        CHECK(iconText({.name = "e", .codepoint = 0xE9}) == "\xC3\xA9");
        CHECK(iconText({.name = "smile", .codepoint = 0x1F600}) == "\xF0\x9F\x98\x80");
        REQUIRE(commandIcon("ith.edit.undo") != nullptr);
        CHECK(commandIcon("ith.edit.undo")->name == "undo-2");
        CHECK(commandIcon("ith.query.document") == nullptr);
    }

    TEST_CASE("an icon and its label are two spaces apart, and a dropdown's face ends in the chevron") {
        CHECK(iconLabel(icons::kSave, "Save") == iconText(icons::kSave) + "  Save");
        CHECK(iconLabel(icons::kSave, "") == iconText(icons::kSave) + "  ");
        const std::string chevron = iconText(icons::kChevronDown);
        CHECK(dropdownLabel(&icons::kLayout, "Default") == iconText(icons::kLayout) + "  Default  " + chevron);
        CHECK(dropdownLabel(nullptr, "0.1 m") == "0.1 m  " + chevron);
        CHECK(dropdownLabel(nullptr, "") == "  " + chevron);
    }

    TEST_CASE("each editor panel has an icon, named by its panel id") {
        const std::vector<std::pair<std::string, std::string>> expected = {
            {"ith.viewport", "monitor"},           {"ith.outliner", "list-tree"},
            {"ith.details", "sliders-horizontal"}, {"ith.content_browser", "folder-tree"},
            {"ith.output_log", "scroll-text"},
        };
        for (const auto& [panel, name] : expected) {
            CAPTURE(panel);
            REQUIRE(panelIcon(panel) != nullptr);
            CHECK(panelIcon(panel)->name == name);
        }
        CHECK(panelIcon("ith.viewport.1") == nullptr); // an instance id, not a panel id
        CHECK(panelIcon("ith.test_other") == nullptr);
    }
}

TEST_SUITE("editor_ui.shader") {
    TEST_CASE("the shader source carries both entry points and the constants of the renderer") {
        const std::string_view source = editorUiShaderSource();
        CHECK(source.find(kEditorUiVertexEntry) != std::string_view::npos);
        CHECK(source.find(kEditorUiPixelEntry) != std::string_view::npos);
        CHECK(source.find("srgbToLinear") != std::string_view::npos);
        CHECK(source.find("vertexOffset") != std::string_view::npos);
    }
}

TEST_SUITE("editor_ui.idle") {
    TEST_CASE("frames run at once after activity, then at the idle rate, lower without focus") {
        using std::chrono::milliseconds;
        IdlePolicy idle({.focused = 10, .unfocused = 2});
        // Start-up draws at once, then settles.
        for (std::uint32_t i = 0; i < 1 + IdlePolicy::kSettleFrames; ++i) {
            CHECK(idle.waitTimeout(true) == milliseconds(0));
            idle.frameFinished();
        }
        CHECK(idle.waitTimeout(true) == milliseconds(100));
        CHECK(idle.waitTimeout(false) == milliseconds(500));
        idle.frameFinished();
        CHECK(idle.pendingFrames() == 0);

        idle.requestFrame();
        CHECK(idle.pendingFrames() == 1 + IdlePolicy::kSettleFrames);
        CHECK(idle.waitTimeout(false) == milliseconds(0));
        idle.frameFinished();
        idle.requestFrame(); // activity again restarts the count
        CHECK(idle.pendingFrames() == 1 + IdlePolicy::kSettleFrames);

        idle.setRates({.focused = 0, .unfocused = -5});
        for (std::uint32_t i = 0; i < 1 + IdlePolicy::kSettleFrames; ++i) {
            idle.frameFinished();
        }
        CHECK(idle.waitTimeout(true) == milliseconds(1000));
        CHECK(idle.waitTimeout(false) == milliseconds(1000));
    }
}

TEST_SUITE("editor_ui.shell_look") {
    TEST_CASE("the window title names the level, its unsaved changes and the project") {
        ShellFixture fixture;
        EditorSession& session = *fixture.session;
        const std::string project(fs::fileName(fixture.root));
        CHECK(editorWindowTitle(session) == "Untitled - " + project + " - Ironthorn Editor");
        REQUIRE(session.execute("ith.entity.create").hasValue());
        CHECK(editorWindowTitle(session) == "Untitled * - " + project + " - Ironthorn Editor");
        // Saved, the level's name without the extension and no marker; a change marks it again.
        REQUIRE(session.execute("ith.file.save_as", json(R"({"path": "Content/Main.ithmap"})")).hasValue());
        session.waitIdle();
        CHECK(editorWindowTitle(session) == "Main - " + project + " - Ironthorn Editor");
        CHECK(documentTitle(session) == "Main");
        REQUIRE(session.execute("ith.entity.create").hasValue());
        CHECK(editorWindowTitle(session) == "Main * - " + project + " - Ironthorn Editor");
        REQUIRE(session.execute("ith.edit.undo").hasValue());
        CHECK(editorWindowTitle(session) == "Main - " + project + " - Ironthorn Editor");

        // The project is its directory's last segment, whatever the slashes; for a root or no
        // directory, none (the editor makes --project absolute, so "." never reaches it).
        const auto titleFor = [](std::string directory) {
            const EditorSession other(types(), {.projectDirectory = std::move(directory)});
            return editorWindowTitle(other);
        };
        CHECK(titleFor("Projects/Sample") == "Untitled - Sample - Ironthorn Editor");
        CHECK(titleFor("C:\\Games\\My Game\\") == "Untitled - My Game - Ironthorn Editor");
        CHECK(titleFor("/") == "Untitled - Ironthorn Editor");
        CHECK(titleFor("") == "Untitled - Ironthorn Editor");
        CHECK(titleFor("C:/") == "Untitled - Ironthorn Editor");
    }

    TEST_CASE("the main toolbar ends where the dock space starts, so it covers no tab bar") {
        ShellFixture fixture;
        // The heights the shell reserves, read inside a frame, where the font size is set: the
        // toolbar's controls take the theme's toolbar padding, and each bar half the window padding
        // above and below its controls.
        const ThemeTokens theme = defaultDarkTheme();
        float frameHeight = 0.0f;
        float toolbarFrameHeight = 0.0f;
        fixture.ui.frame([&] {
            fixture.draw();
            frameHeight = ImGui::GetFrameHeight();
            pushFramePadding(theme.toolbarPaddingX, theme.toolbarPaddingY);
            toolbarFrameHeight = ImGui::GetFrameHeight();
            popFramePadding();
        });
        const ImGuiWindow& toolbar = *windowNamed("Main toolbar###ith.main_toolbar");
        const ImGuiWindow& host = *windowNamed("Dock space###ith.dockspace_host");
        const ImGuiWindow& status = *windowNamed("Status bar###ith.status_bar");
        REQUIRE(frameHeight > 0.0f);
        CHECK(toolbarFrameHeight > frameHeight);
        const float expected = toolbarFrameHeight + ImGui::GetStyle().WindowPadding.y;
        // Exactly the reserved heights: a bar grown past them would cover the dock space.
        CHECK(toolbar.Size.y == expected);
        CHECK(toolbar.Pos.y + toolbar.Size.y == host.Pos.y);
        // The right column's tab bars start at or below the toolbar's bottom edge.
        const PanelRegistry& panels = fixture.session->panels();
        // Their tabs are taller than the controls: the theme's tab padding.
        const float tabHeight = ImGui::GetFontSize() + theme.tabPaddingY * 2.0f;
        for (const std::string_view instance : {"ith.outliner", "ith.details"}) {
            CAPTURE(std::string(instance));
            const ImGuiWindow& panel = *windowNamed(panelWindowName(panels, instance));
            REQUIRE(panel.DockNode != nullptr);
            CHECK(panel.DockNode->Pos.y >= toolbar.Pos.y + toolbar.Size.y);
            CHECK(panel.TitleBarHeight == tabHeight);
        }
        // The status bar is as tall as reserved, under the dock space and inside the window.
        CHECK(status.Size.y == frameHeight + ImGui::GetStyle().WindowPadding.y);
        CHECK(status.Pos.y == host.Pos.y + host.Size.y);
        CHECK(status.Pos.y + status.Size.y == static_cast<float>(kHeight));
    }

    TEST_CASE("the toolbar's transform tool buttons run the tool commands and show the current tool") {
        ShellFixture fixture;
        EditorSession& session = *fixture.session;
        EditorShellState& state = fixture.state;
        CHECK(state.tools[0].command == "ith.viewport.translate_tool");
        CHECK(state.tools[1].command == "ith.viewport.rotate_tool");
        CHECK(state.tools[2].command == "ith.viewport.scale_tool");
        CHECK(state.tools[0].active);
        CHECK_FALSE(state.tools[1].active);
        CHECK_FALSE(state.tools[2].active);
        CHECK(state.tools[0].tooltip.starts_with("Translate (W)\n"));
        // Between the Place menu and the play controls.
        REQUIRE_FALSE(state.toolbar.empty());
        CHECK(state.place.button.x + state.place.button.width < state.tools[0].rect.x);
        CHECK(state.tools[0].rect.x + state.tools[0].rect.width < state.tools[1].rect.x);
        CHECK(state.tools[2].rect.x + state.tools[2].rect.width < state.toolbar.front().rect.x);

        // The current tool's button alone has the accent: its outline and icon.
        CHECK(drewColorIn(state.tools[0].rect, state.theme.accent));
        CHECK_FALSE(drewColorIn(state.tools[1].rect, state.theme.accent));
        CHECK_FALSE(drewColorIn(state.tools[2].rect, state.theme.accent));

        fixture.click(state.tools[1].rect);
        CHECK(session.viewports().tool() == ViewportTool::Rotate);
        CHECK(state.lastCommand == "ith.viewport.rotate_tool");
        CHECK(state.tools[1].active);
        CHECK_FALSE(state.tools[0].active);
        CHECK(drewColorIn(state.tools[1].rect, state.theme.accent));
        CHECK_FALSE(drewColorIn(state.tools[0].rect, state.theme.accent));
        // A tool chosen elsewhere (W/E/R, the viewport toolbar) shows too.
        REQUIRE(session.execute("ith.viewport.scale_tool").hasValue());
        fixture.frames(1);
        CHECK(state.tools[2].active);
        CHECK_FALSE(state.tools[1].active);
        CHECK_FALSE(session.document().history().canUndo()); // choosing a tool is no edit

        // While an interaction is open the commands can't run, and the buttons say why.
        {
            TransactionScope drag = session.document().transactions().begin("Drag");
            fixture.frames(1);
            for (const ToolButton& button : state.tools) {
                CHECK_FALSE(button.enabled);
            }
            fixture.click(state.tools[0].rect);
            CHECK(session.viewports().tool() == ViewportTool::Scale);
            drag.cancel();
        }
        fixture.frames(1);
        CHECK(state.tools[0].enabled);
        CHECK(transformToolButtons(session, *fixture.keymap)[2].active);
    }

    TEST_CASE("the toolbar's layout menu lists the layouts, default first, and loads one through Load Layout") {
        ShellFixture fixture;
        EditorSession& session = *fixture.session;
        EditorShellState& state = fixture.state;
        // A user layout without the Output Log, then back to the default.
        REQUIRE(session.execute("ith.window.close_panel", json(R"({"panel": "ith.output_log"})")).hasValue());
        REQUIRE(session.execute("ith.window.save_layout_as", json(R"({"name": "Test"})")).hasValue());
        REQUIRE(session.execute("ith.window.reset_layout").hasValue());
        fixture.frames(2);
        REQUIRE(isPanelOpen(session.layouts().current(), "ith.output_log"));
        CHECK(state.layout.enabled);
        REQUIRE(state.layout.button.width > 0.0f);
        CHECK(state.layout.items.empty());
        // At the right end of the toolbar, after the play controls.
        CHECK(state.layout.button.x > state.toolbar.back().rect.x + state.toolbar.back().rect.width);
        CHECK(state.layout.button.x + state.layout.button.width >
              static_cast<float>(kWidth) - ImGui::GetStyle().WindowPadding.x - 2.0f);

        fixture.click(state.layout.button);
        REQUIRE(state.layout.items.size() == 3);
        CHECK(state.layout.items[0].label == "Default");
        CHECK(state.layout.items[1].label == "Test");
        CHECK(state.layout.items[2].label == "Reset Layout");
        CHECK(state.layout.button.width == 0.0f); // open
        fixture.click(state.layout.items[1].rect);
        CHECK(state.lastCommand == "ith.window.load_layout");
        CHECK(state.status == session.commands().find("ith.window.load_layout")->displayName);
        CHECK(session.layouts().name() == "Test");
        CHECK_FALSE(isPanelOpen(session.layouts().current(), "ith.output_log"));
        CHECK(state.layout.items.empty());                   // the menu closed
        CHECK_FALSE(session.document().history().canUndo()); // layouts are no edit

        // Reset Layout at the end goes back to the default.
        fixture.click(state.layout.button);
        REQUIRE(state.layout.items.size() == 3);
        fixture.click(state.layout.items[2].rect);
        CHECK(state.lastCommand == "ith.window.reset_layout");
        CHECK(session.layouts().name() == "Default");
        CHECK(isPanelOpen(session.layouts().current(), "ith.output_log"));

        // Disabled while Load Layout can't run (an interaction is open): a click opens nothing.
        TransactionScope drag = session.document().transactions().begin("Drag");
        fixture.frames(1);
        CHECK_FALSE(state.layout.enabled);
        fixture.click(state.layout.button);
        CHECK(state.layout.items.empty());
        drag.cancel();
    }

    TEST_CASE("Help > About shows the engine version, its license and every third-party library") {
        CHECK(kShellMenus.back() == "Help");
        ShellFixture fixture;
        fixture.state.openAbout = true;
        fixture.frames(2);
        CHECK_FALSE(fixture.state.openAbout);
        const std::string text = drawnText(fixture.ui, [&fixture] { fixture.draw(); });
        CHECK(text.find("Ironthorn " + std::string(kEngineVersionString)) != std::string::npos);
        CHECK(text.find(kEngineLicenseNote) != std::string::npos);
        REQUIRE_FALSE(thirdPartyNotices().empty());
        for (const ThirdPartyNotice& notice : thirdPartyNotices()) {
            CAPTURE(notice.name);
            CHECK(text.find(notice.name) != std::string::npos);
            CHECK(text.find(notice.version) != std::string::npos);
            CHECK(text.find(notice.url) != std::string::npos);
        }
        CHECK(text.find("The full license texts") != std::string::npos);
    }
}

TEST_SUITE("editor_ui.third_party_notices") {
    TEST_CASE("the table rows of a Markdown file become notices: links, notes and code spans as plain text") {
        const std::string markdown =
            "# Third-party code\r\n"
            "\r\n"
            "| Library | Version | License | Used for |\r\n"
            "|---|---|---|---|\n"
            "| [Dear ImGui](https://example.com/imgui) (docking branch) | 1.93.0 (`v1.93.0-docking`) | MIT; "
            "bundled [stb](https://example.com/stb) under MIT | the editor UI |\n"
            "  | [Lib](https://example.com/lib) | 2.0 | zlib\n"
            "| [Short](https://example.com/short) | 1.0 |\n"
            "| [Not a link] text | 1.0 | MIT |\n"
            "| Plain | 1.0 | MIT |\n"
            "Text that mentions | [A](b) | in a sentence.\n";
        const std::vector<ThirdPartyNotice> notices = parseThirdPartyNotices(markdown);
        REQUIRE(notices.size() == 2);
        CHECK(notices[0] == ThirdPartyNotice{.name = "Dear ImGui (docking branch)",
                                             .url = "https://example.com/imgui",
                                             .version = "1.93.0 (v1.93.0-docking)",
                                             .license = "MIT; bundled stb under MIT"});
        // Leading spaces and no closing "|" are fine.
        CHECK(notices[1] ==
              ThirdPartyNotice{.name = "Lib", .url = "https://example.com/lib", .version = "2.0", .license = "zlib"});
        CHECK(parseThirdPartyNotices("").empty());
        CHECK(parseThirdPartyNotices("| [").empty());
        CHECK(parseThirdPartyNotices("| [a](b | 1 | 2 |").empty()); // an unclosed link
    }

    TEST_CASE("the embedded docs/development/third-party.md lists the editor's libraries") {
        const std::vector<ThirdPartyNotice>& notices = thirdPartyNotices();
        CHECK(&notices == &thirdPartyNotices()); // parsed once
        const auto find = [&notices](std::string_view name) -> const ThirdPartyNotice* {
            for (const ThirdPartyNotice& notice : notices) {
                if (notice.name == name) {
                    return &notice;
                }
            }
            return nullptr;
        };
        for (const std::string_view name :
             {"Dear ImGui (docking branch)", "SDL", "Inter", "JetBrains Mono", "Lucide (icon font)", "yyjson", "glm"}) {
            CAPTURE(std::string(name));
            CHECK(find(name) != nullptr);
        }
        REQUIRE(find("Dear ImGui (docking branch)") != nullptr);
        CHECK(find("Dear ImGui (docking branch)")->license.starts_with("MIT"));
        CHECK(find("Inter")->license.starts_with("SIL OFL-1.1"));
        for (const ThirdPartyNotice& notice : notices) {
            CAPTURE(notice.name);
            CHECK(notice.url.starts_with("https://"));
            CHECK_FALSE(notice.version.empty());
            CHECK_FALSE(notice.license.empty());
            CHECK(notice.license.find('`') == std::string::npos);
            CHECK(notice.license.find("](") == std::string::npos);
        }
    }
}
