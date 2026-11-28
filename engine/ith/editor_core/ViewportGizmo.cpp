#include "ith/editor_core/ViewportGizmo.h"

#include "ith/ecs/EntityPatch.h"
#include "ith/ecs/Hierarchy.h"
#include "ith/ecs/World.h"
#include "ith/editor_core/CommandArgs.h"
#include "ith/editor_core/CommandRegistry.h"
#include "ith/editor_core/EditorDocument.h"
#include "ith/editor_core/EditorSession.h"
#include "ith/editor_core/Selection.h"
#include "ith/editor_core/Viewports.h"
#include "ith/foundation/Assert.h"
#include "ith/math/Math.h"
#include "ith/math/Transform.h"
#include "ith/reflection/OwnedValue.h"
#include "ith/reflection/Patch.h"
#include "ith/reflection/TypeOf.h"
#include "ith/serialization/Value.h"

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ith {

namespace {

constexpr std::string_view kDuplicate = "ith.edit.duplicate";

// A parent matrix whose 3x3, its columns made unit length, has a smaller determinant collapses a
// direction (a zero scale, or columns nearly parallel): no local translation gives a world-space move
// there. Scale-invariant, so a tiny but uniform scale still moves.
constexpr double kSingularDeterminant = 1e-6;

// A rotate drag whose last angle is within this many radians of a whole number of turns changed
// nothing: snapped steps that add up to a turn don't land on 2 pi exactly in float.
constexpr float kWholeTurnTolerance = 1e-4f;

// The inverse of the parent's 3x3, world-space directions to its space; std::nullopt when it
// collapses a direction or the inverse isn't finite. In double, so a tiny scale's determinant
// doesn't underflow.
std::optional<Mat3> fromWorldOf(const Mat3& parent) noexcept {
    const glm::dmat3 matrix(parent);
    const double lengths = glm::length(matrix[0]) * glm::length(matrix[1]) * glm::length(matrix[2]);
    if (!(lengths > 0.0) || !(std::abs(glm::determinant(matrix)) / lengths >= kSingularDeterminant)) {
        return std::nullopt;
    }
    const Mat3 inverse(glm::inverse(matrix));
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            if (!std::isfinite(inverse[column][row])) {
                return std::nullopt;
            }
        }
    }
    return inverse;
}

bool finite(const Vec3& value) noexcept {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool finite(const Quat& value) noexcept {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z) && std::isfinite(value.w);
}

// The world-space turn `turn` seen in a parent's space: the rotation of P^-1 Q P, where P is the
// parent's world 3x3 `parent` and `fromWorld` its inverse. A proper rotation for parents with a
// uniform scale, mirrored or tiny ones included (the mirror and the scale cancel); the closest one
// (decompose) for a non-uniform scale. std::nullopt when it isn't finite.
std::optional<Quat> turnInParent(const Mat3& fromWorld, const Quat& turn, const Mat3& parent) noexcept {
    const Quat rotation = decompose(Mat4(fromWorld * Mat3(turn) * parent)).rotation;
    if (!finite(rotation)) {
        return std::nullopt;
    }
    return rotation;
}

// The transaction, and so the undo entry, a drag of `tool` opens (ADR-0055 rule 1).
std::string_view transactionName(ViewportTool tool) noexcept {
    switch (tool) {
        case ViewportTool::Translate:
            return "Translate";
        case ViewportTool::Rotate:
            return "Rotate";
        case ViewportTool::Scale:
            return "Scale";
    }
    return "Translate";
}

// The scale gizmo's frame: `entity`'s own axes (ADR-0055 rule 13), at its world position. They come
// from its local rotation under its parent's world matrix, with only the signs of its local scale,
// so a zero or tiny scale of its own keeps them (the world matrix's columns would collapse). A parent
// that collapses a direction still gives the world's axes, as gizmoFrame does.
GizmoFrame scaleFrame(const World& world, Entity entity) noexcept {
    Mat4 own = world.worldMatrixOf(entity);
    if (const auto* local = world.get<const LocalTransform>(entity); local != nullptr) {
        Mat3 axes = glm::mat3_cast(local->value.rotation);
        for (int axis = 0; axis < 3; ++axis) {
            if (local->value.scale[axis] < 0.0f) {
                axes[axis] = -axes[axis]; // a mirrored axis points the other way
            }
        }
        if (const auto* link = world.get<const ChildOf>(entity); link != nullptr) {
            axes = Mat3(world.worldMatrixOf(link->parent)) * axes;
        }
        for (int axis = 0; axis < 3; ++axis) {
            own[axis] = Vec4(axes[axis], 0.0f);
        }
    }
    return gizmoFrame(own, GizmoSpace::Local);
}

