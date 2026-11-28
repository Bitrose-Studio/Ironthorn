// The gizmo benchmark (ADR-0055 rule 21): the layout and hit test of each tool's gizmo, as a viewport
// runs them at most once per frame, on the lowest tier's 1280 x 800 image. Report-only: the ADR sets
// no target beyond "microseconds, far below a frame". Run on a Release build, by hand or as the CTest
// `gizmo_benchmark` (label "benchmark", excluded from normal test runs). It prints numbers and always
// exits with 0.
//
//   cmake --build build/windows --config Release --target ith_gizmo_benchmark
//   build/windows/bin/Release/ith_gizmo_benchmark
//
// Each sample times a batch of layouts, each followed by one hit test at a pixel that moves around
// the gizmo, so the hit test sees presses on rings, arrows, the inside and the outside. The times are
// medians of the samples, per layout and hit test.

#include "ith/editor_core/EditorCamera.h"
#include "ith/editor_core/Gizmo.h"
#include "ith/foundation/Stopwatch.h"
#include "ith/math/Types.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <utility>
#include <vector>

namespace {

using namespace ith;

constexpr int kSamples = 101;
constexpr int kBatch = 1000;
const Vec2 kImage{1280.0f, 800.0f};

double median(std::vector<double> samples) {
    std::ranges::sort(samples);
    return samples[samples.size() / 2];
}

// A pixel on a circle of 0 to 150 pixels around the image's centre, by iteration.
Vec2 pressAt(int iteration) {
    const float angle = 0.37f * static_cast<float>(iteration);
    const float radius = static_cast<float>(iteration % 150);
    return 0.5f * kImage + radius * Vec2{std::cos(angle), std::sin(angle)};
}

// The median time of one layout plus one hit test, in microseconds; `hits` counts the presses that
// grabbed a handle, so the work can't be optimised away.
template <typename Run>
double measure(Run run, int& hits) {
    std::vector<double> samples;
    samples.reserve(kSamples);
    for (int sample = 0; sample < kSamples; ++sample) {
        const Stopwatch stopwatch;
        for (int iteration = 0; iteration < kBatch; ++iteration) {
            hits += run(iteration) != GizmoHandle::None ? 1 : 0;
        }
        samples.push_back(stopwatch.elapsedMilliseconds() * 1000.0 / kBatch);
    }
    return median(std::move(samples));
}

} // namespace

int main() {
    const EditorCamera camera; // the default camera, looking down at the origin
    const GizmoFrame frame;
    const float tolerance = kGizmoGrabTolerance;
    int hits = 0;

    const double translate = measure(
        [&](int iteration) {
            const std::optional<GizmoLayout> layout = layoutGizmo(camera, kImage, frame, kGizmoArrowLength);
            return layout.has_value() ? hitGizmo(*layout, pressAt(iteration), tolerance) : GizmoHandle::None;
        },
        hits);
    const double rotate = measure(
        [&](int iteration) {
            const std::optional<GizmoRingLayout> rings = layoutGizmoRings(camera, kImage, frame, kGizmoArrowLength);
            return rings.has_value() ? hitGizmoRings(*rings, pressAt(iteration), tolerance) : GizmoHandle::None;
        },
        hits);
    const double scale = measure(
        [&](int iteration) {
            const std::optional<GizmoScaleLayout> layout = layoutGizmoScale(camera, kImage, frame, kGizmoArrowLength);
            return layout.has_value() ? hitGizmoScale(*layout, pressAt(iteration), tolerance) : GizmoHandle::None;
        },
        hits);

    std::printf("Gizmo layout plus hit test, %.0f x %.0f image, median of %d batches of %d:\n", kImage.x, kImage.y,
                kSamples, kBatch);
    std::printf("  %-40s %8.3f us\n", "translate (arrows and planes)", translate);
    std::printf("  %-40s %8.3f us\n", "rotate (three rings of 64 points)", rotate);
    std::printf("  %-40s %8.3f us\n", "scale (centre, axes and planes)", scale);
    std::printf("  (%d presses grabbed a handle)\n", hits);
    return 0;
}
