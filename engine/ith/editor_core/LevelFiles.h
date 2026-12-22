#pragma once

// The rules of the File menu's level dialogs (editor_ui's FileDialogs.h), without UI:
//
//   const auto path = ith::levelSavePath("Content/Levels", "Harbour"); // "Content/Levels/Harbour.ithmap"
//   for (const ith::LevelListing& level : ith::findLevels(assets, "harb")) { ... }
//
// Save Level As turns its Name and Folder fields into the path ith.file.save_as takes with
// levelSavePath; Open Level lists the project's levels with findLevels and opens one by its id.

#include "ith/assets/AssetId.h"
#include "ith/foundation/Expected.h"

#include <string>
#include <string_view>
#include <vector>

namespace ith {

class AssetDatabase;

// The path ith.file.save_as gets from a level's folder and name: "<folder>/<name>.ithmap", relative
// to the project. `name` may end in ".ithmap" already (ignoring ASCII case); '\' in `folder` counts
// as '/', and a '/' at its end is dropped. Fails with "editor.content.invalid_name" and a reason a
// dialog shows: an empty name ("Enter a name for the level"), a folder that is not "Content" or
// below it ("The folder must be Content or a folder in it"), or a folder name or file name that
// checkContentName (ContentBrowserModel.h) refuses, with its reason. Whether the file exists is
// not checked.
[[nodiscard]] Expected<std::string> levelSavePath(std::string_view folder, std::string_view name);

// One level of the asset database.
struct LevelListing {
    AssetId id;
    // Its path in the Content folder, e.g. "Levels/Main.ithmap".
    std::string path;
};

// The levels of `assets` (records of type kLevelFormat) whose path holds `search`, ignoring ASCII
// case (every level for an empty `search`), sorted by path.
[[nodiscard]] std::vector<LevelListing> findLevels(const AssetDatabase& assets, std::string_view search);

} // namespace ith
