#pragma once

// The axis triad of a viewport, without any UI: where the world's X, Y and Z axes point on the
// screen for a camera, and the order to draw them in. The Viewport panel draws it in a corner of
// the image, so the user sees which way the camera looks (+Y up, ADR-0006).
//
//   for (const ith::AxisTriadArm& arm : ith::axisTriad(state.camera)) { // far ones first
//       drawLine(centre, centre + arm.direction * length, colorOf(arm.axis));
//   }
//
// Pure math: may be called from any thread.

#include "ith/editor_core/EditorCamera.h"
#include "ith/math/Types.h"

#include <array>
#include <cstddef>

namespace ith {

// One world axis as a camera sees it: a direction only, without perspective or position.
struct AxisTriadArm {
    // The world axis: 0 = +X, 1 = +Y, 2 = +Z.
    std::size_t axis = 0;
    // The axis on the screen, right and down positive. Its length is 1 for an axis across the view
    // and 0 for one along it.
    Vec2 direction{0.0f};
    // How far the axis points toward the viewer: 1 straight at them, -1 straight away.
    float toViewer = 0.0f;
};

// The three world axes as `camera` sees them, in drawing order: the one pointing farthest away
// first, so nearer arms are drawn over farther ones; equal ones keep the order X, Y, Z.
// `camera.pitch` must be in the clamp range maintained by updateCamera, as for viewMatrix.
[[nodiscard]] std::array<AxisTriadArm, 3> axisTriad(const EditorCamera& camera) noexcept;

} // namespace ith
