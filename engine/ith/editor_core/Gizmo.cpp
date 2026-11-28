#include "ith/editor_core/Gizmo.h"

#include "ith/foundation/Assert.h"
#include "ith/math/Math.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>

namespace ith {

namespace {

// A ray within this sine of parallel to an axis, or of lying in a plane, grabs no point: about half a
// degree. Smaller than kGizmoHiddenFacing, so a grabbable handle always grabs at its press.
constexpr float kParallelSine = 0.01f;

// A Gram-Schmidt step shorter than this collapses a direction.
constexpr float kDegenerateLength = 1e-12f;

// The camera's axes in world space.
struct Basis {
    Vec3 right;
    Vec3 up;
    Vec3 forward;
};

Basis basisOf(const EditorCamera& camera) noexcept {
    const Mat4 view = viewMatrix(camera);
    // The rows of the view matrix's rotation (glm is column-major).
    const Vec3 right{view[0][0], view[1][0], view[2][0]};
    const Vec3 up{view[0][1], view[1][1], view[2][1]};
    const Vec3 back{view[0][2], view[1][2], view[2][2]};
    return {.right = right, .up = up, .forward = -back};
}

// The tangents of half the horizontal and vertical angles of the view (ADR-0046).
Vec2 halfTangents(const EditorCamera& camera, Vec2 imageSize) noexcept {
    const float tanX = std::tan(0.5f * camera.fovX);
    return {tanX, tanX * imageSize.y / imageSize.x};
}

std::optional<Vec2> project(const EditorCamera& camera, const Basis& basis, Vec2 tangents, Vec2 imageSize,
                            const Vec3& point) noexcept {
    const Vec3 offset = point - camera.position;
    const float depth = glm::dot(offset, basis.forward);
    if (!(depth >= kViewportNearPlane)) {
        return std::nullopt;
    }
    const float x = glm::dot(offset, basis.right) / (depth * tangents.x);
    const float y = glm::dot(offset, basis.up) / (depth * tangents.y);
    return Vec2{(x + 1.0f) * 0.5f * imageSize.x, (1.0f - y) * 0.5f * imageSize.y};
}

// 0 at kGizmoHiddenFacing or less, 1 from kGizmoOpaqueFacing, linear between.
float opacityOf(float facing) noexcept {
    return std::clamp((facing - kGizmoHiddenFacing) / (kGizmoOpaqueFacing - kGizmoHiddenFacing), 0.0f, 1.0f);
}

float distanceToSegment(Vec2 point, Vec2 a, Vec2 b) noexcept {
    const Vec2 segment = b - a;
    const float length2 = glm::dot(segment, segment);
    const float t = length2 > 0.0f ? std::clamp(glm::dot(point - a, segment) / length2, 0.0f, 1.0f) : 0.0f;
    return glm::length(point - (a + segment * t));
}

float cross(Vec2 a, Vec2 b) noexcept {
    return a.x * b.y - a.y * b.x;
}

// Whether the convex quad `corners` (in order, either winding) with area contains `point`.
bool insideQuad(const std::array<Vec2, 4>& corners, Vec2 point) noexcept {
    const float area = cross(corners[2] - corners[0], corners[3] - corners[1]);
    if (std::abs(area) < 1.0f) {
        return false; // edge-on: no area to press
    }
    for (std::size_t edge = 0; edge < corners.size(); ++edge) {
        const Vec2 from = corners[edge];
        const Vec2 to = corners[(edge + 1) % corners.size()];
        if (cross(to - from, point - from) * area < 0.0f) {
            return false;
        }
    }
    return true;
}

// The visible axis a press at `pixel` grabs: of those whose line from the centre to its end is within
// `tolerance` pixels, or whose end has the pixel within `cubeHalf` pixels in x and y (0: no cube),
// the one whose line is nearest; None when there is none.
GizmoHandle nearestAxis(const GizmoLayout& layout, Vec2 pixel, float tolerance, float cubeHalf) noexcept {
    GizmoHandle best = GizmoHandle::None;
    float bestDistance = 0.0f;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (!(layout.axisOpacity[axis] > 0.0f)) {
            continue;
        }
        const float distance = distanceToSegment(pixel, layout.center, layout.axisEnds[axis]);
        const Vec2 fromEnd = glm::abs(pixel - layout.axisEnds[axis]);
        const bool inCube = cubeHalf > 0.0f && fromEnd.x <= cubeHalf && fromEnd.y <= cubeHalf;
        if ((distance <= tolerance || inCube) && (best == GizmoHandle::None || distance < bestDistance)) {
            best = gizmoAxisHandle(axis);
            bestDistance = distance;
        }
    }
    return best;
}

// The first visible plane square (XY, YZ, XZ) that contains `pixel`, or None.
GizmoHandle planeAt(const GizmoLayout& layout, Vec2 pixel) noexcept {
    for (std::size_t plane = 0; plane < 3; ++plane) {
        if (layout.planeOpacity[plane] > 0.0f && insideQuad(layout.planes[plane], pixel)) {
            return gizmoPlaneHandle(plane);
        }
    }
    return GizmoHandle::None;
}

// The index of the axis normal to plane `plane`.
std::size_t normalOf(std::size_t plane) noexcept {
    const std::array<std::size_t, 2> axes = gizmoPlaneAxes(plane);
    return 3 - axes[0] - axes[1];
}

// The angle between two of a ring's points.
constexpr float kRingStep = kTwoPi / static_cast<float>(kGizmoRingPoints);

// How far a ring point's offset from the pivot may lie behind the plane facing the camera, as a
// fraction of the ring's radius, and still count as front: a ring facing the camera lies in that
// plane, and rounding must not push half of it to the back.
constexpr float kFrontSlack = 1e-4f;

// The world step along a ring's tangent, as a fraction of its radius, that the grab projects to find
// the tangent's direction on screen; a step that moves less than kMinTangentPixels on screen gives no
// direction. A scale handle's screen direction shorter than kMinTangentPixels gives none either.
constexpr float kTangentStep = 0.01f;
constexpr float kMinTangentPixels = 1e-6f;

// How far below the scale snapping's minimum a grid factor may compute and still count as on it:
// above float's rounding of factors near 1, far below any step a user would set.
constexpr float kFloorTolerance = 1e-5f;

// The offset from the pivot of ring `axis`'s point at `angle`, for a ring `radius` large.
Vec3 ringOffset(const GizmoFrame& frame, std::size_t axis, float radius, float angle) noexcept {
    const std::array<std::size_t, 2> axes = gizmoRingAxes(axis);
    return radius * (std::cos(angle) * frame.axes[axes[0]] + std::sin(angle) * frame.axes[axes[1]]);
}

// Segments of a ring whose distances to a press differ by at most this many pixels are as near: the
// one nearer the camera is taken (a ring seen edge-on overlaps its near and far arcs on screen).
constexpr float kTiePixels = 1.0f;

// The point to grab for `pixel` on ring `axis`'s Grabbable segments: the segment, how far along it
// (0 to 1), and the ring's distance to the pixel (the nearest segment's); std::nullopt when the ring
// has no Grabbable segment at a finite distance. Of the segments within kTiePixels of the nearest,
// the one nearer the camera (GizmoRingLayout::nearness) is taken.
struct RingPoint {
    std::size_t segment = 0;
    float along = 0.0f;
    float distance = 0.0f;
};

std::optional<RingPoint> nearestOnRing(const GizmoRingLayout& layout, std::size_t axis, Vec2 pixel) noexcept {
    std::array<float, kGizmoRingPoints> distances{};
    std::array<float, kGizmoRingPoints> alongs{};
    std::optional<float> nearest;
    const std::array<Vec2, kGizmoRingPoints>& points = layout.points[axis];
    for (std::size_t segment = 0; segment < kGizmoRingPoints; ++segment) {
        distances[segment] = std::numeric_limits<float>::infinity();
        if (layout.parts[axis][segment] != GizmoRingPart::Grabbable) {
            continue;
        }
        const Vec2 a = points[segment];
        const Vec2 b = points[(segment + 1) % kGizmoRingPoints];
        const Vec2 edge = b - a;
        const float length2 = glm::dot(edge, edge);
        const float along = length2 > 0.0f ? std::clamp(glm::dot(pixel - a, edge) / length2, 0.0f, 1.0f) : 0.0f;
        const float distance = glm::length(pixel - (a + edge * along));
        if (!std::isfinite(distance)) {
            continue;
        }
        distances[segment] = distance;
        alongs[segment] = along;
        if (!nearest.has_value() || distance < *nearest) {
            nearest = distance;
        }
    }
    if (!nearest.has_value()) {
        return std::nullopt;
    }
    std::optional<RingPoint> best;
    for (std::size_t segment = 0; segment < kGizmoRingPoints; ++segment) {
        if (distances[segment] <= *nearest + kTiePixels &&
            (!best.has_value() || layout.nearness[axis][segment] > layout.nearness[axis][best->segment])) {
            best = RingPoint{.segment = segment, .along = alongs[segment], .distance = *nearest};
        }
    }
    return best;
}

} // namespace

