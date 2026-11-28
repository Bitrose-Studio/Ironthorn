# ADR-0056: Editor viewport rotate and scale gizmos as built (amends 0055)

- **Status:** Accepted (2026-11-28)
- **Date:** 2026-11-28
- **Related:** amends [ADR-0055](0055-editor-viewport-rotate-and-scale-gizmos.md) rules 1, 4 to 7,
  9, 13 to 16 and 18. Builds on
  [ADR-0048](0048-editor-viewport-translate-gizmo-as-built.md) item 2 (the UI
  sees no mouse during a held viewport drag). Guides: [editor core](../development/editor-core.md#gizmos)
  and [editor UI](../development/editor-ui.md#viewport)

## Context

ADR-0055's rotate and scale gizmos are built (`editor_core/{Gizmo, ViewportGizmo, ViewportInput,
Viewports, ViewportCommands}`, `editor_ui/ViewportPanel`, the keymap). Building and testing them
showed gaps in the rules as written:

- rule 7 conjugates the turn by the parent's rotation alone, which turns the wrong way under a
  mirrored parent;
- a frame taken from the world matrix falls back to the world's axes for a primary with a zero
  scale, while the drag still writes its own axes;
- "at least one step" (rule 14) would scale on a press without a move when the step is above 1;
- a ring seen edge-on draws arcs with opposite screen directions on top of each other;
- the UI can't follow the pointer during a held viewport drag (ADR-0048 item 2).

Items 1 to 9 restate the affected rules as built. Rules not listed stand.

## Options considered

Rotating under a parent (item 4):

- **Conjugate by the parent's world rotation** (ADR-0055 rule 7 as written). A mirror is left in the
  scale that `decompose` splits off, so the local turn goes the wrong way. Rejected.
- **Conjugate by the parent's whole 3x3 (chosen).** Mirrors and uniform scales of any size cancel.

The snapped scale floor (item 8):

- **At least one step, as written.** A step above 1 would raise the factor of 1 at the press, and a
  step that doesn't divide 1 would leave the snapping grid or the floor of 0.01 unclear. Rejected.
- **The smallest value of the grid at or above 0.01 (chosen).** Equal to one step for every toolbar
  preset.

Placing the drag's text (item 6):

- **The UI's mouse position.** The UI has none during a viewport drag. Rejected.
- **The pointer the drag last previewed at (chosen).** The text and the applied value always belong
  to the same frame.

## Decision

1. **Whole turns change nothing** (rule 1). A rotate drag released within 1e-4 rad of a whole number
   of turns, zero included, is cancelled and records nothing. *Reason:* the rotations are those of
   the press, and snapped steps that add up to a turn don't land on 2π exactly.
2. **Ring segments** (rule 4). Front and back are decided per segment, with a small slack so a ring
   facing the camera is all front. A segment with an end not in front of the near plane is neither
   drawn nor grabbable.
3. **Pivot and tie-break** (rules 5 and 6). Within the grab tolerance of the pivot nothing is
   grabbed, also where an edge-on ring crosses it. On one ring, the segments within 1 pixel of the
   nearest count as equally near, and the one nearer the camera gives the grabbed point.
   *Reason:* the pivot still picks, and every press on an edge-on ring turns the way its near arc
   moves.
4. **Rotating under a parent** (rule 7). With `P` the parent's world 3x3 (identity without a
   parent), `Q` the world-space turn and `q` the root's local rotation at the press, the new local
   rotation is `normalize(R · q)`, where `R` is the rotation `decompose` reads from `P⁻¹ · Q · P`.
   It is exact under parents with a uniform scale, mirrored and tiny ones included. Under a
   non-uniform scale it is an approximation (Gram-Schmidt, X first, shear dropped), not a
   mathematically nearest rotation; this replaces "closest" in rule 7 and in ADR-0055's
   consequences. A root whose parent gives no finite rotation is skipped, like one with a singular
   parent.
5. **The swept arc** (rule 9) is a sector filled from the pivot, from the grabbed point through the
   angle modulo a full turn with its sign. It is not drawn when the angle is within 1e-4 rad of a whole number of turns or a point of
   the arc is not in front of the near plane. *Reason:* a sector from the pivot shows the angle
   itself.
6. **The drag's text** (rules 9 and 16). The angle and the factor sit on a backdrop below and right
   of the pointer, moved as needed to stay inside the image, also after the pointer has left it.
   The pointer is the viewport consumer's, kept in `ViewportState::gizmoPointer` and updated with
   each preview. An angle that rounds to zero shows as `+0.0°`. *Reason:* the UI is told the mouse
   is gone while a viewport drag is held.
7. **The scale frame** (rule 13) is built from the primary's local rotation, with only the signs of
   its local scale, under the parent's world matrix, then made orthonormal as `gizmoFrame` does.
   A zero or tiny scale of the primary keeps its own axes, and a mirrored axis points the other way.
   A parent that collapses a direction gives the world's axes. *Reason:* the handles must show the
   axes the drag writes.
8. **Scale clamp and snapping** (rules 14 and 15). Without snapping the factor is at least 0.01.
   Snapping rounds the change relative to the press: the factor is `1 + k · step` with a whole
   number `k`, not a multiple of the step. Should that be below 0.01, it is the smallest such value
   that isn't. For a step that divides 1 the two readings agree. Otherwise they differ: with 0.3 the
   floor is 0.1 and 1.5 snaps to 1.6, and with 2 the factor never goes below 1. *Reason:* a press
   without a move must stay a factor of exactly 1.
9. **The rotate snap step** (rule 18). `ith.viewport.set_snap` takes 0.001 to 360 degrees and
   reports the step to three decimals. *Reason:* the store keeps radians, so 10 must read back as
   10, and a smaller step wouldn't read back.

## Consequences

- ADR-0055 now matches the code and its tests (`tests/editor_core/{GizmoRotateTests,
  GizmoScaleTests, ViewportGizmoTests, ViewportTests, KeymapTests}`,
  `tests/editor_ui/ViewportPanelTests`, `tests/editor_ui_gpu/ViewportGoldenTests`, the `viewport`
  automation script).
- The golden images show the rotate and scale gizmos at rest; the drag feedback is covered by the
  null RHI tests only.
- A primary scaled to zero on an axis shows its own axes, but the scale gizmo can't bring that axis
  back from zero; Details does.
- ADR-0055 lists this ADR under "Amended by".
- **Revisit when:**
  - users need an exact or nearest rotation under non-uniformly scaled parents (item 4);
  - users set scale steps that don't divide 1 and expect multiples of the step (item 8);
  - the UI can read the pointer during viewport drags (item 6);
  - any of ADR-0055's revisit triggers fires.
