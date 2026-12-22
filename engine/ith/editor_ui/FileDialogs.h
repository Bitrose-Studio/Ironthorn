#pragma once

// The File menu's dialogs (ADR-0037 rules 1 and 15, ADR-0041 item 3): Open Level, Save Level As and
// the unsaved-changes question. A menu item and a key run their command without arguments, as a
// user's gesture (CommandRegistry::invoke); the File commands that need input get it through the
// prompts registerFilePrompts sets, which open these dialogs, and the dialogs then run the commands
// with arguments. Automation passes the arguments and never sees a dialog.
//
//   const ith::FilePrompts filePrompts = ith::registerFilePrompts(session, shell); // EditorShell.h
//   // every frame, inside drawEditorShell:
//   ith::drawFileDialogs(session, shell);
//
// The rules without UI (the save path, the level list) are editor_core's LevelFiles.h.

#include "ith/editor_ui/EditorUi.h"
#include "ith/serialization/Value.h"

#include <string>
#include <vector>

namespace ith {

class EditorSession;
struct EditorShellState;

// One level of the Open Level dialog's list as the last frame drew it.
struct OpenLevelRow {
    // The level's asset id, as text.
    std::string id;
    // Its path in the Content folder, e.g. "Levels/Main.ithmap".
    std::string path;
    UiRect rect;
};

// The Open Level dialog (File > Open Level, Ctrl + O): the project's levels from the asset database
// (findLevels), filtered by a search text; a double-click on a row, or Open with a row chosen, runs
// ith.file.open_level with its id, asking about unsaved changes first. Cancel or Escape closes it.
struct OpenLevelDialog {
    // The dialog is open, or opens on the next frame.
    bool open = false;
    // The search text: a level is listed when its path holds it, ignoring ASCII case.
    std::string search;
    // The id of the chosen row; empty for none.
    std::string selected;
    // As the last frame drew them: the listed levels, sorted by path, and the buttons.
    std::vector<OpenLevelRow> rows;
    UiRect openButton;
    UiRect cancelButton;
};

// The Save Level As dialog (File > Save Current Level As, Ctrl + Alt + S, and Save of a level that has
// no file yet): a name and a folder in the Content folder, checked as they are typed (levelSavePath);
// Save runs ith.file.save_as with the path. Another existing file asks to be overwritten first; the
// level's own file doesn't. Cancel or Escape closes it.
struct SaveLevelDialog {
    // The dialog is open, or opens on the next frame.
    bool open = false;
    // The level's name, without ".ithmap", and its folder, relative to the project ("Content/Levels").
    std::string name;
    std::string folder;
    // The file exists: Save became Overwrite.
    bool confirmOverwrite = false;
    // Why the last Save was refused; empty when it wasn't.
    std::string error;
    // As the last frame drew them.
    UiRect saveButton;
    UiRect cancelButton;
};

// The buttons of an unsaved-changes question as the last frame drew them.
struct UnsavedButtons {
    UiRect save;
    UiRect discard;
    UiRect cancel;
};

// The question before New Level or Open Level replaces a level with unsaved changes (ADR-0037 rule
// 15): Save, Don't Save or Cancel (or Escape); an answer runs `command` with `args` and "unsaved":
// "save" or "discard". Save is disabled, with the reason as its tooltip, while the level has no file.
// The Content Browser asks the same question, drawn by the same code, before it opens a level.
struct UnsavedQuestion {
    // The question is open, or opens on the next frame.
    bool open = false;
    std::string command;
    serialization::Value args;
    UnsavedButtons buttons;
};

// The prompts registerFilePrompts set, for as long as it lives: its destructor removes them from the
// session's registry. Neither copied nor moved; keep it where it is created.
class FilePrompts {
public:
    FilePrompts(const FilePrompts&) = delete;
    FilePrompts& operator=(const FilePrompts&) = delete;
    FilePrompts(FilePrompts&&) = delete;
    FilePrompts& operator=(FilePrompts&&) = delete;
    ~FilePrompts();

private:
    friend FilePrompts registerFilePrompts(EditorSession& session, EditorShellState& state);
    FilePrompts(EditorSession& session, EditorShellState& state);

    EditorSession* m_session;
};

// Makes the user's gestures for the File commands (the File menu, Ctrl + N, Ctrl + O, Ctrl + S and
// Ctrl + Alt + S) ask for what the commands need, through `state`'s dialogs, while the returned
// registration lives:
// - Open Level opens the Open Level dialog;
// - Save Current Level As opens the Save Level As dialog, with the level's name and folder when its
//   path is a valid levelSavePath target (a relative path in the Content folder), otherwise an empty
//   name in "Content/Levels" (also for a level automation saved under an absolute path);
// - Save Current Level opens that dialog too while the level has no file, and saves otherwise;
// - New Level asks the unsaved-changes question when the level has unsaved changes, and runs
//   otherwise.
// A gesture while one of these dialogs is open does nothing. `session` and `state` must outlive the
// registration; destroy it first.
[[nodiscard]] FilePrompts registerFilePrompts(EditorSession& session, EditorShellState& state);

// Draws whichever of `state`'s File dialogs is open, inside a UI frame; drawEditorShell calls it.
void drawFileDialogs(EditorSession& session, EditorShellState& state);

} // namespace ith
