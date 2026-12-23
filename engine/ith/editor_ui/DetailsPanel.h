#pragma once

// ith::DetailsPanel: the Details panel (ADR-0008 rules 3 and 5, ADR-0040 rule 3), drawn from
// editor_core's DetailsModel.
//
//   ith::DetailsPanel details(session);
//   ith::registerDetails(session.panels(), details); // the "ith.details" panel
//
// The header holds the name (editable with one entity selected), the Enabled check box and Add
// Component, a searchable list of the component types the selection can take. Below it, each
// component is a collapsible group whose header spans the row, with its Remove button at the right
// end, and its properties are rows of a name and a value editor; the name's tooltip is the field's
// Tooltip attribute. A row's buttons (a list's Add and Clear, an element's Remove, Reset to Default)
// are square icon buttons at the right end of its value cell. Each value type has its editor, found
// by type id first, then by Meta(Editor = ...), then by kind:
//
// | Type | Editor |
// |---|---|
// | bool | check box |
// | integers, float, double | drag field, limited to the field's Min and Max |
// | std::string | text field, set when it loses focus or on Enter |
// | enums | combo box |
// | Vec2/3/4, IVec, UVec, DVec3 | one drag field per component, limited to Min and Max; Vec3 and DVec3 with axis tags |
// | Vec3 with Meta(Editor = "Color") | R, G and B fields with tags; a swatch of the linear colour at the right of its name |
// | Quat | X, Y and Z in degrees (DetailsModel's eulerDegrees), with axis tags |
// | Entity | a combo box with a search field over the entities by name, and None |
// | AssetRef, SoftAssetRef, Uuid | the id, read-only for now |
// | std::optional | a check box for present, and the value's editor |
// | std::vector, std::array, structs | a row that expands into its elements or fields; vectors have Add and Clear, their elements Remove |
//
// Add Component is a primary button (Theme.h) while it can be used. Each of the three fields of a
// Vec3, DVec3 or rotation starts with a tag: its letter, X, Y or Z, in the theme's gizmoAxisX,
// gizmoAxisY or gizmoAxisZ on a tint of that colour, first field to last. A colour's fields are
// tagged R, G and B in the same colours, after a swatch that shows the colour (sRGB-encoded from
// the stored linear value, srgbFromLinear) and opens nothing.
//
// The scale of a Transform (LocalTransform's) has a lock toggle at the right of its name, off until
// pressed, for the panel, not saved. While it is on, editing one axis by a drag or a typed number
// sets the other two by the same factor, from the values when the edit began (lockedScale): one
// interaction or one command, so one undo entry. An axis that starts at zero gives no factor, so
// only it changes.
//
// A drag field is one interaction (DetailsModel::beginEdit, previewValue each frame, commitEdit
// when released): the world changes live and the drag is one undo entry; Esc cancels it. Check
// boxes, combo boxes, pickers and text fields set their value with one command. Values that
// differ between the selected entities show "Multiple Values". A row that isn't its default shows
// a Reset to Default button. A refused change is logged.
//
// While playing (ADR-0053 decision 13, docs/specs/play-in-editor.md 3.8) it shows the play
// selection in the game world, under the note kDetailsPlayNote. Values stay editable (drags preview
// and Esc cancels, recording nothing); the name, the Enabled check box, Add Component and Remove are
// disabled.

#include "ith/editor_core/DetailsModel.h"
#include "ith/editor_ui/EditorUi.h"
#include "ith/editor_ui/Theme.h"
#include "ith/math/Types.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ith {

class EditorSession;
class PanelRegistry;

// The note at the top of Details while it shows the game world.
inline constexpr std::string_view kDetailsPlayNote =
    "Game world \xC2\xB7 changes are lost on Stop. Keep Simulation Changes keeps them.";

// The printf format of a number field showing `value` with the fewest decimals, from 1 to
// `maxDecimals` (1 to 3, asserted), that show it as rounding it to `maxDecimals` decimals would:
// 0.75 as "0.75", 2.449 as "2.449", 1 as "1.0". A value that rounds to zero there is "0.0", a format without a conversion, so
// -0.0001 doesn't read "-0.0". The result is a string literal.
[[nodiscard]] const char* trimmedFormat(double value, int maxDecimals);

class DetailsPanel {
public:
    // The tag at the left end of one axis field.
    struct AxisTag {
        // The tag's rectangle, and its whole field's (tag and drag field), in ImGui's coordinates.
        UiRect rect;
        UiRect field;
        ThemeColor color;
        // 'X', 'Y' or 'Z', or 'R', 'G' or 'B' on a colour row.
        char letter = 'X';
    };

    // `session` must outlive the panel. `theme` (copied) colours the axis tags and Add Component;
    // pass the UI's (EditorUi::theme()).
    explicit DetailsPanel(EditorSession& session, const ThemeTokens& theme = defaultDarkTheme());

    // Draws the panel's content inside its window. Main thread, inside a UI frame.
    void draw();

