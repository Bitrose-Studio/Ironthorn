#pragma once

// The gizmos' math (ADR-0042 rules 23, 24 and 26; ADR-0055 rules 4 to 8 and 10 to 15), pure and
// without any UI or GPU: the pick ray through a pixel of a viewport image; the translate gizmo's
// handles on screen, their hit test, the closest point on an axis or a plane to a ray, the drag's
// world-space delta and snapping; the rotate gizmo's rings on screen, their hit test, the drag's
// angle and snapping; and the scale gizmo's handles on screen, their hit test, the drag's factor,
// its clamp and snapping.
//
//   const ith::GizmoFrame frame = ith::gizmoFrame(world.worldMatrixOf(primary), ith::GizmoSpace::World);
//   const std::optional<ith::GizmoLayout> layout =
//       ith::layoutGizmo(camera, imageSize, frame, ith::kGizmoArrowLength * displayScale);
//   const ith::GizmoHandle handle =
//       ith::hitGizmo(*layout, pressPixel, ith::kGizmoGrabTolerance * displayScale);
//   std::optional<ith::GizmoGrab> grab = ith::grabGizmo(handle, frame, ith::pickRay(camera, imageSize, pressPixel));
//   // every frame of the drag:
//   if (const std::optional<ith::Vec3> delta = ith::dragGizmo(*grab, ith::pickRay(camera, imageSize, pixel))) {
//       moved = ith::snapGizmo(*delta, frame, 0.1f); // or *delta without snapping
//   }
//
//   // The rotate gizmo:
//   const std::optional<ith::GizmoRingLayout> rings =
//       ith::layoutGizmoRings(camera, imageSize, frame, ith::kGizmoArrowLength * displayScale);
//   const ith::GizmoHandle ring = ith::hitGizmoRings(*rings, pressPixel, ith::kGizmoGrabTolerance * displayScale);
//   std::optional<ith::GizmoRingGrab> turn = ith::grabGizmoRing(camera, imageSize, frame, *rings, ring, pressPixel);
//   // every frame of the drag, in radians:
//   const float angle = ith::snapGizmoAngle(ith::dragGizmoRing(*turn, pixel), ith::kPi / 18.0f);
//   const ith::Quat rotation = glm::angleAxis(angle, turn->axis);
//
//   // The scale gizmo, always in the primary's local frame:
//   const ith::GizmoFrame own = ith::gizmoFrame(world.worldMatrixOf(primary), ith::GizmoSpace::Local);
//   const std::optional<ith::GizmoScaleLayout> cubes =
//       ith::layoutGizmoScale(camera, imageSize, own, ith::kGizmoArrowLength * displayScale);
//   const ith::GizmoHandle cube = ith::hitGizmoScale(*cubes, pressPixel, ith::kGizmoGrabTolerance * displayScale);
//   std::optional<ith::GizmoScaleGrab> stretch = ith::grabGizmoScale(*cubes, own, cube, pressPixel);
//   // every frame of the drag:
//   const float factor = ith::snapGizmoScale(ith::dragGizmoScale(*stretch, pixel), 0.25f);
//   scale = scaleAtPress * ith::gizmoScaleFactors(stretch->handle, factor);
//
// Pixels are image pixels: window pixels from the viewport image's top-left corner, x right and y
// down, over an image `imageSize` pixels large. The camera's projection is the viewport's
// (ADR-0046): its horizontal fovX across the image's width and verticalFov(fovX, aspect) up it, so a
// pixel's ray and a point's pixel agree with what the viewport draws.
//
// The translate gizmo has three axis handles (X, Y, Z: the frame's axes) and three plane handles (XY,
// YZ, XZ: squares between two axes). Its size on screen is constant: an arrow is `arrowPixels` long
// when its axis is seen side-on. An axis seen nearly end-on, or a plane seen nearly edge-on, fades out
// and can't be grabbed (opacity 0), so a drag never starts where moving the mouse would move the
// entity by unbounded amounts. During a drag, a ray nearly parallel to the dragged axis or plane, or
// one whose closest point lies behind the camera, gives no position (the drag keeps its last one), and
// the drag's reach is clamped to kGizmoMaxReach times the gizmo's distance from the camera: nothing
// explodes.
//
// The rotate gizmo has three rings (handles X, Y, Z: the ring about that axis, in the plane normal to
// it), each `radiusPixels` in radius at the pivot's depth. A ring's half on the camera's side is its
// front, grabbable except where its tangent points nearly at the camera; its back half is never
// grabbable. A drag turns by the pointer's travel along the grabbed point's tangent on screen divided
// by the radius in pixels: linear, signed (positive is right-handed about the axis) and unbounded,
// and it works on a ring seen edge-on.
//
// The scale gizmo has the translate gizmo's axes and planes, each axis ending in a square "cube", and
// a centre square at the pivot (handle Center) that scales all three axes. A drag's factor is
// 1 + the pointer's travel along the handle's screen direction / the arrow length in pixels: one
// arrow length doubles. The factor never falls below kGizmoMinScaleFactor, so a scale never reaches
// zero or changes its sign. All functions are pure and thread-safe.

