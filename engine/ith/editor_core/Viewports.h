#pragma once

// ith::Viewports: the state of the editor's viewports, without any UI (ADR-0042 rules 3 to 5, 20
// and 26).
//
//   ith::ViewportState* viewport = session.viewports().find("ith.viewport.1");
//   ith::updateCamera(viewport->camera, input, deltaSeconds);
//   session.execute("ith.viewport.rotate_tool");
//   const bool rotating = session.viewports().tool() == ith::ViewportTool::Rotate;
//
// One ViewportState per viewport panel instance, "ith.viewport.1" to "ith.viewport.4" (ADR-0040
// rules 2 and 3), whether its panel is open or not: the camera, the game-view and grid flags and the
// image rectangle the panel last reported. The transform tool, the gizmo space and each tool's snapping
// (ADR-0055 rule 17) are one editor-wide state next to them. Panels draw the store, the
// ith.viewport commands change it and headless tests drive it. None of it is level content: it
// never dirties the level or makes an undo entry. The selected viewport, the instance the last mouse
// press on a viewport image went to, is where Play In Editor starts (ADR-0053 decision 5, amending
// ADR-0042 rule 3).
//
// Cameras are remembered per level. saveLevel keeps the cameras for a level and writes the
// viewports file (<project>/Saved/Editor/Viewports.json) when what it holds changed; restoreLevel
// gives every viewport the camera saved for a level, or the default camera. The session calls them
// when a level closes and opens, and at exit (EditorSession::saveViewports). The file is read the
// first time either is called. A missing file (a fresh project) means default cameras, silently; an
// unreadable one means default cameras and one warning in the "EditorViewports" log category. A
// failed write is logged once until a write succeeds.
// The tool, the gizmo space, snapping, the game-view and grid flags and the selected viewport are
// session state and are not saved. While a play session runs, the play viewport's camera is the play camera;
// EditorSession saves it at the start, restores it at Stop and saves the restored one, so the file
// never holds a pose from a session.
//
// The file is an ith.editor_viewports document, version 1; its data holds the cameras by level
// asset id, then by viewport instance id. A camera's missing field keeps its default, and a field
// the camera doesn't have is ignored silently: a camera written with the vertical "fovY" of before
// ADR-0046 keeps its position, yaw and pitch and gets the default fovX:
//
//   {"levels": {"<level id>": {"ith.viewport.1": {"position": {"x": 0, "y": 2, "z": 5}, "yaw": 0,
//                                                  "pitch": 0, "fovX": 1.5707964, "speedStep": 4,
//                                                  "pivot": {"x": 0, "y": 0, "z": 0}}, ...}}}
//
// Main thread only.

#include "ith/editor_core/EditorCamera.h"
#include "ith/editor_core/Gizmo.h"
#include "ith/foundation/Uuid.h"
#include "ith/math/Types.h"
#include "ith/serialization/Document.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace ith {

// The transform tool of every viewport (ADR-0042 rule 26).
enum class ViewportTool : std::uint8_t {
    Translate,
    Rotate,
    Scale,
};

// How many ViewportTool values there are.
inline constexpr std::size_t kViewportToolCount = 3;
static_assert(static_cast<std::size_t>(ViewportTool::Scale) + 1 == kViewportToolCount, "a tool was added");

// The name commands use for `tool`: "translate", "rotate" or "scale" (the tool commands' results and
// ith.viewport.set_snap's "tool" argument).
[[nodiscard]] constexpr std::string_view toolName(ViewportTool tool) noexcept {
    switch (tool) {
        case ViewportTool::Translate:
            return "translate";
        case ViewportTool::Rotate:
            return "rotate";
        case ViewportTool::Scale:
            return "scale";
    }
    return "translate";
}

// The viewport panel's id; its instances are "ith.viewport.1" to "ith.viewport.4".
inline constexpr std::string_view kViewportPanel = "ith.viewport";

// The viewport that commands taking an optional "viewport" argument use when it is left out.
inline constexpr std::string_view kDefaultViewport = "ith.viewport.1";

// How many viewport instances there are (ADR-0040 rule 3).
inline constexpr std::size_t kMaxViewports = 4;

// The snapping steps a session starts with, each tool's snapping on (ADR-0055 rule 17): the
// translate step in metres, the rotate step in radians (10 degrees) and the scale step as a factor.
inline constexpr float kDefaultTranslateSnapStep = 0.1f;
inline constexpr float kDefaultRotateSnapStep = kPi / 18.0f;
inline constexpr float kDefaultScaleSnapStep = 0.25f;

// The smallest rotate step ith.viewport.set_snap takes, in degrees: its result reports the step to
// three decimals, so a smaller one wouldn't read back.
inline constexpr float kMinRotateSnapDegrees = 0.001f;

