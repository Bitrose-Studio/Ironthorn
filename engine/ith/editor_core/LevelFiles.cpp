#include "ith/editor_core/LevelFiles.h"

#include "ith/asset_database/AssetDatabase.h"
#include "ith/asset_database/AssetHeader.h"
#include "ith/editor_core/ContentBrowserModel.h"
#include "ith/foundation/StringUtils.h"
#include "ith/level/LevelFormat.h"

#include <algorithm>

namespace ith {

Expected<std::string> levelSavePath(std::string_view folder, std::string_view name) {
    if (endsWithIgnoreCaseAscii(name, kLevelExtension)) {
        name.remove_suffix(kLevelExtension.size());
    }
    if (name.empty()) {
        return makeError("editor.content.invalid_name", "Enter a name for the level");
    }
    std::string normalized = replaceAll(folder, "\\", "/");
    while (!normalized.empty() && normalized.back() == '/') {
        normalized.pop_back();
    }
    const std::vector<std::string_view> parts = split(normalized, '/');
    if (parts.empty() || parts.front() != kContentFolderName) {
        return makeError("editor.content.invalid_name", "The folder must be Content or a folder in it");
    }
    for (std::size_t index = 1; index < parts.size(); ++index) {
        if (Expected<void> checked = checkContentName(parts[index]); !checked) {
            return makeUnexpected(checked.error());
        }
    }
    const std::string file = std::string(name) + std::string(kLevelExtension);
    if (Expected<void> checked = checkContentName(file); !checked) {
        return makeUnexpected(checked.error());
    }
    return normalized + "/" + file;
}

std::vector<LevelListing> findLevels(const AssetDatabase& assets, std::string_view search) {
    std::vector<LevelListing> levels;
    const std::string needle = toLowerAscii(search);
    for (const AssetRecord* record : assets.records()) {
        if (record->type == kLevelFormat && toLowerAscii(record->path).find(needle) != std::string::npos) {
            levels.push_back({.id = record->id, .path = record->path});
        }
    }
    std::ranges::sort(levels, {}, &LevelListing::path);
    return levels;
}

} // namespace ith
