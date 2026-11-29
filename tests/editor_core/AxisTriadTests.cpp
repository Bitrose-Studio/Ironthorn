// The viewport axis triad's math (AxisTriad.h): where +X, +Y and +Z point on the screen for cameras
// looking along the axes, down and from the default pose, and the far-to-near drawing order.

#include "ith/editor_core/AxisTriad.h"

#include "ith/math/Math.h"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstddef>

namespace {

using Arms = std::array<ith::AxisTriadArm, 3>;

ith::EditorCamera camera(float yaw, float pitch) {
    ith::EditorCamera result;
    result.yaw = yaw;
    result.pitch = pitch;
    return result;
}

ith::AxisTriadArm arm(const Arms& arms, std::size_t axis) {
    for (const ith::AxisTriadArm& found : arms) {
        if (found.axis == axis) {
            return found;
        }
    }
    FAIL("no arm for axis " << axis);
    return {};
}

void checkArm(const Arms& arms, std::size_t axis, ith::Vec2 direction, float toViewer) {
    CAPTURE(axis);
    const ith::AxisTriadArm found = arm(arms, axis);
    CHECK(std::abs(found.direction.x - direction.x) < 1e-5f);
    CHECK(std::abs(found.direction.y - direction.y) < 1e-5f);
    CHECK(std::abs(found.toViewer - toViewer) < 1e-5f);
}

constexpr std::size_t kX = 0;
constexpr std::size_t kY = 1;
constexpr std::size_t kZ = 2;

} // namespace

TEST_SUITE("editor_core.axis_triad") {
    TEST_CASE("looking along -Z: X right, Y up, Z at the viewer and drawn last") {
        const Arms arms = ith::axisTriad(camera(0.0f, 0.0f));
        // Screen directions are right and down positive: up is negative.
        checkArm(arms, kX, {1.0f, 0.0f}, 0.0f);
        checkArm(arms, kY, {0.0f, -1.0f}, 0.0f);
        checkArm(arms, kZ, {0.0f, 0.0f}, 1.0f);
        // X and Y are equally far: they keep their order.
        CHECK(arms[0].axis == kX);
        CHECK(arms[1].axis == kY);
        CHECK(arms[2].axis == kZ);
    }

    TEST_CASE("turned left to look along -X: Z goes left and X comes at the viewer") {
        const Arms arms = ith::axisTriad(camera(ith::kHalfPi, 0.0f));
        checkArm(arms, kX, {0.0f, 0.0f}, 1.0f);
        checkArm(arms, kY, {0.0f, -1.0f}, 0.0f);
        checkArm(arms, kZ, {-1.0f, 0.0f}, 0.0f);
        CHECK(arms[2].axis == kX);
    }

    TEST_CASE("looking along +Z: X goes left and Z away, drawn first") {
        const Arms arms = ith::axisTriad(camera(ith::kPi, 0.0f));
        checkArm(arms, kX, {-1.0f, 0.0f}, 0.0f);
        checkArm(arms, kZ, {0.0f, 0.0f}, -1.0f);
        CHECK(arms[0].axis == kZ);
    }

    TEST_CASE("looking almost straight down: Y comes at the viewer and Z points down the screen") {
        const float pitch = -ith::kHalfPi + 0.001f;
        const Arms arms = ith::axisTriad(camera(0.0f, pitch));
        checkArm(arms, kX, {1.0f, 0.0f}, 0.0f);
        checkArm(arms, kY, {0.0f, -std::cos(pitch)}, -std::sin(pitch));
        checkArm(arms, kZ, {0.0f, -std::sin(pitch)}, std::cos(pitch));
        CHECK(arm(arms, kZ).direction.y > 0.99f);
        CHECK(arms[2].axis == kY);
    }

    TEST_CASE("the default camera sees Y up, X to the right and Z to the left; arms are unit directions") {
        const ith::EditorCamera defaults;
        const Arms arms = ith::axisTriad(defaults);
        CHECK(arm(arms, kY).direction.y < -0.8f);
        CHECK(std::abs(arm(arms, kY).direction.x) < 1e-5f);
        CHECK(arm(arms, kX).direction.x > 0.6f);
        CHECK(arm(arms, kZ).direction.x < -0.6f);
        // From above and in the +X, +Z quadrant, every axis points somewhat at the viewer.
        for (const ith::AxisTriadArm& found : arms) {
            CHECK(found.toViewer > 0.0f);
        }
        for (const float yaw : {-3.0f, -1.2f, 0.3f, 2.2f}) {
            for (const float pitch : {-1.4f, -0.2f, 0.9f}) {
                CAPTURE(yaw);
                CAPTURE(pitch);
                const Arms turned = ith::axisTriad(camera(yaw, pitch));
                CHECK(turned[0].toViewer <= turned[1].toViewer);
                CHECK(turned[1].toViewer <= turned[2].toViewer);
                for (const ith::AxisTriadArm& found : turned) {
                    CHECK(glm::dot(found.direction, found.direction) + found.toViewer * found.toViewer ==
                          doctest::Approx(1.0f));
                }
            }
        }
    }
}
