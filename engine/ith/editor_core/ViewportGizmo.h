#pragma once

// The gizmo of a viewport, from the session (ADR-0042 rules 24 to 26; ADR-0055 rules 1 to 16): whether
// it shows, where, which tool's handles, and its drag as one transaction with a live preview
// (ADR-0037 rule 6, the Details pattern). The math is Gizmo.h's; the drawing is the editor UI's.
//
//   const float scale = window.displayScale();
//   if (const std::optional<ith::ViewportGizmo> gizmo = ith::viewportGizmo(session, state, scale)) {
//       const float tolerance = ith::kGizmoGrabTolerance * scale;
//       if (gizmo->tool == ith::ViewportTool::Translate) {
//           const ith::GizmoHandle handle = ith::hitGizmo(gizmo->layout, pixel, tolerance);
//           ith::Expected<ith::GizmoDrag> drag = ith::GizmoDrag::begin(
//               session, handle, gizmo->frame, ith::pickRay(state.camera, state.imageSize, pixel), /*duplicate=*/alt);
//           drag->preview(ray);   // whenever the pointer moved
//           drag->commit();       // on the release: one undo entry, "Translate"
//       } else if (gizmo->tool == ith::ViewportTool::Rotate) {
//           const ith::GizmoHandle ring = ith::hitGizmoRings(gizmo->rings, pixel, tolerance);
//           const std::optional<ith::GizmoRingGrab> grab =
//               ith::grabGizmoRing(state.camera, state.imageSize, gizmo->frame, gizmo->rings, ring, pixel);
//           ith::Expected<ith::GizmoDrag> drag = ith::GizmoDrag::beginRotate(session, *grab, alt);
//           drag->preview(pointerPixel); // whenever the pointer moved
//           drag->commit();              // one undo entry, "Rotate"
//       } else {
//           const ith::GizmoHandle cube = ith::hitGizmoScale(gizmo->scale, pixel, tolerance);
//           const std::optional<ith::GizmoScaleGrab> grab =
//               ith::grabGizmoScale(gizmo->scale, gizmo->frame, cube, pixel);
//           ith::Expected<ith::GizmoDrag> drag = ith::GizmoDrag::beginScale(session, *grab, alt);
//           drag->preview(pointerPixel); // whenever the pointer moved
//           drag->commit();              // one undo entry, "Scale"
//       }
//   }
//
// The viewport consumer (ViewportInput.h) runs the drag; tests may drive it directly. Main thread
// only, like the session.

#include "ith/editor_core/Gizmo.h"
#include "ith/editor_core/Transactions.h"
#include "ith/editor_core/Viewports.h"
#include "ith/foundation/Entity.h"
#include "ith/foundation/Expected.h"
#include "ith/foundation/Log.h"
#include "ith/math/Geometry.h"
#include "ith/math/Types.h"
#include "ith/reflection/PropertyPath.h"

#include <cstddef>
#include <optional>
#include <vector>