bool hasImageArea(Vec2 imageSize) noexcept {
    return imageSize.x > 0.0f && imageSize.y > 0.0f && std::isfinite(imageSize.x) && std::isfinite(imageSize.y);
}

GizmoFrame gizmoFrame(const Mat4& world, GizmoSpace space) noexcept {
    GizmoFrame frame;
    frame.origin = Vec3(world[3]);
    if (space == GizmoSpace::World) {
        return frame;
    }
    // Gram-Schmidt on the matrix's columns: rotation only, scale and shear dropped.
    std::array<Vec3, 3> axes{Vec3(world[0]), Vec3(world[1]), Vec3(world[2])};
    for (std::size_t index = 0; index < axes.size(); ++index) {
        for (std::size_t before = 0; before < index; ++before) {
            axes[index] -= glm::dot(axes[index], axes[before]) * axes[before];
        }
        const float length = glm::length(axes[index]);
        if (!(length > kDegenerateLength) || !std::isfinite(length)) {
            return frame; // a collapsed direction: the world's axes
        }
        axes[index] /= length;
    }
    frame.axes = axes;
    return frame;
}

Ray pickRay(const EditorCamera& camera, Vec2 imageSize, Vec2 pixel) noexcept {
    const Basis basis = basisOf(camera);
    const bool area = hasImageArea(imageSize);
    ITH_ASSERT_MSG(area, "a pick ray needs an image with area");
    if (!area) {
        return {.origin = camera.position, .direction = basis.forward};
    }
    const Vec2 tangents = halfTangents(camera, imageSize);
    const float x = 2.0f * pixel.x / imageSize.x - 1.0f;
    const float y = 1.0f - 2.0f * pixel.y / imageSize.y;
    const Vec3 direction = basis.forward + basis.right * (x * tangents.x) + basis.up * (y * tangents.y);
    return {.origin = camera.position, .direction = glm::normalize(direction)};
}

