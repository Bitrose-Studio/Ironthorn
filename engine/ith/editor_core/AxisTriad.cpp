#include "ith/editor_core/AxisTriad.h"

#include <algorithm>
#include <utility>

namespace ith {

std::array<AxisTriadArm, 3> axisTriad(const EditorCamera& camera) noexcept {
    // The view matrix's columns are the world axes in view space: X right, Y up, Z toward the viewer.
    const Mat4 view = viewMatrix(camera);
    std::array<AxisTriadArm, 3> arms;
    for (std::size_t axis = 0; axis < arms.size(); ++axis) {
        const Vec3 seen(view[static_cast<glm::length_t>(axis)]);
        arms[axis] = {.axis = axis, .direction = Vec2{seen.x, -seen.y}, .toViewer = seen.z};
    }
    // Farthest first; equal arms in axis order.
    std::ranges::sort(arms, {}, [](const AxisTriadArm& arm) { return std::pair{arm.toViewer, arm.axis}; });
    return arms;
}

} // namespace ith