// Whether `angle` (radians) is a whole number of turns, zero included, within kWholeTurnTolerance.
bool wholeTurns(float angle) noexcept {
    const float rest = std::fmod(std::abs(angle), kTwoPi);
    return rest <= kWholeTurnTolerance || kTwoPi - rest <= kWholeTurnTolerance;
}

} // namespace

std::optional<ViewportGizmo> viewportGizmo(const EditorSession& session, const ViewportState& state,
                                           float displayScale) {
    const EditorDocument& document = session.document();
    // A held rotate or scale drag keeps its tool and its frame from the press, as the drag does.
    const bool held = state.gizmoDrag != GizmoHandle::None;
    const bool rotating = held && state.gizmoRing.has_value();
    const bool scaling = held && state.gizmoScale.has_value();
    ViewportTool tool = session.viewports().tool();
    if (rotating) {
        tool = ViewportTool::Rotate;
    } else if (scaling) {
        tool = ViewportTool::Scale;
    }
    if (state.gameView || document.playing() || document.opening() || !hasImageArea(state.imageSize)) {
        return std::nullopt;
    }
    // Another interaction (a Details field being typed into, say) would refuse a drag: no handle is
    // offered. A gizmo drag's own transaction keeps it shown.
    if (document.transactions().isOpen()) {
        bool gizmoDrag = false;
        for (std::size_t index = 0; index < kMaxViewports; ++index) {
            gizmoDrag = gizmoDrag || session.viewports().at(index).gizmoDrag != GizmoHandle::None;
        }
        if (!gizmoDrag) {
            return std::nullopt;
        }
    }
    const std::optional<Uuid> primary = document.selection().primary();
    if (!primary.has_value()) {
        return std::nullopt;
    }
    const World& world = document.world();
    const Entity entity = world.findByStableId(*primary);
    if (entity.isNull()) {
        return std::nullopt;
    }
    // The scale gizmo is always along the primary's own axes, whatever the space (ADR-0055 rule 13).
    GizmoFrame frame = tool == ViewportTool::Scale
                           ? scaleFrame(world, entity)
                           : gizmoFrame(world.worldMatrixOf(entity), session.viewports().gizmoSpace());
    if (rotating) {
        frame = state.gizmoRing.value_or(GizmoRingGrab{}).frame;
    } else if (scaling) {
        frame = state.gizmoScale.value_or(GizmoScaleGrab{}).frame;
    }
    ViewportGizmo gizmo{.tool = tool, .frame = frame};
    const float size = kGizmoArrowLength * displayScale;
    if (tool == ViewportTool::Translate) {
        const std::optional<GizmoLayout> layout = layoutGizmo(state.camera, state.imageSize, gizmo.frame, size);
        if (!layout.has_value()) {
            return std::nullopt;
        }
        gizmo.layout = *layout;
        return gizmo;
    }
    if (tool == ViewportTool::Scale) {
        const std::optional<GizmoScaleLayout> layout =
            layoutGizmoScale(state.camera, state.imageSize, gizmo.frame, size);
        if (!layout.has_value()) {
            return std::nullopt;
        }
        gizmo.scale = *layout;
        if (scaling) {
            gizmo.scaling = ViewportGizmoScaling{
                .handle = state.gizmoDrag, .factor = state.gizmoFactor, .pointer = state.gizmoPointer};
        }
        return gizmo;
    }
    const std::optional<GizmoRingLayout> rings = layoutGizmoRings(state.camera, state.imageSize, gizmo.frame, size);
    if (!rings.has_value()) {
        return std::nullopt;
    }
    gizmo.rings = *rings;
    if (rotating && state.gizmoRing.has_value()) {
        gizmo.rotation = ViewportGizmoRotation{
            .ring = state.gizmoRing->handle,
            .sweep = sweepGizmoRing(state.camera, state.imageSize, *state.gizmoRing, state.gizmoAngle)
                         .value_or(GizmoRingSweep{.center = rings->center}),
            .degrees = glm::degrees(state.gizmoAngle),
            .pointer = state.gizmoPointer};
    }
    return gizmo;
}

