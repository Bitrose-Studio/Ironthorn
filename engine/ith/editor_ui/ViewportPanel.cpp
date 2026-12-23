#include "ith/editor_ui/ViewportPanel.h"

#include "ith/ecs/Hierarchy.h"
#include "ith/ecs/Query.h"
#include "ith/ecs/StableId.h"
#include "ith/ecs/TransformPropagation.h"
#include "ith/ecs/World.h"
#include "ith/editor_core/AddShape.h"
#include "ith/editor_core/AxisTriad.h"
#include "ith/editor_core/EditorCamera.h"
#include "ith/editor_core/EditorChanges.h"
#include "ith/editor_core/EditorDocument.h"
#include "ith/editor_core/EditorSession.h"
#include "ith/editor_core/Gizmo.h"
#include "ith/editor_core/PanelRegistry.h"
#include "ith/editor_core/PlaySession.h"
#include "ith/editor_core/Selection.h"
#include "ith/editor_core/ViewportGizmo.h"
#include "ith/editor_core/ViewportPick.h"
#include "ith/editor_ui/Icons.h"
#include "ith/editor_ui/PlayIndicators.h"
#include "ith/editor_ui/ShellSupport.h"
#include "ith/editor_ui/Theme.h"
#include "ith/editor_ui/ViewportShaders.h"
#include "ith/foundation/Assert.h"
#include "ith/foundation/Entity.h"
#include "ith/foundation/Log.h"
#include "ith/math/Types.h"
#include "ith/rhi/CommandList.h"
#include "ith/rhi/Pipeline.h"
#include "ith/serialization/Value.h"
#include "ith/shapes/ShapeMesh.h"
#include "ith/shapes/ShapeRenderer.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ith {

