#include "ith/editor_ui/FileDialogs.h"

#include "ith/asset_database/AssetDatabase.h"
#include "ith/editor_core/CommandRegistry.h"
#include "ith/editor_core/ContentBrowserModel.h"
#include "ith/editor_core/EditorSession.h"
#include "ith/editor_core/LevelFiles.h"
#include "ith/editor_ui/EditorShell.h"
#include "ith/editor_ui/ShellSupport.h"
#include "ith/file_system/FileSystem.h"
#include "ith/file_system/Path.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ith {
namespace {

using detail::argsWith;
using detail::beginShellModal;
using detail::rectOfItem;

// The File commands whose gestures open the dialogs.
constexpr std::string_view kNewLevel = "ith.file.new_level";
constexpr std::string_view kOpenLevel = "ith.file.open_level";
constexpr std::string_view kSave = "ith.file.save";
constexpr std::string_view kSaveAs = "ith.file.save_as";

// The folder Save Level As offers for a level without a file in the Content folder.
constexpr std::string_view kDefaultLevelFolder = "Content/Levels";

// Whether one of the File dialogs is open, or opens on the next frame.
bool fileDialogOpen(const EditorShellState& state) {
    return state.openLevel.open || state.saveLevel.open || state.unsaved.open;
}

// Whether something is at `path` (a failed look counts as nothing: the save then reports it).
bool fileExists(const std::string& path) {
    const Expected<std::optional<fs::FileInfo>> info = fs::fileInfo(path);
    return info && info->has_value();
}

// The name of a level file without its extension: "Main" for "Levels/Main.ithmap".
std::string levelName(std::string_view path) {
    const std::string_view file = fs::fileName(path);
    return std::string(file.substr(0, file.size() - fs::extension(file).size()));
}

// Opens the Save Level As dialog: the level's name and folder when its path is a valid target,
// otherwise an empty name in kDefaultLevelFolder.
void openSaveLevelDialog(const EditorSession& session, EditorShellState& state) {
    const std::string& path = session.document().path();
    state.saveLevel = {.open = true, .folder = std::string(kDefaultLevelFolder)};
    if (levelSavePath(fs::parentPath(path), fs::fileName(path))) {
        state.saveLevel.folder = std::string(fs::parentPath(path));
        state.saveLevel.name = levelName(path);
    }
}

// Runs Open Level with the level `id`; asks about unsaved changes first.
void openLevelById(EditorSession& session, EditorShellState& state, const std::string& id) {
    serialization::Value args = argsWith("id", id);
    if (session.document().dirty()) {
        state.unsaved = {.open = true, .command = std::string(kOpenLevel), .args = std::move(args)};
        return;
    }
    runMenuCommand(session, kOpenLevel, state, args);
}

// The rows of the Open Level dialog: findLevels over the session's asset database; none without one.
std::vector<OpenLevelRow> levelRows(const EditorSession& session, std::string_view search) {
    std::vector<OpenLevelRow> rows;
    if (const AssetDatabase* assets = session.options().assets; assets != nullptr) {
        for (LevelListing& level : findLevels(*assets, search)) {
            rows.push_back({.id = level.id.uuid().toString(), .path = std::move(level.path), .rect = {}});
        }
    }
    return rows;
}

void drawOpenLevelDialog(EditorSession& session, EditorShellState& state) {
    OpenLevelDialog& dialog = state.openLevel;
    const float em = ImGui::GetFontSize();
    if (!beginShellModal("Open Level###ith.open_level", dialog.open, em * 36.0f, em * 24.0f)) {
        return;
    }
    std::array<char, 129> search{};
    dialog.search.copy(search.data(), search.size() - 1);
    if (ImGui::IsWindowAppearing()) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint("##search", "Search levels", search.data(), search.size())) {
        dialog.search = search.data();
    }
    dialog.rows = levelRows(session, dialog.search);
    if (std::ranges::find(dialog.rows, dialog.selected, &OpenLevelRow::id) == dialog.rows.end()) {
        dialog.selected.clear(); // filtered out
    }
    std::string chosen;
    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginChild("##levels", ImVec2(0.0f, -footer), ImGuiChildFlags_Borders)) {
        if (dialog.rows.empty()) {
            const char* empty = "No level matches the search";
            if (session.options().assets == nullptr) {
                empty = "No project is open, so there are no levels";
            } else if (dialog.search.empty()) {
                empty = "This project has no levels yet";
            }
            ImGui::TextDisabled("%s", empty);
        }
        for (OpenLevelRow& row : dialog.rows) {
            ImGui::PushID(row.id.c_str());
            const float start = ImGui::GetCursorPosX();
            if (ImGui::Selectable("##row", row.id == dialog.selected, ImGuiSelectableFlags_AllowDoubleClick)) {
                dialog.selected = row.id;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    chosen = row.id;
                }
            }
            row.rect = rectOfItem();
            ImGui::SameLine(start);
            const std::string name = levelName(row.path);
            ImGui::TextUnformatted(name.c_str());
            ImGui::SameLine(start + em * 12.0f);
            const std::string where = std::string(kContentFolderName) + "/" + row.path;
            ImGui::TextDisabled("%s", where.c_str());
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::BeginDisabled(dialog.selected.empty());
    if (ImGui::Button("Open")) {
        chosen = dialog.selected;
    }
    ImGui::EndDisabled();
    dialog.openButton = rectOfItem();
    ImGui::SameLine();
    bool cancel = ImGui::Button("Cancel");
    dialog.cancelButton = rectOfItem();
    cancel = cancel || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (!chosen.empty() || cancel) {
        dialog.open = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    if (!chosen.empty()) {
        openLevelById(session, state, chosen);
    }
}

void drawSaveLevelDialog(EditorSession& session, EditorShellState& state) {
    SaveLevelDialog& dialog = state.saveLevel;
    if (!beginShellModal("Save Level As###ith.save_level", dialog.open)) {
        return;
    }
    const auto field = [&dialog](const char* label, std::string& text, std::size_t capacity) {
        std::vector<char> buffer(capacity + 1, '\0');
        text.copy(buffer.data(), capacity);
        if (ImGui::InputText(label, buffer.data(), buffer.size())) {
            text = buffer.data();
            dialog.confirmOverwrite = false;
            dialog.error.clear();
        }
    };
    if (ImGui::IsWindowAppearing()) {
        ImGui::SetKeyboardFocusHere();
    }
    field("Name", dialog.name, kMaxContentNameSize);
    field("Folder", dialog.folder, 1024);
    const Expected<std::string> path = levelSavePath(dialog.folder, dialog.name);
    if (!path) {
        ImGui::TextUnformatted(path.error().message.c_str());
    } else if (dialog.confirmOverwrite) {
        ImGui::Text("%s exists. Overwrite it?", path->c_str());
    } else if (!dialog.error.empty()) {
        ImGui::TextUnformatted(dialog.error.c_str());
    }
    ImGui::BeginDisabled(!path);
    const bool save = ImGui::Button(dialog.confirmOverwrite ? "Overwrite" : "Save");
    ImGui::EndDisabled();
    dialog.saveButton = rectOfItem();
    ImGui::SameLine();
    bool close = ImGui::Button("Cancel");
    dialog.cancelButton = rectOfItem();
    close = close || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (save && path) {
        if (!dialog.confirmOverwrite && *path != session.document().path() && fileExists(session.resolvePath(*path))) {
            dialog.confirmOverwrite = true;
        } else {
            runMenuCommand(session, kSaveAs, state, argsWith("path", *path));
            close = state.lastResult.hasValue();
            dialog.confirmOverwrite = false;
            dialog.error = close ? std::string() : state.status;
        }
    }
    if (close) {
        dialog.open = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void drawUnsavedQuestion(EditorSession& session, EditorShellState& state) {
    UnsavedQuestion& question = state.unsaved;
    if (!beginShellModal("Unsaved Changes###ith.shell_unsaved", question.open)) {
        return;
    }
    const detail::UnsavedAnswer answer = detail::drawUnsavedChoice(session, question.buttons);
    if (answer != detail::UnsavedAnswer::None) {
        question.open = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    if (const std::string_view unsaved = detail::unsavedArgument(answer); !unsaved.empty()) {
        serialization::Value args = std::move(question.args);
        if (args.kind() != serialization::Value::Kind::Object) {
            args = serialization::Value::object();
        }
        args.set("unsaved", serialization::Value::string(std::string(unsaved)));
        runMenuCommand(session, question.command, state, args);
    }
}

} // namespace

FilePrompts registerFilePrompts(EditorSession& session, EditorShellState& state) {
    return {session, state};
}

FilePrompts::~FilePrompts() {
    for (const std::string_view id : {kNewLevel, kOpenLevel, kSave, kSaveAs}) {
        m_session->commands().setPrompt(id, {});
    }
}

FilePrompts::FilePrompts(EditorSession& session, EditorShellState& state) : m_session(&session) {
    CommandRegistry& commands = session.commands();
    // A prompt that handles the gesture names its command in lastCommand, so runMenuCommand leaves
    // the status bar as it is. A gesture while a dialog is open does nothing.
    const auto handled = [&state](std::string_view id) {
        state.lastCommand = std::string(id);
        return true;
    };
    commands.setPrompt(kOpenLevel, [&state, handled](EditorSession&) {
        if (!fileDialogOpen(state)) {
            state.openLevel = {.open = true};
        }
        return handled(kOpenLevel);
    });
    commands.setPrompt(kSaveAs, [&state, handled](EditorSession& running) {
        if (!fileDialogOpen(state)) {
            openSaveLevelDialog(running, state);
        }
        return handled(kSaveAs);
    });
    commands.setPrompt(kSave, [&state, handled](EditorSession& running) {
        if (!running.document().path().empty()) {
            return false; // saved to its file
        }
        if (!fileDialogOpen(state)) {
            openSaveLevelDialog(running, state);
        }
        return handled(kSave);
    });
    commands.setPrompt(kNewLevel, [&state, handled](EditorSession& running) {
        if (!running.document().dirty()) {
            return false;
        }
        if (!fileDialogOpen(state)) {
            state.unsaved = {.open = true, .command = std::string(kNewLevel), .args = serialization::Value::object()};
        }
        return handled(kNewLevel);
    });
}

void drawFileDialogs(EditorSession& session, EditorShellState& state) {
    drawOpenLevelDialog(session, state);
    drawSaveLevelDialog(session, state);
    drawUnsavedQuestion(session, state);
}

} // namespace ith