// One transform tool's snapping (ADR-0055 rule 17).
struct SnapSetting {
    // Whether a gizmo drag of the tool snaps.
    bool enabled = true;
    // The step: metres for Translate, radians for Rotate, a scale factor for Scale. Finite and
    // positive; 0 only in a default-constructed value, since the store fills in each tool's step.
    float step = 0.0f;

    friend bool operator==(const SnapSetting&, const SnapSetting&) = default;
};

// The viewports file, relative to the project directory (ADR-0042 rule 4).
inline constexpr std::string_view kViewportsFile = "Saved/Editor/Viewports.json";

// The viewports file's format (ADR-0042 rule 4).
inline constexpr serialization::DocumentFormat kEditorViewportsFormat{
    .name = "ith.editor_viewports", .version = 1, .minimumVersion = 1};

// The largest viewports file read.
inline constexpr std::size_t kMaxViewportsFileSize = std::size_t{4} << 20;

// How a click on a viewport image changes the selection (ADR-0042 rule 22).
enum class PickMode : std::uint8_t {
    Replace, // a plain click: the hit entity alone, or nothing on empty space
    Toggle,  // Ctrl: the hit entity in or out; empty space changes nothing
    Add,     // Shift: the hit entity added, as primary; empty space changes nothing
};

// A click on a viewport image that waits to be picked (ADR-0042 rule 22).
struct ViewportClick {
    // Where the press was, in window pixels from the image's top-left corner (imagePosition).
    Vec2 position{0.0f};
    PickMode mode = PickMode::Replace;

    friend bool operator==(const ViewportClick&, const ViewportClick&) = default;
};

// One viewport's state.
struct ViewportState {
    // Saved per level.
    EditorCamera camera;
    // Draws what a game would see: no grid, gizmo or selection tint (ADR-0042 rule 20).
    bool gameView = false;
    // Whether the grid is drawn (ith.viewport.toggle_grid, the toolbar's Show menu); game view hides
    // it whatever this says.
    bool grid = true;
    // The panel's image rectangle in window pixels (the units of mouse events), as the panel last
    // reported it (ADR-0042 rule 8). Panels set a zero size in frames they don't draw the image, so a
    // hidden or closed viewport takes no input; zero size until the panel has drawn.
    Vec2 imagePosition{0.0f};
    Vec2 imageSize{0.0f};
    // Whether the mouse was over the image in the panel's last frame with nothing drawn on top of it
    // (a floating panel, a popup). The viewport consumer takes presses, motion and the wheel only over
    // a hovered image; false until the panel has drawn, and in frames it doesn't draw the image.
    bool imageHovered = false;
    // The last click on the image that the panel has not taken yet: the viewport consumer sets it on
    // a click's release (a newer click replaces it), and the panel takes it in its next render, reads
    // the entity under it back from the GPU and selects it (ADR-0042 rules 21 and 22).
    std::optional<ViewportClick> click;
    // The gizmo handle (an arrow, a plane, a ring or the scale centre, by the drag's tool) that a drag
    // started in this viewport holds, so the panel highlights it; None without one. The viewport
    // consumer sets it at the press and clears it when the drag ends or Esc cancels it (ADR-0042 rule
    // 25).
    GizmoHandle gizmoDrag = GizmoHandle::None;
    // For a rotate drag held in this viewport: its grab at the press and the angle it last applied,
    // in radians (signed, unbounded), from which viewportGizmo() gives the swept arc and the angle
    // (ADR-0055 rule 9). std::nullopt and zero otherwise.
    std::optional<GizmoRingGrab> gizmoRing;
    float gizmoAngle = 0.0f;
    // For a scale drag held in this viewport: its grab at the press and the factor it last applied
    // (ADR-0055 rule 16). std::nullopt and 1 otherwise.
    std::optional<GizmoScaleGrab> gizmoScale;
    float gizmoFactor = 1.0f;
    // For a rotate or scale drag held in this viewport: the pointer it last previewed at, in window
    // pixels from the image's top-left corner (the press at first; outside the image once the pointer
    // has left it), where the panel draws the angle or the factor. Zero otherwise. The UI can't follow
    // the pointer itself: it doesn't see the pointer while a viewport drag is held.
    Vec2 gizmoPointer{0.0f};
    // The viewport consumer sets and clears gizmoRing, gizmoAngle, gizmoScale, gizmoFactor and
    // gizmoPointer with gizmoDrag.

    // The image's width / height; 1 while the image has no area.
    [[nodiscard]] float aspect() const noexcept {
        return imageSize.x > 0.0f && imageSize.y > 0.0f ? imageSize.x / imageSize.y : 1.0f;
    }
};

class Viewports {
public:
    // `file` is the viewports file's path; empty: cameras are kept for the session only, and no
    // file is read or written. Every viewport starts with the default camera.
    explicit Viewports(std::string file = {});

