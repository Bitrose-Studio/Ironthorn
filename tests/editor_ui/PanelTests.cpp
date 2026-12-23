// The Outliner and Details panels (ADR-0008, ADR-0040 rule 3), headless on the RHI's null device,
// driven by mouse and key events through the platform backend and the keymap consumer: a click
// selects, F2 renames in place, a drag reparents, a Details slider drag is one undo entry with a
// live preview, Esc cancels it, a drag that can't begin an edit changes nothing, a click types a
// number into a field (a rotation in degrees, several entities at once), and one drag edits every
// selected entity; the Outliner's level row, row icons and search clear button. Each panel is drawn
// in a fixed window so the tests know where its rows are.

#include "ith/config/Config.h"
#include "ith/ecs/Hierarchy.h"
#include "ith/ecs/StableId.h"
#include "ith/ecs/World.h"
#include "ith/editor_core/AddShape.h"
#include "ith/editor_core/EditorLabel.h"
#include "ith/editor_core/EditorSession.h"
#include "ith/editor_core/Keymap.h"
#include "ith/editor_core/PanelRegistry.h"
#include "ith/editor_ui/DetailsPanel.h"
#include "ith/editor_ui/Icons.h"
#include "ith/editor_ui/OutlinerPanel.h"
#include "ith/foundation/Log.h"
#include "ith/foundation/LogRingBuffer.h"
#include "ith/math/Math.h"
#include "ith/reflection/TypeRegistry.h"
#include "ith/serialization/Json.h"

#include "EditorUiTestSupport.h"

#include <doctest/doctest.h>
#include <imgui.h>

#include <array>
#include <cmath>
#include <optional>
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

Uuid idOf(std::uint64_t n) {
    return Uuid(0xED, n);
}

Keymap engineKeymap(const EditorSession& session) {
    const Config config({{.name = "engine", .directory = "engine/config"}});
    std::vector<Error> warnings;
    return Keymap::load(config, session.commands(), warnings);
}

constexpr std::string_view kTranslation = "ith::LocalTransform.value.translation";

// A session with the Outliner and Details panels, each drawn in a fixed window: the Outliner on the
// left, Details beside it. The engine keymap's consumer sits under the UI, as in the editor.
struct PanelFixture {
    PanelFixture() : session(types()), keymap(engineKeymap(session)), shortcuts(session, keymap), ui({}, &shortcuts) {
        registerOutliner(session, outliner);
        registerDetails(session.panels(), details);
    }

    void draw() {
        // NOLINTNEXTLINE(bugprone-signed-bitwise): ImGui's flags are int enums
        constexpr ImGuiWindowFlags kFixed =
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse;
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(400.0f, 700.0f));
        if (ImGui::Begin("Outliner###test.outliner", nullptr, kFixed)) {
            session.panels().find("ith.outliner")->draw("ith.outliner");
        }
        ImGui::End();
        ImGui::SetNextWindowPos(ImVec2(400.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(detailsWidth, 700.0f));
        if (ImGui::Begin("Details###test.details", nullptr, kFixed)) {
            session.panels().find("ith.details")->draw("ith.details");
        }
        ImGui::End();
    }

    void frames(int count) {
        for (int i = 0; i < count; ++i) {
            ui.frame([this] { draw(); });
        }
    }

    // One frame for each event, so ImGui sees the mouse go down, move and up on separate frames.
    void step(const Event& event) {
        ui.events({event});
        frames(1);
    }

    void move(float x, float y) { step({.type = EventType::MouseMoved, .x = x, .y = y}); }

    void press(float x, float y) {
        move(x, y);
        step({.type = EventType::MouseButtonDown, .mouseButton = MouseButton::Left, .clicks = 1, .x = x, .y = y});
    }

    void release(float x, float y) {
        step({.type = EventType::MouseButtonUp, .mouseButton = MouseButton::Left, .x = x, .y = y});
    }

    void click(float x, float y) {
        press(x, y);
        release(x, y);
        frames(1);
    }

    // Moves the held mouse from (x0, y0) to (x1, y1) over `count` frames.
    void dragTo(float x0, float y0, float x1, float y1, int count) {
        for (int i = 1; i <= count; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(count);
            move(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t);
        }
    }

    void key(Key pressed) {
        step({.type = EventType::KeyDown, .key = pressed});
        step({.type = EventType::KeyUp, .key = pressed});
    }

    void create(std::uint64_t n, std::string_view label) {
        const std::string args = R"({"id": ")" + idOf(n).toString() + R"(", "label": ")" + std::string(label) + "\"}";
        auto parsed = serialization::parseJson(args);
        REQUIRE(parsed.hasValue());
        REQUIRE(session.execute("ith.entity.create", *parsed).hasValue());
    }

    void select(std::vector<std::uint64_t> ids) {
        serialization::Value list = serialization::Value::array();
        for (const std::uint64_t n : ids) {
            list.elements().push_back(serialization::Value::string(idOf(n).toString()));
        }
        serialization::Value args = serialization::Value::object();
        args.set("entities", std::move(list));
        REQUIRE(session.execute("ith.selection.set", args).hasValue());
    }

    UiRect row(std::uint64_t n) const {
        const std::optional<UiRect> rect = outliner.rowRect(idOf(n));
        REQUIRE(rect.has_value());
        return *rect;
    }

    UiRect value(std::string_view key) const {
        const std::optional<UiRect> rect = details.valueRect(key);
        REQUIRE_MESSAGE(rect.has_value(), std::string(key));
        return *rect;
    }

    [[nodiscard]] const Transform& transformOf(std::uint64_t n) const {
        const World& world = session.document().world();
        const auto* local = world.get<const LocalTransform>(world.findByStableId(idOf(n)));
        REQUIRE(local != nullptr);
        return local->value;
    }

    [[nodiscard]] std::string labelOf(std::uint64_t n) const {
        const World& world = session.document().world();
        return world.get<const EditorLabel>(world.findByStableId(idOf(n)))->name;
    }

    [[nodiscard]] std::size_t entries() const { return session.document().history().cursor(); }

    // The Details window's width.
    float detailsWidth = 880.0f;

    EditorSession session;
    Keymap keymap;
    KeymapConsumer shortcuts;
    UiFixture ui;
    OutlinerPanel outliner{session};
    DetailsPanel details{session};
};

} // namespace