#include "ith/editor_core/EditorCamera.h"
#include "ith/math/Geometry.h"
#include "ith/math/Types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace ith {

// What the gizmo's axes follow (ADR-0042 rule 26).
enum class GizmoSpace : std::uint8_t {
    World, // the world axes
    Local, // the primary selected entity's rotation
};

// A handle of a gizmo; None: no handle. X, Y and Z are the translate gizmo's arrows, the rotate
// gizmo's rings (the ring about that axis) and the scale gizmo's axes; the planes are the translate
// and scale gizmos'; Center is the scale gizmo's centre square, which scales all three axes.
enum class GizmoHandle : std::uint8_t {
    None,
    X,
    Y,
    Z,
    XY,
    YZ,
    XZ,
    Center,
};

// An arrow's length on screen, and a rotate ring's radius (ADR-0055 rule 4), in logical points (times
// the display scale in pixels), when its axis is seen side-on.
inline constexpr float kGizmoArrowLength = 100.0f;

// Where a plane square starts along both of its axes, and its side, as fractions of the arrow length.
inline constexpr float kGizmoPlaneOffset = 0.2f;
inline constexpr float kGizmoPlaneSize = 0.25f;

// How far from an arrow or a ring a press still grabs it, in logical points (times the display scale
// in pixels).
inline constexpr float kGizmoGrabTolerance = 6.0f;

// How squarely a handle must face the camera to be drawn and grabbed: for an axis the sine of its
// angle to the view direction, for a plane the cosine of its normal's. At kGizmoHiddenFacing or less
// the handle is hidden (opacity 0); from there it fades in, opaque from kGizmoOpaqueFacing. A ring's
// segment is grabbable only where the sine of its tangent's angle to the view direction is above
// kGizmoHiddenFacing; rings don't fade.
inline constexpr float kGizmoHiddenFacing = 0.1f;
inline constexpr float kGizmoOpaqueFacing = 0.2f;

// A drag moves at most this many times the gizmo's distance from the camera from where it began.
inline constexpr float kGizmoMaxReach = 50.0f;

// Where the gizmo is and which way its axes point: an origin and three orthonormal axes (X, Y, Z),
// the world's by default.
struct GizmoFrame {
    Vec3 origin{0.0f};
    std::array<Vec3, 3> axes{kWorldRight, kWorldUp, Vec3{0.0f, 0.0f, 1.0f}};
};

// The frame of an entity whose world matrix is `world`: its translation, and the world's axes
// (GizmoSpace::World) or the matrix's rotation (GizmoSpace::Local: its columns normalized and made
// orthogonal, X first, so scale and shear are ignored). A matrix that collapses a direction (a zero
// scale) gives the world's axes.
[[nodiscard]] GizmoFrame gizmoFrame(const Mat4& world, GizmoSpace space) noexcept;

// Whether an image `imageSize` pixels large has area: both sides finite and positive. Every function
// here, and the viewport consumer, use this one check.
[[nodiscard]] bool hasImageArea(Vec2 imageSize) noexcept;

// The ray from the camera through `pixel` of an image `imageSize` pixels large: it starts at the
// camera's position and its direction is unit length. Pixels outside the image give rays outside the
// view. Precondition (asserted): the image has area; otherwise the camera's view direction.
[[nodiscard]] Ray pickRay(const EditorCamera& camera, Vec2 imageSize, Vec2 pixel) noexcept;

// Where `point` shows in an image `imageSize` pixels large, possibly outside it; std::nullopt when it
// is not in front of the camera's near plane (kViewportNearPlane) or the image has no area.
[[nodiscard]] std::optional<Vec2> projectToImage(const EditorCamera& camera, Vec2 imageSize,
                                                 const Vec3& point) noexcept;