// What begin(), beginRotate() and beginScale() share: the open transaction and the roots.
struct GizmoDrag::Opened {
    TransactionScope scope;
    PropertyPath translation;
    PropertyPath rotation;
    PropertyPath scale;
    std::vector<Root> roots;
};

GizmoDrag::GizmoDrag(EditorSession& session, ViewportTool tool, GizmoHandle handle, Opened opened)
    : m_session(&session),
      m_tool(tool),
      m_handle(handle),
      m_scope(std::move(opened.scope)),
      m_translation(std::move(opened.translation)),
      m_rotation(std::move(opened.rotation)),
      m_scalePath(std::move(opened.scale)),
      m_roots(std::move(opened.roots)) {}

Expected<GizmoDrag> GizmoDrag::begin(EditorSession& session, GizmoHandle handle, const GizmoFrame& frame,
                                     const Ray& ray, bool duplicate) {
    const std::optional<GizmoGrab> grab = grabGizmo(handle, frame, ray);
    Expected<Opened> opened = open(session, ViewportTool::Translate, grab.has_value(), duplicate);
    if (!opened) {
        return makeUnexpected(std::move(opened).error());
    }
    GizmoDrag drag(session, ViewportTool::Translate, handle, std::move(*opened));
    drag.m_grab = grab.value_or(GizmoGrab{}); // open() fails without a grab
    return drag;
}

Expected<GizmoDrag> GizmoDrag::beginRotate(EditorSession& session, const GizmoRingGrab& grab, bool duplicate) {
    Expected<Opened> opened = open(session, ViewportTool::Rotate, gizmoAxisOf(grab.handle).has_value(), duplicate);
    if (!opened) {
        return makeUnexpected(std::move(opened).error());
    }
    GizmoDrag drag(session, ViewportTool::Rotate, grab.handle, std::move(*opened));
    drag.m_ring = grab;
    return drag;
}

Expected<GizmoDrag> GizmoDrag::beginScale(EditorSession& session, const GizmoScaleGrab& grab, bool duplicate) {
    Expected<Opened> opened = open(session, ViewportTool::Scale, grab.handle != GizmoHandle::None, duplicate);
    if (!opened) {
        return makeUnexpected(std::move(opened).error());
    }
    GizmoDrag drag(session, ViewportTool::Scale, grab.handle, std::move(*opened));
    drag.m_scale = grab;
    return drag;
}

