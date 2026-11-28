- The editor viewport's Scale tool scales the selection by dragging one of its handles: an axis
  scales along it, a plane square along its two axes, and the centre square at the pivot along all
  three. Scaling is always along each selected entity's own axes, whatever the World / Local
  toggle says. One arrow length of travel doubles the scale; the drag snaps to the scale step
  (0.25 by default) and is one undo entry, "Scale". It never reaches zero or flips the sign, so a
  mirrored entity stays mirrored. Several selected entities each scale about their own origin, and
  children follow. Esc or switching away from the editor puts everything back, Alt at the press
  scales copies instead, and a drag that ends where it began records nothing. In the Scale tool a
  click on the pivot scales instead of selecting. The handles are three axis lines ending in
  cubes, three plane squares and the white centre square, with the handle under the pointer
  highlighted. While dragging, the dragged handle stays highlighted and the factor shows next to
  the pointer (`×1.25`).