namespace {

ITH_LOG_CATEGORY(Viewport);

using serialization::Value;

// How much of the theme's selection colour a selected shape takes.
constexpr float kSelectionTint = 0.5f;

// The snapping steps the toolbar offers per tool, in ith.viewport.set_snap's units (ADR-0055 rule 19).
constexpr std::array<float, 6> kTranslateSnapSteps{0.01f, 0.05f, 0.1f, 0.25f, 0.5f, 1.0f};
constexpr std::array<float, 7> kRotateSnapSteps{1.0f, 5.0f, 10.0f, 15.0f, 30.0f, 45.0f, 90.0f};
constexpr std::array<float, 5> kScaleSnapSteps{0.05f, 0.1f, 0.25f, 0.5f, 1.0f};

// A snapping step as the toolbar shows it, in set_snap's units: the store keeps rotation in radians.
float shownSnapStep(ViewportTool tool, float step) {
    return tool == ViewportTool::Rotate ? glm::degrees(step) : step;
}

// The step with its unit: "0.1 m", "10°" or "0.25".
std::string snapStepLabel(ViewportTool tool, float shown) {
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%g", static_cast<double>(shown));
    std::string label = text.data();
    switch (tool) {
        case ViewportTool::Translate:
            return label + " m";
        case ViewportTool::Rotate:
            return label + "\xC2\xB0";
        case ViewportTool::Scale:
            break;
    }
    return label;
}

// The last item's rectangle, in ImGui's coordinates (window pixels at a framebuffer scale of 1).
UiRect rectOfItem() {
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    return UiRect{.x = min.x, .y = min.y, .width = max.x - min.x, .height = max.y - min.y};
}

// Where the grid has faded out: this far, plus this many times the camera's height, in metres.
constexpr float kGridFadeDistance = 50.0f;
constexpr float kGridFadePerHeight = 10.0f;

// The push constants of Shapes.slang. They are at rhi::kMaxPushConstantSize (128 bytes), so the
// entity's id texel (pickTexel()) rides in the words the local-to-view 3x3 leaves free after its
// first two rows, instead of a per-draw buffer (ADR-0047 item 4). The layout matches the shader's
// 16-byte packing: a float3 and a uint share each row.
struct ShapeConstants {
    std::array<Vec4, 4> clip{};
    Vec3 view0{0.0f};
    std::uint32_t entityIndex = 0;
    Vec3 view1{0.0f};
    std::uint32_t entityGeneration = 0;
    Vec4 view2{0.0f};
    Vec3 color{0.0f};
    std::uint32_t vertices = 0;
};

static_assert(sizeof(ShapeConstants) == kViewportShapesConstantsSize);
static_assert(kViewportShapesConstantsSize == rhi::kMaxPushConstantSize, "no word is left for more per-draw data");
static_assert(offsetof(ShapeConstants, entityIndex) == 76);
static_assert(offsetof(ShapeConstants, entityGeneration) == 92);
static_assert(offsetof(ShapeConstants, view2) == 96);

// The push constants of Grid.slang.
struct GridConstants {
    Vec4 right{0.0f};
    Vec4 up{0.0f};
    Vec4 forward{0.0f};
    Vec4 camera{0.0f};
    std::array<std::uint32_t, 4> colors{};
};

static_assert(sizeof(GridConstants) == kViewportGridConstantsSize);

// One shape draw of a frame.
struct ShapeDraw {
    ShapeConstants constants;
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
};

constexpr std::uint64_t alignUp(std::uint64_t value, std::uint64_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

// The index of instance `instance` in the Viewports store.
std::optional<std::size_t> indexOf(std::string_view instance) {
    for (std::size_t index = 0; index < kMaxViewports; ++index) {
        if (Viewports::instanceId(index) == instance) {
            return index;
        }
    }
    return std::nullopt;
}

// Row `row` of `matrix` (glm is column-major).
Vec4 rowOf(const Mat4& matrix, int row) {
    return {matrix[0][row], matrix[1][row], matrix[2][row], matrix[3][row]};
}

// The colour as the grid shader reads it: sRGB channels, red in the lowest byte, then alpha.
std::uint32_t packed(ThemeColor color) {
    return ((color.rgb >> 16) & 0xFFu) | (color.rgb & 0xFF00u) | ((color.rgb & 0xFFu) << 16) |
           (std::uint32_t{color.alpha} << 24);
}

Vec3 linearRgb(ThemeColor color) {
    const std::array<float, 4> linear = linearColor(color);
    return {linear[0], linear[1], linear[2]};
}

// A target side in whole pixels for `pixels`, at most `limit`: 0 for no area.
std::uint32_t targetSide(float pixels, std::uint32_t limit) {
    const double clamped = std::clamp(static_cast<double>(pixels), 0.0, static_cast<double>(limit));
    return static_cast<std::uint32_t>(std::lround(clamped));
}

Unexpected<Error> viewportError(const char* what, const rhi::Error& error) {
    return makeError("editor_ui.viewport_failed", std::string(what) + ": " + error.toString());
}

// Runs a toolbar command, logging a refusal.
void run(EditorSession& session, std::string_view id, const Value& args = {}) {
    if (const Expected<Value> result = session.execute(id, args); !result) {
        ITH_LOG_WARNING(Viewport, "{}", result.error().message);
    }
}

// What an instance last rendered: when any of it changes, the scene renders again. The camera's
// speed step and pivot change nothing drawn, so they are left out; so is the selection in game view.
// The target's size is not here: a new target forgets what was rendered.
struct ViewportRendered {
    Vec3 position{0.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float fovX = 0.0f;
    // The drawn world's EditorChanges: structure, values and document counters, summed.
    std::uint64_t document = 0;
    // The active world's selection counter; 0 in game view.
    std::uint64_t selection = 0;
    // The active world's identity (ActiveWorld::identity): Play and Stop change the world the
    // selection comes from and the play viewport's world, even when every counter happens to match.
    std::uint64_t identity = 0;
    bool gameView = false;
    // Whether the grid pass ran: the viewport's flag, never in game view.
    bool grid = false;

    friend bool operator==(const ViewportRendered&, const ViewportRendered&) = default;
};

// The axis triad, in logical points: an arm's length and line width, how far beyond the arm's end
// its letter's centre sits, and the gap between the triad and the image's bottom-left corner.
constexpr float kTriadArmLength = 24.0f;
constexpr float kTriadLineWidth = 2.0f;
constexpr float kTriadLetterGap = 8.0f;
constexpr float kTriadMargin = 6.0f;

// The play overlay (spec 3.13): the border's width and the labels' padding in logical points, and
// how opaque the backdrop behind a label is.
constexpr float kPlayBorderWidth = 2.0f;
constexpr float kPlayLabelPadding = 6.0f;
constexpr float kPlayLabelBackdrop = 0.75f;

// The gizmo's strokes, in logical points: the arrows' line width (wider when highlighted), their
// heads' length and half width, and the plane squares' outline.
constexpr float kGizmoLineWidth = 2.0f;
constexpr float kGizmoHighlightWidth = 3.0f;
constexpr float kGizmoHeadLength = 14.0f;
constexpr float kGizmoHeadHalfWidth = 5.0f;
constexpr float kGizmoOutlineWidth = 1.0f;
// How opaque a plane square's fill is, and a highlighted one's.
constexpr float kGizmoPlaneFill = 0.35f;
constexpr float kGizmoHighlightFill = 0.6f;

// The theme colour as ImGui's vertex colour (srgbColor), its alpha times `opacity`.
ImU32 vertexColor(ThemeColor color, float opacity) {
    const std::array<float, 4> channels = srgbColor(color);
    return ImGui::ColorConvertFloat4ToU32(
        ImVec4(channels[0], channels[1], channels[2], channels[3] * std::clamp(opacity, 0.0f, 1.0f)));
}

// Image pixel `pixel` in ImGui coordinates: `origin` is the image's top-left corner there, `scale`
// the framebuffer scale.
ImVec2 toUi(Vec2 pixel, ImVec2 origin, ImVec2 scale) {
    return {origin.x + pixel.x / scale.x, origin.y + pixel.y / scale.y};
}

// The theme's gizmo axis colours: X, Y, Z.
std::array<ThemeColor, 3> axisColors(const ThemeTokens& theme) {
    return {theme.gizmoAxisX, theme.gizmoAxisY, theme.gizmoAxisZ};
}

// The plane squares of the translate and scale gizmos onto `list`, over the image whose top-left
// corner is `origin` in ImGui coordinates; the layout is in image pixels, `scale` the framebuffer
// scale. Each is in the colour of the axis normal to it, the highlighted one in the theme's
// gizmoHovered; they fade with their opacity and those at 0 aren't drawn.
void drawGizmoPlanes(ImDrawList& list, const GizmoLayout& layout, GizmoHandle highlighted, ImVec2 origin, ImVec2 scale,
                     float displayScale, const ThemeTokens& theme) {
    // Points to ImGui coordinates: the display scale gives pixels, the framebuffer scale coordinates.
    const float points = displayScale / scale.x;
    const std::array<ThemeColor, 3> colors = axisColors(theme);
    for (std::size_t plane = 0; plane < 3; ++plane) {
        const float opacity = layout.planeOpacity[plane];
        if (!(opacity > 0.0f)) {
            continue;
        }
        const std::array<std::size_t, 2> axes = gizmoPlaneAxes(plane);
        const bool lit = highlighted == gizmoPlaneHandle(plane);
        const ThemeColor color = lit ? theme.gizmoHovered : colors[3 - axes[0] - axes[1]];
        const std::array<Vec2, 4>& corners = layout.planes[plane];
        list.AddQuadFilled(toUi(corners[0], origin, scale), toUi(corners[1], origin, scale),
                           toUi(corners[2], origin, scale), toUi(corners[3], origin, scale),
                           vertexColor(color, opacity * (lit ? kGizmoHighlightFill : kGizmoPlaneFill)));
        list.AddQuad(toUi(corners[0], origin, scale), toUi(corners[1], origin, scale), toUi(corners[2], origin, scale),
                     toUi(corners[3], origin, scale), vertexColor(color, opacity), kGizmoOutlineWidth * points);
    }
}

// Draws the translate gizmo (ADR-0042 rule 24) onto `list`, with the arguments of drawGizmoPlanes():
// the plane squares first (drawGizmoPlanes()), the arrows over them, the highlighted handle in
// gizmoHovered and a highlighted arrow wider.
void drawGizmoTranslate(ImDrawList& list, const GizmoLayout& layout, GizmoHandle highlighted, ImVec2 origin,
                        ImVec2 scale, float displayScale, const ThemeTokens& theme) {
    drawGizmoPlanes(list, layout, highlighted, origin, scale, displayScale, theme);
    const float points = displayScale / scale.x;
    const std::array<ThemeColor, 3> colors = axisColors(theme);
    const ImVec2 center = toUi(layout.center, origin, scale);
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float opacity = layout.axisOpacity[axis];
        if (!(opacity > 0.0f)) {
            continue;
        }
        const bool lit = highlighted == gizmoAxisHandle(axis);
        const ImU32 color = vertexColor(lit ? theme.gizmoHovered : colors[axis], opacity);
        const ImVec2 tip = toUi(layout.axisEnds[axis], origin, scale);
        const float dx = tip.x - center.x;
        const float dy = tip.y - center.y;
        const float length = std::sqrt(dx * dx + dy * dy);
        if (!(length > 0.0f)) {
            continue;
        }
        const ImVec2 along(dx / length, dy / length);
        const ImVec2 across(-along.y, along.x);
        // A head at most half the arrow, so a foreshortened arrow keeps its shaft.
        const float head = std::min(kGizmoHeadLength * points, 0.5f * length);
        const float halfWidth = kGizmoHeadHalfWidth * points * head / (kGizmoHeadLength * points);
        const ImVec2 base(tip.x - along.x * head, tip.y - along.y * head);
        list.AddLine(center, base, color, (lit ? kGizmoHighlightWidth : kGizmoLineWidth) * points);
        list.AddTriangleFilled(tip, ImVec2(base.x + across.x * halfWidth, base.y + across.y * halfWidth),
                               ImVec2(base.x - across.x * halfWidth, base.y - across.y * halfWidth), color);
    }
}

// Draws the scale gizmo (ADR-0055 rules 10 and 16) onto `list`, as drawGizmoTranslate() draws the translate
// gizmo: the plane squares, each axis as a line ending in a filled square (its cube), and over them
// the centre square in the theme's text colour, which never fades. Returns how many axes, each with
// its cube, were drawn.
std::size_t drawGizmoScale(ImDrawList& list, const GizmoScaleLayout& gizmo, GizmoHandle highlighted, ImVec2 origin,
                           ImVec2 scale, float displayScale, const ThemeTokens& theme) {
    const GizmoLayout& layout = gizmo.handles;
    drawGizmoPlanes(list, layout, highlighted, origin, scale, displayScale, theme);
    // A filled square of `halfPixels` image pixels half side around `at`.
    const auto square = [&list, scale](ImVec2 at, float halfPixels, ImU32 color) {
        const ImVec2 half(halfPixels / scale.x, halfPixels / scale.y);
        list.AddRectFilled(ImVec2(at.x - half.x, at.y - half.y), ImVec2(at.x + half.x, at.y + half.y), color);
    };
    const float points = displayScale / scale.x;
    const std::array<ThemeColor, 3> colors = axisColors(theme);
    const ImVec2 center = toUi(layout.center, origin, scale);
    std::size_t cubes = 0;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float opacity = layout.axisOpacity[axis];
        if (!(opacity > 0.0f)) {
            continue;
        }
        const bool lit = highlighted == gizmoAxisHandle(axis);
        const ImU32 color = vertexColor(lit ? theme.gizmoHovered : colors[axis], opacity);
        const ImVec2 end = toUi(layout.axisEnds[axis], origin, scale);
        list.AddLine(center, end, color, (lit ? kGizmoHighlightWidth : kGizmoLineWidth) * points);
        square(end, gizmo.cubeHalfPixels, color);
        ++cubes;
    }
    square(center, gizmo.centerHalfPixels,
           vertexColor(highlighted == GizmoHandle::Center ? theme.gizmoHovered : theme.text, 1.0f));
    return cubes;
}

// A rotate or scale drag's text: how far below and right of the pointer it sits and its backdrop's
// padding, in logical points, and the backdrop's opacity.
constexpr float kGizmoLabelOffset = 16.0f;
constexpr float kGizmoLabelPadding = 3.0f;
constexpr float kGizmoLabelBackdrop = 0.75f;

// The angle as the drag's text shows it (ADR-0055 rule 9): signed degrees, one decimal, "+37.5°".
std::string gizmoAngleLabel(float degrees) {
    // Rounded first, then a negative zero made positive, so a drag back to the start shows +0.0°.
    const float rounded = std::round(degrees * 10.0f) / 10.0f;
    const float shown = rounded == 0.0f ? 0.0f : rounded;
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%+.1f\xC2\xB0", static_cast<double>(shown));
    return text.data();
}

// The factor as the drag's text shows it (ADR-0055 rule 16): two decimals, "×1.25".
std::string gizmoFactorLabel(float factor) {
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "\xC3\x97%.2f", static_cast<double>(factor));
    return text.data();
}

