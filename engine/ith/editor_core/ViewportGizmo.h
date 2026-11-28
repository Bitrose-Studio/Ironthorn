#pragma once

// The gizmo of a viewport, from the session (ADR-0042 rules 24 to 26; ADR-0055 rules 1 to 9): whether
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
//       } else {
//           const ith::GizmoHandle ring = ith::hitGizmoRings(gizmo->rings, pixel, tolerance);
//           const std::optional<ith::GizmoRingGrab> grab =
//               ith::grabGizmoRing(state.camera, state.imageSize, gizmo->frame, gizmo->rings, ring, pixel);
//           ith::Expected<ith::GizmoDrag> drag = ith::GizmoDrag::beginRotate(session, *grab, alt);
//           drag->preview(pointerPixel); // whenever the pointer moved
//           drag->commit();              // one undo entry, "Rotate"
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

// The gizmo a viewport shows: the tool's handles at its frame on the image.
struct ViewportGizmo {
    // Translate or Rotate (the Scale tool shows no gizmo yet).
    ViewportTool tool = ViewportTool::Translate;
    GizmoFrame frame;
    // The translate gizmo's arrows and planes; default (all hidden) for Rotate.
    GizmoLayout layout;
    // The rotate gizmo's rings; default (all Hidden) for Translate.
    GizmoRingLayout rings;
    // While a rotate drag is held in this viewport (ViewportState::gizmoDrag and gizmoRing): what it
    // draws. std::nullopt otherwise, and after Esc.
    std::optional<ViewportGizmoRotation> rotation;
};

// The gizmo of the viewport `state` at `displayScale` (the window's display scale: arrows and ring
// radii are kGizmoArrowLength times it in pixels), or std::nullopt when none shows: the tool is
// Scale, the viewport is in game view, its image has no area, the level is playing or being opened,
// nothing is selected, the primary selected entity isn't live, the primary is not in front of the
// camera, or another interaction's transaction is open (a Details field being typed into: a drag
// would be refused, so no handle is offered; a gizmo drag's own transaction, while any
// ViewportState::gizmoDrag names a handle, keeps it shown).
// The gizmo sits at the primary's world position (World::worldMatrixOf, so it follows a drag at
// once), with the world's axes or the primary's rotation (Viewports::gizmoSpace()), and has the
// current tool's handles (layoutGizmo or layoutGizmoRings). While a rotate drag is held in the
// viewport (ViewportState::gizmoRing), it is the rotate gizmo at the drag's frame from the press,
// whatever the tool and the space are now, as the drag itself keeps them. The camera and the image
// are the state's: what the panel last reported.
[[nodiscard]] std::optional<ViewportGizmo> viewportGizmo(const EditorSession& session, const ViewportState& state,
                                                         float displayScale);

// One gizmo drag: one transaction named "Translate" or "Rotate", by the tool it began with, from the
// press to the release. Changing the tool or the gizmo space during it changes nothing: the drag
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

    // A rotate drag's preview, for the pointer at image pixel `pixel`. The angle is dragGizmoRing's,
    // rounded to the rotate step when the Viewports store's rotate snapping is on (read now); Q is
    // that angle about the grabbed ring's world axis. Every root turns about the pivot (the
    // primary's position at the press): its world position p at the press becomes
    // pivot + Q (p - pivot), mapped into its parent's space as a translate delta is, and its local
    // rotation becomes normalize(R q), where q is its rotation at the press and R the rotation of
    // P^-1 Q P (decompose), P being the parent's world 3x3 (identity for a root of the world): the
    // turn seen in the parent's space. That is exact under parents with a uniform scale, mirrored or
    // tiny ones included, and the closest rotation under one with a non-uniform scale. Both values
    // come from the press, so nothing drifts. An angle equal to the last applied one applies nothing; when any
    // root's new translation or rotation is not finite, the whole frame is skipped. Otherwise as the
    // translate preview. Precondition (asserted): the drag is a rotate drag; otherwise nothing
    // happens.
    Expected<void> preview(Vec2 pixel);

    // Ends the drag: one undo entry for everything previewed. When the change applied last is the
    // identity (delta zero; an angle of zero or a whole number of turns, within about 1e-4 radians:
    // a press and release without a move, nothing that can move, a drag back to the start or once
    // around) it cancels instead, so an Alt press leaves no copies and no entry. Nothing after Esc.
    void commit();

    // Ends the drag and puts everything back, the duplicates removed.
    void cancel();

    // True until commit(), cancel() or Esc.
    [[nodiscard]] bool active() const noexcept { return m_scope.active(); }

    // The tool the drag began with: Translate (begin) or Rotate (beginRotate).
    [[nodiscard]] ViewportTool tool() const noexcept { return m_tool; }

    // The grabbed handle: an arrow or a plane for Translate, a ring for Rotate.
    [[nodiscard]] GizmoHandle handle() const noexcept { return m_handle; }

    // A translate drag's world-space translation last applied; zero at first.
    [[nodiscard]] Vec3 delta() const noexcept { return m_delta; }

    // A rotate drag's angle last applied, in radians (signed, unbounded); zero at first. It keeps
    // that value after the drag ends, Esc included, though Esc put the world back.
    [[nodiscard]] float angle() const noexcept { return m_angle; }

    // How many entities the drag moves (the selected roots).
    [[nodiscard]] std::size_t moved() const noexcept { return m_roots.size(); }

private:
    struct Root {
        Entity entity;
        // The local translation and rotation at the press.
        Vec3 translation{0.0f};
        Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
        // The world position at the press.
        Vec3 position{0.0f};
        // World-space directions to the parent's space: the inverse of the parent's world matrix's
        // 3x3 (identity for a root of the world).
        Mat3 fromWorld{1.0f};
        // The parent's world matrix's 3x3 (identity for a root of the world).
        Mat3 parent{1.0f};
    };

    // The checks, the transaction named after `tool`, the Alt duplicate and the roots, shared by
    // begin() and beginRotate(); `grabbed` is whether the press grabbed a handle.
    struct Opened;
    [[nodiscard]] static Expected<Opened> open(EditorSession& session, ViewportTool tool, bool grabbed, bool duplicate);

    GizmoDrag(EditorSession& session, ViewportTool tool, GizmoHandle handle, Opened opened);

    EditorSession* m_session;
    ViewportTool m_tool;
    GizmoHandle m_handle;
    TransactionScope m_scope;
    // LocalTransform's "value.translation" and "value.rotation".
    PropertyPath m_translation;
    PropertyPath m_rotation;
    std::vector<Root> m_roots;
    // A translate drag's grab and the delta last applied.
    GizmoGrab m_grab;
    Vec3 m_delta{0.0f};
    // A rotate drag's grab and the angle last applied.
    GizmoRingGrab m_ring;
    float m_angle = 0.0f;
};

} // namespace ith
