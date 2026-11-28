// The scale gizmo's math (ADR-0055 rules 10 to 15), pure: the layout is the translate gizmo's axes
// and planes plus the cube and centre sizes, scaled with the display scale; the hit test takes the
// centre square first, then the nearest visible axis by its line or its cube, then the planes, and
// never a hidden handle; the drag's factor is linear in the travel along the handle's screen
// direction (one arrow length doubles), clamped above zero; snapping rounds the factor relative to
// the press and never below one step; the factors per axis, plane and centre keep a scale's sign.

#include "ith/editor_core/EditorCamera.h"
#include "ith/editor_core/Gizmo.h"
#include "ith/math/Math.h"
#include "ith/math/Types.h"

#include "AssertCapture.h"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <limits>
#include <optional>

namespace {

using ith::EditorCamera;
using ith::GizmoFrame;
using ith::GizmoHandle;
using ith::GizmoScaleGrab;
using ith::GizmoScaleLayout;
using ith::Vec2;
using ith::Vec3;

constexpr float kEpsilon = 1e-3f;
// The lowest tier's image (ADR-0055 rule 21).
const Vec2 kImage{1280.0f, 800.0f};
const Vec2 kCenter{640.0f, 400.0f};
const float kDiagonal = std::sqrt(0.5f);

#ifdef ITH_ENABLE_ASSERTS
constexpr int kAssertCount = 1;
#else
constexpr int kAssertCount = 0;
#endif

bool same(const Vec2& a, const Vec2& b, float epsilon = kEpsilon) {
    return glm::all(glm::epsilonEqual(a, b, epsilon));
}

bool same(const Vec3& a, const Vec3& b, float epsilon = kEpsilon) {
    return glm::all(glm::epsilonEqual(a, b, epsilon));
}

// A camera at (0, 0, 10) looking along -Z: the pivot at the origin shows at the image's centre, X to
// the right, Y up, Z end-on (hidden), the XY plane face-on and the other two edge-on (hidden). The
// default field of view is 90 degrees across, so the arrow ends are exactly 100 pixels out.
EditorCamera frontCamera() {
    EditorCamera camera;
    camera.position = Vec3{0.0f, 0.0f, 10.0f};
    camera.yaw = 0.0f;
    camera.pitch = 0.0f;
    return camera;
}

GizmoScaleLayout layoutOf(const GizmoFrame& frame = {}, float scale = 1.0f) {
    const std::optional<GizmoScaleLayout> layout =
        ith::layoutGizmoScale(frontCamera(), kImage, frame, ith::kGizmoArrowLength * scale);
    REQUIRE(layout.has_value());
    return *layout;
}

GizmoScaleGrab grabOf(const GizmoScaleLayout& layout, GizmoHandle handle, Vec2 pixel) {
    const std::optional<GizmoScaleGrab> grab = ith::grabGizmoScale(layout, GizmoFrame{}, handle, pixel);
    REQUIRE(grab.has_value());
    return *grab;
}

// A synthetic layout: the centre at (500, 400), X ending at (600, 400), Y at (500, 300), Z at
// (430, 470) but hidden; no planes; cubes 5 and the centre 8 pixels in half side.
GizmoScaleLayout synthetic() {
    GizmoScaleLayout layout;
    layout.handles.center = {500.0f, 400.0f};
    layout.handles.axisEnds = {Vec2{600.0f, 400.0f}, Vec2{500.0f, 300.0f}, Vec2{430.0f, 470.0f}};
    layout.handles.axisOpacity = {1.0f, 0.5f, 0.0f};
    layout.arrowPixels = 100.0f;
    layout.cubeHalfPixels = 5.0f;
    layout.centerHalfPixels = 8.0f;
    return layout;
}

} // namespace