// Whether a ring segment of `part` is drawn in the front pass (`front`) or the back pass.
bool inRingPass(GizmoRingPart part, bool front) {
    return front ? part == GizmoRingPart::Front || part == GizmoRingPart::Grabbable : part == GizmoRingPart::Back;
}

// Strokes the segments of one ring that are in the pass `front` (inRingPass) onto `list`: `ring` is
// its points in ImGui coordinates, `parts` its segments. Each run of consecutive segments in the pass
// is one polyline, so the joins stay smooth; a ring all in the pass is one closed polyline.
void strokeRingPass(ImDrawList& list, const std::array<ImVec2, kGizmoRingPoints>& ring,
                    const std::array<GizmoRingPart, kGizmoRingPoints>& parts, bool front, ImU32 color, float width) {
    constexpr std::size_t kCount = kGizmoRingPoints;
    const auto in = [&parts, front](std::size_t segment) { return inRingPass(parts[segment % kCount], front); };
    // Start at a segment that begins a run, so no run wraps past the last point.
    std::optional<std::size_t> start;
    for (std::size_t segment = 0; segment < kCount && !start.has_value(); ++segment) {
        if (in(segment) && !in(segment + kCount - 1)) {
            start = segment;
        }
    }
    if (!start.has_value()) {
        if (in(0)) {
            list.AddPolyline(ring.data(), static_cast<int>(kCount), color, width, ImDrawFlags_Closed);
        }
        return;
    }
    std::array<ImVec2, kCount + 1> run{};
    std::size_t length = 0;
    for (std::size_t step = 0; step <= kCount; ++step) {
        const std::size_t segment = (*start + step) % kCount;
        if (step < kCount && in(segment)) {
            if (length == 0) {
                run[length++] = ring[segment];
            }
            run[length++] = ring[(segment + 1) % kCount];
            continue;
        }
        if (length >= 2) {
            list.AddPolyline(run.data(), static_cast<int>(length), color, width);
        }
        length = 0;
    }
}

// Draws the rotate gizmo's rings (ADR-0055 rules 4 and 9) onto `list`, as drawGizmoTranslate() draws the
// translate gizmo: every ring, or only `only` when it names one (the ring a drag holds), in the axis
// colours, `highlighted` in gizmoHovered and wider. Back segments are drawn first at
// kGizmoFaintOpacity, then the front ones opaque over them; Hidden segments aren't drawn.
void drawGizmoRings(ImDrawList& list, const GizmoRingLayout& rings, GizmoHandle only, GizmoHandle highlighted,
                    ImVec2 origin, ImVec2 scale, float displayScale, const ThemeTokens& theme) {
    const float points = displayScale / scale.x;
    const std::array<ThemeColor, 3> colors = axisColors(theme);
    std::array<std::array<ImVec2, kGizmoRingPoints>, 3> ui{};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        for (std::size_t point = 0; point < kGizmoRingPoints; ++point) {
            ui[axis][point] = toUi(rings.points[axis][point], origin, scale);
        }
    }
    for (const bool front : {false, true}) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const GizmoHandle handle = gizmoAxisHandle(axis);
            if (only != GizmoHandle::None && handle != only) {
                continue;
            }
            const bool lit = handle == highlighted;
            const ImU32 color = vertexColor(lit ? theme.gizmoHovered : colors[axis], front ? 1.0f : kGizmoFaintOpacity);
            const float width = (lit ? kGizmoHighlightWidth : kGizmoLineWidth) * points;
            strokeRingPass(list, ui[axis], rings.parts[axis], front, color, width);
        }
    }
}

// Draws a rotate drag's swept arc (ADR-0055 rule 9) onto `list`, filled from the pivot in
// gizmoHovered at kGizmoFaintOpacity; nothing without two points.
void drawGizmoSweep(ImDrawList& list, const GizmoRingSweep& sweep, ImVec2 origin, ImVec2 scale,
                    const ThemeTokens& theme) {
    const std::size_t count = std::min(sweep.count, sweep.points.size());
    if (count < 2) {
        return;
    }
    // The sector from the pivot: concave past half a turn.
    std::array<ImVec2, kGizmoRingPoints + 2> sector{};
    sector[0] = toUi(sweep.center, origin, scale);
    for (std::size_t point = 0; point < count; ++point) {
        sector[point + 1] = toUi(sweep.points[point], origin, scale);
    }
    list.AddConcavePolyFilled(sector.data(), static_cast<int>(count + 1),
                              vertexColor(theme.gizmoHovered, kGizmoFaintOpacity));
}

// Draws a gizmo drag's `label` (the angle or the factor) onto `list` in the theme's text colour, on a backdrop,
// below and right of `pointer`, moved left and up as needed to keep the backdrop inside the image from
// `imageMin` to `imageMax` (its top-left corner wins when the image is smaller than the backdrop).
// Everything is in ImGui coordinates; `points` converts logical points to them. Returns the
// backdrop's top-left and bottom-right corners.
std::array<ImVec2, 2> drawGizmoLabel(ImDrawList& list, std::string_view label, ImVec2 pointer, ImVec2 imageMin,
                                     ImVec2 imageMax, float points, const ThemeTokens& theme) {
    const char* begin = label.data();
    const char* end = label.data() + label.size();
    const ImVec2 extent = ImGui::CalcTextSize(begin, end);
    const float padding = kGizmoLabelPadding * points;
    const float offset = kGizmoLabelOffset * points;
    const auto place = [padding](float wanted, float low, float high, float length) {
        return std::max(low + padding, std::min(wanted, high - padding - length));
    };
    const ImVec2 at(place(pointer.x + offset, imageMin.x, imageMax.x, extent.x),
                    place(pointer.y + offset, imageMin.y, imageMax.y, extent.y));
    const std::array<ImVec2, 2> backdrop{ImVec2(at.x - padding, at.y - padding),
                                         ImVec2(at.x + extent.x + padding, at.y + extent.y + padding)};
    list.AddRectFilled(backdrop[0], backdrop[1], vertexColor(theme.background, kGizmoLabelBackdrop));
    list.AddText(at, vertexColor(theme.text, 1.0f), begin, end);
    return backdrop;
}

// The play session drawn by viewport `index`, or null when it draws the editor world (ADR-0053
// decision 16).
PlaySession* playSessionOf(EditorSession& session, std::size_t index) {
    PlaySession* play = session.play();
    return play != nullptr && play->viewport() == index ? play : nullptr;
}

// What viewport `index` draws (ADR-0053 decisions 16 and 17): the game world for the play viewport,
// as game view while possessed, the editor world otherwise. `slot` is 1 for the game world and 0 for
// the editor world, to propagate each once per graph.
struct DrawnScene {
    World* world = nullptr;
    const EditorChanges* changes = nullptr;
    bool gameView = false;
    std::size_t slot = 0;
};

DrawnScene drawnScene(EditorSession& session, std::size_t index, const ViewportState& state) {
    if (PlaySession* play = playSessionOf(session, index); play != nullptr) {
        return {.world = &play->mutableWorld(),
                .changes = &play->changes(),
                .gameView = state.gameView || play->possessed(),
                .slot = 1};
    }
    return {.world = &session.document().mutableWorld(),
            .changes = &session.document().changes(),
            .gameView = state.gameView,
            .slot = 0};
}

// The play viewport's indicator over its image (spec 3.13): a border in the state's colour, 2 points
// wide, the state's word in the top-left corner and, below it, the capture hint. `origin` and `size`
// are the image in ImGui coordinates; `points` converts logical points to them.
void drawPlayOverlay(ImDrawList& list, const ViewportPlayOverlay& overlay, ImVec2 origin, ImVec2 size, float points,
                     const ThemeTokens& theme) {
    const float border = kPlayBorderWidth * points;
    const ImU32 color = vertexColor(overlay.border, 1.0f);
    list.AddRect(ImVec2(origin.x + border * 0.5f, origin.y + border * 0.5f),
                 ImVec2(origin.x + size.x - border * 0.5f, origin.y + size.y - border * 0.5f), color, 0.0f, border);
    const float padding = kPlayLabelPadding * points;
    ImVec2 at(origin.x + border + padding, origin.y + border + padding);
    const ImU32 backdrop = vertexColor(theme.background, kPlayLabelBackdrop);
    const auto label = [&](std::string_view text, ImU32 textColor) {
        const char* begin = text.data();
        const char* end = text.data() + text.size();
        const ImVec2 extent = ImGui::CalcTextSize(begin, end);
        list.AddRectFilled(ImVec2(at.x - padding, at.y - padding * 0.5f),
                           ImVec2(at.x + extent.x + padding, at.y + extent.y + padding * 0.5f), backdrop);
        list.AddText(at, textColor, begin, end);
        at.y += extent.y + padding;
    };
    list.PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
    label(overlay.label, color);
    if (overlay.captureHint) {
        label(kPlayCaptureHint, vertexColor(theme.text, 1.0f));
    }
    list.PopClipRect();
}

