# ADR-0060: Editor gesture checks and menu commands as built (amends 0037, 0054)

- **Status:** Accepted
- **Date:** 2026-12-23
- **Related:** amends [ADR-0037](0037-editor-commands-transactions-selection-and-automation.md)
  rules 1 (the disabled reason shown as the tooltip, and the category) and 15, and
  [ADR-0054](0054-play-in-editor-as-built.md) item 30 (toolbar buttons disabled by `canExecute`);
  [ADR-0041](0041-editor-amendments-after-outliner-and-details.md) item 3 (Rename's
  prompt), [ADR-0054](0054-play-in-editor-as-built.md) items 5, 7 and 28 (descriptor flags, codes
  that pass through, the Keep prompt), [ADR-0049](0049-editor-content-browser-v1.md) (the Content
  Browser's rename). Guides: [editor core](../development/editor-core.md) and
  [editor UI](../development/editor-ui.md#file-dialogs)

## Context

ADR-0037 rule 1 gives a command one predicate, `canExecute(session)`, which sees no arguments, and
one entry point, `execute(id, args)`. A user's gesture (a key, a menu item, a toolbar button, the
Outliner's Keep Simulation Changes item) goes through `CommandRegistry::invoke`, which runs the
command's prompt when one is set, else `execute` with no arguments.

Two kinds of command didn't fit:

1. **Commands that fall back to the editor's state.** `ith.edit.delete`, `delete_with_children`,
   `duplicate`, `rename` and `ith.viewport.snap_to_floor` act on `ids`/`id` when given, else on the
   selection; `ith.content.rename` acts on `item`, else the current folder when the folder tree has
   the focus, else the primary content item. With nothing selected their menu items were enabled
   and their keys ran, then failed with `editor.command.invalid_args` (`editor.content.not_found`
   for the content rename). A `canExecute` can't refuse only that case: it doesn't see the
   arguments, so it would also refuse a script that names its targets.
2. **Commands a gesture can never give arguments to.** File > Open Level and Save As failed for
   want of a path; `ith.selection.set` sat in the Edit menu although only clicks and scripts can
   give it entities; Save on a level with no file failed with `editor.document.no_path`.

The File dialogs change (Open Level and Save Level As dialogs, the shared unsaved-changes
question, `ith.selection.set` out of the menus) fixed the second kind and added a test that runs
every menu item, default key and toolbar button without arguments in three states. That test
listed the first kind as known failures. This ADR records both changes as built, with tests; the
gesture-check part landed in commit 53c24fa.

Prior art: Unreal's UI actions carry a `CanExecuteAction` delegate beside the action itself, which
menus and toolbars use to grey an entry out
([`FUIAction`](https://dev.epicgames.com/documentation/en-us/unreal-engine/API/Runtime/Slate/FUIAction));
its Python scripting calls editor subsystem functions with explicit targets rather than UI
actions. Whether its Delete entry is greyed out with nothing selected was not checked for this
record.

## Options considered

- **(a) `canExecute` receives the arguments.** One predicate, exact for both paths. But every
  surface that greys out an entry asks before it has arguments, so each would pass a null value
  and each command would branch on it; and every existing `canExecute` changes signature.
  Rejected: more churn for the same result.
- **(b) A plain `canExecute` selection check**, as `ith.viewport.focus_selection` has. The
  follow-up the File dialogs change planned. It refuses a script that names `ids` while nothing
  is selected, which breaks ADR-0037 rule 19's explicit, deterministic scripts. Right for a
  command that always uses the selection (Focus), wrong for these. Rejected.
- **(c) Leave them enabled and report the failure.** No new concept, but the user learns only
  after acting, the key appears broken, and the gesture test keeps a list of exceptions. Rejected.
- **(d) A separate gesture-only predicate, `canInvoke` (chosen).** Optional, argument-free, checked
  only on the gesture path. Scripts are unchanged, menus grey out with a reason, and commands
  without it behave as before.

Commands with no possible gesture arguments: a prompt per command (chosen, as Rename already did,
ADR-0041 item 3) against hiding them from menus. Both are used: a prompt where the user can give
the input (the File dialogs), no menu where they can't (`ith.selection.set`).

## Decision

1. **`CommandDesc::canInvoke`** (amends rule 1's descriptor) is an optional
   `Expected<void>(EditorSession&)`: whether a gesture, which gives no arguments, can run the
   command now. Its error message is the reason; its own code (for example
   `editor.selection.empty`) is not returned.
2. **`CommandRegistry::canInvoke(session, id)`** runs the checks of `execute` (`canExecute`
   included, with ADR-0054 item 7's codes passing through), then the command's `canInvoke`. A
   `canInvoke` refusal is always `editor.command.disabled` with the reason; there is no
   pass-through list for it. An unknown id is `editor.command.unknown`.
3. **`invoke` checks `canInvoke` first, on every path**, before any prompt. Before, it ran
   `canExecute` ahead of a prompt only, and relied on `execute`'s checks otherwise. So a refused
   gesture now starts no prompt (F2 with nothing selected starts no inline rename) and runs
   nothing.
4. **`execute` never runs `canInvoke`.** Automation and scripts that name their targets (`ids`,
   `id`, `item`) run with nothing selected; without targets they still fail as before
   (`editor.command.invalid_args`, `editor.content.not_found`).
5. **Gesture surfaces enable by `canInvoke`:** the File and Edit menu items, the main toolbar's
   play controls and transform tool buttons, and the Outliner's Keep Simulation Changes item. Their
   tooltip shows its error message. This amends ADR-0037 rule 1 (the `canExecute` error is the
   disabled reason shown as the tooltip) and ADR-0054 item 30 (each toolbar button is disabled by
   its `canExecute`): both now take the state and the reason from `canInvoke`, which includes
   `canExecute`'s checks, so a command without a `canInvoke` behaves as before. Keys go through `invoke` (rule 3), so a
   refused key does nothing but record the refusal.
6. **First users.**

   | Command | `canInvoke` refuses when | Reason (own code) |
   |---|---|---|
   | `ith.edit.delete`, `delete_with_children`, `duplicate`, `rename`; `ith.viewport.snap_to_floor` | the active world's selection is empty | "Select an entity first" (`editor.selection.empty`) |
   | `ith.content.rename` | no content item is selected and the folder tree doesn't have the focus | "Select an item first" (`editor.content.nothing_selected`) |

   The content rename's check passes when the folder tree has the focus or no Content Browser
   exists; `execute` then reports the refusals (the root, a missing browser). Rule of thumb: a
   command that always acts on editor state uses `canExecute`; one that acts on its arguments and
   falls back to editor state uses `canInvoke`.
7. **`category` is a grouping, not a menu** (clarifies rule 1's "category, its menu"). The shell
   builds the File and Edit menus from the categories of those names; Entity, Query, Viewport,
   Play, Content and Selection have no menu. A command a gesture can't give its arguments to
   belongs in no menu: `ith.selection.set` moved from "Edit" to "Selection".
8. **Save on a level with no file opens Save Level As** instead of failing with
   `editor.document.no_path`; Open Level and Save As open their dialogs. These are the File
   commands' prompts, so the menu and the keys act alike and automation never sees them.
9. **The unsaved-changes question** (rule 15) disables Save, with its reason as the tooltip, while
   the level has no file. Don't Save and Cancel work as before. This is a known limitation of rule
   15's "ask and issue the command again": Save would need a path the question can't give.

## Consequences

- Menu items and keys that would fail for want of a selection are greyed out with the reason
  before the user acts. The gesture test drops its list of known failures and checks that these
  six commands are disabled, not failing, with nothing selected.
- Scripts are unaffected: the same command with explicit targets runs in any selection state.
- A command now has two predicates; authors pick by rule 6's rule of thumb. A `canInvoke` must
  stay cheap, as it runs whenever a menu or toolbar is drawn.
- Follow-up, done: a disabled reason's tooltip started with the command id
  ("ith.edit.delete: Select an entity first"). This predated this ADR and applied to every
  disabled reason; commit c620911 removed the prefix for all of them with `commandReason`.
- Follow-up, done: the `CommandDesc::category` header comment read "the menu it belongs to"; it
  now calls the category a grouping.
- **Revisit when:**
  - an untitled level's Save in the unsaved-changes question is needed: chain Save Level As, then
    issue the original command again with `unsaved: "discard"` after the save lands;
  - a `canInvoke` refusal needs its own code for automation (`invoke` from a script or an MCP
    adapter), which would need a pass-through list like ADR-0054 item 7;
  - a command needs a gesture check that depends on arguments a surface does supply (a context
    menu on a row), at which point option (a) is worth weighing again;
  - shortcuts gain per-panel contexts (ADR-0037 revisit list), which may move the content rename's
    tree-focus test into the keymap.
