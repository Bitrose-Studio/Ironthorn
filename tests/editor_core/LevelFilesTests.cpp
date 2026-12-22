// The rules of the File menu's level dialogs (LevelFiles.h): the path Save Level As builds from its
// fields and the names and folders it refuses, and the levels Open Level lists.

#include "ith/editor_core/LevelFiles.h"

#include "ith/asset_database/AssetDatabase.h"

#include "ContentTestSupport.h"
#include "EditorTestSupport.h"

#include <doctest/doctest.h>

#include <string>
#include <string_view>
#include <vector>

namespace {

using ith::AssetId;
using ith::Expected;
using ith::findLevels;
using ith::LevelListing;
using ith::levelSavePath;
using ith::test::editor::Project;

// The message levelSavePath refuses `folder` and `name` with; its code is invalid_name.
std::string refused(std::string_view folder, std::string_view name) {
    const Expected<std::string> path = levelSavePath(folder, name);
    REQUIRE_FALSE(path.hasValue());
    CHECK(path.error().code == "editor.content.invalid_name");
    return path.error().message;
}

std::vector<std::string> pathsOf(const std::vector<LevelListing>& levels) {
    std::vector<std::string> paths;
    for (const LevelListing& level : levels) {
        paths.push_back(level.path);
    }
    return paths;
}

} // namespace

TEST_SUITE("editor_core.level_files") {
    TEST_CASE("levelSavePath joins the folder and the name, with or without the extension") {
        CHECK(*levelSavePath("Content/Levels", "Main") == "Content/Levels/Main.ithmap");
        CHECK(*levelSavePath("Content", "Main.ithmap") == "Content/Main.ithmap");
        CHECK(*levelSavePath("Content\\Maps\\", "Main.ITHMAP") == "Content/Maps/Main.ithmap");
        CHECK(*levelSavePath("Content/Maps/Coast", "Harbour 2") == "Content/Maps/Coast/Harbour 2.ithmap");
    }

    TEST_CASE("levelSavePath refuses an empty name, a folder outside Content and invalid names") {
        CHECK(refused("Content/Levels", "") == "Enter a name for the level");
        CHECK(refused("Content/Levels", ".ithmap") == "Enter a name for the level");
        CHECK(refused("Levels", "Main") == "The folder must be Content or a folder in it");
        CHECK(refused("", "Main") == "The folder must be Content or a folder in it");
        CHECK(refused("C:/Content", "Main") == "The folder must be Content or a folder in it");
        CHECK(refused("content/Levels", "Main") == "The folder must be Content or a folder in it");
        CHECK(refused("Content/Levels", "Bad:Name").find("holds one of") != std::string::npos);
        CHECK(refused("Content/Levels", "A/B").find("separate folders") != std::string::npos);
        CHECK(refused("Content/../Levels", "Main").find("ends in '.'") != std::string::npos);
        CHECK(refused("Content//Levels", "Main") == "a name can't be empty");
        CHECK(refused("Content/Levels", "CON").find("device name") != std::string::npos);
    }

    TEST_CASE("findLevels lists the levels whose path holds the search, ignoring case, sorted by path") {
        Project p;
        const AssetId main = p.native("Levels/Main.ithmap", "ith.level");
        p.native("Maps/Coast/Harbour.ithmap", "ith.level");
        p.native("Levels/Arena.ithmap", "ith.level");
        p.native("Levels/Rock.ithasset"); // a material, not a level
        p.rescan();

        CHECK(pathsOf(findLevels(*p.assets, "")) ==
              std::vector<std::string>{"Levels/Arena.ithmap", "Levels/Main.ithmap", "Maps/Coast/Harbour.ithmap"});
        const std::vector<LevelListing> found = findLevels(*p.assets, "MAIN");
        REQUIRE(found.size() == 1);
        CHECK(found[0].id == main);
        CHECK(pathsOf(findLevels(*p.assets, "coast/")) == std::vector<std::string>{"Maps/Coast/Harbour.ithmap"});
        CHECK(findLevels(*p.assets, "rock").empty());
        CHECK(findLevels(*p.assets, "nothing").empty());
    }

    TEST_CASE("findLevels on an empty project lists nothing") {
        Project p;
        p.rescan();
        CHECK(findLevels(*p.assets, "").empty());
    }
}