// The axis triad in the bottom-left corner of the image at `origin`, `size` in ImGui coordinates;
// `points` converts logical points to them. std::nullopt, and nothing drawn, when the image is too
// small to hold it. The result is in image pixels (`scale` per ImGui coordinate).
std::optional<ViewportAxisTriad> drawAxisTriad(ImDrawList& list, const EditorCamera& camera, ImVec2 origin, ImVec2 size,
                                               ImVec2 scale, float points, const ThemeTokens& theme) {
    const float length = kTriadArmLength * points;
    const float gap = kTriadLetterGap * points;
    // How far the letters reach from the triad's centre.
    const float radius = length + gap + ImGui::GetFontSize() * 0.5f;
    const float reach = kTriadMargin * points + radius;
    if (size.x < 2.0f * reach || size.y < 2.0f * reach) {
        return std::nullopt;
    }
    const ImVec2 centre(origin.x + reach, origin.y + size.y - reach);
    const std::array<ThemeColor, 3> colors{theme.gizmoAxisX, theme.gizmoAxisY, theme.gizmoAxisZ};
    constexpr std::array<const char*, 3> kLetters{"X", "Y", "Z"};
    const ViewportAxisTriad drawn{.arms = axisTriad(camera),
                                  .centre = {(centre.x - origin.x) * scale.x, (centre.y - origin.y) * scale.y},
                                  .armLength = length * scale.x};
    // Far arms first, so near ones cover them, their letters included.
    for (const AxisTriadArm& arm : drawn.arms) {
        const ImU32 color = vertexColor(colors[arm.axis], 1.0f);
        const ImVec2 end(centre.x + arm.direction.x * length, centre.y + arm.direction.y * length);
        list.AddLine(centre, end, color, kTriadLineWidth * points);
        // The letter beyond the arm's end; on the centre for an arm along the view.
        const ImVec2 extent = ImGui::CalcTextSize(kLetters[arm.axis]);
        list.AddText(
            ImVec2(end.x + arm.direction.x * gap - extent.x * 0.5f, end.y + arm.direction.y * gap - extent.y * 0.5f),
            color, kLetters[arm.axis]);
    }
    return drawn;
}

// `drawn` is the drawn world's counters, `active` the active world, which the tint's selection is of.
ViewportRendered renderedKey(const ViewportState& state, bool gameView, const EditorChanges& drawn,
                             const ActiveWorld& active) {
    return {.position = state.camera.position,
            .yaw = state.camera.yaw,
            .pitch = state.camera.pitch,
            .fovX = state.camera.fovX,
            .document = drawn.structure() + drawn.values() + drawn.document(),
            .selection = gameView ? 0 : active.changes.selection(),
            .identity = active.identity,
            .gameView = gameView,
            .grid = !gameView && state.grid};
}

} // namespace

struct ViewportPanel::Instance {
    // A click whose texel is being copied: the device frame that copies it, how it selects, and the
    // active world's identity when it was copied. A pick read after Play or Stop changed the active
    // world is dropped: its texel names an entity of a world that is no longer drawn there (world ids
    // and slots are reused, so the texel alone can't tell).
    struct Pick {
        std::uint64_t frame = 0;
        PickMode mode = PickMode::Replace;
        std::uint64_t identity = 0;
    };

    // "Viewport <n> colour" and "Viewport <n> ids", the targets' debug names.
    std::string name;
    std::string idName;
    rhi::TextureHandle color;
    rhi::TextureDesc desc;
    UiTextureId texture = 0;
    // The id target, created and released with the colour target; its state between graphs.
    rhi::TextureHandle ids;
    rhi::TextureDesc idDesc;
    rg::ImportedState idState;
    // At most one per instance: a newer click replaces it.
    std::optional<Pick> pick;
    std::optional<ViewportRendered> rendered;
    // The gizmo the last draw() drew, or std::nullopt when it drew none.
    std::optional<ViewportGizmoDrawn> gizmo;
    // The play overlay the last draw() drew, or std::nullopt when it drew none.
    std::optional<ViewportPlayOverlay> overlay;
    // The axis triad the last draw() drew, or std::nullopt when it drew none.
    std::optional<ViewportAxisTriad> triad;
    // The toolbar the last draw() drew; std::nullopt before the first.
    std::optional<ViewportToolbar> toolbar;
    // Drawn in this frame: draw() sets it, newFrame() releases the target when it is still unset
    // and clears it.
    bool drawn = false;
    // The size a target couldn't be created at, so it is tried again only at another size.
    std::uint32_t failedWidth = 0;
    std::uint32_t failedHeight = 0;
    // The image was larger than the device's largest texture once: logged.
    bool clampLogged = false;
};

ViewportPanel::ViewportPanel(EditorSession& session, EditorUi& ui, rhi::Device& device)
    : m_session(&session), m_ui(&ui), m_device(&device) {
    for (std::size_t index = 0; index < kMaxViewports; ++index) {
        m_instances[index] = std::make_unique<Instance>();
        m_instances[index]->name = "Viewport " + std::to_string(index + 1) + " colour";
        m_instances[index]->idName = "Viewport " + std::to_string(index + 1) + " ids";
    }
}