std::optional<Vec2> projectToImage(const EditorCamera& camera, Vec2 imageSize, const Vec3& point) noexcept {
    if (!hasImageArea(imageSize)) {
        return std::nullopt;
    }
    return project(camera, basisOf(camera), halfTangents(camera, imageSize), imageSize, point);
}

std::optional<float> closestOnAxis(const Ray& ray, const Vec3& origin, const Vec3& axis) noexcept {
    // The closest points of the lines ray.origin + s * d and origin + t * axis.
    const Vec3 offset = ray.origin - origin;
    const float cosine = glm::dot(ray.direction, axis);
    const float sine2 = 1.0f - cosine * cosine;
    if (!(sine2 >= kParallelSine * kParallelSine)) {
        return std::nullopt;
    }
    const float alongRay = glm::dot(ray.direction, offset);
    const float alongAxis = glm::dot(axis, offset);
    const float s = (cosine * alongAxis - alongRay) / sine2;
    if (!(s > 0.0f)) {
        return std::nullopt;
    }
    return (alongAxis - cosine * alongRay) / sine2;
}

std::optional<Vec3> closestOnPlane(const Ray& ray, const Vec3& origin, const Vec3& normal) noexcept {
    const float facing = glm::dot(ray.direction, normal);
    if (!(std::abs(facing) >= kParallelSine)) {
        return std::nullopt;
    }
    const float s = glm::dot(origin - ray.origin, normal) / facing;
    if (!(s > 0.0f)) {
        return std::nullopt;
    }
    return ray.at(s);
}

