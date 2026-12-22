# ADR-0058: Editor viewport Show menu, axis triad and Place menu as built (amends 0042, 0045)

- **Status:** Accepted (2026-12-22)
- **Date:** 2026-12-10
- **Related:** amends [ADR-0042](0042-editor-viewport.md) rules 3, 4, 16, 19 and 29, and
  [ADR-0045](0045-editor-viewport-amendments-after-the-viewport-panel.md) items 8 and 9;
  [ADR-0006](0006-math-and-coordinate-conventions.md) (+Y up, right-handed),
  [ADR-0008](0008-editor-familiar-to-unreal-developers.md) rules 2, 3, 8 and 9 (the toolbar's
  place-actor menu, vocabulary, names, axes),
  [ADR-0037](0037-editor-commands-transactions-selection-and-automation.md) rules 1 and 20
  (commands, automation coverage), [ADR-0048](0048-editor-viewport-translate-gizmo-as-built.md)
  item 1 (drawing over the image), [ADR-0053](0053-play-in-editor-and-simulate.md) rule 14
  (refusals while playing). Guides: [editor UI](../development/editor-ui.md#viewport),
  [the shell](../development/editor-ui.md#the-shell) and
  [editor core](../development/editor-core.md#axis-triad)

## Context

Three small editor features are built and pushed, with tests:

- a **Show** menu in each viewport's toolbar with a **Grid** item, backed by a new command,
  `ith.viewport.toggle_grid`;
- an **axis triad** in the corner of each viewport image, showing which way the world's X, Y and
  Z point for the camera;
- a **Place** menu in the main toolbar that adds a cube, sphere, plane or cylinder.

ADR-0042 lists the viewport's state, its saved data, its redraw rule and its commands, and left
the Place menu as follow-up; ADR-0045 restated the redraw rule (item 8) and placed shapes from the
Outliner only (item 9). None of them has a per-viewport grid flag or a triad. Items 1 to 6 record
what was built; rules and items not named stand.

## Options considered

The grid switch:

- **Panel-local state in `editor_ui`.** Fewest lines, but automation and headless tests can't
  reach it, and ADR-0037 rule 1 makes every action a command. Rejected.
- **A flag in `ViewportState` toggled by a command (chosen).** Same pattern as game view
  (ADR-0045 item 3): per viewport, scriptable, testable headless.

Saving the grid flag:

- **In `Viewports.json` with the cameras.** A format change for a switch users flip for a moment.
  Rejected for now.
- **Session state (chosen),** like game view, the tool, the gizmo space and snapping.

The triad:

- **A scene pass.** Needs depth handling and a re-render whenever it changes. Rejected.
- **Pure direction math in `editor_core`, drawn by the panel over the image (chosen).** Testable
  headless, follows the camera every UI frame with no scene render, like the gizmo (ADR-0048
  item 1).

Where Place lives:

- **In the viewport toolbar.** One menu per viewport instance, all adding in front of the same
  camera. Rejected.
- **In the main toolbar (chosen),** where ADR-0008 rule 2 puts the place-actor menu. The
  Outliner's Add Shape stays.

## Decision

1. **The grid flag** (amends ADR-0042 rule 3). `ViewportState` gains `grid`, on by default, per
   viewport instance. The rest of rule 3 stands: the store holds it, commands change it, panels
   draw it.
2. **Not saved** (amends ADR-0042 rule 4). The grid flag is session state, as the game-view flag
   is: it is not written to `Viewports.json` (the format stays version 1), opening a level keeps
   it (`restoreLevel` changes cameras only), and every editor run starts with the grid on. The
   rest of rule 4 and ADR-0045 item 1 stand.
3. **What hides the grid** (amends ADR-0042 rule 16 as restated by ADR-0045 item 8). The grid
   pass runs when the viewport's grid flag is on and it is not in game view; game view hides the
   grid whatever the flag says (ADR-0042 rule 20 stands). The redraw key gains one entry, whether
   the grid pass runs (`grid && !gameView`), so toggling it re-renders that viewport once and in
   game view not at all. The other entries of item 8 stand.
4. **`ith.viewport.toggle_grid`** (amends ADR-0042 rule 29). The table gains this row:

   | Id | Kind | What it does |
   |---|---|---|
   | `ith.viewport.toggle_grid` | Action | Toggles the grid flag of `viewport`; returns `{"viewport", "grid"}` |

   It takes the optional `viewport` argument of `focus_selection` and `game_view` (default
   `ith.viewport.1`; an unknown instance is `editor.command.invalid_args`), so the sentence "the
   others are viewport-independent" no longer holds for `game_view` (ADR-0045 item 3) and
   `toggle_grid`. It has no default chord and no `canExecute`: as an Action it changes no world,
   so it is not refused while playing (ADR-0053 rule 14 refuses Edit commands). The viewport
   toolbar's **Show** menu, after Game View, has one checked item, **Grid**, which runs it with the
   panel's instance. **Automation coverage** (ADR-0037 rule 20): the `viewport` automation script
   turns the default viewport's grid off, `ith.viewport.2`'s off and the default's back on,
   checking each result, and the
   existing "every registered command is run by at least one script" test would fail without
   that. The rest of rule 29 stands.
5. **The axis triad** (new, under ADR-0042's "What is drawn"). `axisTriad(camera)` in
   `editor_core` (`AxisTriad.h`, pure, any thread) gives the world's +X, +Y and +Z as the camera
   sees them: a screen direction (right and down positive, length 1 across the view, 0 along it)
   and how far each points at the viewer, ordered farthest first. It uses the camera's rotation
   only. The Viewport panel draws it in the image's bottom-left corner on the window's draw list,
   over the image and under the gizmo: three lines 24 logical points long across the view, with
   the letters X, Y and Z, in the theme's `gizmoAxisX`, `gizmoAxisY` and `gizmoAxisZ` (red, green,
   blue; Y is up, ADR-0006). It takes no input and needs no scene render, so it is not in the
   redraw key. It is not drawn in game view (so not in a possessed play viewport) or in an image
   too small to hold it. There is no command to hide it.
6. **The Place menu** (amends ADR-0042 rule 19 and ADR-0045 item 9). The main toolbar starts with
   **Place**, listing Cube, Sphere, Plane and Cylinder (`kShapeChoices`). Choosing one runs
   `ith.entity.create` through the registry with the same arguments as the Outliner's Add Shape:
   one undo entry, the new entity selected, 2 m in front of `ith.viewport.1`'s camera with its
   bottom on y = 0. Both menus get them from `addShapeArgs(shape, viewports)`. The result or error
   shows in the status bar. The menu is disabled, with the reason as its tooltip, while
   `ith.entity.create` can't run (while playing, during an interaction, while a level opens). Rule
   19's "a Place menu is panel follow-up" and item 9's "the viewport has no Place menu yet" are
   replaced by this; the rest of both stands, and no new command is added.

## Consequences

- ADR-0042 and ADR-0045 match the code and its tests (`tests/editor_core/{AxisTriadTests,
  ViewportTests, AutomationTests}`, `tests/editor_core/scripts/viewport.json`,
  `tests/editor_ui/{ViewportPanelTests, ShellTests}`, and the viewport and shell golden images on
  both backends, which now show the triad and the Place button).
- ADR-0008 rule 2's toolbar has its place-actor menu; build controls are still missing. "Place",
  "Show" and "Grid" are generic words, within ADR-0008 rules 3 and 8.
- The triad shows +Y up where users of ADR-0008's reference editor expect +Z up; ADR-0008 rule 9
  already lists that difference.
- ADR-0042 and ADR-0045 are marked as amended by this ADR in their headers and in the index, and
  the editor core guide's Viewport commands note points here.
- **Revisit when:**
  - users want the grid state kept between sessions, or more Show items (the format of
    `Viewports.json` would change);
  - users ask to hide the triad;
  - Place should follow the viewport last used (the selected viewport) instead of
    `ith.viewport.1`;
  - meshes and other placeable types arrive and Place needs more than the four shapes.