namespace ith {

class EditorSession;

// The gizmos' log category: drags that can't begin, refused previews, roots that can't move.
ITH_LOG_CATEGORY(Gizmo);

// What a rotate drag held in a viewport draws (ADR-0055 rule 9): only the dragged ring, in the
// theme's gizmoHovered, the swept arc filled from the grabbed point, and the angle next to the
// pointer.
struct ViewportGizmoRotation {
    // The dragged ring: X, Y or Z; its points are ViewportGizmo::rings's.
    GizmoHandle ring = GizmoHandle::None;
    // The swept arc (sweepGizmoRing); no points when it can't be drawn (a point behind the near
    // plane) or the angle is a whole number of turns.
    GizmoRingSweep sweep;
    // The angle last applied, in degrees: signed and unbounded, snapped when rotate snapping is on.
    float degrees = 0.0f;
    // The pointer the drag last previewed at, in image pixels (ViewportState::gizmoPointer): the
    // angle is drawn next to it. It can lie outside the image.
    Vec2 pointer{0.0f};
};

// What a scale drag held in a viewport draws (ADR-0055 rule 16): the dragged handle in the theme's
// gizmoHovered, and the factor next to the pointer.
struct ViewportGizmoScaling {
    // The dragged handle: an axis, a plane or Center.
    GizmoHandle handle = GizmoHandle::None;
    // The factor last applied (1 at the press), snapped when scale snapping is on; at least
    // kGizmoMinScaleFactor.
    float factor = 1.0f;
    // The pointer the drag last previewed at, in image pixels (ViewportState::gizmoPointer): the
    // factor is drawn next to it. It can lie outside the image.
    Vec2 pointer{0.0f};
};

// The gizmo a viewport shows: the tool's handles at its frame on the image.
struct ViewportGizmo {
    // Translate, Rotate or Scale.
    ViewportTool tool = ViewportTool::Translate;
    GizmoFrame frame;
    // The translate gizmo's arrows and planes; default (all hidden) for the other tools.
    GizmoLayout layout;
    // The rotate gizmo's rings; default (all Hidden) for the other tools.
    GizmoRingLayout rings;
    // The scale gizmo's axes, cubes, planes and centre; default (all hidden, sizes 0) for the other
    // tools.
    GizmoScaleLayout scale;
    // While a rotate drag is held in this viewport (ViewportState::gizmoDrag and gizmoRing): what it
    // draws. std::nullopt otherwise, and after Esc.
    std::optional<ViewportGizmoRotation> rotation;
    // While a scale drag is held in this viewport (ViewportState::gizmoDrag and gizmoScale): what it
    // draws. std::nullopt otherwise, and after Esc.
    std::optional<ViewportGizmoScaling> scaling;
};

// The gizmo of the viewport `state` at `displayScale` (the window's display scale: arrows and ring
// radii are kGizmoArrowLength times it in pixels), or std::nullopt when none shows: the viewport is
// in game view, its image has no area, the level is playing or being opened,
// nothing is selected, the primary selected entity isn't live, the primary is not in front of the
// camera, or another interaction's transaction is open (a Details field being typed into: a drag
// would be refused, so no handle is offered; a gizmo drag's own transaction, while any
// ViewportState::gizmoDrag names a handle, keeps it shown).
// The gizmo sits at the primary's world position (World::worldMatrixOf, so it follows a drag at
// once), with the world's axes or the primary's rotation (Viewports::gizmoSpace(); the Scale tool
// always takes the primary's own axes, ADR-0055 rule 13, which a zero or tiny scale of the primary
// keeps; a parent that collapses a direction gives the world's), and has the current tool's handles
// (layoutGizmo, layoutGizmoRings or layoutGizmoScale). While a rotate or scale drag is held in the
// viewport (ViewportState::gizmoRing or gizmoScale), it is that tool's gizmo at the drag's frame from
// the press, whatever the tool and the space are now, as the drag itself keeps them. The camera and
// the image are the state's: what the panel last reported.
[[nodiscard]] std::optional<ViewportGizmo> viewportGizmo(const EditorSession& session, const ViewportState& state,
                                                         float displayScale);

// One gizmo drag: one transaction named "Translate", "Rotate" or "Scale", by the tool it began with,
// from the press to the release. Changing the tool or the gizmo space during it changes nothing: the drag
// keeps its tool and its frame from the press.
class GizmoDrag {
public:
    // Starts a translate drag of `handle` of the gizmo at `frame` with the press's ray: opens the
    // "Translate" transaction and, with `duplicate` (Alt at the press), first duplicates the selection
    // inside it (as ith.edit.duplicate does, whose copies become the selection), so the copies are
    // dragged and Esc or cancel() removes them again. The dragged entities are the selected roots:
    // selected entities without a selected ancestor, which have a LocalTransform and whose parent's
    // matrix doesn't collapse a direction (scale-invariant: the determinant of its 3x3 with unit
    // columns is at least 1e-6, so a tiny uniform scale still moves); their children follow. Roots
    // skipped for such a parent are logged once per drag (Info, "Gizmo"). Fails, with nothing
    // changed, with "editor.command.interaction_open" (a transaction is open),
    // "editor.command.playing", "editor.document.busy" (a level is being opened),
    // "editor.selection.empty", "editor.gizmo.no_grab" (the ray grabs no point of the handle:
    // grabGizmo) and, with `duplicate`, the duplicate command's errors.
    [[nodiscard]] static Expected<GizmoDrag> begin(EditorSession& session, GizmoHandle handle, const GizmoFrame& frame,
                                                   const Ray& ray, bool duplicate);

