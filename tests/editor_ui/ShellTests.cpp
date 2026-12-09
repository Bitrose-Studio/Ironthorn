// The editor shell (menus from the command registry with keymap chords, the toolbar's Place menu,
// dock space, status bar, start-up summary), the icons checked against the pinned Lucide font and the
// panels' icons, the UI shader source and the idle policy.

#include "ith/config/Config.h"
#include "ith/ecs/Hierarchy.h"
#include "ith/ecs/World.h"
#include "ith/editor_core/AddShape.h"
#include "ith/editor_core/EditorSession.h"
#include "ith/editor_core/Keymap.h"
#include "ith/editor_ui/DockLayout.h"
#include "ith/editor_ui/EditorShell.h"
#include "ith/editor_ui/EditorUiShader.h"
#include "ith/editor_ui/Icons.h"
#include "ith/editor_ui/IdlePolicy.h"
#include "ith/file_system/FileSystem.h"
#include "ith/foundation/Log.h"
#include "ith/foundation/LogRingBuffer.h"
#include "ith/foundation/Version.h"
#include "ith/reflection/TypeRegistry.h"
#include "ith/rhi/Capabilities.h"
#include "ith/shapes/ShapeRenderer.h"

#include "EditorUiTestSupport.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <chrono>
#include <string>
#include <string_view>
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
        // A command that can't run reports why.
        runMenuCommand(session, "ith.edit.redo", state);
        runMenuCommand(session, "ith.edit.redo", state);
        CHECK_FALSE(state.lastResult.hasValue());
        CHECK_FALSE(state.status.empty());
        CHECK(state.lastCommand == "ith.edit.redo");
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