// The parameter t of the point origin + t * axis of the axis line that is closest to `ray`, for a
// unit-length `axis` and ray direction; std::nullopt when the ray is within about half a degree of
// parallel to the axis, or when the closest point on the ray's line lies behind its origin.
[[nodiscard]] std::optional<float> closestOnAxis(const Ray& ray, const Vec3& origin, const Vec3& axis) noexcept;

// Where `ray` meets the plane through `origin` with unit-length `normal`; std::nullopt when the ray
// is within about half a degree of parallel to the plane, or meets it behind its origin.
[[nodiscard]] std::optional<Vec3> closestOnPlane(const Ray& ray, const Vec3& origin, const Vec3& normal) noexcept;

// The gizmo's handles on screen, in image pixels. Plane i (0: XY, 1: YZ, 2: XZ) spans gizmoPlaneAxes(i).
struct GizmoLayout {
    // The origin's pixel.
    Vec2 center{0.0f};
    // Each arrow's tip, by axis.
    std::array<Vec2, 3> axisEnds{};
    // 0 (hidden, not grabbable) to 1 (opaque), by axis.
    std::array<float, 3> axisOpacity{};
    // Each plane square's corners in order around it, by plane.
    std::array<std::array<Vec2, 4>, 3> planes{};
    // 0 to 1, by plane.
    std::array<float, 3> planeOpacity{};
};

// The two axes (frame axis indices) plane handle `plane` (0: XY, 1: YZ, 2: XZ) spans; its normal is
// the third. Precondition (asserted): plane < 3; otherwise XY's.
[[nodiscard]] std::array<std::size_t, 2> gizmoPlaneAxes(std::size_t plane) noexcept;

// The gizmo handle of axis `axis` (0 to 2) or plane `plane` (0 to 2), and back: the axis index of an
// axis handle and the plane index of a plane handle, std::nullopt for the other kinds.
[[nodiscard]] GizmoHandle gizmoAxisHandle(std::size_t axis) noexcept;
[[nodiscard]] GizmoHandle gizmoPlaneHandle(std::size_t plane) noexcept;
[[nodiscard]] std::optional<std::size_t> gizmoAxisOf(GizmoHandle handle) noexcept;
[[nodiscard]] std::optional<std::size_t> gizmoPlaneOf(GizmoHandle handle) noexcept;

// The layout of the gizmo at `frame` seen by `camera` in an image `imageSize` pixels large, with
// arrows `arrowPixels` long when seen side-on (kGizmoArrowLength times the display scale). Plane
// squares span kGizmoPlaneOffset to kGizmoPlaneOffset + kGizmoPlaneSize of the arrow along their
// two axes. A handle facing the camera less than kGizmoHiddenFacing, or with a point not in front
// of the near plane, has opacity 0. std::nullopt when the origin is not in front of the near plane
// or the image has no area: no gizmo is shown. Precondition (asserted): `arrowPixels` is finite and
// positive; otherwise std::nullopt.
[[nodiscard]] std::optional<GizmoLayout> layoutGizmo(const EditorCamera& camera, Vec2 imageSize,
                                                     const GizmoFrame& frame, float arrowPixels) noexcept;

// The handle a press at `pixel` grabs: None within `tolerance` pixels of the centre, where every
// arrow starts (the gizmo has no centre handle in P2, so a click on the pivot still picks); else the
// nearest arrow within `tolerance` pixels of its segment (from the centre to its tip); else the
// first plane square (XY, YZ, XZ) that contains the pixel; else None. Handles with opacity 0 are
// never grabbed.
[[nodiscard]] GizmoHandle hitGizmo(const GizmoLayout& layout, Vec2 pixel, float tolerance) noexcept;

// A drag's start: the grabbed handle, the gizmo's frame at the press, the point the press's ray
// grabbed (on the axis line or the plane) and how far the drag may reach from it, in metres.
struct GizmoGrab {
    GizmoHandle handle = GizmoHandle::None;
    GizmoFrame frame;
    Vec3 start{0.0f};
    float reach = 0.0f;
};

// Starts a drag of `handle` of the gizmo at `frame` with the press's ray; std::nullopt for None or
// when the ray grabs no point of the handle's axis or plane (closestOnAxis, closestOnPlane).
[[nodiscard]] std::optional<GizmoGrab> grabGizmo(GizmoHandle handle, const GizmoFrame& frame, const Ray& ray) noexcept;