    // Starts a rotate drag from `grab` (grabGizmoRing at the press): opens the "Rotate" transaction,
    // with `duplicate` and the same roots as begin(), and fails as it does, except that the grab is
    // already made: "editor.gizmo.no_grab" means `grab` names no ring. A root is also skipped, and
    // counted in the same log line, when its parent's matrix gives no finite rotation to turn it by.
    [[nodiscard]] static Expected<GizmoDrag> beginRotate(EditorSession& session, const GizmoRingGrab& grab,
                                                         bool duplicate);

    // Starts a scale drag from `grab` (grabGizmoScale at the press): opens the "Scale" transaction,
    // with `duplicate` as begin(), and fails as beginRotate() does ("editor.gizmo.no_grab": `grab`
    // names no handle). Its roots are every selected root with a LocalTransform, whatever its parent:
    // a scale drag writes only the local scale, so a parent that collapses a direction skips nothing.
    [[nodiscard]] static Expected<GizmoDrag> beginScale(EditorSession& session, const GizmoScaleGrab& grab,
                                                        bool duplicate);

    GizmoDrag(const GizmoDrag&) = delete;
    GizmoDrag& operator=(const GizmoDrag&) = delete;
    GizmoDrag(GizmoDrag&&) noexcept = default;
    GizmoDrag& operator=(GizmoDrag&&) noexcept = default;
    // Cancels the transaction unless commit() or cancel() ended it.
    ~GizmoDrag() = default;

    // A translate drag's preview. Moves the dragged entities to where the pointer's `ray` drags the
    // handle (dragGizmo), snapped per gizmo axis when the Viewports store's translate snapping is on
    // (its step read now): each root's local translation becomes its translation at the press plus
    // the world-space delta in its parent's space, so it moves the same in the world under rotated
    // and scaled parents. A ray that grabs no point keeps the last position; a delta equal to the
    // last applied one applies nothing. When any root's translation, at the press or moved, is not
    // finite, the whole frame is skipped and the last position stays, so the roots never move apart.
    // Does nothing without roots, and once the transaction ended (Esc: Transactions::cancelOpen).
    // Fails with the transaction's errors; the world then stays at the last position. Precondition
    // (asserted): the drag is a translate drag; otherwise nothing happens.
    Expected<void> preview(const Ray& ray);

    // A rotate or scale drag's preview, for the pointer at image pixel `pixel`.
    //
    // Rotate: the angle is dragGizmoRing's,
    // rounded to the rotate step when the Viewports store's rotate snapping is on (read now); Q is
    // that angle about the grabbed ring's world axis. Every root turns about the pivot (the
    // primary's position at the press): its world position p at the press becomes
    // pivot + Q (p - pivot), mapped into its parent's space as a translate delta is, and its local
    // rotation becomes normalize(R q), where q is its rotation at the press and R the rotation of
    // P^-1 Q P (decompose), P being the parent's world 3x3 (identity for a root of the world): the
    // turn seen in the parent's space. That is exact under parents with a uniform scale, mirrored or
    // tiny ones included; under one with a non-uniform scale it is an approximation (decompose's
    // Gram-Schmidt split, x first, drops the shear), not in general the closest rotation. Both values
    // come from the press, so nothing drifts. An angle equal to the last applied one applies nothing;
    // when any root's new translation or rotation is not finite, the whole frame is skipped. Otherwise as the
    // translate preview.
    //
    // Scale: the factor is dragGizmoScale's (at least kGizmoMinScaleFactor), rounded by
    // snapGizmoScale to the scale step when the Viewports store's scale snapping is on (read now).
    // Each root's LocalTransform.scale becomes its scale at the press times gizmoScaleFactors(handle,
    // factor), component-wise: along the root's own axes, whatever the gizmo space, so the stored
    // transform stays decomposable and no sign changes; translations and rotations are untouched (each
    // root scales about its own origin) and children follow. A factor equal to the last applied one
    // applies nothing; when any root's scale, at the press or scaled, is not finite, the whole frame
    // is skipped. Otherwise as the translate preview.
    //
    // Precondition (asserted): the drag is a rotate or scale drag; otherwise nothing happens.
    Expected<void> preview(Vec2 pixel);

