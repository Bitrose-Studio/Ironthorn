- The editor viewport keeps a snapping toggle and step for each transform tool: Translate on at
  0.1 m, Rotate on at 10°, Scale on at 0.25. The viewport toolbar's Snap toggle and step list show
  the current tool's setting with that tool's presets (0.01 to 1 m; 1, 5, 10, 15, 30, 45 and 90°;
  0.05, 0.1, 0.25, 0.5 and 1), and each tool keeps its own while you switch. `ith.viewport.set_snap`
  takes an optional `"tool"` (`"translate"`, the default, `"rotate"` or `"scale"`), with the rotate
  step in degrees, and returns the tool with its setting; scripts without `"tool"` change translate
  snapping as before. Ctrl + Grave (the key left of 1) toggles World / Local, and the World / Local
  button is disabled in the Scale tool, which always scales along the selection's own axes.