Expected<std::unique_ptr<ViewportPanel>> ViewportPanel::create(EditorSession& session, EditorUi& ui,
                                                               rhi::Device& device, const ViewportShaderCode& shaders) {
    ITH_ASSERT_MSG(!shaders.shapesVertex.empty() && !shaders.shapesPixel.empty() && !shaders.gridVertex.empty() &&
                       !shaders.gridPixel.empty(),
                   "the viewport needs all four compiled shader stages");
    std::unique_ptr<ViewportPanel> panel(new ViewportPanel(session, ui, device));

    const std::array colorTargets{rhi::ColorTarget{.format = kViewportColorFormat, .blend = rhi::BlendMode::Opaque},
                                  rhi::ColorTarget{.format = kViewportIdFormat, .blend = rhi::BlendMode::Opaque}};
    const std::array shapeShaders{rhi::ShaderDesc{.stage = rhi::ShaderStage::Vertex,
                                                  .code = shaders.shapesVertex,
                                                  .entryPoint = kViewportShapesVertexEntry,
                                                  .constantsSize = kViewportShapesConstantsSize},
                                  rhi::ShaderDesc{.stage = rhi::ShaderStage::Pixel,
                                                  .code = shaders.shapesPixel,
                                                  .entryPoint = kViewportShapesPixelEntry,
                                                  .constantsSize = kViewportShapesConstantsSize}};
    Expected<rhi::PipelineHandle, rhi::Error> shapes =
        device.createGraphicsPipeline({.shaders = shapeShaders,
                                       .colorTargets = colorTargets,
                                       .depthFormat = rhi::Format::D32Float,
                                       .depth = {.test = true, .write = true, .compare = rhi::CompareOp::GreaterEqual},
                                       .cullMode = rhi::CullMode::None,
                                       .debugName = "Viewport shapes"});
    if (!shapes) {
        return viewportError("the viewport shapes pipeline could not be created", shapes.error());
    }
    panel->m_shapesPipeline = *shapes;

    const std::array gridTargets{rhi::ColorTarget{.format = kViewportColorFormat, .blend = rhi::BlendMode::Alpha}};
    const std::array gridShaders{rhi::ShaderDesc{.stage = rhi::ShaderStage::Vertex,
                                                 .code = shaders.gridVertex,
                                                 .entryPoint = kViewportGridVertexEntry},
                                 rhi::ShaderDesc{.stage = rhi::ShaderStage::Pixel,
                                                 .code = shaders.gridPixel,
                                                 .entryPoint = kViewportGridPixelEntry,
                                                 .constantsSize = kViewportGridConstantsSize}};
    Expected<rhi::PipelineHandle, rhi::Error> grid =
        device.createGraphicsPipeline({.shaders = gridShaders,
                                       .colorTargets = gridTargets,
                                       .depthFormat = rhi::Format::D32Float,
                                       .depth = {.test = true, .write = false, .compare = rhi::CompareOp::GreaterEqual},
                                       .cullMode = rhi::CullMode::None,
                                       .debugName = "Viewport grid"});
    if (!grid) {
        return viewportError("the viewport grid pipeline could not be created", grid.error());
    }
    panel->m_gridPipeline = *grid;

    // Every shape's unit mesh in one buffer, written once: vertices, then indices offset to their
    // shape's first vertex, so a draw needs no vertex offset.
    std::vector<ShapeVertex> vertices;
    std::vector<std::uint16_t> indices;
    for (std::size_t shape = 0; shape < kShapeChoices.size(); ++shape) {
        const ShapeMesh mesh = shapeMesh(kShapeChoices[shape].shape);
        const std::size_t base = vertices.size();
        ITH_ASSERT_MSG(base + mesh.vertices.size() <= std::numeric_limits<std::uint16_t>::max(),
                       "every shape's vertices fit 16-bit indices");
        panel->m_meshes[shape] = {.firstIndex = static_cast<std::uint32_t>(indices.size()),
                                  .indexCount = static_cast<std::uint32_t>(mesh.indices.size())};
        vertices.insert(vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
        for (const std::uint16_t index : mesh.indices) {
            indices.push_back(static_cast<std::uint16_t>(base + index));
        }
    }
    const std::uint64_t vertexBytes = vertices.size() * sizeof(ShapeVertex);
    panel->m_indexOffset = alignUp(vertexBytes, 16);
    panel->m_meshDesc = {.size = alignUp(panel->m_indexOffset + indices.size() * sizeof(std::uint16_t), 16),
                         .usage = rhi::BufferUsage::ShaderRead | rhi::BufferUsage::Index,
                         .memory = rhi::MemoryType::Upload,
                         .debugName = "Viewport shapes"};
    Expected<rhi::BufferHandle, rhi::Error> mesh = device.createBuffer(panel->m_meshDesc);
    if (!mesh) {
        return viewportError("the viewport shapes buffer could not be created", mesh.error());
    }
    panel->m_mesh = *mesh;
    const std::span<std::byte> memory = device.mappedMemory(panel->m_mesh);
    if (memory.size() < panel->m_meshDesc.size) {
        return makeError("editor_ui.viewport_failed", "the viewport shapes buffer has no mapped memory of its size");
    }
    std::memcpy(memory.data(), vertices.data(), vertexBytes);
    std::memcpy(memory.data() + panel->m_indexOffset, indices.data(), indices.size() * sizeof(std::uint16_t));

    // One texel slot per instance, each at the copy offset alignment; the CPU only reads it.
    panel->m_picksDesc = {.size = kMaxViewports * rhi::kTextureCopyOffsetAlignment,
                          .usage = rhi::BufferUsage::CopyDst,
                          .memory = rhi::MemoryType::Readback,
                          .debugName = "Viewport picks"};
    Expected<rhi::BufferHandle, rhi::Error> picks = device.createBuffer(panel->m_picksDesc);
    if (!picks) {
        return viewportError("the viewport picks buffer could not be created", picks.error());
    }
    panel->m_picks = *picks;
    if (device.mappedMemory(panel->m_picks).size() < panel->m_picksDesc.size) {
        return makeError("editor_ui.viewport_failed", "the viewport picks buffer has no mapped memory of its size");
    }
    return panel;
}

ViewportPanel::~ViewportPanel() {
    for (const std::unique_ptr<Instance>& instance : m_instances) {
        release(*instance);
    }
    m_device->destroy(m_picks);
    m_device->destroy(m_mesh);
    m_device->destroy(m_gridPipeline);
    m_device->destroy(m_shapesPipeline);
}

void ViewportPanel::release(Instance& instance) {
    if (instance.texture != 0) {
        m_ui->unregisterUserTexture(instance.texture);
        instance.texture = 0;
    }
    if (instance.color != rhi::TextureHandle{}) {
        m_device->destroy(instance.color);
        instance.color = {};
    }
    // A pick already copied reads the picks buffer, not the target, so it stays.
    if (instance.ids != rhi::TextureHandle{}) {
        m_device->destroy(instance.ids);
        instance.ids = {};
    }
    instance.idState = {};
    instance.rendered.reset();
}

void ViewportPanel::resize(Instance& instance, std::uint32_t width, std::uint32_t height) {
    release(instance);
    const rhi::TextureDesc desc{.width = width,
                                .height = height,
                                .format = kViewportColorFormat,
                                .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::Sampled,
                                .debugName = instance.name};
    const rhi::TextureDesc idDesc{.width = width,
                                  .height = height,
                                  .format = kViewportIdFormat,
                                  .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::CopySrc,
                                  .debugName = instance.idName};
    // Logged once: draw() tries again only at another size.
    const auto failed = [&](const rhi::Error& error) {
        instance.failedWidth = width;
        instance.failedHeight = height;
        ITH_LOG_WARNING(Viewport, "The viewport targets of {} x {} pixels could not be created: {}", width, height,
                        error.toString());
    };
    Expected<rhi::TextureHandle, rhi::Error> color = m_device->createTexture(desc);
    if (!color) {
        failed(color.error());
        return;
    }
    Expected<rhi::TextureHandle, rhi::Error> ids = m_device->createTexture(idDesc);
    if (!ids) {
        m_device->destroy(*color);
        failed(ids.error());
        return;
    }
    instance.failedWidth = 0;
    instance.failedHeight = 0;
    instance.color = *color;
    instance.desc = desc;
    instance.ids = *ids;
    instance.idDesc = idDesc;
    // New targets: the renderer starts the colour one from Undefined, the id one starts from
    // ImportedState's default, and the scene renders into both.
    instance.texture = m_ui->registerUserTexture(*color, desc);
    if (instance.texture == 0) {
        release(instance);
        instance.failedWidth = width;
        instance.failedHeight = height;
    }
}

void ViewportPanel::drawToolbar(std::string_view instance, const ViewportState& state, ViewportToolbar& drawn) {
    EditorSession& session = *m_session;
    const Viewports& viewports = session.viewports();
    const ViewportTool tool = viewports.tool();
    const ThemeTokens& theme = m_ui->theme();
    const ImGuiStyle& style = ImGui::GetStyle();
    const auto textWidth = [](const std::string& text) { return ImGui::CalcTextSize(text.c_str(), nullptr, true).x; };
    const auto buttonWidth = [&](const std::string& face) { return textWidth(face) + style.FramePadding.x * 2.0f; };
    const auto checkboxWidth = [&](const std::string& label) {
        return ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + textWidth(label);
    };
    // Starts the next group of controls, `width` wide, on this row when it fits (after a separator
    // when `separated`), else at the start of a new row: a narrow viewport wraps its toolbar instead
    // of cutting it off.
    drawn.rows = 1;
    const auto next = [&](float width, bool separated) {
        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x < width + (separated ? detail::toolbarSeparatorWidth() : 0.0f)) {
            ImGui::NewLine();
            ++drawn.rows;
        } else if (separated) {
            detail::toolbarSeparator();
        }
    };

    // The tools as flat buttons with their icons and names, the current one in the active tool style,
    // as the main toolbar shows it.
    struct ToolChoice {
        ViewportTool tool;
        const Icon* icon;
        const char* label;
        std::string_view command;
    };

    const std::array<ToolChoice, 3> tools = {{
        {ViewportTool::Translate, &icons::kTranslate, "Translate", "ith.viewport.translate_tool"},
        {ViewportTool::Rotate, &icons::kRotate, "Rotate", "ith.viewport.rotate_tool"},
        {ViewportTool::Scale, &icons::kScale, "Scale", "ith.viewport.scale_tool"},
    }};
    for (std::size_t i = 0; i < tools.size(); ++i) {
        const ToolChoice& choice = tools[i];
        const std::string face = iconLabel(*choice.icon, choice.label);
        if (i > 0) {
            next(buttonWidth(face), false);
        }
        const bool active = tool == choice.tool;
        if (active) {
            pushActiveToolStyle(theme);
        } else {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4());
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4());
        }
        if (ImGui::Button(face.c_str())) {
            run(session, choice.command);
        }
        if (active) {
            popActiveToolStyle();
        } else {
            ImGui::PopStyleColor(2);
        }
        drawn.toolButtons[i] = {.rect = rectOfItem(), .active = active};
    }

    // The current tool's snapping (ADR-0055 rule 19): each command names the tool. The toggle and the
    // step list stay on one row.
    drawn.snapTool = tool;
    const SnapSetting snapping = viewports.snap(tool);
    const float shown = shownSnapStep(tool, snapping.step);
    drawn.snapLabel = snapStepLabel(tool, shown);
    // One width for every step, so the controls after it stay put.
    const float stepWidth = buttonWidth(dropdownLabel(nullptr, "0.25 m"));
    next(checkboxWidth("Snap") + style.ItemSpacing.x + stepWidth, true);
    bool snap = snapping.enabled;
    if (ImGui::Checkbox("Snap", &snap)) {
        Value args = Value::object();
        args.set("tool", Value::string(std::string(toolName(tool))));
        args.set("enabled", Value::boolean(snap));
        run(session, "ith.viewport.set_snap", args);
    }
    drawn.snapToggle = rectOfItem();
    ImGui::SameLine();
    if (detail::beginDropdown("##snap_step", dropdownLabel(nullptr, drawn.snapLabel), stepWidth)) {
        for (const float step : snapPresets(tool)) {
            const bool current = std::abs(step - shown) <= step * 1e-4f;
            pushSelectableStyle(current);
            if (ImGui::Selectable(snapStepLabel(tool, step).c_str(), current)) {
                Value args = Value::object();
                args.set("tool", Value::string(std::string(toolName(tool))));
                args.set("step", Value::real(step));
                run(session, "ith.viewport.set_snap", args);
            }
            popSelectableStyle();
        }
        ImGui::EndCombo();
    }

    // Scale is always along the selection's own axes (ADR-0055 rule 13): the toggle doesn't apply.
    drawn.spaceEnabled = tool != ViewportTool::Scale;
    const bool world = viewports.gizmoSpace() == GizmoSpace::World;
    const std::string space = dropdownLabel(world ? &icons::kGlobe : &icons::kBox, world ? "World" : "Local");
    next(buttonWidth(space), false);
    ImGui::BeginDisabled(!drawn.spaceEnabled);
    if (ImGui::Button((space + "###gizmo_space").c_str())) {
        run(session, "ith.viewport.toggle_gizmo_space");
    }
    ImGui::EndDisabled();
    drawn.spaceButton = rectOfItem();
    drawn.spaceTooltip = drawn.spaceEnabled ? "Gizmo axes: the world's, or the selection's own"
                                            : "Scale is always along the selection's own axes";
    ImGui::SetItemTooltip("%.*s", static_cast<int>(drawn.spaceTooltip.size()), drawn.spaceTooltip.data());

    next(checkboxWidth("Game View"), false);
    bool gameView = state.gameView;
    if (ImGui::Checkbox("Game View", &gameView)) {
        Value args = Value::object();
        args.set("viewport", Value::string(std::string(instance)));
        run(session, "ith.viewport.game_view", args);
    }

    // What the viewport shows besides the level.
    const std::string show = dropdownLabel(&icons::kEye, "Show");
    next(buttonWidth(show), false);
    if (detail::beginDropdown("##show", show)) {
        if (ImGui::MenuItem("Grid", nullptr, state.grid)) {
            Value args = Value::object();
            args.set("viewport", Value::string(std::string(instance)));
            run(session, "ith.viewport.toggle_grid", args);
        }
        drawn.gridItem = rectOfItem();
        ImGui::EndCombo();
    } else {
        drawn.showButton = rectOfItem();
    }

    // Text, not a menu: the wheel changes the step during a fly.
    const std::string speed = iconLabel(icons::kGauge, "Speed " + std::to_string(state.camera.speedStep));
    next(textWidth(speed), true);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(speed.c_str());
    drawn.speed = rectOfItem();
    ImGui::SetItemTooltip("The fly speed step, 1 to 8: hold the right mouse button and turn the wheel");
}