std::array<std::size_t, 2> gizmoPlaneAxes(std::size_t plane) noexcept {
    ITH_ASSERT_MSG(plane < 3, "the gizmo has three planes");
    switch (plane) {
        case 1:
            return {1, 2};
        case 2:
            return {0, 2};
        default:
            return {0, 1};
    }
}

GizmoHandle gizmoAxisHandle(std::size_t axis) noexcept {
    constexpr std::array<GizmoHandle, 3> kAxes{GizmoHandle::X, GizmoHandle::Y, GizmoHandle::Z};
    ITH_ASSERT_MSG(axis < kAxes.size(), "the gizmo has three axes");
    return axis < kAxes.size() ? kAxes[axis] : GizmoHandle::None;
}

GizmoHandle gizmoPlaneHandle(std::size_t plane) noexcept {
    constexpr std::array<GizmoHandle, 3> kPlanes{GizmoHandle::XY, GizmoHandle::YZ, GizmoHandle::XZ};
    ITH_ASSERT_MSG(plane < kPlanes.size(), "the gizmo has three planes");
    return plane < kPlanes.size() ? kPlanes[plane] : GizmoHandle::None;
}

std::optional<std::size_t> gizmoAxisOf(GizmoHandle handle) noexcept {
    switch (handle) {
        case GizmoHandle::X:
            return 0;
        case GizmoHandle::Y:
            return 1;
        case GizmoHandle::Z:
            return 2;
        default:
            return std::nullopt;
    }
}

std::optional<std::size_t> gizmoPlaneOf(GizmoHandle handle) noexcept {
    switch (handle) {
        case GizmoHandle::XY:
            return 0;
        case GizmoHandle::YZ:
            return 1;
        case GizmoHandle::XZ:
            return 2;
        default:
            return std::nullopt;
    }
}

std::optional<GizmoLayout> layoutGizmo(const EditorCamera& camera, Vec2 imageSize, const GizmoFrame& frame,
                                       float arrowPixels) noexcept {
    const bool validLength = std::isfinite(arrowPixels) && arrowPixels > 0.0f;
    ITH_ASSERT_MSG(validLength, "the gizmo's arrow length must be finite and positive");
    if (!validLength || !hasImageArea(imageSize)) {
        return std::nullopt;
    }
    const Basis basis = basisOf(camera);
    const Vec2 tangents = halfTangents(camera, imageSize);
    const std::optional<Vec2> center = project(camera, basis, tangents, imageSize, frame.origin);
    if (!center.has_value()) {
        return std::nullopt;
    }
    // The world length that shows arrowPixels long at the origin's depth: pixels per metre there are
    // the focal length (half the width over tanX) over the depth.
    const Vec3 toOrigin = frame.origin - camera.position;
    const float depth = glm::dot(toOrigin, basis.forward);
    const float length = arrowPixels * depth * tangents.x / (0.5f * imageSize.x);
    const Vec3 view = glm::normalize(toOrigin);

    GizmoLayout layout;
    layout.center = *center;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const std::optional<Vec2> tip =
            project(camera, basis, tangents, imageSize, frame.origin + frame.axes[axis] * length);
        layout.axisEnds[axis] = tip.value_or(*center);
        layout.axisOpacity[axis] = tip.has_value() ? opacityOf(glm::length(glm::cross(frame.axes[axis], view))) : 0.0f;
    }
    const float inner = kGizmoPlaneOffset * length;
    const float outer = (kGizmoPlaneOffset + kGizmoPlaneSize) * length;
    for (std::size_t plane = 0; plane < 3; ++plane) {
        const std::array<std::size_t, 2> axes = gizmoPlaneAxes(plane);
        const Vec3 a = frame.axes[axes[0]];
        const Vec3 b = frame.axes[axes[1]];
        const std::array<Vec3, 4> corners{frame.origin + a * inner + b * inner, frame.origin + a * outer + b * inner,
                                          frame.origin + a * outer + b * outer, frame.origin + a * inner + b * outer};
        bool visible = true;
        for (std::size_t corner = 0; corner < corners.size(); ++corner) {
            const std::optional<Vec2> pixel = project(camera, basis, tangents, imageSize, corners[corner]);
            visible = visible && pixel.has_value();
            layout.planes[plane][corner] = pixel.value_or(*center);
        }
        const float facing = std::abs(glm::dot(frame.axes[normalOf(plane)], view));
        layout.planeOpacity[plane] = visible ? opacityOf(facing) : 0.0f;
    }
    return layout;
}

