- Editor tooltips that say why a command can't run (menu items, the main toolbar, the Outliner's
  Keep Simulation Changes, the Content Browser's rename) and the status bar's message after a
  failed command show only the reason, such as "Select an entity first", without the command id
  in front. Scripts keep the full message with the id, and a command that fails from a menu or the
  toolbar now logs that full message as a warning in the Output Log. `ith::commandReason` removes
  the id.