void ViewportPanel::draw(std::string_view instanceId) {
    const std::optional<std::size_t> index = indexOf(instanceId);
    ITH_ASSERT_MSG(index.has_value(), "a viewport instance is ith.viewport.1 to ith.viewport.4");
    if (!index.has_value()) {
        return;
    }
    ViewportState& state = m_session->viewports().at(*index);
    Instance& instance = *m_instances[*index];
    instance.drawn = true;
    instance.gizmo.reset();
    instance.overlay.reset();
    instance.triad.reset();
    drawToolbar(instanceId, state, instance.toolbar.emplace());

    // The image fills the rest of the window, its target sized in pixels.
    const ImVec2 size = ImGui::GetContentRegionAvail();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    const ImVec2 display = ImGui::GetMainViewport()->Pos;
    const float pixelWidth = std::max(size.x, 0.0f) * scale.x;
    const float pixelHeight = std::max(size.y, 0.0f) * scale.y;
    // Each side at most the device's largest texture: a larger image shows a stretched target.
    const std::uint32_t limit = m_device->capabilities().limits.maxTextureDimension2D;
    const std::uint32_t width = targetSide(pixelWidth, limit);
    const std::uint32_t height = targetSide(pixelHeight, limit);
    const bool oversize = pixelWidth > static_cast<float>(limit) || pixelHeight > static_cast<float>(limit);
    if (oversize && !instance.clampLogged) {
        instance.clampLogged = true;
        ITH_LOG_WARNING(Viewport, "The viewport image is larger than the largest texture ({} pixels); clamped", limit);
    }
    if (width == 0 || height == 0) {
        release(instance);
        state.imageSize = Vec2{0.0f};
        state.imageHovered = false;
        return;
    }
    const bool sizeChanged =
        instance.color == rhi::TextureHandle{} || instance.desc.width != width || instance.desc.height != height;
    const bool failedBefore = instance.failedWidth == width && instance.failedHeight == height;
    if (sizeChanged && !failedBefore) {
        resize(instance, width, height);
    }
    // The button keeps an LMB drag on the image from moving the window; hover is false while
    // anything (a floating panel, a popup) is drawn over the image.
    ImGui::InvisibleButton("##viewport_image", size);
    const bool hovered = ImGui::IsItemHovered();
    if (instance.texture != 0) {
        ImGui::GetWindowDrawList()->AddImage(static_cast<ImTextureID>(instance.texture), origin,
                                             ImVec2(origin.x + size.x, origin.y + size.y));
    }
    state.imagePosition = {(origin.x - display.x) * scale.x, (origin.y - display.y) * scale.y};
    state.imageSize = {pixelWidth, pixelHeight};
    state.imageHovered = hovered;
    const float displayScale = m_ui->displayScale();

    // The play viewport tells the game world from the editor world in every view (spec 3.13).
    if (const PlaySession* play = playSessionOf(*m_session, *index); play != nullptr) {
        const PlayIndicator indicator = playIndicator(*m_session);
        const ViewportPlayOverlay overlay{.border = playIndicatorColor(indicator, m_ui->theme()),
                                          .label = playIndicatorLabel(indicator),
                                          .captureHint = play->possessed() && !m_session->mouseCaptured()};
        drawPlayOverlay(*ImGui::GetWindowDrawList(), overlay, origin, size, displayScale / scale.x, m_ui->theme());
        instance.overlay = overlay;
    }

    // The gizmo over the image, clipped to it (ADR-0042 rule 24, ADR-0055 rules 4, 9, 10 and 16): the
    // handle being dragged, or else the one under the pointer, is highlighted, hit-tested as the
    // viewport consumer does.
    if (instance.texture == 0) {
        return;
    }
    // The axis triad over the image, under the gizmo; game view shows only what the game would.
    if (!drawnScene(*m_session, *index, state).gameView) {
        instance.triad = drawAxisTriad(*ImGui::GetWindowDrawList(), state.camera, origin, size, scale,
                                       displayScale / scale.x, m_ui->theme());
    }
    const std::optional<ViewportGizmo> gizmo = viewportGizmo(*m_session, state, displayScale);
    if (!gizmo.has_value()) {
        return;
    }
    GizmoHandle highlighted = gizmo->rotation.has_value() ? gizmo->rotation->ring : state.gizmoDrag;
    if (highlighted == GizmoHandle::None && hovered && ImGui::IsMousePosValid()) {
        const ImVec2 mouse = ImGui::GetMousePos();
        const Vec2 pixel{(mouse.x - origin.x) * scale.x, (mouse.y - origin.y) * scale.y};
        const float tolerance = kGizmoGrabTolerance * displayScale;
        switch (gizmo->tool) {
            case ViewportTool::Translate:
                highlighted = hitGizmo(gizmo->layout, pixel, tolerance);
                break;
            case ViewportTool::Rotate:
                highlighted = hitGizmoRings(gizmo->rings, pixel, tolerance);
                break;
            case ViewportTool::Scale:
                highlighted = hitGizmoScale(gizmo->scale, pixel, tolerance);
                break;
        }
    }
    ViewportGizmoDrawn& drawn = instance.gizmo.emplace();
    drawn.tool = gizmo->tool;
    drawn.highlighted = highlighted;
    const ThemeTokens& theme = m_ui->theme();
    ImDrawList& list = *ImGui::GetWindowDrawList();
    list.PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
    // Where a held rotate or scale drag's text goes: next to the pointer the drag last previewed at,
    // in image pixels. ImGui doesn't see the pointer during a held viewport drag: the consumer's is
    // used.
    std::optional<Vec2> labelPointer;
    switch (gizmo->tool) {
        case ViewportTool::Translate:
            drawGizmoTranslate(list, gizmo->layout, highlighted, origin, scale, displayScale, theme);
            break;
        case ViewportTool::Rotate:
            if (!gizmo->rotation.has_value()) {
                drawGizmoRings(list, gizmo->rings, GizmoHandle::None, highlighted, origin, scale, displayScale, theme);
                drawn.rings = 3;
            } else {
                // While dragging, only the dragged ring, over its swept arc, and the angle.
                const ViewportGizmoRotation& rotation = *gizmo->rotation;
                drawGizmoSweep(list, rotation.sweep, origin, scale, theme);
                drawGizmoRings(list, gizmo->rings, rotation.ring, rotation.ring, origin, scale, displayScale, theme);
                drawn.rings = 1;
                drawn.sweepPoints = rotation.sweep.count;
                drawn.label = gizmoAngleLabel(rotation.degrees);
                labelPointer = rotation.pointer;
            }
            break;
        case ViewportTool::Scale:
            // While dragging, every handle stays, the dragged one highlighted, and the factor.
            drawn.cubes = drawGizmoScale(list, gizmo->scale, highlighted, origin, scale, displayScale, theme);
            if (gizmo->scaling.has_value()) {
                drawn.label = gizmoFactorLabel(gizmo->scaling->factor);
                labelPointer = gizmo->scaling->pointer;
            }
            break;
    }
    // The text is kept inside the image once the pointer has left it (the drag goes on).
    if (labelPointer.has_value()) {
        const ImVec2 at = toUi(*labelPointer, origin, scale);
        const std::array<ImVec2, 2> backdrop = drawGizmoLabel(
            list, drawn.label, at, origin, ImVec2(origin.x + size.x, origin.y + size.y), displayScale / scale.x, theme);
        drawn.labelMin = {(backdrop[0].x - origin.x) * scale.x, (backdrop[0].y - origin.y) * scale.y};
        drawn.labelMax = {(backdrop[1].x - origin.x) * scale.x, (backdrop[1].y - origin.y) * scale.y};
    }
    list.PopClipRect();
}