GizmoHandle hitGizmo(const GizmoLayout& layout, Vec2 pixel, float tolerance) noexcept {
    // Every arrow starts at the centre: there no axis is nearer than another, and the centre handle
    // is follow-up work, so a press there grabs nothing and a click on the pivot still picks.
    if (glm::length(pixel - layout.center) <= tolerance) {
        return GizmoHandle::None;
    }
    const GizmoHandle axis = nearestAxis(layout, pixel, tolerance, 0.0f);
    return axis != GizmoHandle::None ? axis : planeAt(layout, pixel);
}

std::optional<GizmoGrab> grabGizmo(GizmoHandle handle, const GizmoFrame& frame, const Ray& ray) noexcept {
    GizmoGrab grab{.handle = handle,
                   .frame = frame,
                   .start = frame.origin,
                   .reach = kGizmoMaxReach * glm::length(frame.origin - ray.origin)};
    if (const std::optional<std::size_t> axis = gizmoAxisOf(handle)) {
        const std::optional<float> t = closestOnAxis(ray, frame.origin, frame.axes[*axis]);
        if (!t.has_value()) {
            return std::nullopt;
        }
        grab.start = frame.origin + frame.axes[*axis] * *t;
        return grab;
    }
    if (const std::optional<std::size_t> plane = gizmoPlaneOf(handle)) {
        const std::optional<Vec3> point = closestOnPlane(ray, frame.origin, frame.axes[normalOf(*plane)]);
        if (!point.has_value()) {
            return std::nullopt;
        }
        grab.start = *point;
        return grab;
    }
    return std::nullopt;
}

std::optional<Vec3> dragGizmo(const GizmoGrab& grab, const Ray& ray) noexcept {
    std::optional<Vec3> point;
    if (const std::optional<std::size_t> axis = gizmoAxisOf(grab.handle)) {
        const Vec3 direction = grab.frame.axes[*axis];
        if (const std::optional<float> t = closestOnAxis(ray, grab.frame.origin, direction)) {
            point = grab.frame.origin + direction * *t;
        }
    } else if (const std::optional<std::size_t> plane = gizmoPlaneOf(grab.handle)) {
        point = closestOnPlane(ray, grab.frame.origin, grab.frame.axes[normalOf(*plane)]);
    }
    if (!point.has_value()) {
        return std::nullopt;
    }
    Vec3 delta = *point - grab.start;
    const float length = glm::length(delta);
    if (length > grab.reach) {
        delta *= grab.reach / length;
    }
    return delta;
}

Vec3 snapGizmo(const Vec3& delta, const GizmoFrame& frame, float step) noexcept {
    const bool valid = std::isfinite(step) && step > 0.0f;
    ITH_ASSERT_MSG(valid, "the snapping step must be finite and positive");
    if (!valid) {
        return delta;
    }
    Vec3 snapped{0.0f};
    for (const Vec3& axis : frame.axes) {
        snapped += axis * (std::round(glm::dot(delta, axis) / step) * step);
    }
    return snapped;
}

std::array<std::size_t, 2> gizmoRingAxes(std::size_t axis) noexcept {
    ITH_ASSERT_MSG(axis < 3, "the gizmo has three rings");
    const std::size_t ring = axis < 3 ? axis : 0;
    return {(ring + 1) % 3, (ring + 2) % 3};
}

