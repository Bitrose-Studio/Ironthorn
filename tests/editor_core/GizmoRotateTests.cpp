// The rotate gizmo's math (ADR-0055 rules 4 to 9), pure: the rings keep a constant radius on screen
// at any display scale and distance, split into a grabbable front half and a back half, and the ends
// of a ring seen edge-on can't be grabbed; the hit test takes the nearest grabbable ring and never
// the back half or the pivot; the drag follows the grabbed point's tangent on screen, exactly at the
// press for a ring facing the camera, signed right-handed for every axis, on an edge-on ring too and
// without wrapping past half or a full turn; snapping rounds the angle; the swept arc for drawing.

#include "ith/editor_core/EditorCamera.h"
#include "ith/editor_core/Gizmo.h"
#include "ith/math/Math.h"
#include "ith/math/Types.h"

#include "AssertCapture.h"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

namespace {

using ith::EditorCamera;
using ith::GizmoFrame;
using ith::GizmoHandle;
using ith::GizmoRingGrab;
using ith::GizmoRingLayout;
using ith::GizmoRingPart;
using ith::kGizmoRingPoints;
using ith::Vec2;
using ith::Vec3;

constexpr float kEpsilon = 1e-3f;
// The lowest tier's image (ADR-0055 rule 21).
const Vec2 kImage{1280.0f, 800.0f};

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

// A camera at `position` looking along -Z (yaw 0, pitch 0).
EditorCamera cameraAt(const Vec3& position) {
    EditorCamera camera;
    camera.position = position;
    camera.yaw = 0.0f;
    camera.pitch = 0.0f;
    return camera;
}

GizmoRingLayout layoutOf(const EditorCamera& camera, const GizmoFrame& frame = {}, float scale = 1.0f) {
    const std::optional<GizmoRingLayout> layout =
        ith::layoutGizmoRings(camera, kImage, frame, ith::kGizmoArrowLength * scale);
    REQUIRE(layout.has_value());
    return *layout;
}

// The middle of segment `segment` of ring `axis`, on screen.
Vec2 segmentMiddle(const GizmoRingLayout& layout, std::size_t axis, std::size_t segment) {
    return 0.5f * (layout.points[axis][segment] + layout.points[axis][(segment + 1) % kGizmoRingPoints]);
}

std::size_t countParts(const GizmoRingLayout& layout, std::size_t axis, GizmoRingPart part) {
    std::size_t count = 0;
    for (const GizmoRingPart each : layout.parts[axis]) {
        count += each == part ? 1 : 0;
    }
    return count;
}

GizmoRingGrab grabAt(const EditorCamera& camera, const GizmoRingLayout& layout, GizmoHandle ring, Vec2 pixel,
                     const GizmoFrame& frame = {}) {
    const std::optional<GizmoRingGrab> grab = ith::grabGizmoRing(camera, kImage, frame, layout, ring, pixel);
    REQUIRE(grab.has_value());
    return *grab;
}

// A synthetic layout: ring X a circle of radius 100 around (500, 400), ring Y one of radius 104, ring Z
// hidden; every shown segment Grabbable.
GizmoRingLayout circles() {
    GizmoRingLayout layout;
    layout.center = {500.0f, 400.0f};
    layout.radiusPixels = 100.0f;
    layout.radius = 1.0f;
    for (std::size_t point = 0; point < kGizmoRingPoints; ++point) {
        const float angle = ith::kTwoPi * static_cast<float>(point) / static_cast<float>(kGizmoRingPoints);
        const Vec2 direction{std::cos(angle), std::sin(angle)};
        layout.points[0][point] = layout.center + 100.0f * direction;
        layout.points[1][point] = layout.center + 104.0f * direction;
        layout.points[2][point] = layout.center;
        layout.parts[0][point] = GizmoRingPart::Grabbable;
        layout.parts[1][point] = GizmoRingPart::Grabbable;
        layout.parts[2][point] = GizmoRingPart::Hidden;
    }
    return layout;
}

} // namespace