Expected<GizmoDrag::Opened> GizmoDrag::open(EditorSession& session, ViewportTool tool, bool grabbed, bool duplicate) {
    EditorDocument& document = session.document();
    if (document.transactions().isOpen()) {
        return makeError("editor.command.interaction_open", "an interaction is in progress");
    }
    if (document.playing()) {
        return makeError("editor.command.playing", "the level can't change while playing");
    }
    if (document.opening()) {
        return makeError("editor.document.busy", "a level is being opened");
    }
    if (document.selection().empty()) {
        return makeError("editor.selection.empty", "Select something to move");
    }
    if (!grabbed) {
        return makeError("editor.gizmo.no_grab", "the press grabs no point of the gizmo's handle");
    }
    Expected<PropertyPath> translation = PropertyPath::parse(typeOf<LocalTransform>(), "value.translation");
    if (!translation) {
        return makeUnexpected(std::move(translation).error());
    }
    Expected<PropertyPath> rotation = PropertyPath::parse(typeOf<LocalTransform>(), "value.rotation");
    if (!rotation) {
        return makeUnexpected(std::move(rotation).error());
    }
    Expected<PropertyPath> scale = PropertyPath::parse(typeOf<LocalTransform>(), "value.scale");
    if (!scale) {
        return makeUnexpected(std::move(scale).error());
    }
    const CommandDesc* duplicateCommand = nullptr;
    if (duplicate) {
        if (Expected<void> allowed = session.commands().canExecute(session, kDuplicate); !allowed) {
            return makeUnexpected(std::move(allowed).error());
        }
        duplicateCommand = session.commands().find(kDuplicate);
    }

    TransactionScope scope = document.transactions().begin(std::string(transactionName(tool)));
    if (duplicateCommand != nullptr) {
        // Inside the open transaction, which the command's changes join: the copies become the
        // selection, and one undo entry holds both the copies and their move. The registry refuses
        // to run a command while a transaction is open, so its function runs directly, after the
        // registry's checks above. Invariant: that function must not run registry commands itself.
        // It runs outside the registry's depth counter here, so a nested command would be refused
        // as an open interaction (see duplicate() in EditCommands.cpp).
        if (Expected<serialization::Value> copied = duplicateCommand->execute(session, serialization::Value());
            !copied) {
            scope.cancel();
            return makeUnexpected(std::move(copied).error());
        }
    }

    // The selected roots: a selected entity whose ancestor is selected moves with it.
    const World& world = document.world();
    std::vector<Entity> selected;
    std::unordered_set<std::uint64_t> bits;
    for (const Uuid& id : document.selection().entities()) {
        const Entity entity = world.findByStableId(id);
        if (!entity.isNull()) {
            selected.push_back(entity);
            bits.insert(entity.bits());
        }
    }
    std::vector<Root> roots;
    std::size_t singular = 0;
    for (const Entity entity : selected) {
        const auto* local = world.get<const LocalTransform>(entity);
        if (local == nullptr || detail::hasAncestorIn(world, entity, bits)) {
            continue;
        }
        Root root{.entity = entity,
                  .translation = local->value.translation,
                  .rotation = local->value.rotation,
                  .scale = local->value.scale,
                  .position = Vec3(world.worldMatrixOf(entity)[3])};
        // A scale drag writes only the local scale: the parent's matrix doesn't matter.
        if (const auto* link = world.get<const ChildOf>(entity); link != nullptr && tool != ViewportTool::Scale) {
            const Mat4 parent = world.worldMatrixOf(link->parent);
            const std::optional<Mat3> fromWorld = fromWorldOf(Mat3(parent));
            if (!fromWorld.has_value()) {
                ++singular;
                continue;
            }
            root.fromWorld = *fromWorld;
            root.parent = Mat3(parent);
        }
        if (tool == ViewportTool::Rotate &&
            !turnInParent(root.fromWorld, Quat(0.0f, 0.0f, 0.0f, 1.0f), root.parent).has_value()) {
            ++singular; // no finite rotation to turn it by
            continue;
        }
        roots.push_back(root);
    }
    if (singular > 0) {
        ITH_LOG_INFO(Gizmo,
                     "{} selected entities can't move: a parent collapses a direction (a zero scale) or gives no "
                     "finite rotation",
                     singular);
    }
    return Opened{.scope = std::move(scope),
                  .translation = std::move(*translation),
                  .rotation = std::move(*rotation),
                  .scale = std::move(*scale),
                  .roots = std::move(roots)};
}

Expected<void> GizmoDrag::preview(const Ray& ray) {
    ITH_ASSERT_MSG(m_tool == ViewportTool::Translate, "a ray previews a translate drag");
    if (m_tool != ViewportTool::Translate || !m_scope.active() || m_roots.empty()) {
        return {}; // Esc cancelled the drag (it waits for its release), or nothing can move
    }
    const std::optional<Vec3> dragged = dragGizmo(m_grab, ray);
    if (!dragged.has_value()) {
        return {};
    }
    Vec3 delta = *dragged;
    const SnapSetting snap = m_session->viewports().snap(ViewportTool::Translate);
    if (snap.enabled) {
        delta = snapGizmo(delta, m_grab.frame, snap.step);
    }
    if (delta == m_delta) {
        return {};
    }
    std::vector<EntityPatch> patches;
    patches.reserve(m_roots.size());
    for (const Root& root : m_roots) {
        const Vec3 translation = root.translation + root.fromWorld * delta;
        if (!finite(root.translation) || !finite(translation)) {
            return {}; // the whole frame, so the roots never move apart: the last position stays
        }
        Patch patch(typeOf<LocalTransform>());
        patch.set(m_translation, OwnedValue::of(translation));
        EntityPatch& entityPatch = patches.emplace_back(EntityPatch{.entity = root.entity});
        entityPatch.changes.push_back(ComponentChange::makePatch(std::move(patch)));
    }
    if (Expected<void> applied = m_scope.apply(patches); !applied) {
        return applied;
    }
    m_delta = delta;
    return {};
}