std::optional<GizmoRingLayout> layoutGizmoRings(const EditorCamera& camera, Vec2 imageSize, const GizmoFrame& frame,
                                                float radiusPixels) noexcept {
    const bool validRadius = std::isfinite(radiusPixels) && radiusPixels > 0.0f;
    ITH_ASSERT_MSG(validRadius, "the gizmo's ring radius must be finite and positive");
    if (!validRadius || !hasImageArea(imageSize)) {
        return std::nullopt;
    }
    const Basis basis = basisOf(camera);
    const Vec2 tangents = halfTangents(camera, imageSize);
    const std::optional<Vec2> center = project(camera, basis, tangents, imageSize, frame.origin);
    if (!center.has_value()) {
        return std::nullopt;
    }
    // As layoutGizmo's arrow: the world length that shows radiusPixels large at the pivot's depth.
    const Vec3 toCamera = camera.position - frame.origin;
    const float depth = glm::dot(-toCamera, basis.forward);
    const float radius = radiusPixels * depth * tangents.x / (0.5f * imageSize.x);
    if (!(radius > 0.0f) || !std::isfinite(radius)) {
        return std::nullopt;
    }
    const float frontLimit = -kFrontSlack * radius * glm::length(toCamera);
    const Vec3 toCameraUnit = glm::normalize(toCamera);

    GizmoRingLayout layout;
    layout.center = *center;
    layout.radiusPixels = radiusPixels;
    layout.radius = radius;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        std::array<bool, kGizmoRingPoints> shown{};
        for (std::size_t point = 0; point < kGizmoRingPoints; ++point) {
            const Vec3 offset = ringOffset(frame, axis, radius, kRingStep * static_cast<float>(point));
            const std::optional<Vec2> pixel = project(camera, basis, tangents, imageSize, frame.origin + offset);
            shown[point] = pixel.has_value();
            layout.points[axis][point] = pixel.value_or(*center);
        }
        for (std::size_t segment = 0; segment < kGizmoRingPoints; ++segment) {
            GizmoRingPart& part = layout.parts[axis][segment];
            if (!shown[segment] || !shown[(segment + 1) % kGizmoRingPoints]) {
                part = GizmoRingPart::Hidden;
                continue;
            }
            // The segment's middle on the ring, and its tangent there (unit length).
            const float angle = kRingStep * (static_cast<float>(segment) + 0.5f);
            const Vec3 offset = ringOffset(frame, axis, radius, angle);
            layout.nearness[axis][segment] = glm::dot(offset, toCameraUnit) / radius;
            if (glm::dot(offset, toCamera) < frontLimit) {
                part = GizmoRingPart::Back;
                continue;
            }
            const Vec3 tangent = glm::cross(frame.axes[axis], offset) / radius;
            const Vec3 view = glm::normalize(frame.origin + offset - camera.position);
            part = glm::length(glm::cross(tangent, view)) > kGizmoHiddenFacing ? GizmoRingPart::Grabbable
                                                                               : GizmoRingPart::Front;
        }
    }
    return layout;
}

GizmoHandle hitGizmoRings(const GizmoRingLayout& layout, Vec2 pixel, float tolerance) noexcept {
    // The pivot picks, as with the translate gizmo; a ring seen edge-on crosses it.
    if (glm::length(pixel - layout.center) <= tolerance) {
        return GizmoHandle::None;
    }
    GizmoHandle best = GizmoHandle::None;
    float bestDistance = 0.0f;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const std::optional<RingPoint> nearest = nearestOnRing(layout, axis, pixel);
        if (nearest.has_value() && nearest->distance <= tolerance &&
            (best == GizmoHandle::None || nearest->distance < bestDistance)) {
            best = gizmoAxisHandle(axis);
            bestDistance = nearest->distance;
        }
    }
    return best;
}

std::optional<GizmoRingGrab> grabGizmoRing(const EditorCamera& camera, Vec2 imageSize, const GizmoFrame& frame,
                                           const GizmoRingLayout& layout, GizmoHandle handle, Vec2 pixel) noexcept {
    const std::optional<std::size_t> axis = gizmoAxisOf(handle);
    if (!axis.has_value() || !hasImageArea(imageSize)) {
        return std::nullopt;
    }
    const std::optional<RingPoint> nearest = nearestOnRing(layout, *axis, pixel);
    if (!nearest.has_value()) {
        return std::nullopt;
    }
    const float angle = kRingStep * (static_cast<float>(nearest->segment) + nearest->along);
    const Vec3 offset = ringOffset(frame, *axis, layout.radius, angle);
    const Vec3 point = frame.origin + offset;
    const Vec3 step = glm::cross(frame.axes[*axis], offset) * kTangentStep;
    const Basis basis = basisOf(camera);
    const Vec2 tangents = halfTangents(camera, imageSize);
    const std::optional<Vec2> from = project(camera, basis, tangents, imageSize, point);
    const std::optional<Vec2> to = project(camera, basis, tangents, imageSize, point + step);
    if (!from.has_value() || !to.has_value()) {
        return std::nullopt;
    }
    const Vec2 moved = *to - *from;
    const float length = glm::length(moved);
    if (!(length > kMinTangentPixels) || !std::isfinite(length)) {
        return std::nullopt;
    }
    return GizmoRingGrab{.handle = handle,
                         .frame = frame,
                         .axis = frame.axes[*axis],
                         .point = point,
                         .pixel = pixel,
                         .tangent = moved / length,
                         .radiusPixels = layout.radiusPixels};
}

