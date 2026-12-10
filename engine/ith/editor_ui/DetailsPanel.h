#pragma once

// ith::DetailsPanel: the Details panel (ADR-0008 rules 3 and 5, ADR-0040 rule 3), drawn from
// editor_core's DetailsModel.
//
//   ith::DetailsPanel details(session);
//   ith::registerDetails(session.panels(), details); // the "ith.details" panel
//
// The header holds the name (editable with one entity selected), the Enabled check box and Add
// Component, a searchable list of the component types the selection can take. Below it, each
// component is a collapsible group with a Remove button, and its properties are rows of a name and
// a value editor; the name's tooltip is the field's Tooltip attribute. Each value type has its
// editor, found by type id first, then by Meta(Editor = ...), then by kind:
//
// | Type | Editor |
// |---|---|
// | bool | check box |
// | integers, float, double | drag field, limited to the field's Min and Max |
// | std::string | text field, set when it loses focus or on Enter |
// | enums | combo box |
// | Vec2/3/4, IVec, UVec, DVec3 | one drag field per component, limited to Min and Max; Vec3 and DVec3 with axis bars |
// | Quat | X, Y and Z in degrees (DetailsModel's eulerDegrees), with axis bars |
// | Entity | a combo box with a search field over the entities by name, and None |
// | AssetRef, SoftAssetRef, Uuid | the id, read-only for now |
// | std::optional | a check box for present, and the value's editor |
// | std::vector, std::array, structs | a row that expands into its elements or fields; vectors have Add and Clear, their elements Remove |
//
// Add Component is a primary button (Theme.h) while it can be used. Each of the three fields of a
// Vec3, DVec3 or rotation has a bar on its left edge in the theme's gizmoAxisX, gizmoAxisY or
// gizmoAxisZ, first field to last; on a colour stored as a Vec3 they read as red, green and blue.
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

class DetailsPanel {
public:
    // The bar on the left edge of one axis field.
    struct AxisTag {
        UiRect rect;
        ThemeColor color;
    };

    // `session` must outlive the panel. `theme` (copied) colours the axis bars and Add Component;
    // pass the UI's (EditorUi::theme()).
    explicit DetailsPanel(EditorSession& session, const ThemeTokens& theme = defaultDarkTheme());

    // Draws the panel's content inside its window. Main thread, inside a UI frame.
    void draw();

    [[nodiscard]] DetailsModel& model() noexcept { return m_model; }

    // Where the last draw put the value editor of the row with `key` (DetailsRow::key), or nullopt
    // when it wasn't drawn.
    [[nodiscard]] std::optional<UiRect> valueRect(std::string_view key) const;

    // The axis bars the last draw put on the fields of the row with `key`, X first, or nullopt when
    // it drew none (another type, or a row that wasn't drawn).
    [[nodiscard]] std::optional<std::array<AxisTag, 3>> axisTags(std::string_view key) const;

    // Whether the scale lock is on.
    [[nodiscard]] bool scaleLocked() const noexcept { return m_scaleLocked; }

    // Where the last draw put the scale lock toggle of the row with `key`, or nullopt when it drew
    // none there (not a Transform's scale, or a row that wasn't drawn).
    [[nodiscard]] std::optional<UiRect> scaleLockRect(std::string_view key) const;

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
    // Draws the axis bars over the three fields of the item just drawn, on the row keyed `key`.
    void drawAxisTags(const std::string& key);
    // Draws the scale lock toggle at the right of the name cell of the row keyed `key`.
    void drawScaleLock(const std::string& key, bool readOnly);
    // With the lock on, turns the edit of one axis of the scale `edited` (the field held `before`
    // when drawn) into the proportional scale; `events` are the field's.
    void lockScale(const std::string& key, const Vec3& before, Vec3& edited, const EditEvents& events);

    EditorSession* m_session;
    ThemeTokens m_theme;
    DetailsModel m_model;
    std::unordered_map<std::string, UiRect> m_values;
    std::unordered_map<std::string, std::array<AxisTag, 3>> m_axisTags;
    std::unordered_map<std::string, UiRect> m_scaleLocks;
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