Expected<void> GizmoDrag::preview(Vec2 pixel) {
    ITH_ASSERT_MSG(m_tool != ViewportTool::Translate, "a pixel previews a rotate or scale drag");
    if (m_tool == ViewportTool::Translate || !m_scope.active() || m_roots.empty()) {
        return {}; // Esc cancelled the drag (it waits for its release), or nothing can move
    }
    return m_tool == ViewportTool::Rotate ? previewRotate(pixel) : previewScale(pixel);
}

Expected<void> GizmoDrag::previewScale(Vec2 pixel) {
    float factor = dragGizmoScale(m_scale, pixel);
    const SnapSetting snap = m_session->viewports().snap(ViewportTool::Scale);
    if (snap.enabled && std::isfinite(factor)) {
        factor = snapGizmoScale(factor, snap.step);
    }
    if (!std::isfinite(factor) || factor == m_factor) {
        return {};
    }
    // Along each root's own axes, component-wise: the stored transform stays decomposable.
    const Vec3 factors = gizmoScaleFactors(m_handle, factor);
    std::vector<EntityPatch> patches;
    patches.reserve(m_roots.size());
    for (const Root& root : m_roots) {
        const Vec3 scale = root.scale * factors;
        if (!finite(root.scale) || !finite(scale)) {
            return {}; // the whole frame, so the roots never scale apart: the last factor stays
        }
        Patch patch(typeOf<LocalTransform>());
        patch.set(m_scalePath, OwnedValue::of(scale));
        EntityPatch& entityPatch = patches.emplace_back(EntityPatch{.entity = root.entity});
        entityPatch.changes.push_back(ComponentChange::makePatch(std::move(patch)));
    }
    if (Expected<void> applied = m_scope.apply(patches); !applied) {
        return applied;
    }
    m_factor = factor;
    return {};
}

Expected<void> GizmoDrag::previewRotate(Vec2 pixel) {
    float angle = dragGizmoRing(m_ring, pixel);
    const SnapSetting snap = m_session->viewports().snap(ViewportTool::Rotate);
    if (snap.enabled && std::isfinite(angle)) {
        angle = snapGizmoAngle(angle, snap.step);
    }
    if (!std::isfinite(angle) || angle == m_angle) {
        return {};
    }
    // The turn in world space about the pivot, and each root's press values turned by it.
    const Quat turn = glm::angleAxis(angle, m_ring.axis);
    const Vec3 pivot = m_ring.frame.origin;
    std::vector<EntityPatch> patches;
    patches.reserve(m_roots.size());
    for (const Root& root : m_roots) {
        const Vec3 orbited = pivot + turn * (root.position - pivot);
        const Vec3 translation = root.translation + root.fromWorld * (orbited - root.position);
        const std::optional<Quat> local = turnInParent(root.fromWorld, turn, root.parent);
        const Quat rotation = glm::normalize(local.value_or(Quat(0.0f, 0.0f, 0.0f, 1.0f)) * root.rotation);
        if (!local.has_value() || !finite(root.translation) || !finite(translation) || !finite(rotation)) {
            return {}; // the whole frame, so the roots never move apart: the last rotation stays
        }
        Patch patch(typeOf<LocalTransform>());
        patch.set(m_translation, OwnedValue::of(translation));
        patch.set(m_rotation, OwnedValue::of(rotation));
        EntityPatch& entityPatch = patches.emplace_back(EntityPatch{.entity = root.entity});
        entityPatch.changes.push_back(ComponentChange::makePatch(std::move(patch)));
    }
    if (Expected<void> applied = m_scope.apply(patches); !applied) {
        return applied;
    }
    m_angle = angle;
    return {};
}

void GizmoDrag::commit() {
    // Nothing changed (the last change applied is the identity): an Alt press leaves no copies behind.
    if (m_delta == Vec3(0.0f) && wholeTurns(m_angle) && m_factor == 1.0f) {
        m_scope.cancel();
        return;
    }
    m_scope.commit();
}

void GizmoDrag::cancel() {
    m_scope.cancel();
}

} // namespace ith