float dragGizmoRing(const GizmoRingGrab& grab, Vec2 pixel) noexcept {
    return glm::dot(pixel - grab.pixel, grab.tangent) / grab.radiusPixels;
}

float snapGizmoAngle(float angle, float step) noexcept {
    const bool valid = std::isfinite(step) && step > 0.0f;
    ITH_ASSERT_MSG(valid, "the snapping step must be finite and positive");
    if (!valid) {
        return angle;
    }
    return std::round(angle / step) * step;
}

bool isWholeGizmoTurn(float angle) noexcept {
    constexpr float kTolerance = 1e-4f; // radians
    const float rest = std::fmod(std::abs(angle), kTwoPi);
    return rest <= kTolerance || kTwoPi - rest <= kTolerance;
}

std::optional<GizmoRingSweep> sweepGizmoRing(const EditorCamera& camera, Vec2 imageSize, const GizmoRingGrab& grab,
                                             float angle) noexcept {
    if (!std::isfinite(angle) || !hasImageArea(imageSize)) {
        return std::nullopt;
    }
    const Basis basis = basisOf(camera);
    const Vec2 tangents = halfTangents(camera, imageSize);
    const std::optional<Vec2> center = project(camera, basis, tangents, imageSize, grab.frame.origin);
    if (!center.has_value()) {
        return std::nullopt;
    }
    GizmoRingSweep sweep;
    sweep.center = *center;
    if (isWholeGizmoTurn(angle)) {
        return sweep;
    }
    const float swept = std::fmod(angle, kTwoPi);
    // At least one step, at most kGizmoRingPoints: |swept| is below a full turn.
    const std::size_t steps =
        std::clamp(static_cast<std::size_t>(std::ceil(std::abs(swept) / kRingStep)), std::size_t{1}, kGizmoRingPoints);
    const Vec3 offset = grab.point - grab.frame.origin;
    for (std::size_t index = 0; index <= steps; ++index) {
        const Quat turn = glm::angleAxis(swept * static_cast<float>(index) / static_cast<float>(steps), grab.axis);
        const std::optional<Vec2> pixel =
            project(camera, basis, tangents, imageSize, grab.frame.origin + turn * offset);
        if (!pixel.has_value()) {
            return std::nullopt;
        }
        sweep.points[index] = *pixel;
    }
    sweep.count = steps + 1;
    return sweep;
}

std::optional<GizmoScaleLayout> layoutGizmoScale(const EditorCamera& camera, Vec2 imageSize, const GizmoFrame& frame,
                                                 float arrowPixels) noexcept {
    const bool validLength = std::isfinite(arrowPixels) && arrowPixels > 0.0f;
    ITH_ASSERT_MSG(validLength, "the gizmo's arrow length must be finite and positive");
    if (!validLength) {
        return std::nullopt;
    }
    const std::optional<GizmoLayout> handles = layoutGizmo(camera, imageSize, frame, arrowPixels);
    if (!handles.has_value()) {
        return std::nullopt;
    }
    const float points = arrowPixels / kGizmoArrowLength; // pixels per logical point
    return GizmoScaleLayout{.handles = *handles,
                            .arrowPixels = arrowPixels,
                            .cubeHalfPixels = kGizmoCubeHalfSize * points,
                            .centerHalfPixels = kGizmoCenterHalfSize * points};
}