// The world-space translation dragging `grab` to `ray` gives: along the grabbed axis, or within the
// grabbed plane, at most grab.reach long. std::nullopt when the ray grabs no point (nearly parallel,
// or behind the camera): the caller keeps the last translation.
[[nodiscard]] std::optional<Vec3> dragGizmo(const GizmoGrab& grab, const Ray& ray) noexcept;

// `delta` with each of its components along the frame's axes rounded to a multiple of `step`, so
// snapping happens in gizmo space. Precondition (asserted): `step` is finite and positive; otherwise
// `delta` unchanged.
[[nodiscard]] Vec3 snapGizmo(const Vec3& delta, const GizmoFrame& frame, float step) noexcept;

// How many points each rotate ring is sampled at (ADR-0055 rule 4).
inline constexpr std::size_t kGizmoRingPoints = 64;

// The opacity a ring's back half, and the swept arc's fill, are drawn at (ADR-0055 rules 4 and 9).
inline constexpr float kGizmoFaintOpacity = 0.25f;

// How one segment of a rotate ring shows (ADR-0055 rule 4).
enum class GizmoRingPart : std::uint8_t {
    Hidden,    // an end not in front of the near plane: not drawn, not grabbed
    Back,      // beyond the plane through the pivot facing the camera: drawn faint, not grabbed
    Front,     // on the camera's side, its tangent pointing nearly at the camera: opaque, not grabbed
    Grabbable, // on the camera's side: opaque and grabbed
};

// The rotate gizmo's rings on screen, in image pixels. Ring `axis` lies in the plane normal to frame
// axis `axis`; its point i is at the angle 2 pi i / kGizmoRingPoints from the ring's first axis
// toward its second (gizmoRingAxes), and its segment i runs from point i to point i + 1 (the last
// one back to point 0).
struct GizmoRingLayout {
    // The pivot's pixel.
    Vec2 center{0.0f};
    // The rings' radius on screen when seen face-on, in pixels: layoutGizmoRings's `radiusPixels`.
    float radiusPixels = 0.0f;
    // The rings' radius in the world, in metres: what shows radiusPixels large at the pivot's depth.
    float radius = 0.0f;
    // Each ring's points, by axis. A point not in front of the near plane is at the centre, and the
    // segments that touch it are Hidden.
    std::array<std::array<Vec2, kGizmoRingPoints>, 3> points{};
    // How each ring's segments show, by axis.
    std::array<std::array<GizmoRingPart, kGizmoRingPoints>, 3> parts{};
    // How near each segment's middle is to the camera, by axis: its offset from the pivot along the
    // unit direction to the camera, as a fraction of the radius (1 nearest, -1 farthest). Where
    // segments of a ring overlap on screen (a ring seen edge-on), the press takes the nearer one.
    std::array<std::array<float, kGizmoRingPoints>, 3> nearness{};
};

// The two frame axes ring `axis` (0 to 2) is drawn from: axis + 1 and axis + 2, modulo 3 (X: Y and Z,
// Y: Z and X, Z: X and Y). Precondition (asserted): axis < 3; otherwise X's.
[[nodiscard]] std::array<std::size_t, 2> gizmoRingAxes(std::size_t axis) noexcept;

// The rings of the rotate gizmo at `frame` seen by `camera` in an image `imageSize` pixels large,
// each `radiusPixels` in radius at the pivot's depth (kGizmoArrowLength times the display scale). A
// segment is Back when its middle lies beyond the plane through the pivot facing the camera (a ring
// facing the camera is all front); else Front when the sine of its tangent's angle to the direction
// from the camera to it is at most kGizmoHiddenFacing (the ends of a ring seen edge-on); else
// Grabbable. std::nullopt when the pivot is not in front of the near plane, the image has no area or
// the radius in the world isn't finite and positive: no gizmo is shown. Precondition (asserted):
// `radiusPixels` is finite and positive; otherwise std::nullopt.
[[nodiscard]] std::optional<GizmoRingLayout> layoutGizmoRings(const EditorCamera& camera, Vec2 imageSize,
                                                              const GizmoFrame& frame, float radiusPixels) noexcept;

// The ring a press at `pixel` grabs: None within `tolerance` pixels of the centre (the pivot picks,
// also where a ring seen edge-on crosses it); else the ring of the nearest Grabbable segment within
// `tolerance` pixels (segments within about a pixel of the nearest count as as near, and of those
// the one nearer the camera is taken: GizmoRingLayout::nearness); else None (the rings' inside, their back halves and everything else pick or
// orbit).
[[nodiscard]] GizmoHandle hitGizmoRings(const GizmoRingLayout& layout, Vec2 pixel, float tolerance) noexcept;