    Viewports(const Viewports&) = delete;
    Viewports& operator=(const Viewports&) = delete;
    Viewports(Viewports&&) = delete;
    Viewports& operator=(Viewports&&) = delete;
    ~Viewports() = default;

    // The state of the viewport instance `instance` ("ith.viewport.1" to "ith.viewport.4"); null
    // for any other id.
    [[nodiscard]] ViewportState* find(std::string_view instance) noexcept;
    [[nodiscard]] const ViewportState* find(std::string_view instance) const noexcept;

    // The state of viewport `index`, 0 to kMaxViewports - 1 (instance "ith.viewport.<index + 1>").
    // Precondition (asserted): index < kMaxViewports; otherwise the last one's.
    [[nodiscard]] ViewportState& at(std::size_t index) noexcept;
    [[nodiscard]] const ViewportState& at(std::size_t index) const noexcept;

    // The instance id of viewport `index`, 0 to kMaxViewports - 1: "ith.viewport.<index + 1>".
    // Precondition (asserted): index < kMaxViewports; otherwise the last one's.
    [[nodiscard]] static std::string instanceId(std::size_t index);

    // The index of the viewport instance id `instance` ("ith.viewport.1" is 0), or std::nullopt for
    // any other id.
    [[nodiscard]] static std::optional<std::size_t> indexOf(std::string_view instance) noexcept;

    // The index of the viewport whose last reported image contains the point at `x`, `y` in window
    // pixels and was hovered in the last frame (ViewportState::imageHovered), or std::nullopt. An
    // image without area contains no point.
    [[nodiscard]] std::optional<std::size_t> imageAt(float x, float y) const noexcept;

    // The selected viewport's index: the viewport whose image the last mouse press went to (the
    // viewport consumer sets it), 0 ("ith.viewport.1") at first (ADR-0053 decision 5). Play In
    // Editor starts in it.
    [[nodiscard]] std::size_t selected() const noexcept { return m_selected; }

    // Selects viewport `index`. Precondition (asserted): index < kMaxViewports; otherwise nothing
    // changes.
    void setSelected(std::size_t index) noexcept;

    // The transform tool; Translate at first.
    [[nodiscard]] ViewportTool tool() const noexcept { return m_tool; }

    void setTool(ViewportTool tool) noexcept { m_tool = tool; }

    // The gizmo space; World at first.
    [[nodiscard]] GizmoSpace gizmoSpace() const noexcept { return m_gizmoSpace; }

    void setGizmoSpace(GizmoSpace space) noexcept { m_gizmoSpace = space; }

    // `tool`'s snapping, editor-wide (ADR-0055 rule 17): a Translate drag snaps its translation per
    // gizmo axis to the step in metres, a Rotate drag its angle to the step in radians, a Scale drag
    // its factor to the step. Each is on at first, at kDefaultTranslateSnapStep,
    // kDefaultRotateSnapStep and kDefaultScaleSnapStep.
    [[nodiscard]] SnapSetting snap(ViewportTool tool) const noexcept;

    // Turns `tool`'s snapping on or off and sets its step, in the units snap() gives; the other
    // tools' snapping stays. Precondition (asserted): `step` is finite and positive, and `tool` is a
    // ViewportTool value; otherwise nothing changes. ith.viewport.set_snap is stricter for Rotate: it
    // takes kMinRotateSnapDegrees to 360 degrees.
    void setSnap(ViewportTool tool, bool enabled, float step) noexcept;

    // Keeps the cameras of every viewport as `level`'s, then writes the viewports file when what it
    // would hold differs from what it holds. A level without kept cameras whose cameras are all the
    // default gets no entry.
    void saveLevel(const Uuid& level);

    // Gives every viewport the camera kept for `level`, or the default camera when there is none.
    // The game-view and grid flags and the image rectangles stay.
    void restoreLevel(const Uuid& level);

private:
    using Cameras = std::array<EditorCamera, kMaxViewports>;
    using LevelCameras = std::map<Uuid, Cameras>;

    // Reads the file the first time it is needed.
    void load();
    void write();

    std::string m_file;
    std::array<ViewportState, kMaxViewports> m_states;
    std::size_t m_selected = 0;
    ViewportTool m_tool = ViewportTool::Translate;
    GizmoSpace m_gizmoSpace = GizmoSpace::World;
    // By ViewportTool value.
    std::array<SnapSetting, kViewportToolCount> m_snap{SnapSetting{.step = kDefaultTranslateSnapStep},
                                                       SnapSetting{.step = kDefaultRotateSnapStep},
                                                       SnapSetting{.step = kDefaultScaleSnapStep}};
    bool m_loaded = false;
    // The cameras kept per level, and what the file holds once read or written.
    LevelCameras m_levels;
    std::optional<LevelCameras> m_written;
    bool m_writeFailed = false;
};

} // namespace ith
