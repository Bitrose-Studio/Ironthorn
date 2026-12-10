- The editor's window title names the level, marks unsaved changes and names the project:
  `Main * - Sample - Ironthorn Editor`. `Window::setTitle` and `Window::title` set and read a
  window's title, and `fs::currentDirectory` reads the working directory, against which the editor
  makes a relative `--project` absolute.
- The main toolbar has Translate, Rotate and Scale buttons, the current tool highlighted, next to
  the Place menu, and a layout menu at its right end that loads a saved layout or resets to the
  default one.
- A Help menu with About Ironthorn shows the engine version and license and lists the third-party
  software used by Ironthorn and its tools, with versions and licenses, taken from
  `docs/development/third-party.md`.
- The Scale field in Details has a lock: while it is on, changing one axis scales the other two by
  the same factor, as one undo step. An axis at zero changes alone, and setting an axis to zero
  zeroes all three.
- The status bar shows the level's name without its file extension.