// A rotate drag's start (ADR-0055 rule 6).
struct GizmoRingGrab {
    // The grabbed ring: X, Y or Z.
    GizmoHandle handle = GizmoHandle::None;
    // The gizmo's frame at the press; its origin is the pivot.
    GizmoFrame frame;
    // The world-space axis the drag turns about, unit length: the ring's frame axis.
    Vec3 axis{0.0f, 1.0f, 0.0f};
    // The grabbed point on the ring, in the world.
    Vec3 point{0.0f};
    // The press, in image pixels.
    Vec2 pixel{0.0f};
    // The unit screen direction the grabbed point moves in as the angle grows: the tangent
    // axis x (point - pivot) projected to the screen.
    Vec2 tangent{1.0f, 0.0f};
    // The ring's radius in pixels (GizmoRingLayout::radiusPixels).
    float radiusPixels = 1.0f;
};

// Starts a rotate drag of ring `handle` of the gizmo at `frame` (the frame `layout` was made for, seen
// by `camera` in an image `imageSize` pixels large) at the press `pixel`: the grabbed point is the
// ring's point nearest to the press on its nearest Grabbable segment, ties broken toward the camera
// as hitGizmoRings breaks them. std::nullopt when `handle` is
// not a ring, the ring has no Grabbable segment, the image has no area, or the grabbed point's
// tangent doesn't project to a direction on screen.
[[nodiscard]] std::optional<GizmoRingGrab> grabGizmoRing(const EditorCamera& camera, Vec2 imageSize,
                                                         const GizmoFrame& frame, const GizmoRingLayout& layout,
                                                         GizmoHandle handle, Vec2 pixel) noexcept;

// The angle, in radians, dragging `grab` to `pixel` gives: the pointer's travel from the press along
// grab.tangent divided by grab.radiusPixels. Signed (positive turns right-handed about grab.axis),
// linear and unbounded: it goes on past half a turn and a full turn without wrapping. A pixel that
// isn't finite gives an angle that isn't.
[[nodiscard]] float dragGizmoRing(const GizmoRingGrab& grab, Vec2 pixel) noexcept;

// `angle` rounded to the nearest multiple of `step`, both in radians; negative angles alike.
// Precondition (asserted): `step` is finite and positive; otherwise `angle` unchanged.
[[nodiscard]] float snapGizmoAngle(float angle, float step) noexcept;

// Whether `angle` radians is a whole number of turns, zero included, within about 1e-4 radians:
// snapped steps that add up to a turn don't land on 2 pi exactly in float. False when `angle` isn't
// finite. A rotate drag's release and its swept arc both go by it.
[[nodiscard]] bool isWholeGizmoTurn(float angle) noexcept;

// The swept arc of a rotate drag on screen, in image pixels (ADR-0055 rule 9).
struct GizmoRingSweep {
    // The pivot's pixel: the fill fans out from it.
    Vec2 center{0.0f};
    // The arc's points: the first at the grabbed point, then at most 2 pi / kGizmoRingPoints apart
    // along the ring, the last at the grabbed point turned by the swept angle.
    std::array<Vec2, kGizmoRingPoints + 1> points{};
    // How many of `points` are used: 0 when the angle is a whole number of turns (isWholeGizmoTurn),
    // else 2 to kGizmoRingPoints + 1.
    std::size_t count = 0;
};

// The arc `grab`'s ring sweeps when turned by `angle` radians from the grabbed point, past a full turn
// the angle modulo a full turn (keeping its sign), seen by `camera` in an image `imageSize` pixels
// large; std::nullopt when the pivot or a point of the arc is not in front of the near plane, the
// image has no area, or the angle isn't finite.
[[nodiscard]] std::optional<GizmoRingSweep> sweepGizmoRing(const EditorCamera& camera, Vec2 imageSize,
                                                           const GizmoRingGrab& grab, float angle) noexcept;

// The half side of the square that ends each scale axis (its "cube"), and of the scale gizmo's
// centre square, in logical points (times the display scale in pixels) (ADR-0055 rule 10).
inline constexpr float kGizmoCubeHalfSize = 5.0f;
inline constexpr float kGizmoCenterHalfSize = 8.0f;

// The smallest factor a scale drag gives (ADR-0055 rule 14): a scale never reaches zero, which no
// later drag could undo, and never changes its sign.
inline constexpr float kGizmoMinScaleFactor = 0.01f;