TEST_SUITE("editor_core.gizmo_rotate") {
    TEST_CASE("a ring keeps its radius on screen at any distance and doubles at display scale 2") {
        // The Z ring faces a camera on +Z: every point is the radius from the centre.
        for (const float distance : {5.0f, 40.0f}) {
            for (const float scale : {1.0f, 2.0f}) {
                const GizmoRingLayout layout = layoutOf(cameraAt(Vec3{0.0f, 0.0f, distance}), {}, scale);
                CHECK(layout.radiusPixels == doctest::Approx(100.0f * scale));
                CHECK(same(layout.center, 0.5f * kImage));
                // Pixels per metre at the pivot: half the width over tan(45 degrees), over the distance.
                CHECK(layout.radius == doctest::Approx(100.0f * scale * distance / 640.0f));
                for (const Vec2 point : layout.points[2]) {
                    CHECK(glm::length(point - layout.center) == doctest::Approx(100.0f * scale).epsilon(1e-4));
                }
                CHECK(countParts(layout, 2, GizmoRingPart::Grabbable) == kGizmoRingPoints);
            }
        }
    }

    TEST_CASE("a tilted ring's far half is the back, its near half the grabbable front") {
        // From above and in front, the Y ring (in the XZ plane) is an ellipse: its +Z half is near.
        EditorCamera camera = cameraAt(Vec3{0.0f, 3.0f, 5.0f});
        camera.pitch = -std::atan2(3.0f, 5.0f);
        const GizmoRingLayout layout = layoutOf(camera);
        // Ring Y's points start at its first axis, +Z, toward +X (gizmoRingAxes: Z and X).
        CHECK(ith::gizmoRingAxes(1) == std::array<std::size_t, 2>{2, 0});
        for (std::size_t segment = 0; segment < kGizmoRingPoints; ++segment) {
            const bool far = segment >= kGizmoRingPoints / 4 && segment < 3 * kGizmoRingPoints / 4;
            CHECK((layout.parts[1][segment] == GizmoRingPart::Back) == far);
        }
        CHECK(countParts(layout, 1, GizmoRingPart::Back) == kGizmoRingPoints / 2);
        // The near point shows below the pivot, the far one above it.
        CHECK(layout.points[1][0].y > layout.center.y);
        CHECK(layout.points[1][kGizmoRingPoints / 2].y < layout.center.y);
        CHECK(layout.parts[1][0] == GizmoRingPart::Grabbable);
    }

    TEST_CASE("a ring seen edge-on is a line whose ends can't be grabbed") {
        // At eye level the yaw ring (Y) is a horizontal line through the pivot, the X ring a vertical one.
        const EditorCamera camera = cameraAt(Vec3{0.0f, 0.0f, 5.0f});
        const GizmoRingLayout layout = layoutOf(camera);
        for (const Vec2 point : layout.points[1]) {
            CHECK(point.y == doctest::Approx(layout.center.y));
        }
        for (const Vec2 point : layout.points[0]) {
            CHECK(point.x == doctest::Approx(layout.center.x));
        }
        CHECK(countParts(layout, 1, GizmoRingPart::Back) == kGizmoRingPoints / 2);
        // The ends, where the view ray grazes the ring, are front but not grabbable; the middle is.
        CHECK(countParts(layout, 1, GizmoRingPart::Front) >= 2);
        CHECK(layout.parts[1][0] == GizmoRingPart::Grabbable);
        CHECK(layout.parts[1][kGizmoRingPoints - 1] == GizmoRingPart::Grabbable);
        CHECK(countParts(layout, 1, GizmoRingPart::Hidden) == 0);

        // A press on the line beside the pivot grabs the yaw ring; on the pivot nothing.
        const float tolerance = ith::kGizmoGrabTolerance;
        CHECK(ith::hitGizmoRings(layout, layout.center + Vec2{40.0f, 0.0f}, tolerance) == GizmoHandle::Y);
        CHECK(ith::hitGizmoRings(layout, layout.center + Vec2{-55.0f, 2.0f}, tolerance) == GizmoHandle::Y);
        CHECK(ith::hitGizmoRings(layout, layout.center, tolerance) == GizmoHandle::None);
        CHECK(ith::hitGizmoRings(layout, layout.center + Vec2{3.0f, 2.0f}, tolerance) == GizmoHandle::None);
    }

    TEST_CASE("the layout refuses a pivot behind the camera, an image without area and a bad radius") {
        const EditorCamera camera = cameraAt(Vec3{0.0f, 0.0f, 5.0f});
        CHECK_FALSE(
            ith::layoutGizmoRings(camera, kImage, GizmoFrame{.origin = {0.0f, 0.0f, 9.0f}}, 100.0f).has_value());
        CHECK_FALSE(ith::layoutGizmoRings(camera, Vec2{0.0f, 800.0f}, GizmoFrame{}, 100.0f).has_value());
        // A radius in pixels so large that the one in the world overflows.
        CHECK_FALSE(ith::layoutGizmoRings(camera, kImage, GizmoFrame{}, 3e38f).has_value());
        ith::test::AssertCapture asserts;
        CHECK_FALSE(ith::layoutGizmoRings(camera, kImage, GizmoFrame{}, 0.0f).has_value());
        CHECK(asserts.count() == kAssertCount);
    }

    TEST_CASE("the ring points near the camera plane are hidden, not drawn through the centre") {
        // A ring larger than the pivot's distance on a tiny image reaches behind the near plane.
        const EditorCamera camera = cameraAt(Vec3{0.0f, 0.0f, 1.0f});
        const std::optional<GizmoRingLayout> layout =
            ith::layoutGizmoRings(camera, Vec2{64.0f, 64.0f}, GizmoFrame{}, ith::kGizmoArrowLength);
        REQUIRE(layout.has_value());
        CHECK(countParts(*layout, 1, GizmoRingPart::Hidden) > 0);
        CHECK(layout->parts[1][kGizmoRingPoints / 2] == GizmoRingPart::Back); // the far side still shows
    }

    TEST_CASE("the hit test takes the nearest grabbable ring, never a back half or the pivot") {
        GizmoRingLayout layout = circles();
        const Vec2 right = layout.center + Vec2{1.0f, 0.0f};
        CHECK(ith::hitGizmoRings(layout, layout.center + 101.5f * Vec2{1.0f, 0.0f}, 6.0f) == GizmoHandle::X);
        CHECK(ith::hitGizmoRings(layout, layout.center + 103.0f * Vec2{1.0f, 0.0f}, 6.0f) == GizmoHandle::Y);
        CHECK(ith::hitGizmoRings(layout, layout.center + 111.0f * Vec2{1.0f, 0.0f}, 6.0f) == GizmoHandle::None);
        // The inside of the rings and the pivot pick.
        CHECK(ith::hitGizmoRings(layout, layout.center + Vec2{50.0f, 20.0f}, 6.0f) == GizmoHandle::None);
        CHECK(ith::hitGizmoRings(layout, right, 6.0f) == GizmoHandle::None);

        // Ring X's back half is never grabbed, even when it is nearest; ring Y within the tolerance is.
        for (GizmoRingPart& part : layout.parts[0]) {
            part = GizmoRingPart::Back;
        }
        CHECK(ith::hitGizmoRings(layout, layout.center + 100.0f * Vec2{1.0f, 0.0f}, 6.0f) == GizmoHandle::Y);
        CHECK(ith::hitGizmoRings(layout, layout.center + 96.0f * Vec2{1.0f, 0.0f}, 6.0f) == GizmoHandle::None);
        // A Front segment (its tangent toward the camera) isn't grabbed either.
        for (GizmoRingPart& part : layout.parts[1]) {
            part = GizmoRingPart::Front;
        }
        CHECK(ith::hitGizmoRings(layout, layout.center + 104.0f * Vec2{1.0f, 0.0f}, 6.0f) == GizmoHandle::None);
        // No ring to grab at all.
        CHECK_FALSE(
            ith::grabGizmoRing(EditorCamera{}, kImage, GizmoFrame{}, layout, GizmoHandle::Y, right).has_value());
    }

    TEST_CASE("a ring facing the camera follows the pointer exactly at the press, linearly beyond") {
        const EditorCamera camera = cameraAt(Vec3{0.0f, 0.0f, 5.0f});
        const GizmoRingLayout layout = layoutOf(camera);
        // The Z ring is grabbed where no other ring crosses it (the edge-on X and Y rings cross it at
        // its top, bottom and sides).
        CHECK(ith::hitGizmoRings(layout, layout.center + 70.71f * Vec2{-1.0f, -1.0f}, ith::kGizmoGrabTolerance) ==
              GizmoHandle::Z);
        // Its top: the world +Y point; turning it right-handed about +Z moves it to -X, left.
        const Vec2 top = layout.center + Vec2{0.0f, -100.0f};
        const GizmoRingGrab grab = grabAt(camera, layout, GizmoHandle::Z, top);
        CHECK(grab.handle == GizmoHandle::Z);
        CHECK(same(grab.axis, Vec3{0.0f, 0.0f, 1.0f}));
        CHECK(same(grab.point, Vec3{0.0f, layout.radius, 0.0f}, 1e-4f));
        CHECK(same(grab.tangent, Vec2{-1.0f, 0.0f}));
        CHECK(grab.radiusPixels == doctest::Approx(100.0f));

        // Along the ring by a small angle: the drag gives that angle.
        const float small = 0.01f;
        const Vec2 along = layout.center + 100.0f * Vec2{-std::sin(small), -std::cos(small)};
        CHECK(ith::dragGizmoRing(grab, along) == doctest::Approx(small).epsilon(1e-3));
        // The travel along the tangent over the radius, in both directions; across it nothing.
        CHECK(ith::dragGizmoRing(grab, top + Vec2{-50.0f, 0.0f}) == doctest::Approx(0.5f));
        CHECK(ith::dragGizmoRing(grab, top + Vec2{50.0f, 0.0f}) == doctest::Approx(-0.5f));
        CHECK(ith::dragGizmoRing(grab, top + Vec2{0.0f, 80.0f}) == doctest::Approx(0.0f));
        // Past half a turn and a full turn, unwrapped.
        CHECK(ith::dragGizmoRing(grab, top + Vec2{-400.0f, 0.0f}) == doctest::Approx(4.0f));
        CHECK(ith::dragGizmoRing(grab, top + Vec2{-700.0f, 0.0f}) == doctest::Approx(7.0f));
        CHECK(ith::dragGizmoRing(grab, top + Vec2{900.0f, 0.0f}) == doctest::Approx(-9.0f));
        CHECK(ith::dragGizmoRing(grab, top) == 0.0f);
    }

    TEST_CASE("every ring's positive angle turns right-handed about its axis, in world and local space") {
        // The default camera sees every ring tilted. A small positive angle moves the grabbed point
        // the way the screen tangent points.
        const EditorCamera camera;
        const ith::Quat turned = glm::angleAxis(0.7f, glm::normalize(Vec3{1.0f, 2.0f, -0.5f}));
        const GizmoFrame local{.origin = Vec3{0.2f, 0.1f, -0.3f},
                               .axes = {turned * Vec3{1.0f, 0.0f, 0.0f}, turned * Vec3{0.0f, 1.0f, 0.0f},
                                        turned * Vec3{0.0f, 0.0f, 1.0f}}};
        for (const GizmoFrame& frame : {GizmoFrame{}, local}) {
            const GizmoRingLayout layout = layoutOf(camera, frame);
            for (std::size_t axis = 0; axis < 3; ++axis) {
                CAPTURE(axis);
                std::size_t segment = 0;
                while (segment < kGizmoRingPoints && layout.parts[axis][segment] != GizmoRingPart::Grabbable) {
                    ++segment;
                }
                REQUIRE(segment < kGizmoRingPoints);
                const Vec2 press = segmentMiddle(layout, axis, segment);
                const GizmoRingGrab grab = grabAt(camera, layout, ith::gizmoAxisHandle(axis), press, frame);
                CHECK(same(grab.axis, frame.axes[axis]));
                const std::optional<Vec2> before = ith::projectToImage(camera, kImage, grab.point);
                const ith::Quat rotation = glm::angleAxis(0.05f, grab.axis);
                const std::optional<Vec2> after =
                    ith::projectToImage(camera, kImage, frame.origin + rotation * (grab.point - frame.origin));
                REQUIRE(before.has_value());
                REQUIRE(after.has_value());
                CHECK(glm::dot(*after - *before, grab.tangent) > 0.0f);
                CHECK(ith::dragGizmoRing(grab, press + 10.0f * grab.tangent) == doctest::Approx(0.1f));
            }
        }
    }

    TEST_CASE("the yaw ring at eye level turns with a sideways drag") {
        const EditorCamera camera = cameraAt(Vec3{0.0f, 0.0f, 5.0f});
        const GizmoRingLayout layout = layoutOf(camera);
        const Vec2 press = layout.center + Vec2{40.0f, 0.0f};
        const GizmoRingGrab grab = grabAt(camera, layout, GizmoHandle::Y, press);
        // The near side of the ring: right on screen is a positive turn about +Y (+Z toward +X).
        CHECK(grab.point.z > 0.0f);
        CHECK(grab.tangent.x > 0.99f);
        CHECK(ith::dragGizmoRing(grab, press + Vec2{30.0f, 0.0f}) == doctest::Approx(0.3f).epsilon(0.01));
        CHECK(ith::dragGizmoRing(grab, press + Vec2{-30.0f, 0.0f}) == doctest::Approx(-0.3f).epsilon(0.01));
    }

    TEST_CASE("an edge-on ring's ends grab the near arc, so every press on the line turns the right way") {
        // Seen exactly edge-on, the near arc and the part of the front half beyond the outline
        // overlap at the line's ends, with opposite directions on screen; the near arc wins.
        const EditorCamera camera = cameraAt(Vec3{0.0f, 0.0f, 5.0f});
        const GizmoRingLayout layout = layoutOf(camera);
        int grabbed = 0;
        for (float x = 10.0f; x <= 110.0f; x += 0.5f) {
            for (const float side : {1.0f, -1.0f}) {
                CAPTURE(x);
                CAPTURE(side);
                const Vec2 press = layout.center + Vec2{side * x, 0.0f};
                if (ith::hitGizmoRings(layout, press, ith::kGizmoGrabTolerance) != GizmoHandle::Y) {
                    continue;
                }
                ++grabbed;
                const GizmoRingGrab grab = grabAt(camera, layout, GizmoHandle::Y, press);
                // The near arc: in front of the outline's points, where the view ray grazes the ring.
                CHECK(grab.point.z > layout.radius * layout.radius / 5.0f);
                // The near side of a turn about +Y moves right, on both halves of the line.
                CHECK(grab.tangent.x > 0.99f);
            }
        }
        CHECK(grabbed > 300); // the line's ends, past 100 pixels, included
    }

    TEST_CASE("grabGizmoRing refuses a handle that is no ring and an image without area") {
        const EditorCamera camera = cameraAt(Vec3{0.0f, 0.0f, 5.0f});
        const GizmoRingLayout layout = layoutOf(camera);
        const Vec2 top = layout.center + Vec2{0.0f, -100.0f};
        CHECK_FALSE(ith::grabGizmoRing(camera, kImage, GizmoFrame{}, layout, GizmoHandle::None, top).has_value());
        CHECK_FALSE(ith::grabGizmoRing(camera, kImage, GizmoFrame{}, layout, GizmoHandle::XY, top).has_value());
        CHECK_FALSE(ith::grabGizmoRing(camera, Vec2{0.0f}, GizmoFrame{}, layout, GizmoHandle::Z, top).has_value());
    }

    TEST_CASE("snapping rounds the angle to the step, negative angles alike") {
        const float step = ith::kPi / 18.0f; // 10 degrees
        CHECK(ith::snapGizmoAngle(glm::radians(14.0f), step) == doctest::Approx(glm::radians(10.0f)));
        CHECK(ith::snapGizmoAngle(glm::radians(16.0f), step) == doctest::Approx(glm::radians(20.0f)));
        CHECK(ith::snapGizmoAngle(glm::radians(-16.0f), step) == doctest::Approx(glm::radians(-20.0f)));
        CHECK(ith::snapGizmoAngle(glm::radians(4.0f), step) == 0.0f);
        CHECK(ith::snapGizmoAngle(glm::radians(-4.0f), step) == 0.0f);
        CHECK(ith::snapGizmoAngle(glm::radians(367.0f), step) == doctest::Approx(glm::radians(370.0f)));
        ith::test::AssertCapture asserts;
        CHECK(ith::snapGizmoAngle(0.3f, 0.0f) == 0.3f);
        CHECK(asserts.count() == kAssertCount);
    }

    TEST_CASE("the swept arc runs from the grabbed point by the angle, modulo a full turn") {
        const EditorCamera camera = cameraAt(Vec3{0.0f, 0.0f, 5.0f});
        const GizmoRingLayout layout = layoutOf(camera);
        const Vec2 top = layout.center + Vec2{0.0f, -100.0f};
        const GizmoRingGrab grab = grabAt(camera, layout, GizmoHandle::Z, top);

        const std::optional<ith::GizmoRingSweep> quarter = ith::sweepGizmoRing(camera, kImage, grab, ith::kHalfPi);
        REQUIRE(quarter.has_value());
        CHECK(same(quarter->center, layout.center));
        CHECK(quarter->count == kGizmoRingPoints / 4 + 1);
        CHECK(same(quarter->points[0], top, 0.01f));
        // A quarter turn about +Z from the top ends on the left.
        CHECK(same(quarter->points[quarter->count - 1], layout.center + Vec2{-100.0f, 0.0f}, 0.01f));

        // Negative: to the right. A full turn and a quarter more shows the quarter.
        const std::optional<ith::GizmoRingSweep> back = ith::sweepGizmoRing(camera, kImage, grab, -ith::kHalfPi);
        REQUIRE(back.has_value());
        CHECK(same(back->points[back->count - 1], layout.center + Vec2{100.0f, 0.0f}, 0.01f));
        const std::optional<ith::GizmoRingSweep> more =
            ith::sweepGizmoRing(camera, kImage, grab, ith::kTwoPi + ith::kHalfPi);
        REQUIRE(more.has_value());
        REQUIRE(more->count >= 2);
        CHECK(same(more->points[more->count - 1], layout.center + Vec2{-100.0f, 0.0f}, 0.05f));

        // A tiny angle still has two points; none and whole turns have none; a bad angle no arc.
        const std::optional<ith::GizmoRingSweep> tiny = ith::sweepGizmoRing(camera, kImage, grab, 0.001f);
        REQUIRE(tiny.has_value());
        CHECK(tiny->count == 2);
        for (const float whole : {0.0f, -2.0f * ith::kTwoPi}) {
            const std::optional<ith::GizmoRingSweep> none = ith::sweepGizmoRing(camera, kImage, grab, whole);
            REQUIRE(none.has_value());
            CHECK(none->count == 0);
            CHECK(same(none->center, layout.center));
        }
        CHECK_FALSE(ith::sweepGizmoRing(camera, kImage, grab, std::nanf("")).has_value());
        // Almost a full turn: every point of the array.
        const std::optional<ith::GizmoRingSweep> full = ith::sweepGizmoRing(camera, kImage, grab, ith::kTwoPi - 0.01f);
        REQUIRE(full.has_value());
        CHECK(full->count == kGizmoRingPoints + 1);
    }

    // Regression: the release counts a whole turn within a tolerance, and so must the arc, or snapped
    // steps that add up to a turn a hair short in float fill nearly the whole disc.
    TEST_CASE("no swept arc for a whole turn that float misses by a hair") {
        const EditorCamera camera = cameraAt(Vec3{0.0f, 0.0f, 5.0f});
        const GizmoRingLayout layout = layoutOf(camera);
        const GizmoRingGrab grab = grabAt(camera, layout, GizmoHandle::Z, layout.center + Vec2{0.0f, -100.0f});
        const auto points = [&](float angle) {
            const std::optional<ith::GizmoRingSweep> sweep = ith::sweepGizmoRing(camera, kImage, grab, angle);
            REQUIRE(sweep.has_value());
            return sweep->count;
        };

        // One float below a turn, and a little either side of one, both ways round.
        for (const float angle : {std::nextafter(ith::kTwoPi, 0.0f), ith::kTwoPi - 5e-5f, ith::kTwoPi + 5e-5f}) {
            CAPTURE(angle);
            CHECK(points(angle) == 0);
            CHECK(points(-angle) == 0);
        }
        // Snapped steps adding up to one, two and three turns.
        for (const int degrees : {1, 2, 3, 4, 5, 6, 8, 9, 10, 12, 15, 18, 20, 24, 30, 36, 40, 45, 60, 72, 90, 120}) {
            const float step = glm::radians(static_cast<float>(degrees));
            for (const int turns : {1, 2, 3}) {
                CAPTURE(degrees);
                CAPTURE(turns);
                const float angle = ith::snapGizmoAngle(static_cast<float>(turns) * ith::kTwoPi, step);
                CHECK(points(angle) == 0);
                CHECK(points(-angle) == 0);
            }
        }
    }
}
