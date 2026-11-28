// The translate gizmo of a viewport (ADR-0042 rules 24 to 26 and 30), headless, through a real Input
// with the keymap consumer below the viewport consumer, as the editor builds it: when the gizmo
// shows and where; a press on a handle drags it (never a click), previewed once per frame and one
// undo entry on the release; Esc cancels and restores; Alt at the press duplicates the selection and
// drags the copies; a press off the handles still clicks or orbits; snapping, the local gizmo space,
// parents that rotate and scale, and selected children of selected parents; GizmoDrag's refusals.

#include "ith/editor_core/ViewportGizmo.h"

#include "ith/ecs/Hierarchy.h"
#include "ith/ecs/World.h"
#include "ith/editor_core/EditorChanges.h"
#include "ith/editor_core/EditorSession.h"
#include "ith/editor_core/Gizmo.h"
#include "ith/editor_core/Keymap.h"
#include "ith/editor_core/Selection.h"
#include "ith/editor_core/ViewportInput.h"
#include "ith/editor_core/Viewports.h"
#include "ith/input/Input.h"
#include "ith/math/Math.h"
#include "ith/math/Transform.h"
#include "ith/math/Types.h"
#include "ith/platform_events/Event.h"

#include "EditorTestSupport.h"

#include <doctest/doctest.h>

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace {

using ith::Event;
using ith::EventType;
using ith::GizmoHandle;
using ith::Key;
using ith::KeyModifiers;
using ith::MouseButton;
using ith::Vec2;
using ith::Vec3;
using ith::ViewportGesture;
using ith::ViewportTool;
using ith::test::editor::idOf;
using ith::test::editor::idText;
using ith::test::editor::run;
using ith::test::editor::types;

constexpr ith::WindowId kWindow = 1;
constexpr float kEpsilon = 1e-3f;

bool same(const Vec3& a, const Vec3& b, float epsilon = kEpsilon) {
    return glm::all(glm::epsilonEqual(a, b, epsilon));
}

bool same(const Vec2& a, const Vec2& b, float epsilon = kEpsilon) {
    return glm::all(glm::epsilonEqual(a, b, epsilon));
}

std::string number(float value) {
    std::array<char, 32> text{};
    const std::to_chars_result written = std::to_chars(text.data(), text.data() + text.size(), value);
    return {text.data(), written.ptr};
}

std::string vec(const Vec3& v) {
    return R"({"x": )" + number(v.x) + R"(, "y": )" + number(v.y) + R"(, "z": )" + number(v.z) + "}";
}

Event press(float x, float y, KeyModifiers modifiers = KeyModifiers::None) {
    return {.type = EventType::MouseButtonDown,
            .modifiers = modifiers,
            .mouseButton = MouseButton::Left,
            .clicks = 1,
            .x = x,
            .y = y};
}

Event release(float x, float y) {
    return {.type = EventType::MouseButtonUp, .mouseButton = MouseButton::Left, .x = x, .y = y};
}

Event moved(float x, float y) {
    return {.type = EventType::MouseMoved, .x = x, .y = y};
}

Event key(Key code) {
    return {.type = EventType::KeyDown, .key = code};
}

// A quarter turn about +Y: local X along world -Z.
const ith::Quat kQuarterTurn = glm::angleAxis(ith::kHalfPi, ith::kWorldUp);

// An editor window's stack: the keymap consumer (no bindings: it only cancels the open transaction
// on Esc), and the viewport consumer with the gizmo above it, viewport 1's image at (100, 100) to
// (500, 400) with the default camera, looking at the origin. The tool is Translate, snapping on at
// 0.1 m.
struct Fixture {
    Fixture() {
        input.addConsumer({.window = kWindow, .layer = ith::ConsumerLayer::Editor, .consumer = &shortcuts});
        input.addConsumer({.window = kWindow, .layer = ith::ConsumerLayer::Editor, .consumer = &viewports});
        ith::ViewportState& first = state();
        first.imagePosition = {100.0f, 100.0f};
        first.imageSize = {400.0f, 300.0f};
        first.imageHovered = true;
        events({Event{.type = EventType::WindowFocusGained}});
    }

    void events(std::vector<Event> list) {
        timeNs += 16'000'000;
        for (Event& event : list) {
            event.timestampNs = timeNs;
            event.window = kWindow;
        }
        input.processEvents(list, timeNs);
    }

    // Routes `list` as one frame and updates the consumer, as the editor's loop does.
    void frame(std::vector<Event> list) {
        events(std::move(list));
        static_cast<void>(viewports.update(1.0f / 60.0f));
    }

    ith::ViewportState& state() { return session.viewports().at(0); }

    // Creates entity n with a transform, a rotation, a scale and optionally a parent; it becomes the
    // selection.
    void create(std::uint64_t n, const Vec3& translation, std::optional<std::uint64_t> parent = std::nullopt,
                const ith::Quat& rotation = ith::Transform{}.rotation, const Vec3& scale = Vec3(1.0f)) {
        std::string args = R"({"id": ")" + idText(n) + R"(", "components": {"ith::LocalTransform": {"value": )" +
                           R"({"translation": )" + vec(translation) + R"(, "rotation": {"x": )" + number(rotation.x) +
                           R"(, "y": )" + number(rotation.y) + R"(, "z": )" + number(rotation.z) + R"(, "w": )" +
                           number(rotation.w) + R"(}, "scale": )" + vec(scale) + "}}}";
        if (parent.has_value()) {
            args += R"(, "parent": ")" + idText(*parent) + R"(")";
        }
        args += "}";
        run(session, "ith.entity.create", args);
    }

    void select(const std::vector<std::uint64_t>& ids) {
        std::string list;
        for (const std::uint64_t n : ids) {
            list += (list.empty() ? "\"" : ", \"") + idText(n) + "\"";
        }
        run(session, "ith.selection.set", R"({"entities": [)" + list + "]}");
    }

    [[nodiscard]] ith::Entity entity(std::uint64_t n) const {
        const ith::Entity found = session.document().world().findByStableId(idOf(n));
        REQUIRE_FALSE(found.isNull());
        return found;
    }

    [[nodiscard]] Vec3 translationOf(std::uint64_t n) const {
        return session.document().world().get<const ith::LocalTransform>(entity(n))->value.translation;
    }

    [[nodiscard]] Vec3 worldPositionOf(std::uint64_t n) const {
        return Vec3(session.document().world().worldMatrixOf(entity(n))[3]);
    }

    [[nodiscard]] ith::ViewportGizmo gizmo() {
        const std::optional<ith::ViewportGizmo> shown = ith::viewportGizmo(session, state(), 1.0f);
        REQUIRE(shown.has_value());
        return *shown;
    }

    // The window pixel in the middle of `handle`: an arrow's midpoint, a plane square's centre.
    [[nodiscard]] Vec2 pixelOf(GizmoHandle handle) {
        const ith::GizmoLayout layout = gizmo().layout;
        Vec2 pixel{0.0f};
        if (const std::optional<std::size_t> axis = ith::gizmoAxisOf(handle)) {
            pixel = 0.5f * (layout.center + layout.axisEnds[*axis]);
        } else if (const std::optional<std::size_t> plane = ith::gizmoPlaneOf(handle)) {
            const std::array<Vec2, 4>& corners = layout.planes[*plane];
            pixel = 0.25f * (corners[0] + corners[1] + corners[2] + corners[3]);
        }
        return state().imagePosition + pixel;
    }

    // The point a press at window pixel `press` grabs on `handle`.
    [[nodiscard]] Vec3 grabbed(GizmoHandle handle, Vec2 press) {
        const std::optional<ith::GizmoGrab> grab = ith::grabGizmo(
            handle, gizmo().frame, ith::pickRay(state().camera, state().imageSize, press - state().imagePosition));
        REQUIRE(grab.has_value());
        return grab->start;
    }

    // Where `point` shows, in window pixels.
    [[nodiscard]] Vec2 windowPixelOf(const Vec3& point) {
        const std::optional<Vec2> pixel = ith::projectToImage(state().camera, state().imageSize, point);
        REQUIRE(pixel.has_value());
        return state().imagePosition + *pixel;
    }

    // Presses on `handle`, then moves to where the grabbed point moved by `offset` shows, and updates;
    // returns that pixel. The drag stays held.
    Vec2 dragBy(GizmoHandle handle, const Vec3& offset, KeyModifiers modifiers = KeyModifiers::None) {
        const Vec2 start = pixelOf(handle);
        const Vec3 point = grabbed(handle, start);
        frame({press(start.x, start.y, modifiers)});
        REQUIRE(viewports.gesture() == ViewportGesture::Gizmo);
        const Vec2 target = windowPixelOf(point + offset);
        frame({moved(target.x, target.y)});
        return target;
    }

    [[nodiscard]] std::size_t undoEntries() const { return session.document().history().cursor(); }

    [[nodiscard]] ith::Quat rotationOf(std::uint64_t n) const {
        return session.document().world().get<const ith::LocalTransform>(entity(n))->value.rotation;
    }

    // The window pixel of the middle of the first grabbable segment of `ring`, in the rotate tool,
    // that a press grabs `ring` at.
    [[nodiscard]] Vec2 ringPixel(GizmoHandle ring) {
        const ith::GizmoRingLayout& layout = gizmo().rings;
        const std::size_t axis = ith::gizmoAxisOf(ring).value_or(0);
        for (std::size_t segment = 0; segment < ith::kGizmoRingPoints; ++segment) {
            const Vec2 middle =
                0.5f * (layout.points[axis][segment] + layout.points[axis][(segment + 1) % ith::kGizmoRingPoints]);
            if (layout.parts[axis][segment] == ith::GizmoRingPart::Grabbable &&
                ith::hitGizmoRings(layout, middle, ith::kGizmoGrabTolerance) == ring) {
                return state().imagePosition + middle;
            }
        }
        FAIL("no pixel grabs the ring");
        return Vec2{0.0f};
    }

    // The grab a press at window pixel `press` makes on `ring`.
    [[nodiscard]] ith::GizmoRingGrab ringGrab(GizmoHandle ring, Vec2 press) {
        const ith::ViewportGizmo shown = gizmo();
        const std::optional<ith::GizmoRingGrab> grab = ith::grabGizmoRing(
            state().camera, state().imageSize, shown.frame, shown.rings, ring, press - state().imagePosition);
        REQUIRE(grab.has_value());
        return *grab;
    }

    // With the rotate tool: presses on `ring`, then moves along its tangent by `degrees` of the
    // drag's mapping, and updates; returns that pixel. The drag stays held.
    Vec2 turnBy(GizmoHandle ring, float degrees, KeyModifiers modifiers = KeyModifiers::None) {
        session.viewports().setTool(ViewportTool::Rotate);
        const Vec2 start = ringPixel(ring);
        const ith::GizmoRingGrab grab = ringGrab(ring, start);
        frame({press(start.x, start.y, modifiers)});
        REQUIRE(viewports.gesture() == ViewportGesture::Gizmo);
        const Vec2 target = start + grab.tangent * (glm::radians(degrees) * grab.radiusPixels);
        frame({moved(target.x, target.y)});
        return target;
    }

    [[nodiscard]] Vec3 scaleOf(std::uint64_t n) const {
        return session.document().world().get<const ith::LocalTransform>(entity(n))->value.scale;
    }

    // The window pixel a press grabs scale handle `handle` at, in the scale tool: the centre, an
    // axis's cube, a plane square's centre.
    [[nodiscard]] Vec2 scalePixel(GizmoHandle handle) {
        const ith::GizmoLayout& layout = gizmo().scale.handles;
        Vec2 pixel = layout.center;
        if (const std::optional<std::size_t> axis = ith::gizmoAxisOf(handle)) {
            pixel = layout.axisEnds[*axis];
        } else if (const std::optional<std::size_t> plane = ith::gizmoPlaneOf(handle)) {
            const std::array<Vec2, 4>& corners = layout.planes[*plane];
            pixel = 0.25f * (corners[0] + corners[1] + corners[2] + corners[3]);
        }
        REQUIRE(ith::hitGizmoScale(gizmo().scale, pixel, ith::kGizmoGrabTolerance) == handle);
        return state().imagePosition + pixel;
    }

    // The grab a press at window pixel `press` makes on scale handle `handle`.
    [[nodiscard]] ith::GizmoScaleGrab scaleGrab(GizmoHandle handle, Vec2 press) {
        const ith::ViewportGizmo shown = gizmo();
        const std::optional<ith::GizmoScaleGrab> grab =
            ith::grabGizmoScale(shown.scale, shown.frame, handle, press - state().imagePosition);
        REQUIRE(grab.has_value());
        return *grab;
    }

    // With the scale tool: presses on `handle`, then moves along its direction by the travel that
    // gives `factor` (before the clamp and snapping), and updates; returns that pixel. The drag stays
    // held.
    Vec2 scaleBy(GizmoHandle handle, float factor, KeyModifiers modifiers = KeyModifiers::None) {
        session.viewports().setTool(ViewportTool::Scale);
        const Vec2 start = scalePixel(handle);
        const ith::GizmoScaleGrab grab = scaleGrab(handle, start);
        frame({press(start.x, start.y, modifiers)});
        REQUIRE(viewports.gesture() == ViewportGesture::Gizmo);
        const Vec2 target = start + grab.direction * ((factor - 1.0f) * grab.arrowPixels);
        frame({moved(target.x, target.y)});
        return target;
    }

    ith::EditorSession session{types()};
    ith::Keymap keymap;
    ith::KeymapConsumer shortcuts{session, keymap};
    ith::ViewportConsumer viewports{session};
    ith::Input input;
    std::uint64_t timeNs = 1'000'000'000;
};

} // namespace