    // Ends the drag: one undo entry for everything previewed. When the change applied last is the
    // identity (delta zero; an angle of zero or a whole number of turns, by isWholeGizmoTurn;
    // a factor of exactly 1: a press and release without a move, nothing that can move, a drag back
    // to the start or once around) it cancels instead, so an Alt press leaves no copies and no entry.
    // Nothing after Esc.
    void commit();

    // Ends the drag and puts everything back, the duplicates removed.
    void cancel();

    // True until commit(), cancel() or Esc.
    [[nodiscard]] bool active() const noexcept { return m_scope.active(); }

    // The tool the drag began with: Translate (begin), Rotate (beginRotate) or Scale (beginScale).
    [[nodiscard]] ViewportTool tool() const noexcept { return m_tool; }

    // The grabbed handle: an arrow or a plane for Translate, a ring for Rotate, an axis, a plane or
    // Center for Scale.
    [[nodiscard]] GizmoHandle handle() const noexcept { return m_handle; }

    // A translate drag's world-space translation last applied; zero at first.
    [[nodiscard]] Vec3 delta() const noexcept { return m_delta; }

    // A rotate drag's angle last applied, in radians (signed, unbounded); zero at first. It keeps
    // that value after the drag ends, Esc included, though Esc put the world back.
    [[nodiscard]] float angle() const noexcept { return m_angle; }

    // A scale drag's factor last applied; 1 at first. It keeps that value after the drag ends, Esc
    // included, though Esc put the world back.
    [[nodiscard]] float factor() const noexcept { return m_factor; }

    // How many entities the drag moves (the selected roots).
    [[nodiscard]] std::size_t moved() const noexcept { return m_roots.size(); }

private:
    struct Root {
        Entity entity;
        // The local translation, rotation and scale at the press.
        Vec3 translation{0.0f};
        Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
        Vec3 scale{1.0f};
        // The world position at the press.
        Vec3 position{0.0f};
        // World-space directions to the parent's space: the inverse of the parent's world matrix's
        // 3x3 (identity for a root of the world).
        Mat3 fromWorld{1.0f};
        // The parent's world matrix's 3x3 (identity for a root of the world).
        Mat3 parent{1.0f};
    };

    // The checks, the transaction named after `tool`, the Alt duplicate and the roots, shared by
    // begin(), beginRotate() and beginScale(); `grabbed` is whether the press grabbed a handle.
    struct Opened;
    [[nodiscard]] static Expected<Opened> open(EditorSession& session, ViewportTool tool, bool grabbed, bool duplicate);

    GizmoDrag(EditorSession& session, ViewportTool tool, GizmoHandle handle, Opened opened);

    // preview(Vec2)'s two halves, by the drag's tool.
    Expected<void> previewRotate(Vec2 pixel);
    Expected<void> previewScale(Vec2 pixel);

    EditorSession* m_session;
    ViewportTool m_tool;
    GizmoHandle m_handle;
    TransactionScope m_scope;
    // LocalTransform's "value.translation", "value.rotation" and "value.scale".
    PropertyPath m_translation;
    PropertyPath m_rotation;
    PropertyPath m_scalePath;
    std::vector<Root> m_roots;
    // A translate drag's grab and the delta last applied.
    GizmoGrab m_grab;
    Vec3 m_delta{0.0f};
    // A rotate drag's grab and the angle last applied.
    GizmoRingGrab m_ring;
    float m_angle = 0.0f;
    // A scale drag's grab and the factor last applied.
    GizmoScaleGrab m_scale;
    float m_factor = 1.0f;
};

} // namespace ith