GizmoHandle hitGizmoScale(const GizmoScaleLayout& layout, Vec2 pixel, float tolerance) noexcept {
    const GizmoLayout& handles = layout.handles;
    // The centre square first: in the Scale tool the pivot scales instead of picking.
    const Vec2 fromCenter = glm::abs(pixel - handles.center);
    if (fromCenter.x <= layout.centerHalfPixels && fromCenter.y <= layout.centerHalfPixels) {
        return GizmoHandle::Center;
    }
    const GizmoHandle axis = nearestAxis(handles, pixel, tolerance, layout.cubeHalfPixels);
    return axis != GizmoHandle::None ? axis : planeAt(handles, pixel);
}

std::optional<GizmoScaleGrab> grabGizmoScale(const GizmoScaleLayout& layout, const GizmoFrame& frame,
                                             GizmoHandle handle, Vec2 pixel) noexcept {
    const GizmoLayout& handles = layout.handles;
    Vec2 direction{0.0f};
    if (handle == GizmoHandle::Center) {
        direction = Vec2{1.0f, -1.0f}; // up and right on screen: image y points down
    } else if (const std::optional<std::size_t> axis = gizmoAxisOf(handle)) {
        direction = handles.axisEnds[*axis] - handles.center;
    } else if (const std::optional<std::size_t> plane = gizmoPlaneOf(handle)) {
        // Toward the square's centre as projected: where its diagonals cross on screen (projection
        // keeps lines straight; the corners' average is off under perspective).
        const std::array<Vec2, 4>& corners = handles.planes[*plane];
        const Vec2 first = corners[2] - corners[0];
        const Vec2 second = corners[3] - corners[1];
        const float denominator = cross(first, second);
        if (!(std::abs(denominator) > kMinTangentPixels)) {
            return std::nullopt; // edge-on: no centre to aim at
        }
        direction = corners[0] + first * (cross(corners[1] - corners[0], second) / denominator) - handles.center;
    } else {
        return std::nullopt;
    }
    const float length = glm::length(direction);
    if (!(length > kMinTangentPixels) || !std::isfinite(length) || !(layout.arrowPixels > 0.0f)) {
        return std::nullopt;
    }
    return GizmoScaleGrab{.handle = handle,
                          .frame = frame,
                          .pixel = pixel,
                          .direction = direction / length,
                          .arrowPixels = layout.arrowPixels};
}

float dragGizmoScale(const GizmoScaleGrab& grab, Vec2 pixel) noexcept {
    const float factor = 1.0f + glm::dot(pixel - grab.pixel, grab.direction) / grab.arrowPixels;
    return std::isfinite(factor) ? std::max(factor, kGizmoMinScaleFactor) : factor;
}

float snapGizmoScale(float factor, float step) noexcept {
    const bool valid = std::isfinite(step) && step > 0.0f;
    ITH_ASSERT_MSG(valid, "the snapping step must be finite and positive");
    if (!valid) {
        return factor;
    }
    // Relative to the press: 1 plus a whole number of steps.
    const float snapped = 1.0f + std::round((factor - 1.0f) / step) * step;
    if (snapped >= kGizmoMinScaleFactor || !std::isfinite(snapped)) {
        return snapped;
    }
    // The smallest step of the same grid at or above the minimum. The tolerance keeps a grid point that
    // lies on the minimum, which float arithmetic misses by a hair, from counting as below it.
    const float steps = std::ceil((kGizmoMinScaleFactor - 1.0f - kFloorTolerance) / step);
    return std::max(1.0f + steps * step, kGizmoMinScaleFactor);
}

Vec3 gizmoScaleFactors(GizmoHandle handle, float factor) noexcept {
    if (handle == GizmoHandle::Center) {
        return Vec3(factor);
    }
    Vec3 factors(1.0f);
    if (const std::optional<std::size_t> axis = gizmoAxisOf(handle)) {
        factors[static_cast<glm::length_t>(*axis)] = factor;
    } else if (const std::optional<std::size_t> plane = gizmoPlaneOf(handle)) {
        for (const std::size_t each : gizmoPlaneAxes(*plane)) {
            factors[static_cast<glm::length_t>(each)] = factor;
        }
    }
    return factors;
}

} // namespace ith