TEST_SUITE("editor_core.viewport_gizmo") {
    TEST_CASE("the gizmo shows with the translate tool and a selection, at the primary's world position") {
        Fixture fixture;
        CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value()); // nothing selected

        fixture.create(1, Vec3{1.0f, 0.0f, 0.0f});
        fixture.create(2, Vec3{0.0f, 1.0f, 0.0f}, 1);
        CHECK(same(fixture.gizmo().frame.origin, Vec3{1.0f, 1.0f, 0.0f}));
        fixture.select({2, 1}); // the primary is the last
        CHECK(same(fixture.gizmo().frame.origin, Vec3{1.0f, 0.0f, 0.0f}));
        // At display scale 2 the arrows are 200 pixels long.
        const std::optional<ith::ViewportGizmo> two = ith::viewportGizmo(fixture.session, fixture.state(), 2.0f);
        REQUIRE(two.has_value());
        const std::optional<ith::GizmoLayout> expected = ith::layoutGizmo(
            fixture.state().camera, fixture.state().imageSize, two->frame, 2.0f * ith::kGizmoArrowLength);
        REQUIRE(expected.has_value());
        CHECK(two->layout.axisEnds == expected->axisEnds);

        CHECK(fixture.gizmo().tool == ViewportTool::Translate);
        CHECK_FALSE(fixture.gizmo().rotation.has_value());
        CHECK_FALSE(fixture.gizmo().scaling.has_value());
        SUBCASE("not in game view") {
            run(fixture.session, "ith.viewport.game_view");
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
        }
        SUBCASE("not while playing") {
            fixture.session.document().setPlaying(true);
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
            fixture.session.document().setPlaying(false);
        }
        SUBCASE("not on an image without area") {
            fixture.state().imageSize = Vec2{0.0f};
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
        }
        SUBCASE("not with an empty selection") {
            run(fixture.session, "ith.edit.select_none");
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
        }
    }

    TEST_CASE("in local space the axes follow the primary's rotation") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f}, std::nullopt, kQuarterTurn, Vec3{3.0f});
        CHECK(same(fixture.gizmo().frame.axes[0], ith::kWorldRight));
        run(fixture.session, "ith.viewport.toggle_gizmo_space");
        const ith::GizmoFrame frame = fixture.gizmo().frame;
        CHECK(same(frame.axes[0], Vec3{0.0f, 0.0f, -1.0f}));
        CHECK(same(frame.axes[2], ith::kWorldRight));

        // A drag along the local X arrow moves along world -Z.
        const Vec2 target = fixture.dragBy(GizmoHandle::X, Vec3{0.0f, 0.0f, -1.0f});
        CHECK(same(fixture.translationOf(1), Vec3{0.0f, 0.0f, -1.0f}));
        fixture.frame({release(target.x, target.y)});
    }

    TEST_CASE("a press on an arrow drags along it: previewed each frame, one undo entry on the release") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        const Vec2 start = fixture.pixelOf(GizmoHandle::X);
        const Vec3 point = fixture.grabbed(GizmoHandle::X, start);
        fixture.events({press(start.x, start.y)});
        CHECK(fixture.viewports.holdsDrag());
        CHECK(fixture.viewports.gesture() == ViewportGesture::Gizmo);
        CHECK(fixture.state().gizmoDrag == GizmoHandle::X);
        CHECK(fixture.session.document().transactions().isOpen());

        // The motion is previewed by update(), once per frame, not as it arrives.
        const Vec2 target = fixture.windowPixelOf(point + Vec3{1.0f, 0.0f, 0.0f});
        fixture.events({moved(target.x - 20.0f, target.y), moved(target.x, target.y)});
        CHECK(same(fixture.translationOf(1), Vec3{0.0f}));
        static_cast<void>(fixture.viewports.update(1.0f / 60.0f));
        CHECK(same(fixture.translationOf(1), Vec3{1.0f, 0.0f, 0.0f}));
        CHECK(fixture.undoEntries() == entries);

        // A further move and the release, which counts its own position: one entry.
        const Vec2 further = fixture.windowPixelOf(point + Vec3{1.5f, 0.0f, 0.0f});
        fixture.events({moved(further.x, further.y), release(further.x, further.y)});
        CHECK(same(fixture.translationOf(1), Vec3{1.5f, 0.0f, 0.0f}));
        CHECK_FALSE(fixture.viewports.holdsDrag());
        CHECK(fixture.state().gizmoDrag == GizmoHandle::None);
        CHECK_FALSE(fixture.state().click.has_value()); // never a click
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
        REQUIRE(fixture.undoEntries() == entries + 1);
        CHECK(fixture.session.document().history().entries().back().name == "Translate");

        run(fixture.session, "ith.edit.undo");
        CHECK(same(fixture.translationOf(1), Vec3{0.0f}));
        run(fixture.session, "ith.edit.redo");
        CHECK(same(fixture.translationOf(1), Vec3{1.5f, 0.0f, 0.0f}));
    }

    TEST_CASE("a press on a handle and its release without a move record nothing") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        const Vec2 start = fixture.pixelOf(GizmoHandle::Y);
        fixture.frame({press(start.x, start.y)});
        fixture.frame({release(start.x, start.y)});
        CHECK(fixture.undoEntries() == entries);
        CHECK_FALSE(fixture.state().click.has_value());
        CHECK(same(fixture.translationOf(1), Vec3{0.0f}));
    }

    TEST_CASE("Esc cancels a drag: the world is restored, nothing recorded, and nothing moves until the release") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        const Vec2 target = fixture.dragBy(GizmoHandle::Z, Vec3{0.0f, 0.0f, 1.0f});
        CHECK(same(fixture.translationOf(1), Vec3{0.0f, 0.0f, 1.0f}));

        fixture.frame({key(Key::Escape)});
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
        CHECK(same(fixture.translationOf(1), Vec3{0.0f}));
        CHECK(fixture.state().gizmoDrag == GizmoHandle::None);
        CHECK(fixture.viewports.holdsDrag()); // until the release

        fixture.frame({moved(target.x + 30.0f, target.y + 10.0f)});
        CHECK(same(fixture.translationOf(1), Vec3{0.0f}));
        fixture.frame({release(target.x + 30.0f, target.y + 10.0f)});
        CHECK_FALSE(fixture.viewports.holdsDrag());
        CHECK(fixture.undoEntries() == entries);
        CHECK_FALSE(fixture.state().click.has_value());
    }

    TEST_CASE("Alt at the press duplicates the selection and drags the copies, in one undo entry") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        const Vec2 target = fixture.dragBy(GizmoHandle::X, Vec3{2.0f, 0.0f, 0.0f}, KeyModifiers::Alt);
        CHECK(fixture.session.document().world().entityCount() == 2);
        const std::vector<ith::Uuid> copies = fixture.session.document().selection().entities();
        REQUIRE(copies.size() == 1);
        CHECK(copies[0] != idOf(1));

        SUBCASE("the release keeps the copy where it was dragged, the original where it was") {
            fixture.frame({release(target.x, target.y)});
            CHECK(same(fixture.translationOf(1), Vec3{0.0f}));
            const ith::World& world = fixture.session.document().world();
            const ith::Entity copy = world.findByStableId(copies[0]);
            REQUIRE_FALSE(copy.isNull());
            CHECK(same(world.get<const ith::LocalTransform>(copy)->value.translation, Vec3{2.0f, 0.0f, 0.0f}));
            REQUIRE(fixture.undoEntries() == entries + 1);
            CHECK(fixture.session.document().history().entries().back().name == "Translate");

            // One undo removes the copy and selects the original again.
            run(fixture.session, "ith.edit.undo");
            CHECK(fixture.session.document().world().entityCount() == 1);
            CHECK(fixture.session.document().selection().entities() == std::vector<ith::Uuid>{idOf(1)});
        }
        SUBCASE("Esc removes the copy and selects the original again") {
            fixture.frame({key(Key::Escape)});
            CHECK(fixture.session.document().world().entityCount() == 1);
            CHECK(fixture.session.document().selection().entities() == std::vector<ith::Uuid>{idOf(1)});
            fixture.frame({release(target.x, target.y)});
            CHECK(fixture.undoEntries() == entries);
        }
    }

    TEST_CASE("a press off the handles is still a click, Alt + LMB off them still orbits, the centre clicks") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        // Far from the gizmo, near the image's corner.
        fixture.frame({press(110.0f, 110.0f)});
        CHECK(fixture.viewports.gesture() == ViewportGesture::Click);
        fixture.frame({release(110.0f, 110.0f)});
        CHECK(fixture.state().click.has_value());
        CHECK_FALSE(fixture.session.document().transactions().isOpen());

        fixture.frame({press(110.0f, 110.0f, KeyModifiers::Alt)});
        CHECK(fixture.viewports.gesture() == ViewportGesture::Orbit);
        fixture.frame({release(110.0f, 110.0f)});

        // The pivot, where every arrow starts, picks: a click on the selected shape still toggles it.
        const Vec2 centre = fixture.state().imagePosition + fixture.gizmo().layout.center;
        fixture.frame({press(centre.x, centre.y, KeyModifiers::Control)});
        CHECK(fixture.viewports.gesture() == ViewportGesture::Click);
        fixture.frame({release(centre.x, centre.y)});
        CHECK(fixture.state().click.has_value());
    }

    TEST_CASE("in game view or during another interaction, a handle's place clicks") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const Vec2 arrow = fixture.pixelOf(GizmoHandle::X);

        SUBCASE("game view") {
            run(fixture.session, "ith.viewport.game_view");
        }
        SUBCASE("another interaction's transaction is open, as a Details field being typed into") {
            // The gizmo is hidden, so no handle is offered that a drag would refuse.
            ith::TransactionScope other = fixture.session.document().transactions().begin("Set Property");
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
            fixture.frame({press(arrow.x, arrow.y)});
            CHECK(fixture.viewports.gesture() == ViewportGesture::Click);
            fixture.frame({release(arrow.x, arrow.y)});
            CHECK(fixture.state().click.has_value());
            other.cancel();
            return;
        }
        fixture.frame({press(arrow.x, arrow.y)});
        CHECK(fixture.viewports.gesture() == ViewportGesture::Click);
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
        fixture.frame({release(arrow.x, arrow.y)});
        CHECK(fixture.state().click.has_value());
    }

    TEST_CASE("snapping rounds the drag per axis to the step; without it the drag is exact") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        run(fixture.session, "ith.viewport.set_snap", R"({"step": 0.25})");
        Vec2 target = fixture.dragBy(GizmoHandle::X, Vec3{0.6f, 0.0f, 0.0f});
        CHECK(same(fixture.translationOf(1), Vec3{0.5f, 0.0f, 0.0f}));
        fixture.frame({release(target.x, target.y)});

        // The rotate and scale snapping are their own (ADR-0055 rule 17): turning them off or
        // changing their steps leaves translate's.
        run(fixture.session, "ith.viewport.set_snap", R"({"tool": "rotate", "enabled": false, "step": 1})");
        run(fixture.session, "ith.viewport.set_snap", R"({"tool": "scale", "enabled": false, "step": 0.05})");
        target = fixture.dragBy(GizmoHandle::X, Vec3{0.3f, 0.0f, 0.0f});
        CHECK(same(fixture.translationOf(1), Vec3{0.75f, 0.0f, 0.0f}));
        fixture.frame({release(target.x, target.y)});

        run(fixture.session, "ith.viewport.set_snap", R"({"enabled": false})");
        target = fixture.dragBy(GizmoHandle::X, Vec3{0.37f, 0.0f, 0.0f});
        CHECK(same(fixture.translationOf(1), Vec3{1.12f, 0.0f, 0.0f}));
        fixture.frame({release(target.x, target.y)});
    }

    TEST_CASE("a plane drag moves within the plane, snapped per axis") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f, 1.0f, 0.0f});
        const Vec2 target = fixture.dragBy(GizmoHandle::XZ, Vec3{0.52f, 0.0f, -0.31f});
        CHECK(same(fixture.translationOf(1), Vec3{0.5f, 1.0f, -0.3f}));
        fixture.frame({release(target.x, target.y)});
    }

    TEST_CASE(
        "a child under a rotated, scaled parent moves by the world delta; a selected child moves with its parent") {
        Fixture fixture;
        fixture.create(1, Vec3{0.5f, 0.0f, 0.0f}, std::nullopt, kQuarterTurn, Vec3{2.0f});
        fixture.create(2, Vec3{0.25f, 0.0f, 0.0f}, 1);
        const Vec3 before = fixture.worldPositionOf(2);
        CHECK(same(before, Vec3{0.5f, 0.0f, -0.5f}));

        SUBCASE("the child alone: its local translation is the world move in the parent's space") {
            const Vec2 target = fixture.dragBy(GizmoHandle::X, Vec3{1.0f, 0.0f, 0.0f});
            CHECK(same(fixture.worldPositionOf(2), before + Vec3{1.0f, 0.0f, 0.0f}));
            // A quarter turn and a scale of 2: one metre along world X is half a metre along local +Z.
            CHECK(same(fixture.translationOf(2), Vec3{0.25f, 0.0f, 0.5f}));
            fixture.frame({release(target.x, target.y)});
        }
        SUBCASE("the child and its parent: only the parent's translation changes") {
            fixture.select({2, 1});
            const Vec2 target = fixture.dragBy(GizmoHandle::Y, Vec3{0.0f, 1.0f, 0.0f});
            CHECK(same(fixture.translationOf(1), Vec3{0.5f, 1.0f, 0.0f}));
            CHECK(same(fixture.translationOf(2), Vec3{0.25f, 0.0f, 0.0f}));
            CHECK(same(fixture.worldPositionOf(2), before + Vec3{0.0f, 1.0f, 0.0f}));
            fixture.frame({release(target.x, target.y)});
        }
    }

    TEST_CASE("a drag held outside the image goes on, and its release there commits") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        const Vec2 start = fixture.pixelOf(GizmoHandle::X);
        const Vec3 point = fixture.grabbed(GizmoHandle::X, start);
        fixture.frame({press(start.x, start.y)});
        // Far along X, beyond the image's right edge.
        const Vec2 outside = fixture.windowPixelOf(point + Vec3{4.0f, 0.0f, 0.0f});
        REQUIRE(outside.x > 500.0f);
        fixture.frame({moved(outside.x, outside.y), release(outside.x, outside.y)});
        CHECK(same(fixture.translationOf(1), Vec3{4.0f, 0.0f, 0.0f}, 0.01f));
        CHECK(fixture.undoEntries() == entries + 1);
    }

    TEST_CASE("GizmoDrag refuses to begin during another interaction, with no selection or no grab") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const ith::ViewportGizmo gizmo = fixture.gizmo();
        const Vec2 pixel = fixture.pixelOf(GizmoHandle::X) - fixture.state().imagePosition;
        const ith::Ray ray = ith::pickRay(fixture.state().camera, fixture.state().imageSize, pixel);

        CHECK(ith::GizmoDrag::begin(fixture.session, GizmoHandle::None, gizmo.frame, ray, false).error().code ==
              "editor.gizmo.no_grab");
        {
            ith::TransactionScope other = fixture.session.document().transactions().begin("Other");
            CHECK(ith::GizmoDrag::begin(fixture.session, GizmoHandle::X, gizmo.frame, ray, false).error().code ==
                  "editor.command.interaction_open");
        }
        fixture.session.document().setPlaying(true);
        CHECK(ith::GizmoDrag::begin(fixture.session, GizmoHandle::X, gizmo.frame, ray, false).error().code ==
              "editor.command.playing");
        fixture.session.document().setPlaying(false);
        run(fixture.session, "ith.edit.select_none");
        CHECK(ith::GizmoDrag::begin(fixture.session, GizmoHandle::X, gizmo.frame, ray, false).error().code ==
              "editor.selection.empty");
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
    }

    TEST_CASE("GizmoDrag previews only a new delta, and a drag destroyed without commit cancels") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const ith::ViewportGizmo gizmo = fixture.gizmo();
        const ith::ViewportState& state = fixture.state();
        const Vec2 press = fixture.pixelOf(GizmoHandle::X) - state.imagePosition;
        const Vec3 point = fixture.grabbed(GizmoHandle::X, press + state.imagePosition);
        const std::size_t entries = fixture.undoEntries();
        {
            ith::Expected<ith::GizmoDrag> drag =
                ith::GizmoDrag::begin(fixture.session, GizmoHandle::X, gizmo.frame,
                                      ith::pickRay(state.camera, state.imageSize, press), false);
            REQUIRE(drag.hasValue());
            CHECK(drag->active());
            CHECK(drag->moved() == 1);
            const Vec2 target = fixture.windowPixelOf(point + Vec3{0.8f, 0.0f, 0.0f}) - state.imagePosition;
            const ith::Ray ray = ith::pickRay(state.camera, state.imageSize, target);
            REQUIRE(drag->preview(ray).hasValue());
            CHECK(same(drag->delta(), Vec3{0.8f, 0.0f, 0.0f}));
            const std::uint64_t values = fixture.session.document().changes().values();
            // The same delta again, and a snapped-equal one, change nothing.
            REQUIRE(drag->preview(ray).hasValue());
            const ith::Ray close =
                ith::pickRay(state.camera, state.imageSize, target + Vec2{0.5f, 0.0f}); // under half a step
            REQUIRE(drag->preview(close).hasValue());
            CHECK(fixture.session.document().changes().values() == values);
        }
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
        CHECK(same(fixture.translationOf(1), Vec3{0.0f}));
        CHECK(fixture.undoEntries() == entries);
    }

    TEST_CASE("an Alt press on a handle released without a move cancels: no copy, no entry") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        const Vec2 start = fixture.pixelOf(GizmoHandle::X);
        fixture.frame({press(start.x, start.y, KeyModifiers::Alt)});
        CHECK(fixture.session.document().world().entityCount() == 2); // the copy, while held
        fixture.frame({release(start.x, start.y)});
        CHECK(fixture.session.document().world().entityCount() == 1);
        CHECK(fixture.undoEntries() == entries);
        CHECK(fixture.session.document().selection().entities() == std::vector<ith::Uuid>{idOf(1)});

        // Pressed again and again, the copies don't stack.
        for (int again = 0; again < 3; ++again) {
            fixture.frame({press(start.x, start.y, KeyModifiers::Alt)});
            fixture.frame({release(start.x, start.y)});
        }
        CHECK(fixture.session.document().world().entityCount() == 1);
        CHECK(fixture.undoEntries() == entries);
    }

    TEST_CASE("an Alt drag of a primary without a LocalTransform moves nothing and records nothing") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        run(fixture.session, "ith.entity.remove_component",
            R"({"ids": [")" + idText(1) + R"("], "type": "ith::LocalTransform"})");
        const std::size_t entries = fixture.undoEntries();
        const Vec2 target = fixture.dragBy(GizmoHandle::X, Vec3{1.0f, 0.0f, 0.0f}, KeyModifiers::Alt);
        fixture.frame({release(target.x, target.y)});
        CHECK(fixture.session.document().world().entityCount() == 1);
        CHECK(fixture.undoEntries() == entries);
    }

    TEST_CASE("redo of an Alt drag brings the copy back where it was dragged, selected") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const Vec2 target = fixture.dragBy(GizmoHandle::X, Vec3{2.0f, 0.0f, 0.0f}, KeyModifiers::Alt);
        fixture.frame({release(target.x, target.y)});
        const ith::Uuid copy = fixture.session.document().selection().entities().front();
        run(fixture.session, "ith.edit.undo");
        CHECK(fixture.session.document().world().entityCount() == 1);
        run(fixture.session, "ith.edit.redo");
        CHECK(fixture.session.document().world().entityCount() == 2);
        CHECK(fixture.session.document().selection().entities() == std::vector<ith::Uuid>{copy});
        const ith::World& world = fixture.session.document().world();
        CHECK(same(world.get<const ith::LocalTransform>(world.findByStableId(copy))->value.translation,
                   Vec3{2.0f, 0.0f, 0.0f}));
        CHECK(same(fixture.translationOf(1), Vec3{0.0f}));
    }

    TEST_CASE("a drag moves every selected root by the same delta, in one entry") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        fixture.create(2, Vec3{-1.0f, 0.0f, 0.5f});
        fixture.create(3, Vec3{0.5f, 0.5f, 0.0f});
        fixture.select({1, 3, 2});
        const std::size_t entries = fixture.undoEntries();
        const Vec2 target = fixture.dragBy(GizmoHandle::Y, Vec3{0.0f, 1.0f, 0.0f});
        fixture.frame({release(target.x, target.y)});
        CHECK(same(fixture.translationOf(1), Vec3{0.0f, 1.0f, 0.0f}));
        CHECK(same(fixture.translationOf(2), Vec3{-1.0f, 1.0f, 0.5f}));
        CHECK(same(fixture.translationOf(3), Vec3{0.5f, 1.5f, 0.0f}));
        CHECK(fixture.undoEntries() == entries + 1);
    }

    TEST_CASE("losing focus cancels a held drag: nothing moves, nothing is recorded, Alt copies go") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        bool alt = false;
        SUBCASE("a plain drag") {}
        SUBCASE("an Alt drag") {
            alt = true;
        }
        static_cast<void>(
            fixture.dragBy(GizmoHandle::X, Vec3{1.0f, 0.0f, 0.0f}, alt ? KeyModifiers::Alt : KeyModifiers::None));
        CHECK(same(fixture.translationOf(1), alt ? Vec3{0.0f} : Vec3{1.0f, 0.0f, 0.0f}));
        // As the editor does: before routing a batch that holds the focus loss, whose synthetic
        // release must not commit.
        fixture.viewports.focusLost();
        CHECK(fixture.state().gizmoDrag == GizmoHandle::None);
        fixture.frame({Event{.type = EventType::WindowFocusLost}});
        CHECK_FALSE(fixture.viewports.holdsDrag());
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
        CHECK(same(fixture.translationOf(1), Vec3{0.0f}));
        CHECK(fixture.session.document().world().entityCount() == 1);
        CHECK(fixture.undoEntries() == entries);
        CHECK_FALSE(fixture.state().click.has_value());
    }

    TEST_CASE("a drag that begins drops the clicks waiting to be picked") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        fixture.state().click = ith::ViewportClick{.position = {10.0f, 10.0f}};
        fixture.session.viewports().at(1).click = ith::ViewportClick{.position = {5.0f, 5.0f}};
        const Vec2 start = fixture.pixelOf(GizmoHandle::X);
        fixture.frame({press(start.x, start.y)});
        CHECK_FALSE(fixture.state().click.has_value());
        CHECK_FALSE(fixture.session.viewports().at(1).click.has_value());
        fixture.frame({release(start.x, start.y)});
    }

    TEST_CASE("after Esc, a new transaction or an undo before the release isn't touched by the dead drag") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const Vec2 target = fixture.dragBy(GizmoHandle::X, Vec3{1.0f, 0.0f, 0.0f});
        fixture.frame({key(Key::Escape)});
        const std::size_t entries = fixture.undoEntries();

        SUBCASE("a Details-like transaction stays open across the release") {
            ith::TransactionScope other = fixture.session.document().transactions().begin("Other");
            fixture.frame({release(target.x, target.y)});
            CHECK(other.active());
            CHECK(fixture.session.document().transactions().isOpen());
            other.cancel();
            CHECK(fixture.undoEntries() == entries);
        }
        SUBCASE("a duplicate made meanwhile stays") {
            run(fixture.session, "ith.edit.duplicate");
            fixture.frame({release(target.x, target.y)});
            CHECK(fixture.session.document().world().entityCount() == 2);
            CHECK(fixture.undoEntries() == entries + 1);
            CHECK(fixture.session.document().history().entries().back().name == "Duplicate");
        }
        SUBCASE("an undo meanwhile stays undone") {
            run(fixture.session, "ith.edit.undo"); // the create
            fixture.frame({release(target.x, target.y)});
            CHECK(fixture.session.document().world().entityCount() == 0);
            CHECK(fixture.undoEntries() == entries - 1);
        }
        CHECK_FALSE(fixture.viewports.holdsDrag());
    }

    TEST_CASE("a non-finite root skips the whole preview frame, so the roots never move apart") {
        Fixture fixture;
        // A ray from a camera at (0, 3, 5) through `point`.
        const auto rayTo = [](const Vec3& point) {
            const Vec3 camera{0.0f, 3.0f, 5.0f};
            return ith::Ray{.origin = camera, .direction = glm::normalize(point - camera)};
        };
        fixture.create(1, Vec3{0.0f});
        SUBCASE("a root whose translation is NaN") {
            fixture.create(2, Vec3{0.0f, 0.0f, -1.0f});
            fixture.session.document().mutableWorld().get<ith::LocalTransform>(fixture.entity(2))->value.translation.y =
                std::numeric_limits<float>::quiet_NaN();
        }
        SUBCASE("a root whose move overflows: the largest float under a parent scaled 1e-35") {
            fixture.create(3, Vec3{0.0f}, std::nullopt, ith::Transform{}.rotation, Vec3{1e-35f});
            fixture.create(2, Vec3{std::numeric_limits<float>::max(), 0.0f, 0.0f}, 3);
        }
        fixture.select({1, 2});
        ith::Expected<ith::GizmoDrag> drag = ith::GizmoDrag::begin(fixture.session, GizmoHandle::X, ith::GizmoFrame{},
                                                                   rayTo(Vec3{0.5f, 0.0f, 0.0f}), false);
        REQUIRE(drag.hasValue());
        CHECK(drag->moved() == 2);
        REQUIRE(drag->preview(rayTo(Vec3{1.5f, 0.0f, 0.0f})).hasValue());
        CHECK(same(fixture.translationOf(1), Vec3{0.0f}));
        CHECK(drag->delta() == Vec3{0.0f});
        drag->commit(); // nothing moved: cancelled
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
    }

    TEST_CASE("a root under a tiny but uniform scale moves; one under a zero scale is skipped") {
        Fixture fixture;
        const auto rayTo = [](const Vec3& point) {
            const Vec3 camera{0.0f, 3.0f, 5.0f};
            return ith::Ray{.origin = camera, .direction = glm::normalize(point - camera)};
        };
        fixture.create(1, Vec3{0.0f}, std::nullopt, ith::Transform{}.rotation, Vec3{1e-20f});
        fixture.create(2, Vec3{0.0f}, 1);
        fixture.create(3, Vec3{0.0f}, std::nullopt, ith::Transform{}.rotation, Vec3{1.0f, 0.0f, 1.0f});
        fixture.create(4, Vec3{0.0f}, 3);
        fixture.select({4, 2});
        ith::Expected<ith::GizmoDrag> drag = ith::GizmoDrag::begin(fixture.session, GizmoHandle::X, ith::GizmoFrame{},
                                                                   rayTo(Vec3{0.5f, 0.0f, 0.0f}), false);
        REQUIRE(drag.hasValue());
        CHECK(drag->moved() == 1); // the zero-scale parent's child is skipped
        REQUIRE(drag->preview(rayTo(Vec3{1.5f, 0.0f, 0.0f})).hasValue());
        CHECK(same(fixture.worldPositionOf(2), Vec3{1.0f, 0.0f, 0.0f}));
        CHECK(fixture.translationOf(2).x == doctest::Approx(1e20f).epsilon(0.001));
        CHECK(same(fixture.translationOf(4), Vec3{0.0f}));
        drag->commit();
    }
}

