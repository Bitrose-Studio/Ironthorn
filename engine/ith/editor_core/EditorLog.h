#pragma once

// The editor's own log category, "Editor" (ADR-0007): what the editor as a whole reports, such as the
// start-up summary (editor_ui's logEditorStartup), a level that opened (EditorSession) and the editor
// application's warnings. Panels and subsystems keep their own categories (Outliner, ContentBrowser,
// ...).
//
//   #include "ith/editor_core/EditorLog.h"
//   ITH_LOG_INFO(Editor, "Opened level {}", name);
//
// Include it in .cpp files only: it includes Log.h, which includes <format>.

#include "ith/foundation/Log.h"

namespace ith {

ITH_LOG_CATEGORY(Editor);

} // namespace ith