TEST_SUITE("editor_ui.panels") {
    TEST_CASE("the panels register as Outliner and Details, docked at the right") {
        PanelFixture fixture;
        const PanelDesc* outliner = fixture.session.panels().find("ith.outliner");
        const PanelDesc* details = fixture.session.panels().find("ith.details");
        REQUIRE(outliner != nullptr);
        REQUIRE(details != nullptr);
        CHECK(outliner->displayName == "Outliner");
        CHECK(details->displayName == "Details");
        CHECK(outliner->defaultDock == DockPlace::Right);
        CHECK(details->defaultDock == DockPlace::Right);
        // An empty level draws both, with Details asking for a selection.
        fixture.frames(3);
        CHECK(fixture.outliner.emptyRect().has_value());
        CHECK_FALSE(fixture.details.valueRect(kTranslation).has_value());
    }

    TEST_CASE("Location, Rotation and Scale have a bar on each field in the X, Y and Z axis colours") {
        constexpr std::string_view kRotation = "ith::LocalTransform.value.rotation";
        constexpr std::string_view kScale = "ith::LocalTransform.value.scale";
        const ThemeTokens theme = defaultDarkTheme();
        PanelFixture fixture;
        fixture.frames(3);
        CHECK_FALSE(fixture.details.axisTags(kTranslation).has_value()); // no selection, no bars
        fixture.create(1, "Cube");
        fixture.frames(3);
        const std::array<ThemeColor, 3> colors = {theme.gizmoAxisX, theme.gizmoAxisY, theme.gizmoAxisZ};
        for (const std::string_view key : {kTranslation, kRotation, kScale}) {
            CAPTURE(std::string(key));
            const auto tags = fixture.details.axisTags(key);
            REQUIRE(tags.has_value());
            const UiRect value = fixture.value(key);
            CHECK((*tags)[0].rect.x == value.x);
            for (std::size_t axis = 0; axis < tags->size(); ++axis) {
                const DetailsPanel::AxisTag& tag = (*tags)[axis];
                CHECK(tag.color == colors[axis]);
                CHECK(tag.letter == "XYZ"[axis]);
                CHECK(tag.field.x == tag.rect.x);
                CHECK(tag.field.width > tag.rect.width);
                CHECK(tag.rect.width > 0.0f);
                CHECK(tag.rect.y == value.y);
                CHECK(tag.rect.height == value.height);
                // In the third of the row that holds its field.
                CHECK(tag.rect.x >= value.x + value.width * static_cast<float>(axis) / 3.0f - 1.0f);
                CHECK(tag.rect.x <= value.x + value.width * static_cast<float>(axis) / 3.0f + 4.0f);
            }
        }
        // Only the three-component values have them: not a component's group row.
        CHECK_FALSE(fixture.details.axisTags("ith::LocalTransform").has_value());

        // Each bar starts its field: a click just right of the Y bar types into Y.
        const UiRect bar = (*fixture.details.axisTags(kScale))[1].rect;
        fixture.click(bar.x + bar.width + 2.0f, bar.centerY());
        fixture.frames(2);
        REQUIRE(fixture.ui.ui->wantsTextInput());
        fixture.step({.type = EventType::TextInput, .text = "3"});
        fixture.key(Key::Enter);
        fixture.frames(2);
        CHECK(fixture.transformOf(1).scale == Vec3{1.0f, 3.0f, 1.0f});
    }

    TEST_CASE("a number field shows as few decimals as show its value, and -0 as 0.0") {
        CHECK(std::string(trimmedFormat(0.75, 3)) == "%.2f");
        CHECK(std::string(trimmedFormat(0.75f, 3)) == "%.2f");
        CHECK(std::string(trimmedFormat(2.449f, 3)) == "%.3f");
        CHECK(std::string(trimmedFormat(1.0, 3)) == "%.1f");
        CHECK(std::string(trimmedFormat(0.1f, 3)) == "%.1f");
        CHECK(std::string(trimmedFormat(-12.5, 3)) == "%.1f");
        CHECK(std::string(trimmedFormat(0.0, 3)) == "0.0");
        CHECK(std::string(trimmedFormat(-0.0, 3)) == "0.0");
        CHECK(std::string(trimmedFormat(-0.0004, 3)) == "0.0");
        CHECK(std::string(trimmedFormat(0.0005, 3)) == "%.3f");
        // Rotation shows two decimals at most: 12.345 rounds as "%.2f" would.
        CHECK(std::string(trimmedFormat(12.345, 2)) == "%.2f");
        CHECK(std::string(trimmedFormat(90.0, 2)) == "%.1f");
        CHECK(std::string(trimmedFormat(-0.001, 2)) == "0.0");
    }

    TEST_CASE("at the default dock width the Details fields show their values whole, rounded where narrow") {
        PanelFixture fixture;
        fixture.create(1, "Cube");
        fixture.select({1});
        fixture.frames(2);
        const auto set = [&fixture](std::string_view axis, std::string_view value) {
            auto args = serialization::parseJson(R"({"ids": [")" + idOf(1).toString() + R"("], "path": ")" +
                                                 std::string(kTranslation) + "." + std::string(axis) +
                                                 R"(", "value": )" + std::string(value) + "}");
            REQUIRE(args.hasValue());
            REQUIRE(fixture.session.execute("ith.entity.set_property", *args).hasValue());
        };
        set("x", "0.75");
        set("y", "2.449");
        set("z", "-0.0");
        fixture.frames(3);
        // Wide: three decimals where the value has them.
        const std::string wide = drawnText(fixture.ui, [&fixture] { fixture.draw(); });
        CHECK(wide.find("0.75") != std::string::npos);
        CHECK(wide.find("2.449") != std::string::npos);
        CHECK(wide.find("0.750") == std::string::npos);

        // The right column of the default layout in a 1280 pixel wide window: 2.449 is too wide for
        // its field, so it shows rounded to 2.45 (the full value is its tooltip), never cut to 2.44.
        fixture.detailsWidth = 280.0f;
        fixture.frames(3);
        const std::string text = drawnText(fixture.ui, [&fixture] { fixture.draw(); });
        const auto tags = fixture.details.axisTags(kTranslation);
        REQUIRE(tags.has_value());
        const std::array<std::string_view, 3> shown = {"0.75", "2.45", "0.0"};
        for (std::size_t axis = 0; axis < shown.size(); ++axis) {
            CAPTURE(std::string(shown[axis]));
            CHECK(text.find(shown[axis]) != std::string::npos);
            // The text fits between the tag and the field's right end, where ImGui clips it.
            const DetailsPanel::AxisTag& tag = (*tags)[axis];
            const float room = tag.field.width - tag.rect.width;
            CHECK(ImGui::CalcTextSize(shown[axis].data(), shown[axis].data() + shown[axis].size()).x <= room);
        }
        CHECK(text.find("-0.0") == std::string::npos);
        CHECK(text.find("2.449") == std::string::npos);
        // Showing 2.45 writes nothing: a click into the field and Enter keep 2.449.
        const std::size_t before = fixture.entries();
        const UiRect y = (*tags)[1].field;
        fixture.click(y.x + y.width - 4.0f, y.centerY());
        fixture.frames(2);
        fixture.key(Key::Enter);
        fixture.frames(2);
        CHECK(fixture.transformOf(1).translation.y == 2.449f);
        CHECK(fixture.entries() == before);

        // Too wide even at one decimal: no decimals. 123.4 shows 123, a rotation of -90 degrees -90.
        set("x", "123.4");
        const auto rotation = serialization::parseJson(
            R"({"ids": [")" + idOf(1).toString() +
            R"("], "path": "ith::LocalTransform.value.rotation", "value": {"x": -0.70710678, "y": 0, "z": 0, "w": 0.70710678}})");
        REQUIRE(rotation.hasValue());
        REQUIRE(fixture.session.execute("ith.entity.set_property", *rotation).hasValue());
        fixture.frames(3);
        const std::string whole = drawnText(fixture.ui, [&fixture] { fixture.draw(); });
        CHECK(whole.find("123") != std::string::npos);
        CHECK(whole.find("123.4") == std::string::npos);
        CHECK(whole.find("-90") != std::string::npos);
        CHECK(whole.find("-90.0") == std::string::npos);
        const auto fits = [&fixture](std::string_view key, std::size_t axis, std::string_view label) {
            const auto drawn = fixture.details.axisTags(key);
            REQUIRE(drawn.has_value());
            const DetailsPanel::AxisTag& tag = (*drawn)[axis];
            return ImGui::CalcTextSize(label.data(), label.data() + label.size()).x <= tag.field.width - tag.rect.width;
        };
        CHECK(fits(kTranslation, 0, "123"));
        CHECK_FALSE(fits(kTranslation, 0, "123.4"));
        CHECK(fits("ith::LocalTransform.value.rotation", 0, "-90"));
        CHECK_FALSE(fits("ith::LocalTransform.value.rotation", 0, "-90.0"));
    }

    TEST_CASE("a drag moves an axis field in the field's own steps, not the shown decimals") {
        constexpr std::string_view kScale = "ith::LocalTransform.value.scale";
        PanelFixture fixture;
        fixture.create(1, "Cube");
        fixture.select({1});
        fixture.frames(3);
        // The X field shows "1.0"; rounding to that format would move it in 0.1 steps. Its own step is
        // 0.05 per pixel, so a few one-pixel moves reach a value between tenths.
        const auto tags = fixture.details.axisTags(kScale);
        REQUIRE(tags.has_value());
        const UiRect x = (*tags)[0].field;
        const float startX = x.x + x.width - 6.0f;
        fixture.press(startX, x.centerY());
        bool betweenTenths = false;
        for (int pixel = 1; pixel <= 12; ++pixel) {
            fixture.move(startX + static_cast<float>(pixel), x.centerY());
            const float value = fixture.transformOf(1).scale.x;
            betweenTenths = betweenTenths || std::abs(value * 10.0f - std::round(value * 10.0f)) > 0.25f;
        }
        fixture.release(startX + 12.0f, x.centerY());
        fixture.frames(2);
        CHECK(betweenTenths);
        CHECK(fixture.transformOf(1).scale.x > 1.0f);
    }

    TEST_CASE("a component's Remove button, over its header row, removes it and doesn't toggle the header") {
        constexpr std::string_view kShape = "ith::ShapeRenderer";
        PanelFixture fixture;
        REQUIRE(fixture.session.execute("ith.entity.create", addShapeArgs(Shape::Cube, fixture.session.viewports()))
                    .hasValue());
        fixture.frames(3);
        const std::optional<UiRect> remove = fixture.details.removeButtonRect(kShape);
        REQUIRE(remove.has_value());
        // At the right end of the header, which spans the row.
        CHECK(remove->x > fixture.value("ith::ShapeRenderer.shape").x);
        const std::size_t before = fixture.entries();
        fixture.click(remove->centerX(), remove->centerY());
        fixture.frames(2);
        const World& world = fixture.session.document().world();
        const Entity cube = world.findByStableId(fixture.session.document().selection().entities().front());
        CHECK_FALSE(world.has<ShapeRenderer>(cube));
        CHECK(fixture.entries() == before + 1);
        CHECK_FALSE(fixture.details.removeButtonRect(kShape).has_value());
        // The other component's header is still open: its rows are drawn.
        CHECK(fixture.details.valueRect(kTranslation).has_value());
    }

    TEST_CASE("a colour row shows a swatch by its name, and R, G and B fields tagged in the axis colours") {
        constexpr std::string_view kColor = "ith::ShapeRenderer.color";
        const ThemeTokens theme = defaultDarkTheme();
        PanelFixture fixture;
        REQUIRE(fixture.session.execute("ith.entity.create", addShapeArgs(Shape::Cube, fixture.session.viewports()))
                    .hasValue());
        fixture.frames(3);
        const auto tags = fixture.details.axisTags(kColor);
        REQUIRE(tags.has_value());
        const UiRect value = fixture.value(kColor);
        const std::array<ThemeColor, 3> colors = {theme.gizmoAxisX, theme.gizmoAxisY, theme.gizmoAxisZ};
#ifdef ITH_SHIPPING // Shipping compiles out Meta(Editor = "Color"): a plain Vec3 with X, Y and Z
        constexpr std::string_view kLetters = "XYZ";
#else
        constexpr std::string_view kLetters = "RGB";
#endif
        for (std::size_t axis = 0; axis < tags->size(); ++axis) {
            CHECK((*tags)[axis].color == colors[axis]);
            CHECK((*tags)[axis].letter == kLetters[axis]);
            CHECK((*tags)[axis].rect.height == value.height);
        }
        // The translation of the same entity is still X, Y and Z.
        CHECK((*fixture.details.axisTags(kTranslation))[0].letter == 'X');
        // The fields take the whole value cell: the R tag starts it.
        CHECK((*tags)[0].rect.x == value.x);
#ifndef ITH_SHIPPING // Shipping compiles out Meta(Editor = "Color"): the fields stay, without the swatch
        // The swatch, a frame-high square, at the right end of the name cell, in the cube's colour.
        const std::optional<UiRect> swatch = fixture.details.colorSwatchRect(kColor);
        REQUIRE(swatch.has_value());
        CHECK(swatch->width == value.height);
        CHECK(swatch->height == value.height);
        CHECK(swatch->x + swatch->width <= value.x);
        CHECK(swatch->x + swatch->width > value.x - value.height);
        CHECK(swatch->y == value.y);
#endif
        // A plain Vec3 without Meta(Editor = "Color") has no swatch.
        CHECK_FALSE(fixture.details.colorSwatchRect(kTranslation).has_value());

        // Just right of the G tag is the green channel's field.
        const UiRect green = (*tags)[1].rect;
        fixture.click(green.x + green.width + 4.0f, green.centerY());
        fixture.frames(2);
        REQUIRE(fixture.ui.ui->wantsTextInput());
        fixture.step({.type = EventType::TextInput, .text = "0.25"});
        fixture.key(Key::Enter);
        fixture.frames(2);
        const World& world = fixture.session.document().world();
        const Entity cube = world.findByStableId(fixture.session.document().selection().entities().front());
        const auto* renderer = world.get<const ShapeRenderer>(cube);
        REQUIRE(renderer != nullptr);
        CHECK(renderer->color.y == doctest::Approx(0.25f));
        CHECK(renderer->color.x == doctest::Approx(0.8f));
    }

    TEST_CASE("the scale lock keeps the scale's proportions: a drag or a typed axis is one undo entry") {
        constexpr std::string_view kScale = "ith::LocalTransform.value.scale";
        PanelFixture fixture;
        fixture.create(1, "Cube");
        fixture.frames(3);
        // Only the scale has a lock, off at first, in its name cell left of the value.
        CHECK_FALSE(fixture.details.scaleLocked());
        CHECK_FALSE(fixture.details.scaleLockRect(kTranslation).has_value());
        CHECK_FALSE(fixture.details.scaleLockRect("ith::LocalTransform.value.rotation").has_value());
        const std::optional<UiRect> lock = fixture.details.scaleLockRect(kScale);
        REQUIRE(lock.has_value());
        const UiRect scale = fixture.value(kScale);
        CHECK(lock->x + lock->width <= scale.x);
        CHECK(lock->y >= scale.y - 1.0f);
        CHECK(lock->y + lock->height <= scale.y + scale.height + 1.0f);
        const std::size_t start = fixture.entries();
        fixture.click(lock->centerX(), lock->centerY());
        CHECK(fixture.details.scaleLocked());
        CHECK(fixture.entries() == start); // the lock is the panel's, no edit

        // A drag on X scales all three by its factor, as one undo entry.
        const float x = scale.x + scale.width / 6.0f;
        const float y = scale.centerY();
        fixture.press(x, y);
        fixture.dragTo(x, y, x + 60.0f, y, 6);
        const Vec3 dragging = fixture.transformOf(1).scale;
        CHECK(dragging.x > 1.5f); // previewed while the mouse is down
        CHECK(dragging.y == doctest::Approx(dragging.x));
        fixture.release(x + 60.0f, y);
        fixture.frames(2);
        const Vec3 dragged = fixture.transformOf(1).scale;
        CHECK(dragged.x > 1.5f);
        CHECK(dragged.y == doctest::Approx(dragged.x));
        CHECK(dragged.z == doctest::Approx(dragged.x));
        CHECK(fixture.entries() == start + 1);
        REQUIRE(fixture.session.execute("ith.edit.undo").hasValue());
        CHECK(fixture.transformOf(1).scale == Vec3(1.0f));

        // A number typed into one axis of a non-uniform scale keeps its proportions.
        const auto setScale = [&fixture](Vec3 value) {
            const std::array<std::pair<std::string_view, float>, 3> axes{
                {{"x", value.x}, {"y", value.y}, {"z", value.z}}};
            for (const auto& [axis, number] : axes) {
                REQUIRE(fixture.session
                            .execute("ith.entity.set_property",
                                     *serialization::parseJson(R"({"ids": [")" + idOf(1).toString() +
                                                               R"("], "path": "ith::LocalTransform.value.scale.)" +
                                                               std::string(axis) + R"(", "value": )" +
                                                               std::to_string(number) + "}"))
                            .hasValue());
            }
            fixture.frames(30); // the next click isn't a double click
        };
        const auto typeInto = [&fixture, &scale, y](int axis, std::string_view text) {
            fixture.click(scale.x + scale.width * (static_cast<float>(axis) * 2.0f + 1.0f) / 6.0f, y);
            fixture.frames(2);
            REQUIRE(fixture.ui.ui->wantsTextInput());
            fixture.step({.type = EventType::TextInput, .text = std::string(text)});
            fixture.key(Key::Enter);
            fixture.frames(2);
        };
        setScale(Vec3(1.0f, 2.0f, 4.0f));
        std::size_t before = fixture.entries();
        typeInto(0, "3");
        CHECK(fixture.transformOf(1).scale == Vec3(3.0f, 6.0f, 12.0f));
        CHECK(fixture.entries() == before + 1);
        REQUIRE(fixture.session.execute("ith.edit.undo").hasValue());
        CHECK(fixture.transformOf(1).scale == Vec3(1.0f, 2.0f, 4.0f));

        // Zero guard: an axis at zero gives no factor, so only it changes, with no infinity or NaN.
        setScale(Vec3(0.0f, 2.0f, 4.0f));
        before = fixture.entries();
        typeInto(0, "5");
        CHECK(fixture.transformOf(1).scale == Vec3(5.0f, 2.0f, 4.0f));
        CHECK(fixture.entries() == before + 1);

        // Unlocked again, one axis changes alone.
        fixture.frames(30);
        fixture.click(lock->centerX(), lock->centerY());
        CHECK_FALSE(fixture.details.scaleLocked());
        fixture.frames(30);
        typeInto(1, "7");
        CHECK(fixture.transformOf(1).scale == Vec3(5.0f, 7.0f, 4.0f));

        // With nothing selected no scale row is drawn, so the last frame has no lock toggle.
        REQUIRE(fixture.session.execute("ith.edit.select_none").hasValue());
        fixture.frames(2);
        CHECK_FALSE(fixture.details.scaleLockRect(kScale).has_value());
    }

    TEST_CASE("Details labels its add button Add Component") {
        PanelFixture fixture;
        fixture.create(1, "Cube");
        fixture.frames(3);
        const std::string text = drawnText(fixture.ui, [&fixture] { fixture.draw(); });
        CHECK(text.find("Add Component") != std::string::npos);
    }

    TEST_CASE("a click in the Outliner selects; a click on the empty space clears the selection") {
        PanelFixture fixture;
        fixture.create(1, "Table");
        fixture.create(2, "Lamp");
        fixture.frames(3);
        const UiRect table = fixture.row(1);
        fixture.click(table.centerX(), table.centerY());
        CHECK(fixture.session.document().selection().entities() == std::vector<Uuid>{idOf(1)});
        // Details now shows the Table.
        fixture.frames(1);
        CHECK(fixture.details.valueRect(kTranslation).has_value());
        const UiRect empty = *fixture.outliner.emptyRect();
        fixture.click(empty.centerX(), empty.y + 10.0f);
        CHECK(fixture.session.document().selection().empty());
        CHECK(fixture.entries() == 2); // selecting makes no undo entry
    }

    TEST_CASE("F2 renames the selection in place: the typed name is kept on Enter, Esc drops it") {
        PanelFixture fixture;
        fixture.create(1, "Table");
        fixture.frames(3);
        fixture.key(Key::F2);
        fixture.frames(2);
        REQUIRE(fixture.outliner.model().renaming() == idOf(1));
        CHECK(fixture.ui.ui->wantsTextInput());
        // The field starts with the whole name selected, so typing replaces it.
        fixture.step({.type = EventType::TextInput, .text = "Desk"});
        fixture.key(Key::Enter);
        fixture.frames(2);
        CHECK_FALSE(fixture.outliner.model().renaming().has_value());
        CHECK(fixture.labelOf(1) == "Desk");
        CHECK(fixture.entries() == 2);

        fixture.key(Key::F2);
        fixture.frames(2);
        fixture.step({.type = EventType::TextInput, .text = "Chair"});
        fixture.key(Key::Escape);
        fixture.frames(2);
        CHECK_FALSE(fixture.outliner.model().renaming().has_value());
        CHECK(fixture.labelOf(1) == "Desk");
        CHECK(fixture.entries() == 2);
        // Esc in the field went to the field, not to Select None.
        CHECK(fixture.session.document().selection().entities() == std::vector<Uuid>{idOf(1)});
    }

    TEST_CASE("dragging a row onto another reparents it in one undo entry") {
        PanelFixture fixture;
        fixture.create(1, "Table");
        fixture.create(2, "Lamp");
        fixture.frames(3);
        const UiRect lamp = fixture.row(2);
        const UiRect table = fixture.row(1);
        const std::size_t before = fixture.entries();
        fixture.press(lamp.centerX(), lamp.centerY());
        fixture.dragTo(lamp.centerX(), lamp.centerY(), table.centerX(), table.centerY(), 8);
        fixture.frames(2);
        fixture.release(table.centerX(), table.centerY());
        fixture.frames(2);
        const World& world = fixture.session.document().world();
        const auto* link = world.get<const ChildOf>(world.findByStableId(idOf(2)));
        REQUIRE(link != nullptr);
        CHECK(link->parent == world.findByStableId(idOf(1)));
        CHECK(fixture.entries() == before + 1);
        REQUIRE(fixture.session.execute("ith.edit.undo").hasValue());
        CHECK_FALSE(world.has<ChildOf>(world.findByStableId(idOf(2))));
    }

    TEST_CASE("a Details slider drag previews live and becomes one undo entry; Esc cancels a drag") {
        PanelFixture fixture;
        fixture.create(1, "Table");
        fixture.frames(3);
        const UiRect translation = fixture.value(kTranslation);
        // The X field is the first third of the three.
        const float x = translation.x + translation.width / 6.0f;
        const float y = translation.centerY();
        const std::size_t before = fixture.entries();

        fixture.press(x, y);
        fixture.dragTo(x, y, x + 60.0f, y, 6);
        const float dragged = fixture.transformOf(1).translation.x;
        CHECK(dragged > 0.5f); // applied while the mouse is still down
        CHECK(fixture.session.document().transactions().isOpen());
        fixture.dragTo(x + 60.0f, y, x + 100.0f, y, 4);
        fixture.release(x + 100.0f, y);
        fixture.frames(2);
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
        CHECK(fixture.transformOf(1).translation.x > dragged);
        CHECK(fixture.transformOf(1).translation.y == 0.0f);
        CHECK(fixture.entries() == before + 1);
        CHECK(fixture.session.document().history().entries().back().name == "Set Property");
        REQUIRE(fixture.session.execute("ith.edit.undo").hasValue());
        CHECK(fixture.transformOf(1).translation.x == 0.0f);

        // Esc during the drag puts the value back and records nothing. (Frames pass first, so the press
        // isn't a double click, which would type into the field.)
        fixture.frames(30);
        fixture.press(x, y);
        fixture.dragTo(x, y, x + 60.0f, y, 6);
        CHECK(fixture.transformOf(1).translation.x > 0.5f);
        fixture.key(Key::Escape);
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
        CHECK(fixture.transformOf(1).translation.x == 0.0f);
        fixture.dragTo(x + 60.0f, y, x + 90.0f, y, 3); // the rest of the drag does nothing
        fixture.release(x + 90.0f, y);
        fixture.frames(2);
        CHECK(fixture.transformOf(1).translation.x == 0.0f);
        CHECK(fixture.entries() == before);
        // Esc reached the drag, not Select None.
        CHECK(fixture.session.document().selection().entities() == std::vector<Uuid>{idOf(1)});
    }

    TEST_CASE("a click on a Details number field types into it: Enter or a click away sets it, Esc drops it") {
        constexpr std::string_view kScale = "ith::LocalTransform.value.scale";
        PanelFixture fixture;
        fixture.create(1, "Cube");
        fixture.frames(3);
        const UiRect scale = fixture.value(kScale);
        const float x = scale.x + scale.width / 6.0f;
        const float z = scale.x + scale.width * 5.0f / 6.0f;
        const float y = scale.centerY();
        const std::size_t before = fixture.entries();

        // A click without moving opens the X field's text, all selected; "2" and Enter set it.
        fixture.click(x, y);
        fixture.frames(2);
        REQUIRE(fixture.ui.ui->wantsTextInput());
        fixture.step({.type = EventType::TextInput, .text = "2"});
        fixture.key(Key::Enter);
        fixture.frames(2);
        CHECK_FALSE(fixture.ui.ui->wantsTextInput());
        CHECK(fixture.transformOf(1).scale == Vec3{2.0f, 1.0f, 1.0f});
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
        CHECK(fixture.entries() == before + 1);
        CHECK(fixture.session.document().history().entries().back().name == "Set Property");

        // Z: "4", then a click on empty space keeps it.
        fixture.frames(30);
        fixture.click(z, y);
        fixture.frames(2);
        REQUIRE(fixture.ui.ui->wantsTextInput());
        fixture.step({.type = EventType::TextInput, .text = "4"});
        fixture.click(scale.x, 650.0f);
        fixture.frames(2);
        CHECK_FALSE(fixture.ui.ui->wantsTextInput());
        CHECK(fixture.transformOf(1).scale == Vec3{2.0f, 1.0f, 4.0f});
        CHECK(fixture.entries() == before + 2);

        // Enter without typing records nothing.
        fixture.frames(30);
        fixture.click(z, y);
        fixture.frames(2);
        REQUIRE(fixture.ui.ui->wantsTextInput());
        fixture.key(Key::Enter);
        fixture.frames(2);
        CHECK(fixture.entries() == before + 2);

        // Esc after typing drops the text; it reaches the field, not Select None.
        fixture.frames(30);
        fixture.click(z, y);
        fixture.frames(2);
        fixture.step({.type = EventType::TextInput, .text = "9"});
        fixture.key(Key::Escape);
        fixture.frames(2);
        CHECK_FALSE(fixture.ui.ui->wantsTextInput());
        CHECK(fixture.transformOf(1).scale.z == 4.0f);
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
        CHECK(fixture.entries() == before + 2);
        CHECK(fixture.session.document().selection().entities() == std::vector<Uuid>{idOf(1)});

        REQUIRE(fixture.session.execute("ith.edit.undo").hasValue());
        CHECK(fixture.transformOf(1).scale == Vec3{2.0f, 1.0f, 1.0f});
    }

    TEST_CASE("Ctrl + click on a Details number field types into it too") {
        PanelFixture fixture;
        fixture.create(1, "Cube");
        fixture.frames(3);
        const UiRect scale = fixture.value("ith::LocalTransform.value.scale");
        const float x = scale.x + scale.width / 2.0f;
        const float y = scale.centerY();
        const std::size_t before = fixture.entries();
        fixture.move(x, y);
        fixture.step({.type = EventType::KeyDown, .key = Key::LeftControl, .modifiers = KeyModifiers::Control});
        fixture.step({.type = EventType::MouseButtonDown,
                      .modifiers = KeyModifiers::Control,
                      .mouseButton = MouseButton::Left,
                      .clicks = 1,
                      .x = x,
                      .y = y});
        fixture.step({.type = EventType::MouseButtonUp,
                      .modifiers = KeyModifiers::Control,
                      .mouseButton = MouseButton::Left,
                      .x = x,
                      .y = y});
        fixture.step({.type = EventType::KeyUp, .key = Key::LeftControl});
        fixture.frames(2);
        REQUIRE(fixture.ui.ui->wantsTextInput());
        fixture.step({.type = EventType::TextInput, .text = "3"});
        fixture.key(Key::Enter);
        fixture.frames(2);
        CHECK(fixture.transformOf(1).scale == Vec3{1.0f, 3.0f, 1.0f});
        CHECK(fixture.entries() == before + 1);
    }

    TEST_CASE("degrees typed into the Rotation field set the rotation in one undo entry") {
        PanelFixture fixture;
        fixture.create(1, "Cube");
        fixture.frames(3);
        const UiRect rotation = fixture.value("ith::LocalTransform.value.rotation");
        const float x = rotation.x + rotation.width / 6.0f;
        const float y = rotation.centerY();
        const std::size_t before = fixture.entries();
        fixture.click(x, y);
        fixture.frames(2);
        REQUIRE(fixture.ui.ui->wantsTextInput());
        fixture.step({.type = EventType::TextInput, .text = "90"});
        fixture.key(Key::Enter);
        fixture.frames(2);
        const Quat expected = glm::angleAxis(glm::radians(90.0f), Vec3{1.0f, 0.0f, 0.0f});
        CHECK(std::abs(glm::dot(fixture.transformOf(1).rotation, expected)) == doctest::Approx(1.0f));
        CHECK(fixture.entries() == before + 1);
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
    }

    TEST_CASE("a number typed into a field with several entities selected sets all of them in one undo entry") {
        PanelFixture fixture;
        fixture.create(1, "Table");
        fixture.create(2, "Lamp");
        fixture.select({1, 2});
        fixture.frames(3);
        const UiRect scale = fixture.value("ith::LocalTransform.value.scale");
        const float x = scale.x + scale.width / 6.0f;
        const float y = scale.centerY();
        const std::size_t before = fixture.entries();
        fixture.click(x, y);
        fixture.frames(2);
        REQUIRE(fixture.ui.ui->wantsTextInput());
        fixture.step({.type = EventType::TextInput, .text = "2"});
        fixture.key(Key::Enter);
        fixture.frames(2);
        CHECK(fixture.transformOf(1).scale == Vec3{2.0f, 1.0f, 1.0f});
        CHECK(fixture.transformOf(2).scale == Vec3{2.0f, 1.0f, 1.0f});
        CHECK(fixture.entries() == before + 1);
        REQUIRE(fixture.session.execute("ith.edit.undo").hasValue());
        CHECK(fixture.transformOf(1).scale.x == 1.0f);
        CHECK(fixture.transformOf(2).scale.x == 1.0f);
    }

    TEST_CASE("a Details drag that can't begin an edit (while playing) changes nothing and warns once") {
        PanelFixture fixture;
        fixture.create(1, "Table");
        fixture.frames(3);
        const UiRect translation = fixture.value(kTranslation);
        const float x = translation.x + translation.width / 6.0f;
        const float y = translation.centerY();
        const std::size_t before = fixture.entries();
        fixture.session.document().setPlaying(true);
        LogRingBuffer log(64);
        REQUIRE(addLogSink(log.sink()).hasValue());
        fixture.press(x, y);
        fixture.dragTo(x, y, x + 80.0f, y, 8);
        fixture.release(x + 80.0f, y);
        fixture.frames(2);
        removeLogSink(log.sink());
        fixture.session.document().setPlaying(false);
        CHECK(fixture.transformOf(1).translation.x == 0.0f);
        CHECK(fixture.entries() == before);
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
        std::vector<LogEntry> entries;
        static_cast<void>(log.read(0, entries));
        std::size_t warnings = 0;
        for (const LogEntry& entry : entries) {
            if (entry.level == LogLevel::Warning && std::string_view(entry.category->name()) == "Details") {
                ++warnings;
            }
        }
        CHECK(warnings == 1);
    }

    TEST_CASE("one Details drag edits every selected entity in one undo entry") {
        PanelFixture fixture;
        fixture.create(1, "Table");
        fixture.create(2, "Lamp");
        REQUIRE(fixture.session
                    .execute("ith.entity.set_property",
                             *serialization::parseJson(
                                 R"({"ids": [")" + idOf(2).toString() +
                                 R"("], "path": "ith::LocalTransform.value.translation.x", "value": 5})"))
                    .hasValue());
        fixture.select({1, 2});
        fixture.frames(3);
        // The two differ, so the field shows Multiple Values until the drag sets them.
        const std::optional<std::size_t> row = fixture.details.model().findRow(kTranslation);
        REQUIRE(row.has_value());
        CHECK(fixture.details.model().rows()[*row].mixed);
        const UiRect translation = fixture.value(kTranslation);
        const float x = translation.x + translation.width / 6.0f;
        const float y = translation.centerY();
        const std::size_t before = fixture.entries();
        fixture.press(x, y);
        fixture.dragTo(x, y, x + 80.0f, y, 8);
        fixture.release(x + 80.0f, y);
        fixture.frames(2);
        CHECK(fixture.entries() == before + 1);
        CHECK(fixture.transformOf(1).translation.x == fixture.transformOf(2).translation.x);
        CHECK(fixture.transformOf(1).translation.x != 0.0f);
        CHECK_FALSE(fixture.details.model().rows()[*fixture.details.model().findRow(kTranslation)].mixed);
        REQUIRE(fixture.session.execute("ith.edit.undo").hasValue());
        CHECK(fixture.transformOf(1).translation.x == 0.0f);
        CHECK(fixture.transformOf(2).translation.x == 5.0f);
    }

    TEST_CASE("the Outliner's first row names the level, Untitled or its file's name, above the entities") {
        PanelFixture fixture;
        fixture.create(1, "Table");
        fixture.frames(3);
        const std::optional<UiRect> level = fixture.outliner.levelRowRect();
        REQUIRE(level.has_value());
        const UiRect table = fixture.row(1);
        // The entities are below it, one level deeper.
        CHECK(table.y >= level->y + level->height - 1.0f);
        CHECK(table.x >= level->x + ImGui::GetStyle().IndentSpacing - 1.0f);
        std::string text = drawnText(fixture.ui, [&fixture] { fixture.draw(); });
        const std::size_t untitled = text.find(iconText(icons::kMap) + "  Untitled");
        REQUIRE(untitled != std::string::npos);
        CHECK(untitled < text.find("Table"));

        // The row only names the level: a click on it neither selects nor clears the selection.
        fixture.select({1});
        fixture.click(level->centerX(), level->centerY());
        CHECK(fixture.session.document().selection().entities() == std::vector<Uuid>{idOf(1)});
        CHECK_FALSE(fixture.outliner.model().renaming().has_value());

        fixture.session.document().adopt(Uuid::generate(), "Content/Levels/Main.ithmap");
        fixture.frames(2);
        text = drawnText(fixture.ui, [&fixture] { fixture.draw(); });
        CHECK(text.find(iconText(icons::kMap) + "  Main") != std::string::npos);
        CHECK(text.find("Untitled") == std::string::npos);
    }

    TEST_CASE("each Outliner row shows its shape's icon, or the entity icon without a shape") {
        PanelFixture fixture;
        fixture.create(1, "Table");
        for (const ShapeChoice& choice : kShapeChoices) {
            REQUIRE(
                fixture.session.execute("ith.entity.create", addShapeArgs(choice.shape, fixture.session.viewports()))
                    .hasValue());
        }
        fixture.frames(3);
        const std::string text = drawnText(fixture.ui, [&fixture] { fixture.draw(); });
        CHECK(text.find(iconText(icons::kEntity) + "  Table") != std::string::npos);
        CHECK(text.find(iconText(icons::kBox) + "  Cube") != std::string::npos);
        CHECK(text.find(iconText(icons::kSphere) + "  Sphere") != std::string::npos);
        CHECK(text.find(iconText(icons::kPlane) + "  Plane") != std::string::npos);
        CHECK(text.find(iconText(icons::kCylinder) + "  Cylinder") != std::string::npos);

        // A changed shape changes the icon without rebuilding the rows; a stale handle has the entity
        // icon. The last shape added, the cylinder, is the selection.
        const World& world = fixture.session.document().world();
        const Uuid cylinderId = fixture.session.document().selection().entities().front();
        const Entity cylinder = world.findByStableId(cylinderId);
        CHECK(&outlinerIcon(world, cylinder) == &icons::kCylinder);
        CHECK(&outlinerIcon(world, Entity{}) == &icons::kEntity);
        CHECK(&shapeIcon(Shape::Cube) == &icons::kBox);
        CHECK(&shapeIcon(Shape::Plane) == &icons::kPlane);
        const std::uint64_t rebuilds = fixture.outliner.model().rebuilds();
        const auto args = serialization::parseJson(R"({"ids": [")" + cylinderId.toString() +
                                                   R"("], "path": "ith::ShapeRenderer.shape", "value": "Sphere"})");
        REQUIRE(args.hasValue());
        REQUIRE(fixture.session.execute("ith.entity.set_property", *args).hasValue());
        fixture.frames(2);
        CHECK(fixture.outliner.model().rebuilds() == rebuilds);
        CHECK(&outlinerIcon(world, cylinder) == &icons::kSphere);
        const std::string changed = drawnText(fixture.ui, [&fixture] { fixture.draw(); });
        CHECK(changed.find(iconText(icons::kSphere) + "  Cylinder") != std::string::npos);
    }

    TEST_CASE("the Outliner's search filters the rows, and its clear button empties it") {
        PanelFixture fixture;
        fixture.create(1, "Table");
        fixture.create(2, "Lamp");
        fixture.frames(3);
        CHECK_FALSE(fixture.outliner.clearSearchRect().has_value()); // nothing to clear
        const UiRect field = *fixture.outliner.searchRect();
        fixture.click(field.centerX(), field.centerY());
        fixture.step({.type = EventType::TextInput, .text = "lamp"});
        fixture.frames(2);
        CHECK(fixture.outliner.search() == "lamp");
        CHECK(fixture.outliner.model().tree().filter() == "lamp");
        CHECK_FALSE(fixture.outliner.rowRect(idOf(1)).has_value());
        CHECK(fixture.outliner.rowRect(idOf(2)).has_value());
        // The field makes room for the button beside it.
        const std::optional<UiRect> clear = fixture.outliner.clearSearchRect();
        REQUIRE(clear.has_value());
        CHECK(fixture.outliner.searchRect()->x + fixture.outliner.searchRect()->width <= clear->x);
        CHECK(clear->centerY() == doctest::Approx(fixture.outliner.searchRect()->centerY()).epsilon(0.01));

        fixture.click(clear->centerX(), clear->centerY());
        fixture.frames(2);
        CHECK(fixture.outliner.search().empty());
        CHECK(fixture.outliner.model().tree().filter().empty());
        CHECK(fixture.outliner.rowRect(idOf(1)).has_value());
        CHECK(fixture.outliner.rowRect(idOf(2)).has_value());
        CHECK_FALSE(fixture.outliner.clearSearchRect().has_value());
        // The field is empty again: typing starts a new search.
        CHECK(drawnText(fixture.ui, [&fixture] { fixture.draw(); }).find("lamp") == std::string::npos);
    }
}