namespace {

// Whether two unit quaternions are the same rotation (q and -q are).
bool sameRotation(const ith::Quat& a, const ith::Quat& b, float epsilon = 1e-4f) {
    return std::abs(std::abs(glm::dot(a, b)) - 1.0f) < epsilon;
}

ith::Quat about(float degrees, const Vec3& axis) {
    return glm::angleAxis(glm::radians(degrees), glm::normalize(axis));
}

} // namespace

// The rotate gizmo of a viewport (ADR-0055 rules 1 to 9), through the same input stack: the rings
// show where the translate gizmo would; a press on a ring turns the selection about the primary's
// pivot, previewed once per frame, one "Rotate" entry on the release, undo restoring the quaternion
// exactly; world and local axes; roots orbiting the pivot under rotated, non-uniformly scaled and
// singular parents; snapping; Esc, focus loss, the Alt duplicate and releases that change nothing;
// the drag keeping its tool; and the drawing data of a held drag.
TEST_SUITE("editor_core.viewport_rotate") {
    TEST_CASE("the rotate tool shows rings at the primary; none while playing, in game view or another interaction") {
        Fixture fixture;
        fixture.create(1, Vec3{0.5f, 0.0f, -0.5f});
        fixture.session.viewports().setTool(ViewportTool::Rotate);
        const ith::ViewportGizmo gizmo = fixture.gizmo();
        CHECK(gizmo.tool == ViewportTool::Rotate);
        CHECK(same(gizmo.frame.origin, Vec3{0.5f, 0.0f, -0.5f}));
        const std::optional<ith::GizmoRingLayout> expected = ith::layoutGizmoRings(
            fixture.state().camera, fixture.state().imageSize, gizmo.frame, ith::kGizmoArrowLength);
        REQUIRE(expected.has_value());
        CHECK(gizmo.rings.points == expected->points);
        CHECK(gizmo.rings.parts == expected->parts);
        CHECK_FALSE(gizmo.rotation.has_value());
        // At display scale 2 the rings are 200 pixels in radius.
        const std::optional<ith::ViewportGizmo> two = ith::viewportGizmo(fixture.session, fixture.state(), 2.0f);
        REQUIRE(two.has_value());
        CHECK(two->rings.radiusPixels == doctest::Approx(200.0f));

        SUBCASE("not while playing") {
            fixture.session.document().setPlaying(true);
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
            fixture.session.document().setPlaying(false);
        }
        SUBCASE("not in game view") {
            run(fixture.session, "ith.viewport.game_view");
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
        }
        SUBCASE("not while a level opens") {
            fixture.session.document().setOpening(true);
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
            fixture.session.document().setOpening(false);
            CHECK(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
        }
        SUBCASE("not during another interaction, where a ring's place clicks") {
            const Vec2 ring = fixture.ringPixel(GizmoHandle::Y);
            ith::TransactionScope other = fixture.session.document().transactions().begin("Set Property");
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
            fixture.frame({press(ring.x, ring.y)});
            CHECK(fixture.viewports.gesture() == ViewportGesture::Click);
            fixture.frame({release(ring.x, ring.y)});
            other.cancel();
        }
    }

    TEST_CASE("a ring drag turns the selection: previewed each frame, one Rotate entry, undo exact") {
        Fixture fixture;
        const ith::Quat start = about(25.0f, Vec3{1.0f, 1.0f, 0.0f});
        fixture.create(1, Vec3{0.0f, 0.5f, 0.0f}, std::nullopt, start);
        const ith::Quat pressed = fixture.rotationOf(1);
        const std::size_t entries = fixture.undoEntries();
        fixture.session.viewports().setTool(ViewportTool::Rotate);
        const Vec2 ring = fixture.ringPixel(GizmoHandle::Y);
        const ith::GizmoRingGrab grab = fixture.ringGrab(GizmoHandle::Y, ring);
        fixture.events({press(ring.x, ring.y)});
        CHECK(fixture.state().gizmoDrag == GizmoHandle::Y);
        REQUIRE(fixture.state().gizmoRing.has_value());
        CHECK(fixture.state().gizmoRing->handle == GizmoHandle::Y);
        CHECK(same(fixture.state().gizmoPointer, ring - fixture.state().imagePosition)); // the press at first
        CHECK(fixture.session.document().transactions().isOpen());

        // Previewed by update(), once per frame: 30 degrees about world +Y.
        const Vec2 target = ring + grab.tangent * (glm::radians(30.0f) * grab.radiusPixels);
        fixture.events({moved(target.x, target.y)});
        CHECK(fixture.rotationOf(1) == pressed);
        static_cast<void>(fixture.viewports.update(1.0f / 60.0f));
        CHECK(sameRotation(fixture.rotationOf(1), about(30.0f, ith::kWorldUp) * start));
        CHECK(same(fixture.translationOf(1), Vec3{0.0f, 0.5f, 0.0f})); // it turns about its own pivot
        CHECK(fixture.state().gizmoAngle == doctest::Approx(glm::radians(30.0f)));
        // The pointer of the preview, for the panel to draw the angle next to.
        CHECK(same(fixture.state().gizmoPointer, target - fixture.state().imagePosition));
        const std::optional<ith::ViewportGizmo> held = ith::viewportGizmo(fixture.session, fixture.state(), 1.0f);
        REQUIRE(held.has_value());
        REQUIRE(held->rotation.has_value());
        CHECK(same(held->rotation->pointer, target - fixture.state().imagePosition));

        fixture.events({release(target.x, target.y)});
        CHECK_FALSE(fixture.viewports.holdsDrag());
        CHECK(fixture.state().gizmoDrag == GizmoHandle::None);
        CHECK_FALSE(fixture.state().gizmoRing.has_value());
        CHECK(same(fixture.state().gizmoPointer, Vec2{0.0f}));
        CHECK_FALSE(fixture.state().click.has_value());
        REQUIRE(fixture.undoEntries() == entries + 1);
        CHECK(fixture.session.document().history().entries().back().name == "Rotate");

        run(fixture.session, "ith.edit.undo");
        CHECK(fixture.rotationOf(1) == pressed); // the quaternion exactly
        run(fixture.session, "ith.edit.redo");
        CHECK(sameRotation(fixture.rotationOf(1), about(30.0f, ith::kWorldUp) * start));
    }

    TEST_CASE("a negative drag turns the other way, and a drag goes on past half a turn") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        run(fixture.session, "ith.viewport.set_snap", R"({"tool": "rotate", "enabled": false})");
        Vec2 target = fixture.turnBy(GizmoHandle::Y, -40.0f);
        CHECK(sameRotation(fixture.rotationOf(1), about(-40.0f, ith::kWorldUp)));
        fixture.frame({release(target.x, target.y)});

        // 250 degrees: past half a turn, not wrapped to -110 (the same rotation, a different angle).
        run(fixture.session, "ith.edit.undo");
        target = fixture.turnBy(GizmoHandle::Y, 250.0f);
        CHECK(fixture.state().gizmoAngle == doctest::Approx(glm::radians(250.0f)));
        CHECK(sameRotation(fixture.rotationOf(1), about(250.0f, ith::kWorldUp)));
        fixture.frame({release(target.x, target.y)});
    }

    TEST_CASE("in local space the rings follow the primary's rotation") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f}, std::nullopt, kQuarterTurn);
        run(fixture.session, "ith.viewport.toggle_gizmo_space");
        fixture.session.viewports().setTool(ViewportTool::Rotate);
        CHECK(same(fixture.gizmo().frame.axes[0], Vec3{0.0f, 0.0f, -1.0f}));
        // The local X ring turns about world -Z: the same as turning about local X.
        const Vec2 target = fixture.turnBy(GizmoHandle::X, 20.0f);
        CHECK(sameRotation(fixture.rotationOf(1), about(20.0f, Vec3{0.0f, 0.0f, -1.0f}) * kQuarterTurn));
        CHECK(sameRotation(fixture.rotationOf(1), kQuarterTurn * about(20.0f, ith::kWorldRight)));
        fixture.frame({release(target.x, target.y)});
    }

    TEST_CASE("every selected root orbits the primary's pivot and turns with it") {
        Fixture fixture;
        fixture.create(1, Vec3{1.0f, 0.0f, 0.0f});
        fixture.create(2, Vec3{0.0f, 0.0f, 0.0f});
        fixture.select({1, 2}); // the primary, the pivot, is 2
        const std::size_t entries = fixture.undoEntries();
        const Vec2 target = fixture.turnBy(GizmoHandle::Y, 90.0f);
        fixture.frame({release(target.x, target.y)});
        // A quarter turn about +Y takes +X to -Z.
        CHECK(same(fixture.translationOf(1), Vec3{0.0f, 0.0f, -1.0f}));
        CHECK(same(fixture.translationOf(2), Vec3{0.0f}));
        CHECK(sameRotation(fixture.rotationOf(1), kQuarterTurn));
        CHECK(sameRotation(fixture.rotationOf(2), kQuarterTurn));
        CHECK(fixture.undoEntries() == entries + 1);
    }

    TEST_CASE("under rotated, mirrored and tiny uniform parents the world result is exact") {
        Fixture fixture;
        ith::Quat parentRotation = kQuarterTurn;
        Vec3 parentScale{2.0f};
        SUBCASE("rotated, scaled 2") {}
        SUBCASE("mirrored in z") {
            parentRotation = ith::Transform{}.rotation;
            parentScale = Vec3{1.0f, 1.0f, -1.0f};
        }
        SUBCASE("mirrored in every axis") {
            parentRotation = about(40.0f, Vec3{1.0f, 0.0f, 1.0f});
            parentScale = Vec3{-1.0f};
        }
        SUBCASE("rotated, scaled 1e-11") {
            parentScale = Vec3{1e-11f};
        }
        fixture.create(1, Vec3{0.5f, 0.0f, 0.0f}, std::nullopt, parentRotation, parentScale);
        fixture.create(2, Vec3{0.25f, 0.0f, 0.0f}, 1, about(35.0f, Vec3{0.0f, 0.0f, 1.0f}));
        fixture.create(3, Vec3{0.0f, 0.0f, 0.5f}); // the primary: the pivot
        fixture.select({2, 3});
        const ith::Mat4 before = fixture.session.document().world().worldMatrixOf(fixture.entity(2));
        const Vec3 pivot{0.0f, 0.0f, 0.5f};
        const Vec2 target = fixture.turnBy(GizmoHandle::Z, 30.0f);
        const ith::Quat turn = about(30.0f, Vec3{0.0f, 0.0f, 1.0f});
        const ith::Mat4 after = fixture.session.document().world().worldMatrixOf(fixture.entity(2));
        // The whole world matrix: the turn about the pivot applied to it. Its 3x3 columns compared
        // relative to their length, so the tiny scale is checked as closely as the others.
        const ith::Mat4 expected = glm::translate(ith::Mat4(1.0f), pivot) * glm::mat4_cast(turn) *
                                   glm::translate(ith::Mat4(1.0f), -pivot) * before;
        for (int column = 0; column < 3; ++column) {
            const float length = glm::length(Vec3(before[column]));
            CHECK(same(Vec3(after[column]) / length, Vec3(expected[column]) / length));
        }
        CHECK(same(Vec3(after[3]), Vec3(expected[3])));
        CHECK(same(Vec3(after[3]), pivot + turn * (Vec3(before[3]) - pivot)));
        CHECK(std::abs(glm::length(fixture.rotationOf(2)) - 1.0f) < kEpsilon);
        fixture.frame({release(target.x, target.y)});
    }

    TEST_CASE("under a non-uniformly scaled parent the position is exact and the rotation approximate") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f}, std::nullopt, ith::Transform{}.rotation, Vec3{1.0f, 2.0f, 1.0f});
        const ith::Quat start = about(20.0f, ith::kWorldRight);
        fixture.create(2, Vec3{1.0f, 0.0f, 0.0f}, 1, start);
        fixture.create(3, Vec3{0.0f}); // the primary, at the parent's origin
        fixture.select({2, 3});
        const Vec2 target = fixture.turnBy(GizmoHandle::Y, 90.0f);
        CHECK(same(fixture.worldPositionOf(2), Vec3{0.0f, 0.0f, -1.0f}));
        // The parent has no rotation: the local rotation is the turn applied to it, normalized.
        CHECK(sameRotation(fixture.rotationOf(2), kQuarterTurn * start));
        CHECK(std::abs(glm::length(fixture.rotationOf(2)) - 1.0f) < kEpsilon);
        fixture.frame({release(target.x, target.y)});
    }

    TEST_CASE("a root under a parent with a zero scale is skipped") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f}, std::nullopt, ith::Transform{}.rotation, Vec3{1.0f, 0.0f, 1.0f});
        fixture.create(2, Vec3{1.0f, 0.0f, 0.0f}, 1);
        fixture.create(3, Vec3{0.0f});
        fixture.select({2, 3});
        fixture.session.viewports().setTool(ViewportTool::Rotate);
        const Vec2 ring = fixture.ringPixel(GizmoHandle::Y);
        ith::Expected<ith::GizmoDrag> drag =
            ith::GizmoDrag::beginRotate(fixture.session, fixture.ringGrab(GizmoHandle::Y, ring), false);
        REQUIRE(drag.hasValue());
        CHECK(drag->tool() == ViewportTool::Rotate);
        CHECK(drag->handle() == GizmoHandle::Y);
        CHECK(drag->moved() == 1);
        drag->cancel();
    }

    TEST_CASE("snapping rounds the angle to the rotate step; translate's setting doesn't count") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        Vec2 target = fixture.turnBy(GizmoHandle::Y, 23.0f);
        CHECK(sameRotation(fixture.rotationOf(1), about(20.0f, ith::kWorldUp))); // the 10 degree default
        fixture.frame({release(target.x, target.y)});
        run(fixture.session, "ith.edit.undo");

        run(fixture.session, "ith.viewport.set_snap", R"({"tool": "rotate", "step": 45})");
        run(fixture.session, "ith.viewport.set_snap", R"({"enabled": false})"); // translate's
        target = fixture.turnBy(GizmoHandle::Y, 30.0f);
        CHECK(sameRotation(fixture.rotationOf(1), about(45.0f, ith::kWorldUp)));
        fixture.frame({release(target.x, target.y)});
        run(fixture.session, "ith.edit.undo");

        run(fixture.session, "ith.viewport.set_snap", R"({"tool": "rotate", "enabled": false})");
        target = fixture.turnBy(GizmoHandle::Y, 23.0f);
        CHECK(sameRotation(fixture.rotationOf(1), about(23.0f, ith::kWorldUp)));
        fixture.frame({release(target.x, target.y)});
    }

    TEST_CASE("Esc cancels a rotate drag: the rotation is restored and nothing turns until the release") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const ith::Quat pressed = fixture.rotationOf(1);
        const std::size_t entries = fixture.undoEntries();
        const Vec2 target = fixture.turnBy(GizmoHandle::Y, 30.0f);
        CHECK_FALSE(sameRotation(fixture.rotationOf(1), pressed));
        fixture.frame({key(Key::Escape)});
        CHECK(fixture.rotationOf(1) == pressed);
        CHECK(fixture.state().gizmoDrag == GizmoHandle::None);
        CHECK_FALSE(fixture.state().gizmoRing.has_value());
        CHECK_FALSE(fixture.gizmo().rotation.has_value());
        CHECK(fixture.viewports.holdsDrag());
        fixture.frame({moved(target.x + 40.0f, target.y)});
        CHECK(fixture.rotationOf(1) == pressed);
        fixture.frame({release(target.x + 40.0f, target.y)});
        CHECK(fixture.undoEntries() == entries);
    }

    TEST_CASE("losing focus cancels a rotate drag") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        static_cast<void>(fixture.turnBy(GizmoHandle::Y, 30.0f));
        fixture.viewports.focusLost();
        CHECK(fixture.state().gizmoDrag == GizmoHandle::None);
        CHECK_FALSE(fixture.state().gizmoRing.has_value());
        fixture.frame({Event{.type = EventType::WindowFocusLost}});
        CHECK_FALSE(fixture.viewports.holdsDrag());
        CHECK(fixture.rotationOf(1) == ith::Transform{}.rotation);
        CHECK(fixture.undoEntries() == entries);
    }

    TEST_CASE("Alt at the press duplicates the selection and turns the copies, in one Rotate entry") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        const Vec2 target = fixture.turnBy(GizmoHandle::Y, 90.0f, KeyModifiers::Alt);
        fixture.frame({release(target.x, target.y)});
        const std::vector<ith::Uuid> copies = fixture.session.document().selection().entities();
        REQUIRE(copies.size() == 1);
        CHECK(copies[0] != idOf(1));
        const ith::World& world = fixture.session.document().world();
        CHECK(world.entityCount() == 2);
        CHECK(sameRotation(world.get<const ith::LocalTransform>(world.findByStableId(copies[0]))->value.rotation,
                           kQuarterTurn));
        CHECK(fixture.rotationOf(1) == ith::Transform{}.rotation);
        REQUIRE(fixture.undoEntries() == entries + 1);
        CHECK(fixture.session.document().history().entries().back().name == "Rotate");
        run(fixture.session, "ith.edit.undo");
        CHECK(fixture.session.document().world().entityCount() == 1);
    }

    TEST_CASE("a press and release on a ring, or a drag back to the start, records nothing") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        fixture.session.viewports().setTool(ViewportTool::Rotate);
        const Vec2 ring = fixture.ringPixel(GizmoHandle::Y);

        SUBCASE("without a move, with Alt: no copy") {
            fixture.frame({press(ring.x, ring.y, KeyModifiers::Alt)});
            CHECK(fixture.session.document().world().entityCount() == 2);
            fixture.frame({release(ring.x, ring.y)});
            CHECK(fixture.session.document().world().entityCount() == 1);
        }
        SUBCASE("there and back") {
            static_cast<void>(fixture.turnBy(GizmoHandle::Y, 30.0f));
            fixture.frame({moved(ring.x, ring.y), release(ring.x, ring.y)});
        }
        SUBCASE("once around, in snapped steps, and twice back") {
            run(fixture.session, "ith.viewport.set_snap", R"({"tool": "rotate", "step": 90})");
            Vec2 target = fixture.turnBy(GizmoHandle::Y, 360.0f);
            CHECK(fixture.state().gizmoAngle == doctest::Approx(ith::kTwoPi));
            fixture.frame({release(target.x, target.y)});
            target = fixture.turnBy(GizmoHandle::Y, -720.0f);
            fixture.frame({release(target.x, target.y)});
        }
        CHECK(fixture.undoEntries() == entries);
        CHECK(fixture.rotationOf(1) == ith::Transform{}.rotation);
        CHECK_FALSE(fixture.state().click.has_value());
    }

    TEST_CASE("the pivot picks in the rotate tool") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        fixture.session.viewports().setTool(ViewportTool::Rotate);
        const Vec2 centre = fixture.state().imagePosition + fixture.gizmo().rings.center;
        fixture.frame({press(centre.x, centre.y)});
        CHECK(fixture.viewports.gesture() == ViewportGesture::Click);
        fixture.frame({release(centre.x, centre.y)});
        CHECK(fixture.state().click.has_value());
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
    }

    TEST_CASE("a rotate drag keeps its tool and its frame when they change during it") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f}, std::nullopt, kQuarterTurn);
        const Vec2 target = fixture.turnBy(GizmoHandle::Y, 30.0f);
        fixture.session.viewports().setTool(ViewportTool::Translate);
        fixture.session.viewports().setGizmoSpace(ith::GizmoSpace::Local); // the store: commands wait for the drag
        // What the panel draws keeps them too: the rotate gizmo at the press's world axes.
        const ith::ViewportGizmo drawn = fixture.gizmo();
        CHECK(drawn.tool == ViewportTool::Rotate);
        CHECK(same(drawn.frame.axes[0], ith::kWorldRight));
        CHECK(same(drawn.frame.axes[2], Vec3{0.0f, 0.0f, 1.0f}));
        REQUIRE(drawn.rotation.has_value());
        CHECK(drawn.rotation->ring == GizmoHandle::Y);
        fixture.frame({moved(target.x + 0.25f, target.y), release(target.x + 0.25f, target.y)});
        CHECK(sameRotation(fixture.rotationOf(1), about(30.0f, ith::kWorldUp) * kQuarterTurn));
        // Released, the store's tool and space count again.
        CHECK(fixture.gizmo().tool == ViewportTool::Translate);
        CHECK(fixture.session.document().history().entries().back().name == "Rotate");
    }

    TEST_CASE("a held rotate drag gives the dragged ring, the swept arc and the angle to draw") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const Vec2 target = fixture.turnBy(GizmoHandle::Z, 34.0f);
        const ith::ViewportGizmo gizmo = fixture.gizmo();
        REQUIRE(gizmo.rotation.has_value());
        CHECK(gizmo.rotation->ring == GizmoHandle::Z);
        CHECK(gizmo.rotation->degrees == doctest::Approx(30.0f)); // snapped
        const ith::GizmoRingSweep& sweep = gizmo.rotation->sweep;
        CHECK(same(Vec3(sweep.center, 0.0f), Vec3(gizmo.rings.center, 0.0f)));
        REQUIRE(sweep.count >= 2);
        // It starts at the grabbed point and ends 30 degrees on along the ring.
        REQUIRE(fixture.state().gizmoRing.has_value());
        const ith::GizmoRingGrab grab = fixture.state().gizmoRing.value_or(ith::GizmoRingGrab{});
        const std::optional<Vec2> grabbed =
            ith::projectToImage(fixture.state().camera, fixture.state().imageSize, grab.point);
        REQUIRE(grabbed.has_value());
        CHECK(same(Vec3(sweep.points[0], 0.0f), Vec3(*grabbed, 0.0f), 0.01f));
        const std::optional<Vec2> end = ith::projectToImage(fixture.state().camera, fixture.state().imageSize,
                                                            about(30.0f, Vec3{0.0f, 0.0f, 1.0f}) * grab.point);
        REQUIRE(end.has_value());
        CHECK(same(Vec3(sweep.points[sweep.count - 1], 0.0f), Vec3(*end, 0.0f), 0.01f));
        fixture.frame({release(target.x, target.y)});
        CHECK_FALSE(fixture.gizmo().rotation.has_value());
    }

    TEST_CASE("beginRotate refuses a grab that names no ring, and refuses as begin does") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        fixture.session.viewports().setTool(ViewportTool::Rotate);
        const ith::GizmoRingGrab grab = fixture.ringGrab(GizmoHandle::Y, fixture.ringPixel(GizmoHandle::Y));
        CHECK(ith::GizmoDrag::beginRotate(fixture.session, ith::GizmoRingGrab{}, false).error().code ==
              "editor.gizmo.no_grab");
        {
            ith::TransactionScope other = fixture.session.document().transactions().begin("Other");
            CHECK(ith::GizmoDrag::beginRotate(fixture.session, grab, false).error().code ==
                  "editor.command.interaction_open");
        }
        fixture.session.document().setPlaying(true);
        CHECK(ith::GizmoDrag::beginRotate(fixture.session, grab, false).error().code == "editor.command.playing");
        fixture.session.document().setPlaying(false);
        run(fixture.session, "ith.edit.select_none");
        CHECK(ith::GizmoDrag::beginRotate(fixture.session, grab, false).error().code == "editor.selection.empty");
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
    }
}