    [[nodiscard]] DetailsModel& model() noexcept { return m_model; }

    // Where the last draw put the value editor of the row with `key` (DetailsRow::key), or nullopt
    // when it wasn't drawn.
    [[nodiscard]] std::optional<UiRect> valueRect(std::string_view key) const;

    // The axis tags the last draw put on the fields of the row with `key`, X (or R) first, or nullopt
    // when it drew none (another type, or a row that wasn't drawn).
    [[nodiscard]] std::optional<std::array<AxisTag, 3>> axisTags(std::string_view key) const;

    // Whether the scale lock is on.
    [[nodiscard]] bool scaleLocked() const noexcept { return m_scaleLocked; }

    // Where the last draw put the scale lock toggle of the row with `key`, or nullopt when it drew
    // none there (not a Transform's scale, or a row that wasn't drawn).
    [[nodiscard]] std::optional<UiRect> scaleLockRect(std::string_view key) const;

    // Where the last draw put the colour swatch of the row with `key` (a Vec3 with
    // Meta(Editor = "Color"), at the right end of its name cell), or nullopt when it drew none there.
    [[nodiscard]] std::optional<UiRect> colorSwatchRect(std::string_view key) const;

    // Where the last draw put the Remove button of the component row with `key` (at the right end of
    // its header), or nullopt when it drew none there.
    [[nodiscard]] std::optional<UiRect> removeButtonRect(std::string_view key) const;

    // What a value editor did in a frame (DetailsPanel.cpp).
    struct EditEvents;

private:
    void drawHeader();
    void drawAddComponent();
    void drawRow(std::size_t index);
    void drawValue(std::size_t index);
    // Turns an inline editor's events into the model's edit calls for the row at `index`, keyed `key`;
    // `edited` is the value the editor wrote.
    void applyEdit(std::size_t index, const std::string& key, EditEvents events, const void* edited);
    EditEvents drawEditor(const DetailsRow& row, const TypeInfo& type, void* value, bool mixed);
    EditEvents drawRotation(const DetailsRow& row, Quat& value, bool mixed);
    EditEvents drawOptional(const DetailsRow& row, const TypeInfo& type, void* value, bool mixed);
    EditEvents drawText(const DetailsRow& row, std::string& value, bool mixed);
    EditEvents drawEntity(const DetailsRow& row, Entity& value, bool mixed);
    // Draws the three tagged fields of the Vec3 or DVec3 `value` of `row` (whose components are of
    // `element`), as wide as the next item, as one group: R, G and B on a colour row.
    // Records the tags; returns whether a value changed.
    bool drawAxes(const DetailsRow& row, const TypeInfo& element, void* value, bool mixed);
    // The theme's axis colours, X first.
    [[nodiscard]] std::array<ThemeColor, 3> axisColors() const;
    // Draws the scale lock toggle at the right of the name cell of the row keyed `key`.
    void drawScaleLock(const std::string& key, bool readOnly);
    // Draws the swatch of the linear Vec3 colour at `value` at the right end of the name cell of the
    // row keyed `key`, and records its rectangle.
    void drawColorSwatch(const std::string& key, const void* value);
    // With the lock on, turns the edit of one axis of the scale `edited` (the field held `before`
    // when drawn) into the proportional scale; `events` are the field's.
    void lockScale(const std::string& key, const Vec3& before, Vec3& edited, const EditEvents& events);

    EditorSession* m_session;
    ThemeTokens m_theme;
    DetailsModel m_model;
    std::unordered_map<std::string, UiRect> m_values;
    std::unordered_map<std::string, std::array<AxisTag, 3>> m_axisTags;
    std::unordered_map<std::string, UiRect> m_scaleLocks;
    std::unordered_map<std::string, UiRect> m_removeButtons;
    std::unordered_map<std::string, UiRect> m_swatches;
    bool m_scaleLocked = false;
    // The scale row being dragged with the lock on, and its value when the drag began.
    std::string m_scaleKey;
    Vec3 m_scaleStart{1.0f};
    // The text field being edited and its text, kept while it is active.
    std::string m_textKey;
    std::array<char, 1024> m_text{};
    // The field whose press couldn't begin an edit (while playing, for one), until it is released:
    // its drag changes nothing.
    std::string m_refusedKey;
    // The row of the drag the model is editing, while it lasts: when Play or Stop drops that edit, the
    // drag becomes refused (m_refusedKey) until ImGui releases it.
    std::string m_editKey;
    // The rotation being dragged, kept as Euler degrees so the drag doesn't drift.
    std::string m_eulerKey;
    Vec3 m_euler{0.0f};
    // The search fields of Add Component and of the entity picker.
    std::string m_componentSearch;
    std::string m_entitySearch;
};

// Registers the "ith.details" panel (Details, docked at the right) drawing `panel`, which must
// outlive the registry's use.
void registerDetails(PanelRegistry& panels, DetailsPanel& panel);

} // namespace ith