// The scale gizmo's handles on screen, in image pixels (ADR-0055 rule 10).
struct GizmoScaleLayout {
    // The axes and planes, laid out and faded as the translate gizmo's (layoutGizmo): each axis runs
    // from the centre to its end, where its cube sits; the centre is the pivot's pixel, where the
    // centre square sits. The centre square never fades.
    GizmoLayout handles;
    // The arrow length in pixels a drag's travel is divided by (layoutGizmoScale's `arrowPixels`).
    float arrowPixels = 0.0f;
    // The half sides of the cubes and of the centre square, in pixels: kGizmoCubeHalfSize and
    // kGizmoCenterHalfSize scaled as the arrow is (arrowPixels / kGizmoArrowLength).
    float cubeHalfPixels = 0.0f;
    float centerHalfPixels = 0.0f;
};

// The scale gizmo at `frame` (the primary's local frame: the scale gizmo has no world space) seen by
// `camera` in an image `imageSize` pixels large, with axes `arrowPixels` long when seen side-on
// (kGizmoArrowLength times the display scale): layoutGizmo's axes and planes, plus the cube and
// centre sizes in pixels. std::nullopt when layoutGizmo gives none. Precondition (asserted):
// `arrowPixels` is finite and positive; otherwise std::nullopt.
[[nodiscard]] std::optional<GizmoScaleLayout> layoutGizmoScale(const EditorCamera& camera, Vec2 imageSize,
                                                               const GizmoFrame& frame, float arrowPixels) noexcept;

// The handle a press at `pixel` grabs (ADR-0055 rule 11): Center inside the centre square (the pivot
// is a handle in the Scale tool); else the nearest axis with opacity above 0 whose line (from the
// centre to its end) is within `tolerance` pixels or whose cube contains the pixel, by the distance
// to the line; else the first plane square (XY, YZ, XZ) with opacity above 0 that contains the
// pixel; else None.
[[nodiscard]] GizmoHandle hitGizmoScale(const GizmoScaleLayout& layout, Vec2 pixel, float tolerance) noexcept;

// A scale drag's start (ADR-0055 rule 12).
struct GizmoScaleGrab {
    // The grabbed handle: an axis, a plane or Center.
    GizmoHandle handle = GizmoHandle::None;
    // The gizmo's frame at the press; its origin is the pivot.
    GizmoFrame frame;
    // The press, in image pixels.
    Vec2 pixel{0.0f};
    // The unit screen direction whose travel grows the factor: the axis's direction on screen, the
    // direction from the centre to the plane square's centre, or up and right, (1, -1) / sqrt 2, for
    // Center.
    Vec2 direction{1.0f, 0.0f};
    // The travel that doubles the factor, in pixels (GizmoScaleLayout::arrowPixels).
    float arrowPixels = 1.0f;
};

// Starts a scale drag of `handle` of the gizmo at `frame` (the frame `layout` was made for) at the
// press `pixel`; std::nullopt for None, or when an axis or a plane gives no direction on screen
// (seen exactly end-on or edge-on).
[[nodiscard]] std::optional<GizmoScaleGrab> grabGizmoScale(const GizmoScaleLayout& layout, const GizmoFrame& frame,
                                                           GizmoHandle handle, Vec2 pixel) noexcept;

// The factor dragging `grab` to `pixel` gives: 1 + the pointer's travel from the press along
// grab.direction / grab.arrowPixels, at least kGizmoMinScaleFactor. A pixel that isn't finite gives a
// factor that isn't.
[[nodiscard]] float dragGizmoScale(const GizmoScaleGrab& grab, Vec2 pixel) noexcept;

// `factor` rounded to 1 plus a whole number of `step`s (relative to the press, whose factor is 1),
// and, should that fall below kGizmoMinScaleFactor, the smallest such value that doesn't: with a
// step that divides 1 (every toolbar preset) that is one step. Precondition (asserted): `step` is
// finite and positive; otherwise `factor` unchanged.
[[nodiscard]] float snapGizmoScale(float factor, float step) noexcept;

// The per-axis factors (along the frame's X, Y and Z) that `factor` on `handle` gives: an axis
// changes its component, a plane its two, Center all three; the others stay 1. None gives (1, 1, 1).
[[nodiscard]] Vec3 gizmoScaleFactors(GizmoHandle handle, float factor) noexcept;

} // namespace ith