// The scale gizmo of a viewport (ADR-0055 rules 1, 2 and 10 to 16), through the same input stack: it
// shows where the other gizmos do, always along the primary's own axes; a press on an axis, a plane
// or the centre (the pivot) scales the selection, previewed once per frame, one "Scale" entry on the
// release, undo exact; only each root's local scale changes, component-wise, under any parent, and
// children follow; the factor never reaches zero and a mirrored scale stays mirrored; snapping; Esc,
// focus loss, the Alt duplicate and releases that change nothing; the drag keeping its tool and
// frame; beginScale's refusals and a non-finite root skipping the frame.
TEST_SUITE("editor_core.viewport_scale") {
    TEST_CASE("the scale tool shows its handles at the primary, always along its own axes; hidden as the others") {
        Fixture fixture;
        fixture.create(1, Vec3{0.5f, 0.0f, -0.5f}, std::nullopt, kQuarterTurn);
        fixture.session.viewports().setTool(ViewportTool::Scale);
        REQUIRE(fixture.session.viewports().gizmoSpace() == ith::GizmoSpace::World);
        const ith::ViewportGizmo gizmo = fixture.gizmo();
        CHECK(gizmo.tool == ViewportTool::Scale);
        CHECK(same(gizmo.frame.origin, Vec3{0.5f, 0.0f, -0.5f}));
        // The primary's axes, though the space is World: local X is world -Z.
        CHECK(same(gizmo.frame.axes[0], Vec3{0.0f, 0.0f, -1.0f}));
        CHECK(same(gizmo.frame.axes[2], ith::kWorldRight));
        const std::optional<ith::GizmoScaleLayout> expected = ith::layoutGizmoScale(
            fixture.state().camera, fixture.state().imageSize, gizmo.frame, ith::kGizmoArrowLength);
        REQUIRE(expected.has_value());
        CHECK(gizmo.scale.handles.axisEnds == expected->handles.axisEnds);
        CHECK(gizmo.scale.handles.planes == expected->handles.planes);
        CHECK(gizmo.scale.centerHalfPixels == doctest::Approx(ith::kGizmoCenterHalfSize));
        CHECK_FALSE(gizmo.scaling.has_value());
        CHECK_FALSE(gizmo.rotation.has_value());
        // At display scale 2 the axes are 200 pixels long and the squares twice as large.
        const std::optional<ith::ViewportGizmo> two = ith::viewportGizmo(fixture.session, fixture.state(), 2.0f);
        REQUIRE(two.has_value());
        CHECK(two->scale.arrowPixels == doctest::Approx(200.0f));
        CHECK(two->scale.cubeHalfPixels == doctest::Approx(2.0f * ith::kGizmoCubeHalfSize));
        // The local space changes nothing.
        run(fixture.session, "ith.viewport.toggle_gizmo_space");
        CHECK(fixture.gizmo().frame.axes == gizmo.frame.axes);

        SUBCASE("not while playing") {
            fixture.session.document().setPlaying(true);
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
            fixture.session.document().setPlaying(false);
        }
        SUBCASE("not in game view") {
            run(fixture.session, "ith.viewport.game_view");
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
        }
        SUBCASE("not while a level opens") {
            fixture.session.document().setOpening(true);
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
            fixture.session.document().setOpening(false);
        }
        SUBCASE("not on an image without area, or with an empty selection") {
            fixture.state().imageSize = Vec2{0.0f};
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
            fixture.state().imageSize = Vec2{400.0f, 300.0f};
            run(fixture.session, "ith.edit.select_none");
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
        }
        SUBCASE("not during another interaction, where the pivot clicks") {
            const Vec2 pivot = fixture.scalePixel(GizmoHandle::Center);
            ith::TransactionScope other = fixture.session.document().transactions().begin("Set Property");
            CHECK_FALSE(ith::viewportGizmo(fixture.session, fixture.state(), 1.0f).has_value());
            fixture.frame({press(pivot.x, pivot.y)});
            CHECK(fixture.viewports.gesture() == ViewportGesture::Click);
            fixture.frame({release(pivot.x, pivot.y)});
            CHECK(fixture.state().click.has_value());
            other.cancel();
        }
    }

    TEST_CASE("a primary with a zero or tiny scale of its own keeps its own axes, mirrored ones included") {
        Fixture fixture;
        Vec3 scale{0.0f, 1.0f, 1.0f};
        Vec3 axisX{0.0f, 0.0f, -1.0f}; // local X after the quarter turn
        Vec3 axisZ = ith::kWorldRight;
        SUBCASE("zero on X") {}
        SUBCASE("zero in every axis") {
            scale = Vec3{0.0f};
        }
        SUBCASE("tiny") {
            scale = Vec3{1e-20f};
        }
        SUBCASE("mirrored in X, zero in Y") {
            scale = Vec3{-1.0f, 0.0f, 1.0f};
            axisX = -axisX;
        }
        fixture.create(1, Vec3{0.0f}, std::nullopt, kQuarterTurn, scale);
        fixture.session.viewports().setTool(ViewportTool::Scale);
        const ith::GizmoFrame frame = fixture.gizmo().frame;
        CHECK(same(frame.axes[0], axisX));
        CHECK(same(frame.axes[1], ith::kWorldUp));
        CHECK(same(frame.axes[2], axisZ));
        // Under a rotated parent the parent's turn adds to it.
        fixture.create(2, Vec3{0.0f}, std::nullopt, kQuarterTurn);
        fixture.create(3, Vec3{0.0f}, 2, kQuarterTurn, Vec3{0.0f});
        CHECK(same(fixture.gizmo().frame.axes[0], Vec3{-1.0f, 0.0f, 0.0f}));
        // And the drag works there: Z of entity 1 is still draggable.
        fixture.select({1});
        const Vec2 target = fixture.scaleBy(GizmoHandle::Z, 2.0f);
        CHECK(same(fixture.scaleOf(1), Vec3{scale.x, scale.y, scale.z * 2.0f}));
        fixture.frame({release(target.x, target.y)});
    }

    TEST_CASE("an axis drag scales along it: previewed each frame, one Scale entry, undo exact") {
        Fixture fixture;
        const ith::Quat start = about(25.0f, Vec3{1.0f, 1.0f, 0.0f});
        fixture.create(1, Vec3{0.0f, 0.5f, 0.0f}, std::nullopt, start, Vec3{1.0f, 2.0f, 3.0f});
        const Vec3 pressedScale = fixture.scaleOf(1);
        const Vec3 pressedTranslation = fixture.translationOf(1);
        const ith::Quat pressedRotation = fixture.rotationOf(1);
        const std::size_t entries = fixture.undoEntries();
        fixture.session.viewports().setTool(ViewportTool::Scale);
        const Vec2 cube = fixture.scalePixel(GizmoHandle::X);
        const ith::GizmoScaleGrab grab = fixture.scaleGrab(GizmoHandle::X, cube);
        fixture.events({press(cube.x, cube.y)});
        CHECK(fixture.state().gizmoDrag == GizmoHandle::X);
        REQUIRE(fixture.state().gizmoScale.has_value());
        CHECK(fixture.state().gizmoScale->handle == GizmoHandle::X);
        CHECK_FALSE(fixture.state().gizmoRing.has_value());
        CHECK(fixture.state().gizmoFactor == 1.0f);
        CHECK(same(fixture.state().gizmoPointer, cube - fixture.state().imagePosition)); // the press at first
        CHECK(fixture.session.document().transactions().isOpen());

        // Previewed by update(), once per frame: one arrow length along the axis doubles it.
        const Vec2 target = cube + grab.direction * grab.arrowPixels;
        fixture.events({moved(target.x, target.y)});
        CHECK(fixture.scaleOf(1) == pressedScale);
        static_cast<void>(fixture.viewports.update(1.0f / 60.0f));
        CHECK(same(fixture.scaleOf(1), Vec3{2.0f, 2.0f, 3.0f}));
        // Only the scale: it scales about its own origin, and its rotation stays exactly.
        CHECK(fixture.translationOf(1) == pressedTranslation);
        CHECK(fixture.rotationOf(1) == pressedRotation);
        CHECK(fixture.state().gizmoFactor == doctest::Approx(2.0f));
        CHECK(same(fixture.state().gizmoPointer, target - fixture.state().imagePosition));
        const ith::ViewportGizmo held = fixture.gizmo();
        CHECK(held.tool == ViewportTool::Scale);
        REQUIRE(held.scaling.has_value());
        CHECK(held.scaling->handle == GizmoHandle::X);
        CHECK(held.scaling->factor == doctest::Approx(2.0f));
        CHECK(same(held.scaling->pointer, target - fixture.state().imagePosition));

        fixture.events({release(target.x, target.y)});
        CHECK_FALSE(fixture.viewports.holdsDrag());
        CHECK(fixture.state().gizmoDrag == GizmoHandle::None);
        CHECK_FALSE(fixture.state().gizmoScale.has_value());
        CHECK(fixture.state().gizmoFactor == 1.0f);
        CHECK(same(fixture.state().gizmoPointer, Vec2{0.0f}));
        CHECK_FALSE(fixture.gizmo().scaling.has_value());
        CHECK_FALSE(fixture.state().click.has_value());
        REQUIRE(fixture.undoEntries() == entries + 1);
        CHECK(fixture.session.document().history().entries().back().name == "Scale");

        run(fixture.session, "ith.edit.undo");
        CHECK(fixture.scaleOf(1) == pressedScale);
        run(fixture.session, "ith.edit.redo");
        CHECK(same(fixture.scaleOf(1), Vec3{2.0f, 2.0f, 3.0f}));
    }

    TEST_CASE("a plane drag scales its two axes, the centre all three; the pivot is the centre handle") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f}, std::nullopt, ith::Transform{}.rotation, Vec3{1.0f, 2.0f, 3.0f});
        const std::size_t entries = fixture.undoEntries();
        Vec2 target{0.0f};
        Vec3 expected{0.0f};
        SUBCASE("the XZ plane") {
            target = fixture.scaleBy(GizmoHandle::XZ, 1.5f);
            expected = Vec3{1.5f, 2.0f, 4.5f};
        }
        SUBCASE("the YZ plane") {
            target = fixture.scaleBy(GizmoHandle::YZ, 2.0f);
            expected = Vec3{1.0f, 4.0f, 6.0f};
        }
        SUBCASE("the centre, at the pivot: no click") {
            target = fixture.scaleBy(GizmoHandle::Center, 0.5f);
            expected = Vec3{0.5f, 1.0f, 1.5f};
        }
        CHECK(same(fixture.scaleOf(1), expected));
        fixture.frame({release(target.x, target.y)});
        CHECK_FALSE(fixture.state().click.has_value());
        REQUIRE(fixture.undoEntries() == entries + 1);
        CHECK(fixture.session.document().history().entries().back().name == "Scale");
        CHECK(same(fixture.translationOf(1), Vec3{0.0f}));
    }

    TEST_CASE("every selected root scales about its own origin; children follow, translations unchanged") {
        Fixture fixture;
        fixture.create(1, Vec3{1.0f, 0.0f, 0.0f});
        fixture.create(3, Vec3{0.0f, 1.0f, 0.0f}, 1);
        fixture.create(2, Vec3{0.0f, 0.0f, 2.0f});
        fixture.select({3, 1, 2}); // 3 is a child of 1: it is no root; the primary, the pivot, is 2
        const std::size_t entries = fixture.undoEntries();
        const Vec2 target = fixture.scaleBy(GizmoHandle::Center, 2.0f);
        fixture.frame({release(target.x, target.y)});
        CHECK(same(fixture.scaleOf(1), Vec3{2.0f}));
        CHECK(same(fixture.scaleOf(2), Vec3{2.0f}));
        CHECK(fixture.scaleOf(3) == Vec3{1.0f});
        CHECK(fixture.translationOf(1) == Vec3{1.0f, 0.0f, 0.0f});
        CHECK(fixture.translationOf(2) == Vec3{0.0f, 0.0f, 2.0f});
        CHECK(fixture.translationOf(3) == Vec3{0.0f, 1.0f, 0.0f});
        // The child follows its parent's scale in the world.
        CHECK(same(fixture.worldPositionOf(3), Vec3{1.0f, 2.0f, 0.0f}));
        CHECK(fixture.undoEntries() == entries + 1);
    }

    TEST_CASE("under rotated, non-uniform, mirrored, tiny and collapsed parents only the local scale changes") {
        Fixture fixture;
        ith::Quat parentRotation = kQuarterTurn;
        Vec3 parentScale{1.0f, 2.0f, 1.0f};
        SUBCASE("rotated, scaled non-uniformly") {}
        SUBCASE("mirrored in z") {
            parentRotation = ith::Transform{}.rotation;
            parentScale = Vec3{1.0f, 1.0f, -1.0f};
        }
        SUBCASE("rotated, scaled 1e-11") {
            parentScale = Vec3{1e-11f};
        }
        SUBCASE("collapsed: a zero scale, which translate and rotate skip") {
            parentScale = Vec3{1.0f, 0.0f, 1.0f};
        }
        fixture.create(1, Vec3{0.5f, 0.0f, 0.0f}, std::nullopt, parentRotation, parentScale);
        const ith::Quat rotation = about(35.0f, Vec3{0.0f, 0.0f, 1.0f});
        fixture.create(2, Vec3{0.25f, 0.0f, 0.0f}, 1, rotation, Vec3{1.0f, 2.0f, 3.0f});
        fixture.create(3, Vec3{0.0f, 0.0f, 0.5f}); // the primary: the pivot
        fixture.select({2, 3});
        const Vec3 translation = fixture.translationOf(2);
        const ith::Quat pressedRotation = fixture.rotationOf(2);
        fixture.session.viewports().setTool(ViewportTool::Scale);
        const ith::GizmoScaleGrab grab =
            fixture.scaleGrab(GizmoHandle::Center, fixture.scalePixel(GizmoHandle::Center));
        ith::Expected<ith::GizmoDrag> drag = ith::GizmoDrag::beginScale(fixture.session, grab, false);
        REQUIRE(drag.hasValue());
        CHECK(drag->tool() == ViewportTool::Scale);
        CHECK(drag->handle() == GizmoHandle::Center);
        CHECK(drag->moved() == 2);
        REQUIRE(drag->preview(grab.pixel + grab.direction * grab.arrowPixels).hasValue());
        CHECK(drag->factor() == doctest::Approx(2.0f));
        CHECK(same(fixture.scaleOf(2), Vec3{2.0f, 4.0f, 6.0f}));
        CHECK(same(fixture.scaleOf(3), Vec3{2.0f}));
        CHECK(fixture.translationOf(2) == translation);
        CHECK(fixture.rotationOf(2) == pressedRotation);
        drag->commit();
        CHECK(fixture.session.document().history().entries().back().name == "Scale");
    }

    TEST_CASE("the factor never reaches zero: one step with snapping, the minimum without; mirrors stay") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f}, std::nullopt, ith::Transform{}.rotation, Vec3{-1.0f, 1.0f, 2.0f});
        // Dragged far past the pivot along a mirrored X: one step (0.25), the sign kept.
        Vec2 target = fixture.scaleBy(GizmoHandle::X, -20.0f);
        CHECK(fixture.state().gizmoFactor == doctest::Approx(0.25f));
        CHECK(same(fixture.scaleOf(1), Vec3{-0.25f, 1.0f, 2.0f}));
        fixture.frame({release(target.x, target.y)});
        run(fixture.session, "ith.edit.undo");
        CHECK(fixture.scaleOf(1) == Vec3{-1.0f, 1.0f, 2.0f});

        run(fixture.session, "ith.viewport.set_snap", R"({"tool": "scale", "enabled": false})");
        target = fixture.scaleBy(GizmoHandle::Z, -20.0f);
        CHECK(fixture.state().gizmoFactor == ith::kGizmoMinScaleFactor);
        CHECK(same(fixture.scaleOf(1), Vec3{-1.0f, 1.0f, 2.0f * ith::kGizmoMinScaleFactor}, 1e-6f));
        fixture.frame({release(target.x, target.y)});
        CHECK(fixture.scaleOf(1).z > 0.0f);
    }

    TEST_CASE("snapping rounds the factor to the scale step; the other tools' settings don't count") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        Vec2 target = fixture.scaleBy(GizmoHandle::X, 1.4f);
        CHECK(same(fixture.scaleOf(1), Vec3{1.5f, 1.0f, 1.0f})); // the 0.25 default
        fixture.frame({release(target.x, target.y)});
        run(fixture.session, "ith.edit.undo");

        run(fixture.session, "ith.viewport.set_snap", R"({"tool": "scale", "step": 0.1})");
        run(fixture.session, "ith.viewport.set_snap", R"({"enabled": false})");                   // translate's
        run(fixture.session, "ith.viewport.set_snap", R"({"tool": "rotate", "enabled": false})"); // rotate's
        target = fixture.scaleBy(GizmoHandle::X, 1.37f);
        CHECK(same(fixture.scaleOf(1), Vec3{1.4f, 1.0f, 1.0f}));
        fixture.frame({release(target.x, target.y)});
        run(fixture.session, "ith.edit.undo");

        run(fixture.session, "ith.viewport.set_snap", R"({"tool": "scale", "enabled": false})");
        target = fixture.scaleBy(GizmoHandle::X, 1.37f);
        CHECK(same(fixture.scaleOf(1), Vec3{1.37f, 1.0f, 1.0f}));
        fixture.frame({release(target.x, target.y)});
    }

    TEST_CASE("Esc cancels a scale drag: the scale is restored and nothing scales until the release") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        const Vec2 target = fixture.scaleBy(GizmoHandle::Y, 2.0f);
        CHECK(same(fixture.scaleOf(1), Vec3{1.0f, 2.0f, 1.0f}));
        fixture.frame({key(Key::Escape)});
        CHECK(fixture.scaleOf(1) == Vec3{1.0f});
        CHECK(fixture.state().gizmoDrag == GizmoHandle::None);
        CHECK_FALSE(fixture.state().gizmoScale.has_value());
        CHECK(fixture.state().gizmoFactor == 1.0f);
        CHECK_FALSE(fixture.gizmo().scaling.has_value());
        CHECK(fixture.viewports.holdsDrag());
        fixture.frame({moved(target.x + 40.0f, target.y - 40.0f)});
        CHECK(fixture.scaleOf(1) == Vec3{1.0f});
        fixture.frame({release(target.x + 40.0f, target.y - 40.0f)});
        CHECK(fixture.undoEntries() == entries);
        CHECK_FALSE(fixture.state().click.has_value());
    }

    TEST_CASE("losing focus cancels a scale drag") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        static_cast<void>(fixture.scaleBy(GizmoHandle::Center, 2.0f));
        fixture.viewports.focusLost();
        CHECK(fixture.state().gizmoDrag == GizmoHandle::None);
        CHECK_FALSE(fixture.state().gizmoScale.has_value());
        fixture.frame({Event{.type = EventType::WindowFocusLost}});
        CHECK_FALSE(fixture.viewports.holdsDrag());
        CHECK(fixture.scaleOf(1) == Vec3{1.0f});
        CHECK(fixture.undoEntries() == entries);
    }

    TEST_CASE("Alt at the press duplicates the selection and scales the copies, in one Scale entry") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        const Vec2 target = fixture.scaleBy(GizmoHandle::X, 2.0f, KeyModifiers::Alt);
        fixture.frame({release(target.x, target.y)});
        const std::vector<ith::Uuid> copies = fixture.session.document().selection().entities();
        REQUIRE(copies.size() == 1);
        CHECK(copies[0] != idOf(1));
        const ith::World& world = fixture.session.document().world();
        CHECK(world.entityCount() == 2);
        CHECK(same(world.get<const ith::LocalTransform>(world.findByStableId(copies[0]))->value.scale,
                   Vec3{2.0f, 1.0f, 1.0f}));
        CHECK(fixture.scaleOf(1) == Vec3{1.0f});
        REQUIRE(fixture.undoEntries() == entries + 1);
        CHECK(fixture.session.document().history().entries().back().name == "Scale");
        run(fixture.session, "ith.edit.undo");
        CHECK(fixture.session.document().world().entityCount() == 1);
    }

    TEST_CASE("a press and release on a handle, or a drag back to the start, records nothing") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        const std::size_t entries = fixture.undoEntries();
        fixture.session.viewports().setTool(ViewportTool::Scale);

        SUBCASE("on the pivot without a move: no click either") {
            const Vec2 pivot = fixture.scalePixel(GizmoHandle::Center);
            fixture.frame({press(pivot.x, pivot.y)});
            CHECK(fixture.viewports.gesture() == ViewportGesture::Gizmo);
            fixture.frame({release(pivot.x, pivot.y)});
        }
        SUBCASE("without a move, with Alt: no copy") {
            const Vec2 cube = fixture.scalePixel(GizmoHandle::X);
            fixture.frame({press(cube.x, cube.y, KeyModifiers::Alt)});
            CHECK(fixture.session.document().world().entityCount() == 2);
            fixture.frame({release(cube.x, cube.y)});
            CHECK(fixture.session.document().world().entityCount() == 1);
        }
        SUBCASE("there and back") {
            const Vec2 cube = fixture.scalePixel(GizmoHandle::X);
            static_cast<void>(fixture.scaleBy(GizmoHandle::X, 2.0f));
            fixture.frame({moved(cube.x, cube.y), release(cube.x, cube.y)});
        }
        SUBCASE("a small move that snaps back to 1") {
            const Vec2 target = fixture.scaleBy(GizmoHandle::X, 1.1f);
            CHECK(fixture.state().gizmoFactor == 1.0f);
            fixture.frame({release(target.x, target.y)});
        }
        CHECK(fixture.undoEntries() == entries);
        CHECK(fixture.scaleOf(1) == Vec3{1.0f});
        CHECK_FALSE(fixture.state().click.has_value());
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
    }

    TEST_CASE("a scale drag keeps its tool and its frame when they change during it") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f}, std::nullopt, kQuarterTurn);
        const Vec2 target = fixture.scaleBy(GizmoHandle::X, 2.0f);
        fixture.session.viewports().setTool(ViewportTool::Rotate);
        fixture.session.viewports().setGizmoSpace(ith::GizmoSpace::Local); // the store: commands wait for the drag
        const ith::ViewportGizmo drawn = fixture.gizmo();
        CHECK(drawn.tool == ViewportTool::Scale);
        CHECK(same(drawn.frame.axes[0], Vec3{0.0f, 0.0f, -1.0f}));
        REQUIRE(drawn.scaling.has_value());
        CHECK(drawn.scaling->handle == GizmoHandle::X);
        fixture.frame({moved(target.x + 0.25f, target.y), release(target.x + 0.25f, target.y)});
        CHECK(same(fixture.scaleOf(1), Vec3{2.0f, 1.0f, 1.0f}));
        // Released, the store's tool counts again.
        CHECK(fixture.gizmo().tool == ViewportTool::Rotate);
        CHECK(fixture.session.document().history().entries().back().name == "Scale");
    }

    TEST_CASE("a non-finite root skips the whole scale frame, so the roots never scale apart") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        fixture.create(2, Vec3{0.0f, 0.0f, -1.0f});
        SUBCASE("a root whose scale is NaN") {
            fixture.session.document().mutableWorld().get<ith::LocalTransform>(fixture.entity(2))->value.scale.y =
                std::numeric_limits<float>::quiet_NaN();
        }
        SUBCASE("a root whose scale overflows") {
            fixture.session.document().mutableWorld().get<ith::LocalTransform>(fixture.entity(2))->value.scale.x =
                std::numeric_limits<float>::max();
        }
        fixture.select({2, 1});
        fixture.session.viewports().setTool(ViewportTool::Scale);
        const ith::GizmoScaleGrab grab =
            fixture.scaleGrab(GizmoHandle::Center, fixture.scalePixel(GizmoHandle::Center));
        ith::Expected<ith::GizmoDrag> drag = ith::GizmoDrag::beginScale(fixture.session, grab, false);
        REQUIRE(drag.hasValue());
        CHECK(drag->moved() == 2);
        REQUIRE(drag->preview(grab.pixel + grab.direction * grab.arrowPixels).hasValue());
        CHECK(fixture.scaleOf(1) == Vec3{1.0f});
        CHECK(drag->factor() == 1.0f);
        drag->commit(); // nothing changed: cancelled
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
    }

    TEST_CASE("beginScale refuses a grab that names no handle, and refuses as begin does") {
        Fixture fixture;
        fixture.create(1, Vec3{0.0f});
        fixture.session.viewports().setTool(ViewportTool::Scale);
        const ith::GizmoScaleGrab grab =
            fixture.scaleGrab(GizmoHandle::Center, fixture.scalePixel(GizmoHandle::Center));
        CHECK(ith::GizmoDrag::beginScale(fixture.session, ith::GizmoScaleGrab{}, false).error().code ==
              "editor.gizmo.no_grab");
        {
            ith::TransactionScope other = fixture.session.document().transactions().begin("Other");
            CHECK(ith::GizmoDrag::beginScale(fixture.session, grab, false).error().code ==
                  "editor.command.interaction_open");
        }
        fixture.session.document().setPlaying(true);
        CHECK(ith::GizmoDrag::beginScale(fixture.session, grab, false).error().code == "editor.command.playing");
        fixture.session.document().setPlaying(false);
        fixture.session.document().setOpening(true);
        CHECK(ith::GizmoDrag::beginScale(fixture.session, grab, false).error().code == "editor.document.busy");
        fixture.session.document().setOpening(false);
        run(fixture.session, "ith.edit.select_none");
        CHECK(ith::GizmoDrag::beginScale(fixture.session, grab, false).error().code == "editor.selection.empty");
        CHECK_FALSE(fixture.session.document().transactions().isOpen());
    }
}
