#pragma once

// The third-party software Help > About lists, read from docs/development/third-party.md, the one
// list of the engine's dependencies: the build embeds that file into this module (CMakeLists.txt),
// so the dialog and the documentation can't disagree, and editing the file reconfigures the build.
//
// Each row of the file's table that starts with "| [" is one entry:
//
//   | [Name](url) (note) | version | license | used for | shipped in games |
//
// The cells are separated by "|", so a cell can't hold one. Links keep their text, and code
// spans lose their backticks.

#include <string>
#include <string_view>
#include <vector>

namespace ith {

// One library of the third-party table.
struct ThirdPartyNotice {
    // The link's text and what follows it: "Dear ImGui (docking branch)".
    std::string name;
    // The link's target, where the library and its full license text are found.
    std::string url;
    std::string version;
    // The license cell as plain text: "MIT", "SIL OFL-1.1 (font; no Reserved Font Name)".
    std::string license;

    friend bool operator==(const ThirdPartyNotice&, const ThirdPartyNotice&) = default;
};

// Where the full license texts are, as Help > About says it under the list.
inline constexpr std::string_view kLicenseTextsNote =
    "The full license texts are in each library's source, at the address shown. The editor's fonts "
    "and icons ship with theirs in the fonts folder next to the editor.";

// The entries of the rows in `markdown` that start with "| [" (after optional spaces), in order.
// A row with fewer than three cells, or whose first cell isn't a link, is skipped.
[[nodiscard]] std::vector<ThirdPartyNotice> parseThirdPartyNotices(std::string_view markdown);

// The entries of docs/development/third-party.md as this build embedded it, parsed once.
[[nodiscard]] const std::vector<ThirdPartyNotice>& thirdPartyNotices();

} // namespace ith