void ViewportPanel::newFrame() {
    for (const std::unique_ptr<Instance>& instance : m_instances) {
        if (!instance->drawn) {
            release(*instance);
        }
        instance->drawn = false;
    }
}

void ViewportPanel::invalidate() noexcept {
    for (const std::unique_ptr<Instance>& instance : m_instances) {
        instance->rendered.reset();
        instance->pick.reset();
    }
}

bool ViewportPanel::picking() const noexcept {
    return std::ranges::any_of(m_instances,
                               [](const std::unique_ptr<Instance>& instance) { return instance->pick.has_value(); });
}

void ViewportPanel::readPicks(std::uint64_t open) {
    // Inside frame `open`, beginFrame() has waited for every frame up to open - kFramesInFlight: those
    // copies are done, and their bytes are the CPU's to read (Device::mappedMemory()).
    const std::span<const std::byte> memory = m_device->mappedMemory(m_picks);
    for (std::size_t index = 0; index < kMaxViewports; ++index) {
        Instance& instance = *m_instances[index];
        if (!instance.pick.has_value() || instance.pick->frame + rhi::kFramesInFlight > open) {
            continue;
        }
        const PickMode mode = instance.pick->mode;
        const std::uint64_t identity = instance.pick->identity;
        instance.pick.reset();
        const ActiveWorld active = m_session->active();
        if (identity != active.identity) {
            continue; // Play or Stop since the copy: the texel is of a world no longer drawn there
        }
        if (m_session->document().transactions().isOpen() || active.transactions.isOpen()) {
            continue; // a drag began since the click (a gizmo, or Details on the game world): it wins
        }
        std::array<std::uint32_t, 2> texel{};
        std::memcpy(texel.data(), memory.data() + index * rhi::kTextureCopyOffsetAlignment, sizeof(texel));
        if (const Expected<void> applied =
                applyPick(*m_session, index, {.index = texel[0], .generation = texel[1]}, mode);
            !applied) {
            ITH_LOG_WARNING(Viewport, "{}", applied.error().message);
        }
    }
}

rg::Texture ViewportPanel::importIds(rg::RenderGraph& graph, Instance& instance) {
    return graph.importTexture(
        {.texture = instance.ids, .desc = instance.idDesc, .state = &instance.idState, .writable = true});
}

void ViewportPanel::addRenderPasses(rg::RenderGraph& graph, const rhi::Frame& opened) {
    // First, so a selection a pick changes is drawn by this frame's scene passes.
    readPicks(opened.number);
    // The device frame these passes run in.
    const std::uint64_t frame = opened.number;
    rg::Buffer mesh;
    rg::Buffer picks;
    const ActiveWorld active = m_session->active();
    // Whether this graph propagated the editor world's transforms, and the game world's.
    std::array<bool, 2> propagated{};
    for (std::size_t index = 0; index < kMaxViewports; ++index) {
        Instance& instance = *m_instances[index];
        ViewportState& state = m_session->viewports().at(index);
        if (!instance.drawn) {
            // Hidden or closed: no image takes input, and the next newFrame() releases the target.
            state.imageSize = Vec2{0.0f};
            state.imageHovered = false;
            state.click.reset();
            continue;
        }
        if (instance.texture == 0) {
            state.click.reset();
            continue;
        }
        rg::Texture ids;
        const DrawnScene scene = drawnScene(*m_session, index, state);
        const ViewportRendered now = renderedKey(state, scene.gameView, *scene.changes, active);
        if (instance.rendered != now) {
            // Once per graph and world, before its first draw list: world matrices for what changed.
            // It writes only the Transient WorldTransform, so no history or dirty state moves.
            if (!propagated[scene.slot]) {
                propagateTransforms(*scene.world);
                propagated[scene.slot] = true;
            }
            if (mesh.isNull()) {
                mesh = graph.importBuffer({.buffer = m_mesh, .desc = m_meshDesc, .state = &m_meshState});
            }
            ids = addScenePasses(graph, instance, state, {.world = scene.world, .gameView = scene.gameView}, mesh);
            if (!ids.isNull()) {
                instance.rendered = now;
                ++m_renders;
            }
        }
        if (!state.click.has_value()) {
            continue;
        }
        const ViewportClick click = *state.click;
        state.click.reset();
        if (!instance.rendered.has_value() || state.imageSize.x <= 0.0f || state.imageSize.y <= 0.0f) {
            continue; // nothing drawn to pick from
        }
        if (ids.isNull()) {
            ids = importIds(graph, instance);
        }
        if (picks.isNull()) {
            picks =
                graph.importBuffer({.buffer = m_picks, .desc = m_picksDesc, .state = &m_picksState, .writable = true});
        }
        // Window pixels to the target's texels: the same unless the target was clamped. Inside the
        // target, also for a position on or past the image's edge.
        const auto texelOf = [](float position, float imageSide, std::uint32_t side) -> std::uint32_t {
            ITH_ASSERT(side > 0);
            const float texel = std::floor(position * static_cast<float>(side) / imageSide);
            if (side == 0 || !(texel > 0.0f)) {
                return 0; // also NaN
            }
            return texel >= static_cast<float>(side - 1) ? side - 1 : static_cast<std::uint32_t>(texel);
        };
        const rhi::TexelRegion region{.x = texelOf(click.position.x, state.imageSize.x, instance.idDesc.width),
                                      .y = texelOf(click.position.y, state.imageSize.y, instance.idDesc.height),
                                      .width = 1,
                                      .height = 1,
                                      .depth = 1};
        const std::uint64_t offset = index * std::uint64_t{rhi::kTextureCopyOffsetAlignment};
        graph.addPass(
            "ViewportPick", rg::PassType::Copy,
            [&](rg::PassBuilder& pass) {
                pass.read(ids, rg::TextureUse::CopySrc);
                pass.write(picks, rg::BufferUse::CopyDst);
            },
            [ids, picks, offset, region](rg::PassContext& context) {
                context.list().copyTextureToBuffer({.buffer = context.buffer(picks),
                                                    .bufferOffset = offset,
                                                    .rowPitch = rhi::kTextureCopyRowAlignment,
                                                    .texture = context.texture(ids),
                                                    .region = region});
            },
            rg::PassFlags::NeverCull);
        instance.pick = Instance::Pick{.frame = frame, .mode = click.mode, .identity = active.identity};
    }
}