TEST_SUITE("editor_core.gizmo_scale") {
    TEST_CASE("the layout is the translate gizmo's handles plus cube and centre sizes that follow the display scale") {
        for (const float scale : {1.0f, 2.0f}) {
            const GizmoScaleLayout layout = layoutOf({}, scale);
            const std::optional<ith::GizmoLayout> translate =
                ith::layoutGizmo(frontCamera(), kImage, GizmoFrame{}, ith::kGizmoArrowLength * scale);
            REQUIRE(translate.has_value());
            CHECK(layout.handles.axisEnds == translate->axisEnds);
            CHECK(layout.handles.axisOpacity == translate->axisOpacity);
            CHECK(layout.handles.planes == translate->planes);
            CHECK(layout.handles.planeOpacity == translate->planeOpacity);
            CHECK(same(layout.handles.center, kCenter));
            CHECK(same(layout.handles.axisEnds[0], kCenter + Vec2{100.0f * scale, 0.0f}));
            CHECK(same(layout.handles.axisEnds[1], kCenter - Vec2{0.0f, 100.0f * scale}));
            CHECK(layout.arrowPixels == doctest::Approx(100.0f * scale));
            CHECK(layout.cubeHalfPixels == doctest::Approx(ith::kGizmoCubeHalfSize * scale));
            CHECK(layout.centerHalfPixels == doctest::Approx(ith::kGizmoCenterHalfSize * scale));
        }
    }

    TEST_CASE("the layout refuses a pivot behind the camera, an image without area and a bad arrow length") {
        CHECK_FALSE(ith::layoutGizmoScale(frontCamera(), kImage, GizmoFrame{.origin = {0.0f, 0.0f, 11.0f}}, 100.0f)
                        .has_value());
        CHECK_FALSE(ith::layoutGizmoScale(frontCamera(), Vec2{0.0f, 800.0f}, GizmoFrame{}, 100.0f).has_value());
        for (const float bad : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()}) {
            ith::test::AssertCapture asserts;
            CHECK_FALSE(ith::layoutGizmoScale(frontCamera(), kImage, GizmoFrame{}, bad).has_value());
            CHECK(asserts.count() == kAssertCount);
        }
    }

    TEST_CASE("the centre square comes first: the pivot and the axes' starts scale all three axes") {
        const GizmoScaleLayout layout = layoutOf();
        const float tolerance = ith::kGizmoGrabTolerance;
        CHECK(ith::hitGizmoScale(layout, kCenter, tolerance) == GizmoHandle::Center);
        // Its corners, though an axis's line runs through it.
        CHECK(ith::hitGizmoScale(layout, kCenter + Vec2{7.5f, -7.5f}, tolerance) == GizmoHandle::Center);
        CHECK(ith::hitGizmoScale(layout, kCenter + Vec2{-7.5f, 7.5f}, tolerance) == GizmoHandle::Center);
        CHECK(ith::hitGizmoScale(layout, kCenter + Vec2{7.0f, 0.0f}, tolerance) == GizmoHandle::Center);
        // Just outside it, on X's line: X.
        CHECK(ith::hitGizmoScale(layout, kCenter + Vec2{9.0f, 0.0f}, tolerance) == GizmoHandle::X);
        // At display scale 2 the square is twice as large.
        const GizmoScaleLayout two = layoutOf({}, 2.0f);
        CHECK(ith::hitGizmoScale(two, kCenter + Vec2{15.0f, 0.0f}, 2.0f * tolerance) == GizmoHandle::Center);
        CHECK(ith::hitGizmoScale(two, kCenter + Vec2{17.0f, 0.0f}, 2.0f * tolerance) == GizmoHandle::X);
        // The centre never fades: an all-hidden layout still has it.
        GizmoScaleLayout hidden = layout;
        hidden.handles.axisOpacity = {};
        hidden.handles.planeOpacity = {};
        CHECK(ith::hitGizmoScale(hidden, kCenter, tolerance) == GizmoHandle::Center);
        CHECK(ith::hitGizmoScale(hidden, kCenter + Vec2{50.0f, 0.0f}, tolerance) == GizmoHandle::None);
    }

    TEST_CASE("an axis is grabbed by its line within the tolerance or inside its cube, the nearest first") {
        const GizmoScaleLayout layout = synthetic();
        const float tolerance = 6.0f;
        CHECK(ith::hitGizmoScale(layout, Vec2{550.0f, 405.0f}, tolerance) == GizmoHandle::X);
        CHECK(ith::hitGizmoScale(layout, Vec2{550.0f, 407.0f}, tolerance) == GizmoHandle::None);
        CHECK(ith::hitGizmoScale(layout, Vec2{503.0f, 350.0f}, tolerance) == GizmoHandle::Y); // half opacity counts
        // The cube's corner: beyond the tolerance of the line's end, inside the cube.
        CHECK(ith::hitGizmoScale(layout, Vec2{605.0f, 395.0f}, tolerance) == GizmoHandle::X);
        CHECK(ith::hitGizmoScale(layout, Vec2{605.0f, 405.0f}, tolerance) == GizmoHandle::X);
        CHECK(ith::hitGizmoScale(layout, Vec2{607.0f, 405.0f}, tolerance) == GizmoHandle::None);
        // Near both lines, at the corner they make: the nearer wins.
        CHECK(ith::hitGizmoScale(layout, Vec2{511.0f, 395.0f}, tolerance) == GizmoHandle::X);
        CHECK(ith::hitGizmoScale(layout, Vec2{505.0f, 389.0f}, tolerance) == GizmoHandle::Y);
        // A hidden axis is grabbed neither by its line nor by its cube.
        CHECK(ith::hitGizmoScale(layout, Vec2{465.0f, 435.0f}, tolerance) == GizmoHandle::None);
        CHECK(ith::hitGizmoScale(layout, Vec2{430.0f, 470.0f}, tolerance) == GizmoHandle::None);
    }

    TEST_CASE("after the axes, the first visible plane square containing the pixel; edge-on planes never") {
        const GizmoScaleLayout layout = layoutOf();
        const float tolerance = ith::kGizmoGrabTolerance;
        // The XY square spans 20 to 45 pixels along X and Y (up).
        CHECK(ith::hitGizmoScale(layout, kCenter + Vec2{32.5f, -32.5f}, tolerance) == GizmoHandle::XY);
        CHECK(ith::hitGizmoScale(layout, kCenter + Vec2{44.0f, -21.0f}, tolerance) == GizmoHandle::XY);
        CHECK(ith::hitGizmoScale(layout, kCenter + Vec2{50.0f, -50.0f}, tolerance) == GizmoHandle::None);
        // Inside the square but within the tolerance of X's line: the axis first.
        GizmoScaleLayout wide = layout;
        wide.handles.planes[0] = {kCenter + Vec2{2.0f, -2.0f}, kCenter + Vec2{45.0f, -2.0f},
                                  kCenter + Vec2{45.0f, -45.0f}, kCenter + Vec2{2.0f, -45.0f}};
        CHECK(ith::hitGizmoScale(wide, kCenter + Vec2{30.0f, -4.0f}, tolerance) == GizmoHandle::X);
        // YZ and XZ are edge-on from the front: hidden.
        CHECK(layout.handles.planeOpacity[1] == 0.0f);
        CHECK(layout.handles.planeOpacity[2] == 0.0f);
        CHECK(ith::hitGizmoScale(layout, kCenter + Vec2{-30.0f, 30.0f}, tolerance) == GizmoHandle::None);
        // Z is end-on: hidden, so nothing beyond the centre square along its (degenerate) line.
        CHECK(layout.handles.axisOpacity[2] == 0.0f);
    }

    TEST_CASE("the grab's direction is the axis on screen, toward the plane square, or up and right for the centre") {
        const GizmoScaleLayout layout = layoutOf();
        const Vec2 press = kCenter + Vec2{60.0f, 2.0f};
        const GizmoScaleGrab x = grabOf(layout, GizmoHandle::X, press);
        CHECK(x.handle == GizmoHandle::X);
        CHECK(same(x.direction, Vec2{1.0f, 0.0f}));
        CHECK(same(x.pixel, press));
        CHECK(x.arrowPixels == doctest::Approx(100.0f));
        CHECK(same(grabOf(layout, GizmoHandle::Y, press).direction, Vec2{0.0f, -1.0f}));
        CHECK(same(grabOf(layout, GizmoHandle::XY, press).direction, Vec2{kDiagonal, -kDiagonal}));
        CHECK(same(grabOf(layout, GizmoHandle::Center, press).direction, Vec2{kDiagonal, -kDiagonal}));
        // The frame is kept for the drag.
        const GizmoFrame frame{.origin = {1.0f, 2.0f, 3.0f}};
        const std::optional<GizmoScaleGrab> framed = ith::grabGizmoScale(layout, frame, GizmoHandle::Center, press);
        REQUIRE(framed.has_value());
        CHECK(same(framed->frame.origin, frame.origin));
    }

    TEST_CASE("under perspective a plane's direction aims at the square's projected centre, not the corners' mean") {
        // The default camera looks at the origin from above and to the side.
        const EditorCamera camera;
        const std::optional<GizmoScaleLayout> layout =
            ith::layoutGizmoScale(camera, kImage, GizmoFrame{}, ith::kGizmoArrowLength);
        REQUIRE(layout.has_value());
        // The arrow's world length: 100 pixels at the pivot's depth (half the width is one depth).
        const float depth = glm::dot(-camera.position, glm::normalize(-camera.position));
        const float length = ith::kGizmoArrowLength * depth / (0.5f * kImage.x);
        const float middle = (ith::kGizmoPlaneOffset + 0.5f * ith::kGizmoPlaneSize) * length;
        for (std::size_t plane = 0; plane < 3; ++plane) {
            const std::array<std::size_t, 2> axes = ith::gizmoPlaneAxes(plane);
            const GizmoFrame frame;
            const std::optional<Vec2> center =
                ith::projectToImage(camera, kImage, (frame.axes[axes[0]] + frame.axes[axes[1]]) * middle);
            REQUIRE(center.has_value());
            const GizmoScaleGrab grab = grabOf(*layout, ith::gizmoPlaneHandle(plane), *center);
            CHECK(same(grab.direction, glm::normalize(*center - layout->handles.center), 1e-4f));
        }
        // A square seen as a line has no centre to aim at.
        GizmoScaleLayout flat = synthetic();
        flat.handles.planes[0] = {Vec2{520.0f, 400.0f}, Vec2{540.0f, 400.0f}, Vec2{560.0f, 400.0f},
                                  Vec2{530.0f, 400.0f}};
        CHECK_FALSE(ith::grabGizmoScale(flat, GizmoFrame{}, GizmoHandle::XY, Vec2{530.0f, 400.0f}).has_value());
    }

    TEST_CASE("grabGizmoScale refuses None and a handle without a direction on screen") {
        const GizmoScaleLayout layout = layoutOf();
        CHECK_FALSE(ith::grabGizmoScale(layout, GizmoFrame{}, GizmoHandle::None, kCenter).has_value());
        // Z is exactly end-on: its end is the centre.
        CHECK_FALSE(ith::grabGizmoScale(layout, GizmoFrame{}, GizmoHandle::Z, kCenter).has_value());
        // A layout default-constructed (no arrow length) gives no grab, not a division by zero.
        GizmoScaleLayout empty;
        empty.handles.axisEnds[0] = Vec2{10.0f, 0.0f};
        CHECK_FALSE(ith::grabGizmoScale(empty, GizmoFrame{}, GizmoHandle::X, kCenter).has_value());
    }

    TEST_CASE("the factor is one plus the travel along the direction over the arrow: one arrow doubles") {
        const GizmoScaleLayout layout = layoutOf();
        const Vec2 press = kCenter + Vec2{60.0f, 0.0f};
        const GizmoScaleGrab x = grabOf(layout, GizmoHandle::X, press);
        CHECK(ith::dragGizmoScale(x, press) == 1.0f);
        CHECK(ith::dragGizmoScale(x, press + Vec2{100.0f, 0.0f}) == doctest::Approx(2.0f));
        CHECK(ith::dragGizmoScale(x, press + Vec2{250.0f, 0.0f}) == doctest::Approx(3.5f));
        CHECK(ith::dragGizmoScale(x, press - Vec2{50.0f, 0.0f}) == doctest::Approx(0.5f));
        // Only the travel along the direction counts.
        CHECK(ith::dragGizmoScale(x, press + Vec2{25.0f, 80.0f}) == doctest::Approx(1.25f));
        // The centre: up and right grows, down and left shrinks, sideways along the other diagonal
        // changes nothing.
        const GizmoScaleGrab center = grabOf(layout, GizmoHandle::Center, kCenter);
        CHECK(ith::dragGizmoScale(center, kCenter + Vec2{50.0f, -50.0f}) == doctest::Approx(1.0f + kDiagonal));
        CHECK(ith::dragGizmoScale(center, kCenter + Vec2{-30.0f, 30.0f}) ==
              doctest::Approx(1.0f - 60.0f * kDiagonal / 100.0f));
        CHECK(ith::dragGizmoScale(center, kCenter + Vec2{40.0f, 40.0f}) == doctest::Approx(1.0f));
        CHECK(ith::dragGizmoScale(center, kCenter + Vec2{100.0f, 0.0f}) == doctest::Approx(1.0f + kDiagonal));
        // A plane, toward its square.
        const GizmoScaleGrab plane = grabOf(layout, GizmoHandle::XY, kCenter + Vec2{30.0f, -30.0f});
        CHECK(ith::dragGizmoScale(plane, kCenter + Vec2{30.0f, -30.0f} + 100.0f * Vec2{kDiagonal, -kDiagonal}) ==
              doctest::Approx(2.0f));
        // At display scale 2 an arrow is 200 pixels: 100 pixels of travel give 1.5.
        const GizmoScaleGrab twice = grabOf(layoutOf({}, 2.0f), GizmoHandle::X, press);
        CHECK(ith::dragGizmoScale(twice, press + Vec2{100.0f, 0.0f}) == doctest::Approx(1.5f));
    }

    TEST_CASE("the factor is clamped to the minimum, never zero or negative, and a non-finite pixel isn't") {
        const GizmoScaleGrab x = grabOf(layoutOf(), GizmoHandle::X, kCenter + Vec2{60.0f, 0.0f});
        CHECK(ith::dragGizmoScale(x, kCenter + Vec2{-40.0f, 0.0f}) == ith::kGizmoMinScaleFactor); // exactly zero
        CHECK(ith::dragGizmoScale(x, Vec2{-1e6f, 400.0f}) == ith::kGizmoMinScaleFactor);
        CHECK(ith::dragGizmoScale(x, kCenter + Vec2{-38.0f, 0.0f}) == doctest::Approx(0.02f));
        CHECK_FALSE(std::isfinite(ith::dragGizmoScale(x, Vec2{std::numeric_limits<float>::quiet_NaN(), 0.0f})));
        CHECK_FALSE(std::isfinite(ith::dragGizmoScale(x, Vec2{std::numeric_limits<float>::infinity(), 0.0f})));
    }

    TEST_CASE("snapping rounds the factor to a step relative to the press, and never below one step") {
        const float step = 0.25f;
        CHECK(ith::snapGizmoScale(1.0f, step) == 1.0f);
        CHECK(ith::snapGizmoScale(1.1f, step) == 1.0f);
        CHECK(ith::snapGizmoScale(1.13f, step) == doctest::Approx(1.25f));
        CHECK(ith::snapGizmoScale(2.4f, step) == doctest::Approx(2.5f));
        CHECK(ith::snapGizmoScale(0.6f, step) == doctest::Approx(0.5f));
        CHECK(ith::snapGizmoScale(0.3f, step) == doctest::Approx(0.25f));
        // Below one step, the clamp: one step, not zero.
        CHECK(ith::snapGizmoScale(0.1f, step) == doctest::Approx(0.25f));
        CHECK(ith::snapGizmoScale(ith::kGizmoMinScaleFactor, step) == doctest::Approx(0.25f));
        CHECK(ith::snapGizmoScale(ith::kGizmoMinScaleFactor, 0.05f) == doctest::Approx(0.05f));
        CHECK(ith::snapGizmoScale(ith::kGizmoMinScaleFactor, 1.0f) == doctest::Approx(1.0f));
        // Relative to the press: with a step that doesn't divide 1 the grid is 1 + k step, and the
        // clamp keeps to it.
        CHECK(ith::snapGizmoScale(1.5f, 0.3f) == doctest::Approx(1.6f));
        CHECK(ith::snapGizmoScale(0.03f, 0.3f) == doctest::Approx(0.1f));
        // A step over 1 never shrinks: the smallest grid factor above zero is 1.
        CHECK(ith::snapGizmoScale(0.2f, 2.0f) == doctest::Approx(1.0f));
        CHECK(ith::snapGizmoScale(3.9f, 2.0f) == doctest::Approx(3.0f));
        // A step below the minimum: the grid factor at or just above it.
        const float tiny = ith::snapGizmoScale(ith::kGizmoMinScaleFactor, 0.004f);
        CHECK(tiny >= ith::kGizmoMinScaleFactor - 1e-6f);
        CHECK(tiny < ith::kGizmoMinScaleFactor + 0.004f);
        CHECK_FALSE(std::isfinite(ith::snapGizmoScale(std::numeric_limits<float>::quiet_NaN(), step)));
        // A tiny step whose grid has a point on the minimum gives it, not one step (or more) higher.
        for (const float fine : {0.01f, 0.005f, 0.002f, 0.001f, 0.0001f}) {
            const float floor = ith::snapGizmoScale(ith::kGizmoMinScaleFactor, fine);
            CHECK(floor >= ith::kGizmoMinScaleFactor);
            CHECK(floor == doctest::Approx(ith::kGizmoMinScaleFactor));
        }

        for (const float bad : {0.0f, -0.25f, std::numeric_limits<float>::infinity()}) {
            ith::test::AssertCapture asserts;
            CHECK(ith::snapGizmoScale(1.13f, bad) == 1.13f);
            CHECK(asserts.count() == kAssertCount);
        }
    }

    TEST_CASE("an axis changes its component, a plane its two, the centre all three") {
        CHECK(ith::gizmoScaleFactors(GizmoHandle::X, 2.0f) == Vec3{2.0f, 1.0f, 1.0f});
        CHECK(ith::gizmoScaleFactors(GizmoHandle::Y, 2.0f) == Vec3{1.0f, 2.0f, 1.0f});
        CHECK(ith::gizmoScaleFactors(GizmoHandle::Z, 2.0f) == Vec3{1.0f, 1.0f, 2.0f});
        CHECK(ith::gizmoScaleFactors(GizmoHandle::XY, 0.5f) == Vec3{0.5f, 0.5f, 1.0f});
        CHECK(ith::gizmoScaleFactors(GizmoHandle::YZ, 0.5f) == Vec3{1.0f, 0.5f, 0.5f});
        CHECK(ith::gizmoScaleFactors(GizmoHandle::XZ, 0.5f) == Vec3{0.5f, 1.0f, 0.5f});
        CHECK(ith::gizmoScaleFactors(GizmoHandle::Center, 3.0f) == Vec3{3.0f});
        CHECK(ith::gizmoScaleFactors(GizmoHandle::None, 3.0f) == Vec3{1.0f});
    }

    TEST_CASE("a mirrored scale keeps its sign at any drag") {
        const GizmoScaleGrab x = grabOf(layoutOf(), GizmoHandle::X, kCenter + Vec2{60.0f, 0.0f});
        const Vec3 mirrored{-2.0f, 1.0f, 1.0f};
        for (const float travel : {-1e6f, -60.0f, -59.0f, 0.0f, 35.0f, 1e6f}) {
            const float factor = ith::dragGizmoScale(x, kCenter + Vec2{60.0f + travel, 0.0f});
            for (const float snapped : {factor, ith::snapGizmoScale(factor, 0.25f)}) {
                const Vec3 scaled = mirrored * ith::gizmoScaleFactors(GizmoHandle::X, snapped);
                CHECK(scaled.x < 0.0f);
                CHECK(scaled.y == 1.0f);
            }
        }
    }
}
