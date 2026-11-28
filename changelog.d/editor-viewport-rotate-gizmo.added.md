- The editor viewport's Rotate tool turns the selection with three rings around the primary
  selected entity, one per axis, each 100 points in radius on screen at any distance, in world or
  local space by the World / Local toggle. Dragging a ring's near half turns the selection about
  that axis by how far the pointer moves along the ring where it was grabbed: it works on a ring
  seen edge-on (the yaw ring at eye level), and it goes on past half a turn and a full turn. The
  drag snaps to the rotate step (10° by default) and is one undo entry, "Rotate"; Esc or switching
  away from the editor puts everything back, Alt at the press turns copies instead, and a drag
  that ends where it began records nothing. Several selected entities orbit the primary's pivot
  and turn with it, also under rotated, scaled or mirrored parents. The pivot and the inside of the
  rings still select. Each ring's far half is drawn faint, and the ring under the pointer is
  highlighted. While dragging, only the dragged ring shows, with the swept arc filled and the
  signed angle in degrees next to the pointer (`+37.5°`).