rg::Texture ViewportPanel::addScenePasses(rg::RenderGraph& graph, Instance& instance, const ViewportState& state,
                                          const SceneView& scene, rg::Buffer mesh) {
    const rg::Texture color = m_ui->importUserTexture(graph, instance.texture);
    if (color.isNull()) {
        return {};
    }
    const rg::Texture ids = importIds(graph, instance);
    const std::uint32_t width = instance.desc.width;
    const std::uint32_t height = instance.desc.height;
    const rg::Texture depth = graph.createTexture(
        {.width = width, .height = height, .format = rhi::Format::D32Float, .debugName = "Viewport depth"});
    const ThemeTokens& theme = m_ui->theme();

    // Camera-relative (ADR-0006 rule 7): the view has no translation, and every world matrix has the
    // camera's position subtracted.
    const EditorCamera& camera = state.camera;
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const Mat4 view = viewMatrix(camera);
    const Mat3 rotation(view);
    const Mat4 clipFromWorld = projectionMatrix(camera, aspect, kViewportNearPlane) * Mat4(rotation);

    std::vector<ShapeDraw> draws;
    const bool tint = !scene.gameView;
    const Vec3 tintColor = linearRgb(theme.viewportSelection);
    // Every viewport tints the active selection, matched by stable id in the world it draws.
    const Selection& selection = m_session->active().selection;
    World& world = *scene.world;
    world.query<const ShapeRenderer, const WorldTransform>().forEach(
        [&](Entity entity, const ShapeRenderer& renderer, const WorldTransform& transform) {
            const auto shape = static_cast<std::size_t>(renderer.shape);
            if (shape >= m_meshes.size()) {
                return;
            }
            Mat4 relative = transform.matrix;
            relative[3] -= Vec4(camera.position, 0.0f);
            const Mat4 clip = clipFromWorld * relative;
            const Mat3 viewFromLocal = rotation * Mat3(transform.matrix);
            Vec3 shapeColor = renderer.color;
            if (tint) {
                const auto* id = world.get<const StableId>(entity);
                if (id != nullptr && selection.contains(id->id)) {
                    shapeColor = glm::mix(shapeColor, tintColor, kSelectionTint);
                }
            }
            ShapeDraw& draw = draws.emplace_back();
            draw.constants.clip = {rowOf(clip, 0), rowOf(clip, 1), rowOf(clip, 2), rowOf(clip, 3)};
            draw.constants.view0 = {viewFromLocal[0][0], viewFromLocal[1][0], viewFromLocal[2][0]};
            draw.constants.view1 = {viewFromLocal[0][1], viewFromLocal[1][1], viewFromLocal[2][1]};
            draw.constants.view2 = {viewFromLocal[0][2], viewFromLocal[1][2], viewFromLocal[2][2], 0.0f};
            const PickTexel texel = pickTexel(entity);
            draw.constants.entityIndex = texel.index;
            draw.constants.entityGeneration = texel.generation;
            draw.constants.color = shapeColor;
            draw.firstIndex = m_meshes[shape].firstIndex;
            draw.indexCount = m_meshes[shape].indexCount;
        });
    m_lastShapeDraws = static_cast<std::uint32_t>(draws.size());

    const std::array<float, 4> clearColor = linearColor(theme.viewportBackground);
    graph.addPass(
        "ViewportShapes", rg::PassType::Raster,
        [&](rg::PassBuilder& pass) {
            pass.renderTarget(color, rhi::LoadOp::Clear, clearColor);
            pass.renderTarget(ids, rhi::LoadOp::Clear, {0.0f, 0.0f, 0.0f, 0.0f}); // 0: no entity
            pass.depth(depth, rhi::LoadOp::Clear, 0.0f);
            pass.read(mesh, rg::BufferUse::ShaderRead, rhi::PipelineStage::VertexShader);
            pass.read(mesh, rg::BufferUse::Index);
        },
        [draws = std::move(draws), mesh, pipeline = m_shapesPipeline,
         indexOffset = m_indexOffset](rg::PassContext& context) {
            if (draws.empty()) {
                return;
            }
            rhi::CommandList& list = context.list();
            list.setPipeline(pipeline);
            list.setIndexBuffer(context.buffer(mesh), indexOffset, rhi::IndexFormat::Uint16);
            const std::uint32_t vertices = context.shaderReadIndex(mesh);
            for (const ShapeDraw& draw : draws) {
                ShapeConstants constants = draw.constants;
                constants.vertices = vertices;
                list.pushConstants(constants);
                list.drawIndexed(draw.indexCount, 1, draw.firstIndex, 0, 0);
            }
        });

    // Game view draws what a game would see: no grid. The Show menu hides it too.
    if (scene.gameView || !state.grid) {
        return ids;
    }
    // The projection's angles (ADR-0046): fovX across the image, the derived vertical angle up it.
    const float tanX = std::tan(0.5f * camera.fovX);
    const float tanY = std::tan(0.5f * verticalFov(camera.fovX, aspect));
    const Vec3 right(rowOf(view, 0));
    const Vec3 up(rowOf(view, 1));
    const Vec3 forward = -Vec3(rowOf(view, 2));
    const GridConstants grid{
        .right = Vec4(right * tanX, kViewportNearPlane),
        .up = Vec4(up * tanY, static_cast<float>(width)),
        .forward = Vec4(forward, static_cast<float>(height)),
        .camera = Vec4(camera.position, kGridFadeDistance + kGridFadePerHeight * std::abs(camera.position.y)),
        .colors = {packed(theme.gridMinor), packed(theme.gridMajor), packed(theme.gridAxisX), packed(theme.gridAxisZ)}};
    graph.addPass(
        "ViewportGrid", rg::PassType::Raster,
        [&](rg::PassBuilder& pass) {
            pass.renderTarget(color, rhi::LoadOp::Load);
            pass.depth(depth, rhi::LoadOp::Load);
        },
        [grid, pipeline = m_gridPipeline](rg::PassContext& context) {
            rhi::CommandList& list = context.list();
            list.setPipeline(pipeline);
            list.pushConstants(grid);
            list.draw(3);
        });
    return ids;
}

UiTextureId ViewportPanel::texture(std::string_view instance) const {
    const std::optional<std::size_t> index = indexOf(instance);
    return index.has_value() ? m_instances[*index]->texture : 0;
}

std::optional<rhi::TextureDesc> ViewportPanel::colorTarget(std::string_view instance) const {
    const std::optional<std::size_t> index = indexOf(instance);
    if (!index.has_value() || m_instances[*index]->color == rhi::TextureHandle{}) {
        return std::nullopt;
    }
    return m_instances[*index]->desc;
}

std::optional<ViewportGizmoDrawn> ViewportPanel::drawnGizmo(std::string_view instance) const {
    const std::optional<std::size_t> index = indexOf(instance);
    return index.has_value() ? m_instances[*index]->gizmo : std::nullopt;
}

std::optional<ViewportAxisTriad> ViewportPanel::drawnAxisTriad(std::string_view instance) const {
    const std::optional<std::size_t> index = indexOf(instance);
    return index.has_value() ? m_instances[*index]->triad : std::nullopt;
}

std::optional<ViewportPlayOverlay> ViewportPanel::drawnPlayOverlay(std::string_view instance) const {
    const std::optional<std::size_t> index = indexOf(instance);
    return index.has_value() ? m_instances[*index]->overlay : std::nullopt;
}

std::optional<ViewportToolbar> ViewportPanel::drawnToolbar(std::string_view instance) const {
    const std::optional<std::size_t> index = indexOf(instance);
    return index.has_value() ? m_instances[*index]->toolbar : std::nullopt;
}

std::span<const float> snapPresets(ViewportTool tool) noexcept {
    switch (tool) {
        case ViewportTool::Translate:
            return kTranslateSnapSteps;
        case ViewportTool::Rotate:
            return kRotateSnapSteps;
        case ViewportTool::Scale:
            return kScaleSnapSteps;
    }
    return kTranslateSnapSteps;
}

std::optional<rhi::TextureDesc> ViewportPanel::idTarget(std::string_view instance) const {
    const std::optional<std::size_t> index = indexOf(instance);
    if (!index.has_value() || m_instances[*index]->ids == rhi::TextureHandle{}) {
        return std::nullopt;
    }
    return m_instances[*index]->idDesc;
}

void registerViewport(PanelRegistry& panels, ViewportPanel& panel) {
    panels.add({.id = std::string(kViewportPanel),
                .displayName = "Viewport",
                .defaultDock = DockPlace::Center,
                .maxInstances = kMaxViewports,
                .draw = [&panel](std::string_view instance) { panel.draw(instance); }});
}

} // namespace ith
