# Editor core

`engine/ith/editor_core` is the editor without its UI
([ADR-0029](../decisions/0029-editor-ui-toolkit.md) rule 1,
[ADR-0037](../decisions/0037-editor-commands-transactions-selection-and-automation.md)): the
document and its world, commands, transactions and undo, selection, change counters, the panels'
view models, panels and layouts, the viewports, level files, the keymap and automation. It includes
no ImGui and opens no window, so everything here is tested headless, under sanitizers too.
`editor_ui` draws its state and calls its commands.

## The session

```cpp
#include "ith/editor_core/EditorSession.h"

ith::TypeRegistry types;
ith::generated::registerReflection_ecs(types);
ith::generated::registerReflection_editor_core(types);
// ... and the game's modules

ith::EditorSession session(types, {.projectDirectory = project, .jobs = &jobs, .assets = &assets});
auto created = session.execute("ith.entity.create", args); // args: a serialization::Value object
```

An `EditorSession` owns one `EditorDocument` and the `CommandRegistry`, with the built-in
commands registered. `types` names the component types that commands and level files may use.
The options give the project directory that relative paths start from, the job system for file
work (without one, files are read and written at once on the calling thread) and the asset
database, for opening levels by id and for the [Content Browser](#content-browser), which scans it
(and, with file operations, will change it). Everything is main thread only.

The document owns the editor world, the open level's asset id, the undo history, the selection,
the change counters and the transactions. The world is read through `document().world()`;
changes go through commands or transactions, never straight to the world, so the history always
matches it. Systems that run in the editor world write only Transient data.

## Commands

Every action is a command with a stable id (`ith.<area>.<verb>`), a display name, a tooltip, a
menu category, a kind, an optional `canExecute`, an optional `canInvoke` and `execute`. Panels
and automation call `registry.execute(session, id, args)`; menus, the toolbar and shortcuts, a
user's gestures, go through `registry.invoke(session, id)` (see [Prompts](#prompts)).

| Kind | What it is | Refused |
|---|---|---|
| `Edit` | changes the [active world](#play-in-editor), inside one transaction named by the display name; a failure cancels it | while playing unless `playEditable`, and while an interaction holds a transaction open in either world |
| `Action` | changes editor state without its own transaction (undo, redo, selection, files, play) | while an interaction holds a transaction open in either world, unless `runsDuringInteraction` |
| `Query` | reads only | never |

While a level is being opened, `Edit` and `Action` commands are refused with
`editor.document.busy`. `canExecute` failures come back as `editor.command.disabled` with the
reason, except the refusals the Play In Editor spec names, which keep their codes:
`editor.command.playing`, `editor.command.interaction_open`, `editor.command.nested`,
`editor.document.busy` and every `editor.play.*` code. Arguments and results are JSON objects (`serialization::Value`): entities by
stable id, components by fully qualified type name, values as `fromValue` reads them, unknown
fields refused. Commands that take `ids` use the active selection when it is left out.

A command can also have a `canInvoke`: whether a user's gesture, which gives no arguments, can run
it now. `CommandRegistry::canInvoke(session, id)` runs the checks of `execute`, then the command's
`canInvoke`, whose error comes back as `editor.command.disabled` with its reason; `invoke` checks
it first, and menus and toolbar buttons are enabled and show their reason by it. `execute` never
checks it, so a script that names its targets runs whatever is selected. Commands that act on the
selection when their arguments name nothing set it: `ith.edit.delete`, `delete_with_children`,
`duplicate`, `rename` and `ith.viewport.snap_to_floor` are disabled with nothing selected ("Select
an entity first"), and `ith.content.rename` with no content item selected, unless the folder tree
has the focus ("Select an item first"). Run by `execute` without targets, they still fail with
`editor.command.invalid_args` (`editor.content.not_found` for the content rename).

`CommandDesc::playEditable` marks the `Edit` commands that run on the game world while a play
session exists ([ADR-0053](../decisions/0053-play-in-editor-and-simulate.md) decision 13): the four
value commands `ith.entity.set_property`, `reset_property`, `insert_element` and `erase_element`.
They run in a transaction of the game world's `Transactions`, whose history is private and never
undone, so they leave the editor world, its history and its dirty state alone.
`CommandDesc::runsDuringInteraction` marks the Actions that run while an interaction is open: the
play commands (Stop drops a game-world drag, Step and Pause keep the game going during one). The
registry asserts that only `Edit` commands set `playEditable` and only Actions set
`runsDuringInteraction`. `CommandRegistry::depth()` is how many executes are running.

Built-in commands:

| Id | Arguments | What it does |
|---|---|---|
| `ith.edit.undo`, `ith.edit.redo` | | Undo or redo one entry, restoring the selection |
| `ith.entity.create` | `id`, `label`, `parent`, `components` | An entity with a stable id, an `EditorLabel` and a transform; it becomes the selection. Returns `{"id"}` |
| `ith.edit.rename` | `id` (else the primary selection), `label` | Sets the `EditorLabel` |
| `ith.entity.attach`, `ith.entity.detach` | `ids`, `parent` (attach), `before` | Reparent or make roots, keeping the world placement. Without `before` a new child is appended and a root stays where it is; with it the entities, in the order given, go before that sibling (a child of the parent, or a root), or to the end when it is null |
| `ith.entity.move_before` | `id`, `before` (null: the end) | Reorder among siblings |
| `ith.entity.add_component`, `ith.entity.remove_component` | `ids`, `type`, `value` | Add (or replace) or remove a component |
| `ith.entity.set_property` | `ids`, `path`, `value` | Set one value by component path (`ith::LocalTransform.value.translation.x`); read-only fields are refused with `editor.command.read_only`. An optional takes null to empty it |
| `ith.entity.reset_property` | `ids`, `path` | Reset to Default: the value a default-constructed component has there (an element or an optional's value the default lacks: its type's default) |
| `ith.entity.insert_element`, `ith.entity.erase_element` | `ids`, `path` (a `std::vector`), `index`, `value` (insert) | Insert an element (at the end of each entity's list without `index`), or remove the one at `index` |
| `ith.entity.set_enabled` | `ids`, `enabled` | Remove or add the `Disabled` tag (ADR-0031 rule 9) |
| `ith.edit.delete` | `ids` | Delete; other children are detached in place |
| `ith.edit.delete_with_children` | `ids` | Delete with the whole subtree |
| `ith.edit.duplicate` | `ids` | Copies with new ids, each right after its original; they become the selection. Children are copied only when selected too; references between the copied entities (a selected child's parent) point at the copies. Returns `{"ids"}` |
| `ith.selection.set` | `entities`, `mode` (`replace`, `add`, `toggle`, `remove`) | Change the selection. Category "Selection", so it is in no menu: it needs its entities, which clicks and scripts give |
| `ith.edit.select_all`, `ith.edit.select_none` | | Select every entity in Outliner order, or none |
| `ith.file.new_level` | `unsaved` | An empty, untitled level |
| `ith.file.open_level` | `path` or `id`, `unsaved` | Open a level file, by path or by asset id; finishes in the background |
| `ith.file.save`, `ith.file.save_as` | `path` (Save As) | Save the level; the write finishes in the background, making missing folders. Save As replaces an existing file without asking (the dialog asks), gives the level a new id on a new path and takes an overwritten level's id (see Level files) |
| `ith.query.document` | | `path`, `levelId`, `dirty`, `saving`, `opening`, `playing`, `entities`, `lastError` |
| `ith.query.selection` | `world` | `entities`, `primary` |
| `ith.query.entity` | `id`, `world` | `label`, `parent`, `children` and `components` (JSON, entities as stable ids) |
| `ith.query.find` | `label`, `world` | `ids`, in Outliner order |
| `ith.query.history` | | `entries` (names), `cursor`, `canUndo`, `canRedo` |
| `ith.query.world_hash` | `world` | `hash` of the level as it would be saved, `entities` |

The selection, entity, find and world-hash queries read the active world; `world` (`"editor"` or
`"game"`) reads that one instead, `"game"` failing with `editor.play.not_running` without a
session. The play commands and `ith.query.play` are listed under [Play In Editor](#play-in-editor).

## Transactions and undo

```cpp
ith::TransactionScope drag = session.document().transactions().begin("Move");
drag.apply(patches); // every frame: applied at once
drag.commit();       // one undo entry; or drag.cancel() on Esc
```

- One transaction per interaction. A scope destroyed without `commit()` cancels: the collected
  inverse is applied and nothing is recorded. Scopes nest: an inner scope joins the outer one,
  and an inner `cancel()` cancels the whole transaction.
- Each apply is one `World::applyPatches`; its inverse goes in front of the earlier ones, and a
  `set` of a path an earlier inverse already sets is dropped, so a long drag keeps one old value
  per property.
- An undo entry is a name, the patches in the stored form, and the selection before and after.
  Stored patches name entities by stable id (`StoredPatches.h`: placeholders indexing a table of
  ids), so entries keep working after undo spawns an entity again with a new handle.
- The history keeps at most 500 entries and 256 MiB (estimated through reflection) by default,
  dropping the oldest first; the newest entry is always kept.
- The document is dirty while the history is not at the saved marker; undoing back to it makes
  the document clean again. A saved position that can't come back keeps it dirty until the next
  save.
- While playing, nothing is undoable and `Edit` commands are refused, except the `playEditable`
  ones, which change the game world and record nothing.
- `TransactionScope::release()` forgets a scope whose `Transactions` is gone without touching it:
  the game world's are destroyed at Stop, which first drops their open transaction with
  `abandonOpen()` (no replay: the world goes with it).
- `setForeignWriters(true)` (the game world's, set by `PlaySession`): game systems change the world
  outside the transactions, so an inverse that no longer applies when a drag is cancelled is
  dropped and logged as a warning instead of asserting.
- Selecting alone makes no entry: entries carry the selection, and undo and redo restore it.

## Change counters

`document().changes()` holds generation counters that view models poll once per frame:
`structure` (spawns, despawns, parents, order, component sets, labels), `values`, `selection` and
`document`. A gizmo drag bumps only `values`, so the Outliner doesn't rebuild.

Each view model keeps the `values` generation it last saw and asks
`touchedSince(seen)` which entities' values changed after it, so several panels read the same
changes. The log behind it keeps the last 4,096 bumps; a panel that fell further behind gets
`nullopt` and refreshes everything. `bumpAllValues()` says "every value may have changed": it
empties the log, so every older generation gets `nullopt`. A game world's tick bumps it.

## Play In Editor

```cpp
session.startPlay(ith::PlayMode::Simulate, /*paused*/ true); // or ith.play.simulate {"paused": true}
session.play()->step(3, 1.0 / 60.0);                         // or ith.play.step {"frames": 3}
session.play()->tick(input.frameTimeNs());                   // the editor, once per frame
session.stopPlay();                                          // or ith.play.stop
```

[ADR-0053](../decisions/0053-play-in-editor-and-simulate.md), as built in
[ADR-0054](../decisions/0054-play-in-editor-as-built.md), and the
[spec](../specs/play-in-editor.md). `ith::PlaySession` (`PlaySession.h`) is one run from Play or
Simulate to Stop; `EditorSession` owns it while it exists (`play()`, null otherwise).

- **Start** (`startPlay`): `canStartPlay()` refuses, in this order, with `editor.play.running`,
  `editor.document.busy` and `editor.command.interaction_open` (Play and Simulate use it as their
  `canExecute` too); then `gameplay`'s `buildGameSchedule` with
  `EditorSessionOptions::gameSystems` (empty in P2; its `ecs.schedule.*` error is logged), a new
  `World` filled by `copyWorld` with `excludeEditorOnly` (`editor.play.copy_failed` when refused),
  a default `ith::Time`, the play selection set to the editor selection, and the document's play
  flag. Nothing is read from or written to disk, so an untitled level plays as it is. Each failure
  changes nothing. Play starts possessed, Simulate ejected; `paused` starts it paused.
- **Ticking**: `tick(nowNs)` runs `tickGameWorld` with the time since its previous call; the first
  call after a start or a resume only records the time, so time spent paused never reaches the
  game. Paused, it does nothing. `step(frames, seconds)` runs ticks of exactly `seconds`; headless
  sessions tick only that way. After every tick the game world's `EditorChanges` bump `structure`
  when `World::structureGeneration()` moved, and `bumpAllValues()`.
- **Stop** (`stopPlay`) can't fail: it drops an open game-world interaction without a replay
  (`abandonOpen`), releases the mouse and turns capture on click off, drops the play viewport's
  waiting click, restores its camera bit for bit, destroys the session (world, schedule, `Time`,
  play selection, spectator pose) and clears the play flag. The editor world, history, dirty state,
  selection and every camera are as before Play. The two lifecycle points are marked in code
  ("`WorldStarted` goes here", "`WorldEnding` goes here") until the engine has events.
- **The active world** (`active()`, an `ith::ActiveWorld`): the game world's world, `Transactions`,
  play selection, `EditorChanges` and entity mapping while a session exists, the document's
  otherwise, with an `identity` that differs for every world (0 for the editor world). The selection
  commands, the four value commands, the world queries, the Outliner and Details models and the
  keymap's Escape act on it; the file commands and the history use
  `document()`. The view models key their caches on `identity` too, so Play and Stop always rebuild
  them. Labels in the game world, which has no `EditorLabel`, are the editor twins'. Entities
  spawned during play have no stable id: the Outliner lists them as "Spawned <slot>", greyed and
  not selectable. Game-world entity handles are never kept across Stop, since world ids are
  recycled; the Details model reports nothing from its handles between Play or Stop and its next
  `update()`. After a tick, Details compares its shown values with its working copy and refreshes
  only when one changed.
- **Nesting**: Play, Simulate and Stop create or destroy the game world and its transactions, so
  they refuse to run from inside another command with `editor.command.nested`; `startPlay` and
  `stopPlay` assert that they aren't called from a nested command.
- **Refused while playing** with `editor.command.playing`: Undo, Redo, every `Edit` command but the
  four value commands (`ith.entity.set_enabled` included: it adds or removes `Disabled`), New Level,
  Open Level, opening a level from the Content Browser, Save and Save As. The Content Browser's file
  operations stay allowed.

| Id | Arguments | Result | Refused with |
|---|---|---|---|
| `ith.play.play`, `ith.play.simulate` | `paused` | `state`, `possessed`, `paused`, `viewport` | `editor.play.running`, `editor.document.busy`, `editor.command.interaction_open`, `editor.command.nested` |
| `ith.play.stop` | | `state: "stopped"` | `editor.play.not_running`, `editor.command.nested` |
| `ith.play.pause` | `paused` (without it: toggles) | `paused` | `editor.play.not_running` |
| `ith.play.step` | `frames` (1 to 1000, default 1), `deltaSeconds` ((0, 0.1], default 1/60) | `frame`, `elapsed` | `editor.play.not_running`, `editor.play.not_paused`, `editor.command.invalid_args` |
| `ith.play.possess_or_eject` | `possess` (without it: toggles) | `possessed` | `editor.play.not_running` |
| `ith.play.free_mouse` | | `captured: false` | `editor.play.not_running` |
| `ith.play.keep_simulation_changes` | `ids` (stable ids; without it: the play selection) | `kept`, `skipped`, `ignored`, `warnings` | `editor.play.not_running`, `editor.document.busy`, `editor.command.interaction_open`, `editor.command.invalid_args` |
| `ith.query.play` | | `state`, `possessed`, `paused`, `captured`, `viewport`, `frame`, `elapsed`, `entities`, `spawned` | never |

### Keep Simulation Changes

```cpp
session.execute("ith.play.keep_simulation_changes", args); // {"ids": [...]}, or {} for the play selection
```

`KeepSimulationChanges.cpp`, ADR-0053 decisions 24 to 27 and the spec's 3.12. While a session runs,
paused or not, possessed or not, it copies values from game-world entities back to their editor
twins. K runs it in the Editor context, so only while the mouse is free; while captured, K is the
game's.

- **Matching**: each id is looked up in both worlds by stable id. One the game world doesn't have
  (a system despawned it) is `skipped` with `editor.play.not_found`; one the editor world doesn't
  have (spawned during play with a new stable id) is `skipped` with "not in the level". Repeated
  ids count once; an empty play selection keeps nothing.
- **Compared**: each component type the entity has in both worlds that is neither Transient nor
  EditorOnly, except `StableId` and `ChildOf`, through `TypeInfo::equals`, which compares
  reflected fields only. A type that may hold entities (`TypeInfo::containsEntities`) is copied
  first and its references mapped to the editor world with `remapEntities`, so every `Entity`
  field must be reflected (the precondition of `ith/reflection/Entities.h`); other types are
  compared in place and copied only when they differ.
- **References**: a game entity with a stable id maps to the editor entity with that id. One
  without maps to the editor entity in the same slot with the same generation, when that one is
  alive and has no stable id either: `copyWorld` keeps slots and generations and the editor world
  doesn't change during play, so only an entity copied from the editor world matches. Anything
  else becomes null, and adds a warning (`editor.play.reference_dropped`, its message starting with
  the entity's id) only when the component is kept: not for a value that then equals the editor's,
  and not for a `ChildOf`.
- **Kept**: every differing component, as a `set` of the whole value, or an Add that replaces it
  for an immutable type (ADR-0030). Within an entity the Adds come before the sets, so a hook an
  Add runs can't overwrite a kept value. Those hooks (`onReplace`, `onInsert`) run in the editor
  world, which has none of the game's resources (no `Time`), and the commands they record are
  applied to the editor world too. `kept` lists `{id, components}` with the components' type
  names.
- **Reported, not applied** (`ignored`, `{id, component, reason}`): a component only the game world
  has ("added during play"), one only the editor world has ("removed during play"), a different or
  added or removed `ChildOf` ("parent changed") and an added or removed `Disabled` ("enabled state
  changed"). When the parent changed, a differing `LocalTransform` is not kept and is reported
  with "parent changed" too: it is relative to the game parent.
- **One editor transaction** named "Keep Simulation Changes", recorded at once although a session
  runs (ADR-0037 rule 10's one exception). It makes the level dirty, carries the editor selection
  before and after (neither selection changes), and bumps the editor world's counters, so the
  viewports that draw the editor world show the kept values at once. Undo stays refused until Stop;
  then one Undo reverts the whole call. A call with nothing to keep records nothing, so a second
  call with no new differences adds no entry. If the transaction fails (a bug), nothing is kept and
  its error is returned. The game world doesn't change.
- **Cost**: linear in the entities given times their components. The play session benchmark
  measures it on all 10,000 entities (report-only; the spec sets no target).
- **Refused** without a session (`editor.play.not_running`), during an interaction in either
  world and when run from inside another command that holds an editor-world transaction open
  (`editor.command.interaction_open`), and while a level opens (`editor.document.busy`). It is an
  Action that records its own history entry.

### Views and input while playing

```cpp
session.setPlayInput(&input, window.id());   // once, before any session: where capture happens
ith::SpectatorConsumer spectator(session);
ith::PlayInputConsumer playKeys(session, keymap);
input.addConsumer({.window = id, .layer = ith::ConsumerLayer::Game, .consumer = &spectator});
// ... the keymap's, the viewports' and the UI's consumers, then, last, so it is on top:
input.addConsumer({.window = id, .layer = ith::ConsumerLayer::Editor, .consumer = &playKeys});
// each frame, after processEvents:
if (spectator.update(deltaSeconds)) { idle.requestFrame(); }
playKeys.reportUi(textFieldActive, popupOpen); // at the end of the UI's frame
```

`PlayInput.h`, ADR-0053 decisions 5 and 16 to 22.

- **The selected viewport** (`Viewports::selected`): the viewport the last mouse press on a viewport
  image went to, `ith.viewport.1` at first. A session plays there (`PlaySession::viewport`), except
  when the Viewport panel is registered and that instance is not open in the current layout: then
  in `ith.viewport.1`, which the UI opens. `ith.query.play` and the Play and Simulate results name
  it. It is session state, not saved.
- **The play camera** is the play viewport's own camera. The session keeps its pose from the start
  (`PlaySession::savedCamera`) and Stop puts it back; `saveViewports` during a session writes that
  pose, so `Viewports.json` never holds a session pose. Simulate and an ejected session fly it with
  every editor control.
- **The spectator** (`ith::SpectatorConsumer`, `Game` layer): while possessed and captured, mouse
  motion turns the play camera as RMB look does and the physical W/A/S/D/Q/E keys fly it at its
  speed step (`update` moves it, the first frame of a movement for at most `kMaxFlyStepSeconds`).
  Motion that is not finite is ignored. With the mouse free or the session ejected it moves nothing
  and forgets the keys it held. It gets input exactly when a game would, which the keymap consumer
  decides.
- **Possess and Eject** (`EditorSession::setPossessed`, F8) keep one spectator pose: Eject leaves the
  camera where the spectator was and keeps that pose; Possess moves the camera back to it, or, with
  no Eject yet in the session (it started with Simulate), leaves it where it is. Possessing turns
  capture on click on for the bound window; ejecting turns it off and releases the mouse.
- **Capture.** With an `Input` bound (`setPlayInput`), Play turns capture on click on. While
  possessed, the viewport consumer leaves presses, motion and the wheel over the play viewport's
  image alone, and the keymap consumer passes that press on while capture on click is on, so capture
  on click takes it: the mouse is captured, nothing is picked and no game consumer sees the press.
  Shift + F1 (`ith.play.free_mouse`, `EditorSession::freeMouse`), Eject, Stop and focus loss end
  capture, and only the bound window's: another window's capture is left alone. Headless, with
  nothing bound, the mouse is never captured.
- **The binding's lifetime:** bind before any session starts; stop the session and unbind
  (`setPlayInput(nullptr, kNoWindow)`) before the `Input` is destroyed. `setPlayInput` asserts that
  no session runs, and the `EditorSession` destructor stops a session still running, through the
  bound `Input`.
- **The Play In Editor consumer** (`ith::PlayInputConsumer`, `Editor` layer, on top): while a
  session runs, a press bound in the Play In Editor context runs its command and is consumed.
  Escape (`ith.play.stop`) passes on, while the mouse is free, when an interaction holds a
  transaction open in either world (the keymap consumer cancels it) or the UI's last `reportUi`
  said a text field is active or a popup is open; while captured it always stops. Shift + F1 and F8
  always run.
- **The keymap consumer while playing:** with the mouse captured it runs nothing and consumes
  nothing, so W, K, Delete, Ctrl + Z and Ctrl + S reach the game. With the mouse free it runs its
  chords and consumes every key press, mouse press, motion and wheel event, bound or not (the
  gate), except a possessed press on the play viewport's image; gamepad presses and axes pass on
  only while possessed.
- **Picking and Focus:** `applyPick(session, viewport, texel, mode)` reads the texel in the world
  that viewport draws (`EditorSession::drawnWorld`: the game world in the play viewport, the editor
  world elsewhere) and applies the hit's stable id to the active selection; spawned entities and
  ids the active world doesn't have change nothing. Focus frames the active selection in the world
  its viewport draws. The gizmo stays hidden while playing.

The UI and the application side (the toolbar, the indicators, the play viewport drawing the game
world, the Escape report, Keep Simulation Changes' menu entries and notice, and the editor's tick,
consumer order and Quit) are in the [editor UI guide](editor-ui.md#play-in-editor).

Not here yet: the lifecycle events `WorldStarted` and `WorldEnding` (requirement 36), which wait
for ECS events (ADR-0053 decision 11), and a player with a view target in place of the spectator,
which comes with the gameplay framework.

## Editor camera

`EditorCamera` is the camera state of one viewport ([ADR-0042](../decisions/0042-editor-viewport.md)
rules 2 and 5, amended by [ADR-0046](../decisions/0046-editor-viewport-horizontal-field-of-view.md)).
It is plain view state, not an entity, and changing it does not dirty the document or make an undo
entry. Its default is six metres back-right and above the origin, looking at the origin with yaw 45
degrees and pitch −30 degrees, a 90-degree horizontal field of view (`fovX`) and the origin as its
orbit pivot. All angles in the API are radians.

The camera stores only the horizontal angle. The vertical one follows from the image's aspect
(width over height) each time it is needed and is never stored:
`verticalFov(fovX, aspect) = 2 * atan(tan(fovX / 2) / aspect)`. At 90 degrees across, a 1280x460
image is about 39.5 degrees tall, a square one 90 degrees and a 640x960 one about 112.6 degrees.

```cpp
#include "ith/editor_core/EditorCamera.h"

ith::EditorCamera camera;
ith::CameraInput input;
input.rmb = true;
input.forward = true;
ith::updateCamera(camera, input, deltaSeconds);

const ith::Mat4 view = ith::viewMatrix(camera);
const ith::Mat4 projection = ith::projectionMatrix(camera, width / height, 0.1f);
ith::focus(camera, worldBounds, width / height); // an ith::Aabb in world space
```

`CameraInput` is one frame of held input, with mouse motion in pixels and wheel input in notches.
The viewport routes input to it and accumulates fractional wheel input for speed stepping; the camera
controller has no UI or platform dependency.

| Input | Action |
|---|---|
| RMB + mouse | Look; 0.005 radians per pixel |
| RMB + W/A/S/D | Fly along the camera's forward and right axes |
| RMB + Q/E | Fly down/up along world Y |
| RMB + wheel | Change speed by one step per whole notch, clamped to 1–8 |
| Alt + LMB | Orbit the pivot, preserving its distance; the scene follows the drag (right decreases yaw, down decreases pitch) |
| Alt + RMB | Dolly toward or away from the pivot; 100 vertical pixels are one step |
| Wheel without RMB | Dolly by steps |
| MMB | Pan position and pivot together |

The eight speed steps are **0.5, 1, 2, 4, 8, 16, 32 and 64 m/s**, each twice the previous one; the
default step is 4. `updateCamera` clamps `speedStep` to 1–8, wraps yaw into [−π, π), and normalizes
diagonal fly input. Pitch stays strictly between −π/2 and π/2. RMB look and fly finish by setting the
pivot to `position + forward * max(previous pivot distance, 1 m)`, so a later orbit or wheel dolly
uses the point in view. Each dolly step multiplies the pivot distance by 0.9, with upward wheel or
drag motion moving closer. Panning moves opposite the horizontal drag and along the vertical drag,
scaled by 0.001 times the pivot distance per pixel (using one metre when the distance is smaller); it
does not track the cursor exactly.

`viewMatrix` follows the right-handed, +Y-up, −Z-forward convention. `projectionMatrix` delegates to
`perspectiveReversedInfinite` with `verticalFov(fovX, aspect)`, so the image is `fovX` wide at any
aspect; near depth is 1, distant depth approaches 0 and there is no far plane. Use the viewport's
0.1 m near plane.

`focus` keeps yaw and pitch, moves the pivot to the world bounds' centre and backs away until the
bounds fit at the supplied width/height aspect, in both directions. For `radius = length(bounds.halfExtents())` and
`limitingHalfFov = min(fovX, verticalFov(fovX, aspect)) / 2`, the pivot distance is
`max(1 m, 1.1 * radius / sin(limitingHalfFov))`. This enclosing-sphere fit has a 10% margin and
conservatively includes every corner; point bounds are viewed from one metre. Empty bounds are a
programmer error and leave the camera unchanged.

## Viewports

`session.viewports()` is the `ith::Viewports` store (`Viewports.h`,
[ADR-0042](../decisions/0042-editor-viewport.md) rules 3, 4, 20 and 26). It holds one
`ViewportState` per viewport panel instance, `ith.viewport.1` to `ith.viewport.4`, whether the
panel is open or not: the `camera`, the `gameView` and `grid` flags and the image rectangle the
panel reports (`imagePosition`, `imageSize` in window pixels; `aspect()` is 1 until the panel has
drawn) and whether the image is hovered with nothing on top of it (`imageHovered`), the last `click` on
the image that the panel hasn't taken yet (see [Click picking](#click-picking)), and the gizmo
handle a drag in it holds (`gizmoDrag`, with a rotate drag's grab and angle in `gizmoRing` and
`gizmoAngle`, a scale drag's grab and factor in `gizmoScale` and `gizmoFactor`, and either one's
latest pointer in `gizmoPointer`, see [Gizmos](#gizmos)). Next to them is one editor-wide state: the transform tool
(translate at first), the gizmo space (world), a snapping toggle and step per tool (`snap(tool)`
and `setSnap(tool, enabled, step)`,
[ADR-0055](../decisions/0055-editor-viewport-rotate-and-scale-gizmos.md) rule 17: translate on at
0.1 m, rotate on at 10°, kept in radians, and scale on at 0.25) and the selected viewport, where
Play In Editor starts (`selected()`, the last one a press on its image went to). Panels draw the
store, the commands below change it and tests drive it directly. None of it dirties the level or
makes an undo entry.

```cpp
ith::ViewportState* viewport = session.viewports().find("ith.viewport.1");
ith::updateCamera(viewport->camera, input, deltaSeconds);
const ith::Mat4 projection =
    ith::projectionMatrix(viewport->camera, viewport->aspect(), ith::kViewportNearPlane);
```

Cameras are remembered per user, per project, per level in `<project>/Saved/Editor/Viewports.json`,
an `ith.editor_viewports` document (version 1) whose `levels` object holds, by level asset id, each
viewport instance's reflected `EditorCamera`. The session keeps the closing level's cameras when New
Level runs and when Open Level has loaded its level, then gives the new level its saved cameras or
the default ones; the editor calls `session.saveViewports()` at exit. An untitled level keeps none,
and a level whose cameras are all the default gets no entry until they change. The file is read the
first time it is needed and written atomically, only when what it would hold changed. A missing
file, as in a fresh project, simply means default cameras. An unreadable file (another format, a
newer version, a camera with a speed step outside 1–8 or a pitch outside (−π/2, π/2)) means default
cameras and one warning in the `EditorViewports` log category; the next save replaces it. A
camera's missing field keeps its default and a field it doesn't have is ignored silently, so a
camera written with the vertical `fovY` of before ADR-0046 keeps its position, yaw and pitch and
gets the default `fovX`. The tool, the gizmo space, each tool's snapping, the game-view and grid
flags and the selected viewport are session state and are not saved. Follow-up: pruning the
entries of levels that no longer exist.

The Viewport commands are those of [ADR-0042](../decisions/0042-editor-viewport.md) rule 29 and
`ith.viewport.toggle_grid` of [ADR-0058](../decisions/0058-editor-viewport-show-menu-axis-triad-and-place-menu-as-built.md);
the keys in the table are bound in `Keymap.json`, and `set_snap` and `toggle_grid` have none. Those that
take a `"viewport"` argument use `ith::kDefaultViewport` (`ith.viewport.1`) when it is left out.

| Id | Key | Kind | What it does |
|---|---|---|---|
| `ith.viewport.translate_tool`, `rotate_tool`, `scale_tool` | W, E, R | Action | Selects the tool; returns `{"tool": "translate"}` and so on |
| `ith.viewport.cycle_tool` | Space | Action | Translate → rotate → scale → translate |
| `ith.viewport.focus_selection` | F | Action | Frames the selection in `"viewport"`; disabled with an empty selection; not undoable |
| `ith.viewport.snap_to_floor` | End | Edit | Drops the selection (or `"ids"`) onto what is below it; one undo entry. A gesture with nothing selected is disabled (`canInvoke`) |
| `ith.viewport.toggle_gizmo_space` | Ctrl + Grave | Action | World ↔ local; Ctrl + Grave works in every tool, Scale included; returns `{"space": ...}` |
| `ith.viewport.set_snap` | | Action | Sets one tool's snapping (below); returns `{"tool", "enabled", "step"}` |
| `ith.viewport.game_view` | G | Action | Toggles the game-view flag of `"viewport"` |
| `ith.viewport.toggle_grid` | | Action | Toggles the grid of `"viewport"` (on at first); returns `{"viewport", "grid"}` ([ADR-0058](../decisions/0058-editor-viewport-show-menu-axis-triad-and-place-menu-as-built.md)) |
| `ith.viewport.immersive` | F11 | Action | Registered; disabled with the reason "not in P2" |

`ith.viewport.set_snap` takes `"tool"` (`"translate"`, the default, so scripts written before
ADR-0055 keep their meaning, `"rotate"` or `"scale"`), `"enabled"` and `"step"`, each optional; what
is left out stays, and only that tool's snapping changes. The step is in metres (positive) for
translate, in degrees from 0.001 (`kMinRotateSnapDegrees`) to 360 for rotate, and a positive factor
for scale. The result gives the step in the same units, rotate's to three decimals, which is why
smaller rotate steps are refused: they wouldn't read back. The World ↔ local toggle and its key work
in every tool, though the Scale tool's axes are always the selection's own.

World bounds are a `ShapeRenderer`'s `shapeBounds` moved by `World::worldMatrixOf`, the matrix
`WorldTransform` holds once transforms are propagated, computed at once. **Focus** frames the union
of the selected entities' bounds (an entity without a shape adds its position) with `ith::focus` at
the viewport's aspect. **Snap to Floor** moves each selected root that has a shape (a selected
entity with no selected ancestor) straight down or up, by its own shape only: its children's shapes
don't count (ADR-0042 rule 28 as written). Its bottom comes to rest on the highest support at or
below it, within 1 mm, or, when it hangs below every support, on the highest one. Supports are the
ground (y = 0) and the tops of the bounds of enabled shapes outside the moved subtrees whose X and Z
ranges overlap the entity's; a disabled entity is never a support. Children follow their roots;
entities without a shape are skipped, and so is a root whose parent has a zero scale, where no local
translation can move it. A drop under 0.01 mm counts as resting, so what already rests makes no
entry.

When a level is opened, every entity with a `LocalTransform` gets an identity `WorldTransform`, as
`ith.entity.create` gives one: the component is Transient, so levels don't save it, and transform
propagation fills only entities that have it. This is not a change of the level: no undo entry, and
the level stays clean.

Placing a shape needs no command of its own: `ith.entity.create` with an `ith::ShapeRenderer` in
`components` does it. The editor registers the `shapes` module's reflection for that.

**Add Shape** (`AddShape.h`): `kShapeChoices` lists the four shapes with their names, in
enumerator order, and `addShapeArgs(shape, camera)` gives the arguments of `ith.entity.create` that
add one: labelled with its name, a `ShapeRenderer` of the default colour, 2 m in front of the camera
along its view direction, its bottom on y = 0. `addShapeArgs(shape, session.viewports())` does it
with the camera of `ith.viewport.1`, which the Outliner's context menu and the main toolbar's Place
menu use ([editor UI](editor-ui.md#viewport)).

### Axis triad

`axisTriad(camera)` (`AxisTriad.h`) gives the world's +X, +Y and +Z as the camera sees them, as
three `AxisTriadArm`s: the axis, its `direction` on the screen (right and down positive; length 1
across the view, 0 along it) and `toViewer` (1 straight at the viewer, -1 straight away). They are
in drawing order, the farthest first, equal ones as X, Y, Z. It uses the camera's rotation only, no
position or perspective, and is pure math; the Viewport panel draws it
([editor UI](editor-ui.md#viewport)).

### Viewport input

`ith::ViewportConsumer` (`ViewportInput.h`, [ADR-0042](../decisions/0042-editor-viewport.md) rules
6 to 12) is the viewport consumer of an editor window's input stack. The application adds it after
the keymap consumer and before creating the UI, so the stack is, top first: the UI's consumer, the
viewports', the keymap's (ADR-0042 rule 8 amends ADR-0029 rule 7), with the Play In Editor consumer
on top of them ([Views and input while playing](#views-and-input-while-playing)). Each frame, after
`processEvents`, it calls `update` with the frame's time:

```cpp
ith::KeymapConsumer shortcuts(session, keymap);
ith::ViewportConsumer viewportInput(session);
input.addConsumer({.window = id, .layer = ith::ConsumerLayer::Editor, .consumer = &shortcuts});
input.addConsumer({.window = id, .layer = ith::ConsumerLayer::Editor, .consumer = &viewportInput});
// ... EditorUi::create({..., .viewports = &viewportInput}) ...
viewportInput.setPixelDensity(pixelDensity); // window pixels per window coordinate
viewportInput.setDisplayScale(window.displayScale()); // the click slop's points to pixels
if (/* the batch holds WindowFocusLost for the window */) {
    viewportInput.focusLost(); // before routing: the synthetic release neither picks nor commits
}
input.processEvents(events, platform.pumpTimeNs());
if (viewportInput.update(deltaSeconds)) {
    idle.requestFrame(); // a camera moved: keep drawing, also while a held W sends no events
}
```

It routes by the image rectangles the panels reported to the `Viewports` store in the last frame.
Mouse presses, motion and the wheel are consumed only over a hovered viewport image (`imageHovered`:
no floating panel or popup over it in that frame), or while the consumer
holds a drag that started on one; the drag stays held outside the image until its button's release.
One drag is held at a time, and presses of other buttons during it are swallowed. The button and
Alt at the press decide the gesture:

| Press on an image | Gesture |
|---|---|
| RMB | Fly: mouse look, W/A/S/D/Q/E move at the speed step, the wheel steps the speed |
| Alt + RMB | Dolly toward the pivot |
| Alt + LMB | Orbit around the pivot |
| MMB | Pan |
| LMB, with or without Alt, on a gizmo handle | A gizmo drag ([Gizmos](#gizmos)); checked first |
| LMB | A click candidate: a click picks ([Click picking](#click-picking)) |
| The wheel, without a drag | Dolly by steps |

**The letter-key rule.** While fly is active, the consumer takes every key press without Ctrl or
Alt: the physical keys W/A/S/D move along the camera's axes and Q/E down and up in world space, and
other keys are swallowed, so W doesn't switch the tool mid-flight. Chords with Ctrl or Alt go on to
the keymap, so Ctrl + Z still undoes. Without fly it takes no key: **W is the translate tool without
RMB and forward with it.** Releases reach only the consumers that saw the press, so a W pressed
during fly never releases into the keymap, and a W held from before fly doesn't fly.

Mouse motion and the wheel change the camera of the dragged or hovered viewport through
`updateCamera` as their events arrive. Drag motion reaches the camera in window coordinates: the
application calls `setPixelDensity` each frame with the window's pixels per window coordinate, and
the consumer divides event pixels by it, so orbit, pan and dolly feel the same at 100% and 200%
display scale. Fly's look motion is relative mode's raw mouse motion, which no density scales.

Held fly keys move the camera in `update`. The first update of a movement (keys held after an
update without them) moves for at most `kMaxFlyStepSeconds` (1/30 s), so the frame after an idle
wait doesn't jump; later updates use their whole frame time, so the fly speed is the same at any
frame rate, the lowest scalability tier's included. `update` also reports whether any camera
changed since the last call. The wheel's fractions during fly are kept until they make a whole
notch. The UI asks `flying()` for relative mouse mode, `dragStart()` for where to put the cursor
back when fly ends, and `holdsDrag()` and `viewportAt()` to leave the viewport's mouse events alone
([editor UI](editor-ui.md#input-routing)).

The Alt gestures can collide with the window manager: some Linux desktops (Xfce, Cinnamon, MATE,
Plasma 5) move or resize windows on Alt + drag by default, and the editor never sees those drags.
The user changes the window manager's modifier (often to Super); a configurable orbit modifier is
follow-up work.

### Click picking

A **click** is an LMB press without Alt on an image and its release, with the pointer never more
than `kClickSlop` (4) logical points from the press in between. In pixels that is `kClickSlop`
times the window's display scale, which the application sets each frame with
`setDisplayScale(window.displayScale())`: the platform's content scale, which includes the pixel
density on every platform. So the slop is 4 pixels at 100% and 8 at 200% on Windows, X11, Wayland
and macOS alike (ADR-0047 item 1). It is separate from `setPixelDensity`, which only scales pan,
orbit and dolly. A longer drag stays a drag even if the pointer comes back, and does nothing. RMB,
MMB, the Alt gestures and an LMB press during another drag never click.
On the release the consumer sets the viewport's `ViewportState::click` (`ViewportClick`, in
`Viewports.h`): the press's position in window pixels from the image's corner, and the press's
modifiers as a `PickMode`. Ctrl toggles, else Shift adds, else the click replaces; Ctrl+Shift
toggles. A newer click replaces one the panel hasn't taken yet. The editor UI's Viewport panel
takes the click, reads the entity under it back from its id target, and applies it exactly
`kFramesInFlight` frames later, in the render phase: the viewport's tint changes in that frame, the
Outliner and Details a frame later ([editor UI](editor-ui.md#viewport)).

**Focus loss never picks or moves anything.** On focus loss `Input` synthesises the release of
every held button before it delivers `WindowFocusLost`. For a held LMB press that release would be
a click, and for a gizmo drag a commit. So when a batch of events holds `WindowFocusLost` for the
window, the application calls `focusLost()` before `Input` routes the batch. It cancels a held
gizmo drag (removing the copies of an Alt drag), and drops every viewport's waiting click and the
held press's candidate (ADR-0047 item 2). The batch counts as a whole: a real release just before
the focus loss in the same batch is cancelled too.

The gizmo hit-tests its handles at the press first ([Gizmos](#gizmos)).
Only a press that misses them, or lands on the pivot itself, stays a click candidate, except in the
Scale tool, where the pivot is the centre handle.

`ViewportPick.h` holds the GPU-free half (ADR-0042 rules 21 and 22):

- `pickTexel(entity)` is what the shapes pass writes into the `R32G32Uint` id target: the slot
  index + 1 and the generation. The empty texel (index 0) means no entity, and the target is
  cleared to it. The world id isn't stored: the target shows one world, the one its viewport draws.
- `pickedEntity(texel, worldId)` turns a texel back into a handle.
- `applyPick(session, viewport, texel, mode)` reads the texel in the world viewport `viewport`
  draws (`EditorSession::drawnWorld`) and changes the active selection through `ith.selection.set`:

| Texel | `Replace` (click) | `Toggle` (Ctrl) | `Add` (Shift) |
|---|---|---|---|
| Empty space | Clears the selection | Nothing | Nothing |
| A live entity with a stable id | Selects it alone | Toggles it | Adds it as primary |
| A stale entity (despawned since the frame was drawn: `isAlive` fails) | Nothing | Nothing | Nothing |
| An entity without a `StableId` (ADR-0037 rule 5; spawned during play) | Nothing | Nothing | Nothing |
| While playing, an entity whose stable id the game world doesn't have | Nothing | Nothing | Nothing |

### Gizmos

The translate gizmo ([ADR-0042](../decisions/0042-editor-viewport.md) rules 23 to 26), the
rotate gizmo and the scale gizmo
([ADR-0055](../decisions/0055-editor-viewport-rotate-and-scale-gizmos.md) rules 1 to 16) have two
headless halves: the pure math in `Gizmo.h`, and the session side in `ViewportGizmo.h`, which the
viewport consumer runs. The editor UI only draws them ([editor UI](editor-ui.md#viewport)).

**The math** (`Gizmo.h`; pure, thread-safe). Pixels are image pixels: window pixels from the
image's top-left corner.

- `pickRay(camera, imageSize, pixel)` is the ray from the camera through a pixel, and
  `projectToImage(camera, imageSize, point)` its inverse. Both use the viewport's projection: the
  horizontal `fovX` across the image and the derived vertical angle up it
  ([ADR-0046](../decisions/0046-editor-viewport-horizontal-field-of-view.md)).
- `closestOnAxis(ray, origin, axis)` and `closestOnPlane(ray, origin, normal)` give the point an
  axis line or a plane offers a ray. A ray within about half a degree of parallel, or one whose
  point lies behind the camera, gives none.
- `gizmoFrame(worldMatrix, space)` is the gizmo's origin and axes: the world's (`GizmoSpace::World`)
  or the matrix's rotation with scale and shear removed (`Local`; a collapsed matrix falls back to
  the world's axes).
- `layoutGizmo(camera, imageSize, frame, arrowPixels)` places the handles on screen: three arrows
  `arrowPixels` long when seen side-on (`kGizmoArrowLength`, 100 points, times the display
  scale), and three plane squares (XY, YZ, XZ) spanning 0.2 to 0.45 of the arrow along their two
  axes. Each handle has an opacity: an axis whose angle to the view direction has a sine below
  `kGizmoHiddenFacing` (0.1), or a plane whose normal's cosine to it is below that, is hidden and
  can't be grabbed; it fades in up to `kGizmoOpaqueFacing` (0.2). No layout when the origin is
  behind the near plane.
- `hitGizmo(layout, pixel, tolerance)` is the handle a press grabs: nothing within the tolerance of
  the centre (translate has no centre handle in P2, so a click on the pivot still picks), else the
  nearest visible arrow within the tolerance (`kGizmoGrabTolerance`, 6 points, times the display
  scale), else the first visible plane square that contains the pixel.
- `grabGizmo(handle, frame, ray)` starts a drag at the point the press's ray grabs;
  `dragGizmo(grab, ray)` is the world-space translation since then, along the axis or within the
  plane. A ray that grabs no point gives none, so the drag keeps its last translation, and the
  translation is clamped to `kGizmoMaxReach` (50) times the gizmo's distance from the camera.
  Nothing explodes near the horizon.
- `snapGizmo(delta, frame, step)` rounds each component along the frame's axes to the step, so
  snapping happens in gizmo space.

The rotate gizmo's math, in the same header:

- `layoutGizmoRings(camera, imageSize, frame, radiusPixels)` places three rings, X, Y and Z, each in
  the plane normal to its axis and `radiusPixels` in radius at the pivot's depth
  (`kGizmoArrowLength`, 100 points, times the display scale), sampled at `kGizmoRingPoints` (64).
  Ring `axis` starts at its first axis of `gizmoRingAxes(axis)` (X: Y and Z, Y: Z and X, Z: X and
  Y) and runs toward its second. Each segment is a `GizmoRingPart`: `Back` when its middle lies
  beyond the plane through the pivot facing the camera (drawn at `kGizmoFaintOpacity`, 25 %, never
  grabbed; a ring facing the camera is all front), `Front` where the sine of its tangent's angle to
  the view direction is at most `kGizmoHiddenFacing` (0.1: the ends of a ring seen edge-on, drawn
  opaque, not grabbed), `Grabbable` otherwise, and `Hidden` when an end is behind the near plane.
  Rings never fade, so the yaw ring works at eye level. Each segment also has a `nearness`, how far
  its middle lies toward the camera. No layout when the pivot is behind the near plane or the
  ring's radius in the world isn't finite and positive.
- `hitGizmoRings(layout, pixel, tolerance)` is the ring of the nearest `Grabbable` segment within
  the tolerance. The pivot (within the tolerance of the centre, where edge-on rings cross it), the
  rings' inside and the back halves grab nothing: a press there picks or orbits.
- `grabGizmoRing(camera, imageSize, frame, layout, ring, pixel)` takes the ring's point nearest to
  the press on its grabbable segments. Segments within a pixel of the nearest count as as near, and
  of those the one nearer the camera wins: seen edge-on, a ring's near arc and the part of its front
  half beyond the outline overlap on the line's ends and move in opposite directions on screen, and
  the near arc is the one the user sees. The grab then projects the tangent
  `axis × (point − pivot)` there to a unit screen direction. `dragGizmoRing(grab, pixel)` is the
  pointer's travel from the press along it divided by the radius in pixels, in radians: linear,
  signed (positive is right-handed about the axis), unbounded past ±180° and a full turn, and exact
  at the press for a ring facing the camera. An edge-on ring follows a sideways drag.
- `snapGizmoAngle(angle, step)` rounds the angle to a multiple of the step, negative angles alike.
- `isWholeGizmoTurn(angle)` says whether an angle is a whole number of turns, zero included, within
  1e-4 radians: snapped steps that add up to a turn don't land on 2π exactly in float.
- `sweepGizmoRing(camera, imageSize, grab, angle)` is the swept arc on screen for drawing: points
  from the grabbed point along the ring by the angle, past a full turn by the angle modulo a full
  turn, at most 2π/64 apart, with the centre to fan the fill from. A whole number of turns
  (`isWholeGizmoTurn`) has no points.

The scale gizmo's math, in the same header. Its frame is always the primary's own axes, whatever
the world/local toggle says (ADR-0055 rule 13). `viewportGizmo` takes them from the primary's local
rotation (and the signs of its scale) under its parent's world matrix, so a zero or tiny scale of
the primary keeps them, where `gizmoFrame` of its world matrix would fall back to the world's axes;
a parent that collapses a direction still gives the world's:

- `layoutGizmoScale(camera, imageSize, frame, arrowPixels)` is `layoutGizmo`'s axes and planes,
  faded the same way, plus the pixel sizes of the squares: each axis ends in a "cube" of
  `kGizmoCubeHalfSize` (5 points) half side, and the pivot carries a centre square of
  `kGizmoCenterHalfSize` (8 points), which never fades. `arrowPixels` is kept for the drag.
- `hitGizmoScale(layout, pixel, tolerance)` takes the centre square first (`GizmoHandle::Center`:
  in the Scale tool the pivot scales instead of picking), then the nearest visible axis whose line
  is within the tolerance or whose cube contains the pixel, then the first visible plane square
  that contains it.
- `grabGizmoScale(layout, frame, handle, pixel)` keeps the press and a unit screen direction: the
  axis on screen, the direction from the pivot to the plane square's centre, or up and right,
  (1, −1)/√2, for the centre. An axis seen exactly end-on gives no grab.
  `dragGizmoScale(grab, pixel)` is `1 + travel / arrowPixels`, the travel being the pointer's
  motion along that direction: one arrow length doubles, linear both ways, clamped to at least
  `kGizmoMinScaleFactor` (0.01), so a scale never reaches zero or changes its sign.
- `snapGizmoScale(factor, step)` rounds the factor to `1 + k · step` (relative to the press) and,
  should that fall below the minimum, takes the smallest such value above it: one step for every
  step that divides 1 (all the toolbar presets), 1 for a step over 1, so a snapped drag never
  shrinks to zero.
- `gizmoScaleFactors(handle, factor)` is the per-axis factor: an axis changes its component, a
  plane its two, the centre all three.

**The session side** (`ViewportGizmo.h`). `viewportGizmo(session, state, displayScale)` is the
gizmo a viewport shows, or none: it needs a live primary selected entity, no game view, an image
with area, and a level that is neither playing nor being opened. It is also hidden while another
interaction's transaction is open (a Details field being typed into), since a drag would be
refused; a gizmo drag's own transaction keeps it shown. It sits at the primary's world position
(`World::worldMatrixOf`, so it follows a drag at once) with the axes of `Viewports::gizmoSpace()`,
or in the Scale tool always the primary's own. Its `tool` says which handles it has: `layout`
(arrows and planes) for Translate, `rings` for Rotate, `scale` (axes, cubes, planes and centre) for
Scale. While a scale drag is held, `scaling` holds the dragged `handle`, the `factor` last applied
and the `pointer` of the last preview, for the panel to draw the factor next to (ADR-0055 rule 16);
the consumer keeps them in `ViewportState::gizmoScale`, `gizmoFactor` and `gizmoPointer`. While a
rotate drag is held in the viewport, `rotation` holds what
the panel draws instead of the three rings (ADR-0055 rule 9): the dragged `ring`, the `sweep` arc,
the angle last applied in `degrees` (signed, unbounded, snapped when snapping is on), and the
`pointer` it was previewed at, in image pixels (outside the image once the pointer has left it),
which the panel draws the angle next to: the UI doesn't see the pointer during a held viewport drag.
The consumer keeps the drag's grab, angle and pointer in `ViewportState::gizmoRing`, `gizmoAngle`
and `gizmoPointer` for that.
While a rotate or scale drag is held, `viewportGizmo` is that tool's gizmo at the drag's frame from
the press, whatever the tool and the space are now, as the drag itself keeps them.

`GizmoDrag` is one drag, one transaction named "Translate", "Rotate" or "Scale" (ADR-0037 rule 6,
the Details pattern). It keeps the tool and the frame of its press, so changing the tool or the space
during it changes nothing:

```cpp
ith::Expected<ith::GizmoDrag> drag = ith::GizmoDrag::begin(session, handle, gizmo.frame, pressRay, alt);
drag->preview(ray); // whenever the pointer moved
drag->commit();     // one undo entry if it moved; cancel() or Esc puts everything back

ith::Expected<ith::GizmoDrag> turn = ith::GizmoDrag::beginRotate(session, ringGrab, alt);
turn->preview(pointerPixel); // a rotate drag previews the pointer's image pixel
turn->commit();

ith::Expected<ith::GizmoDrag> stretch = ith::GizmoDrag::beginScale(session, scaleGrab, alt);
stretch->preview(pointerPixel); // so does a scale drag
stretch->commit();
```

- `begin`, `beginRotate` and `beginScale` open the transaction. With Alt at the press they first
  run the duplicate command's function inside it, so the copies become the selection and are what
  moves; the registry's checks for `ith.edit.duplicate` run before. That function runs outside the
  registry's depth counter, so it must not run registry commands itself (recorded at
  `duplicate()`). All refuse during another interaction, while playing or opening, with an empty
  selection, and when the press grabs nothing (for `beginRotate` and `beginScale`, a grab that
  names no handle).
- The moved entities are the selected roots: a selected entity whose ancestor is also selected
  moves with it. An entity without a `LocalTransform` is skipped, and so is one whose parent's
  matrix collapses a direction. That test is scale-invariant: the determinant of the parent's 3x3
  with unit columns must be at least 1e-6, computed in double, so a tiny but uniform scale still
  moves and a zero scale doesn't. A rotate drag also skips a root whose parent gives no finite
  rotation to turn it by. Roots skipped for their parent are logged once per drag (Info, `Gizmo`).
  A scale drag skips no root for its parent: it writes only the local scale, so every selected
  root with a `LocalTransform` scales.
- A translate drag's `preview(ray)` sets each root's `LocalTransform.translation` to its translation at the press plus the
  world-space delta in its parent's space (the inverse of the parent's world 3x3), so it moves the
  same in the world under rotated and scaled parents. The delta is snapped when the store's
  translate snapping is on, at its current step; the rotate and scale settings don't affect it. A
  delta equal to the last applied one applies nothing. If any root's translation, at the press or
  moved, isn't finite, the whole frame is skipped and the last position stays, so the roots never
  move apart.
- A rotate drag's `preview(pixel)` takes `dragGizmoRing`'s angle, rounded to the rotate step when
  rotate snapping is on, and turns every root by `Q`, that angle about the ring's world axis, about
  the pivot (the primary's position at the press). A root's world position `p` at the press becomes
  `pivot + Q (p − pivot)`, mapped into its parent's space as a translate delta is, and its local
  rotation becomes `normalize(R · q)`, where `q` is its rotation at the press and `R` the rotation
  of `P⁻¹ · Q · P` (`decompose`), `P` being the parent's world 3x3 (identity for a root of the
  world): the turn seen in the parent's space. That is exact under parents with a uniform scale,
  mirrored and tiny ones included, where the mirror and the scale cancel; under a non-uniform scale
  the position is still exact, but the rotation is an approximation: `decompose` splits the matrix
  by Gram-Schmidt, x first, and drops the shear, which doesn't in general give the closest rotation. One patch per root sets both fields, always from the press values, so nothing drifts
  over a long drag. An angle equal to the last applied one applies nothing, and a frame with a
  value that isn't finite is skipped whole.
- **As built** (ADR-0056): ADR-0055 rule 7 writes the local rotation as
  `normalize(qp⁻¹ · Q · qp · q)` with `qp` the parent's decomposed world rotation. That is wrong
  under a mirrored parent, whose decomposition folds the mirror into a negative z scale, so the
  build conjugates by the parent's whole 3x3 instead, as above. Under parents without a mirror both
  give the same rotation.
- A scale drag's `preview(pixel)` takes `dragGizmoScale`'s factor, rounded by `snapGizmoScale` to
  the scale step when scale snapping is on, and sets each root's `LocalTransform.scale` to its
  scale at the press times `gizmoScaleFactors(handle, factor)`, component-wise along the root's own
  axes. Translations and rotations don't change: each root scales about its own origin, also in a
  multi-selection, and children follow. The stored transform therefore stays decomposable; under a
  rotated, non-uniformly scaled parent the world result is skewed by the parent, as a Details edit
  of the scale would be. A mirrored scale keeps its sign, since the factor is always positive. A
  factor equal to the last applied one applies nothing, and a frame with a scale that isn't finite
  is skipped whole.
- `commit` records the entry only when the last change applied isn't the identity: a non-zero
  delta, an angle that isn't a whole number of turns (`isWholeGizmoTurn`, as the swept arc), or a
  factor other than exactly 1. Otherwise (a
  press and release without a move, nothing that can move, a drag back to the start or once
  around, a small scale drag that snaps to 1) it cancels, so an Alt press leaves no copies and no
  entry. `angle()` and `factor()` keep the last applied value after the drag ends, Esc included.
- Esc reaches the keymap consumer, which cancels the open transaction
  (`Transactions::cancelOpen`): the world and the selection come back, the copies of an Alt drag
  are removed, and `preview` and `commit` then do nothing.

**In the consumer.** An LMB press on an image, with or without Alt, first hit-tests the handles of
`viewportGizmo()` at `setDisplayScale()`: `hitGizmo` in the Translate tool, `hitGizmoRings` in the
Rotate tool, `hitGizmoScale` in the Scale tool (where a press on the pivot scales). A hit starts the
`Gizmo` gesture and `GizmoDrag::begin`, `grabGizmoRing` and `GizmoDrag::beginRotate`, or
`grabGizmoScale` and `GizmoDrag::beginScale`; `ViewportState::gizmoDrag` names the handle while it
is held, so the panel highlights it, for a rotate drag `gizmoRing` and `gizmoAngle` hold its grab
and angle, for a scale drag `gizmoScale` and `gizmoFactor` its grab and factor, and for either
`gizmoPointer` the pointer of its last preview (the press at first). A drag previews with the
pointer's pick ray (Translate) or image pixel (Rotate, Scale). A drag that begins
drops every viewport's waiting click, which would otherwise select inside the drag's transaction
and be refused. The pointer's motion is stored, and `update()` previews its latest position once
per frame. The release previews its own position and commits. After Esc, the next `update()`
clears all of that, and the drag stays held, moving nothing, until the release; a
transaction opened or an undo made before that release is left alone. A drag that can't begin is
logged as a warning in the `Gizmo` category (except a press that grabs no point of the handle, an
expected fallback), and the press starts the gesture it would have started without the gizmo. A
drag never clicks. `focusLost()` cancels a held drag ([Click picking](#click-picking)).

**Cost.** The layout and hit test run at most once per viewport per frame, in fixed-size arrays
without heap allocation. `ith_gizmo_benchmark` (CTest `gizmo_benchmark`, label `benchmark`,
report-only) times each tool's layout plus hit test on a 1280 x 800 image.

**Not yet.** Each preview frame applies one patch per root, and `Transactions::merge` compares it
with every earlier inverse of the drag, so a drag of many roots costs quadratic work per frame.
Indexing the collected inverse by entity is follow-up work.

## View models

The panels' state lives here, as plain data and commands; `editor_ui` only draws it
([ADR-0029](../decisions/0029-editor-ui-toolkit.md) rule 1).

### Tree view model

`TreeViewModel` holds the rows of a virtualized tree: the Outliner today, the Content Browser's
folders later. The owner gives items in tree order (each item, then its subtree, with its depth)
and stable keys. `rows()` flattens what is shown:

- the children of collapsed items are left out;
- a filter shows only the items whose label contains it, plus their ancestors, expanded;
- the rows are rebuilt only when the items, the filter or the expansion changed, so the panel
  calls `rows()` every frame and draws the visible part with a list clipper.

Expansion and selection are kept by key across rebuilds. `range(from, to)` gives the keys of a
Shift-click range.

### Outliner

`OutlinerModel` shows the editor world in Outliner order: the roots in the World's order, each
followed by its children in their order (ADR-0031 rule 5). A row's label is the entity's
`EditorLabel`, or its stable id; each entry also keeps its `Entity` handle, so the panel reads the
entity's components while drawing (its row icon) without a rebuild. The rows are rebuilt on a
`structure` or `document` change, and
the tree's selected keys follow the `Selection` on a `selection` change. Selecting an entity also
expands its ancestors.

Every change is a command:

| Action | Command |
|---|---|
| Click, Ctrl + click, Shift + click | `ith.selection.set` (replace, toggle, or the range in row order; the clicked entity becomes primary) |
| F2, or rename from a menu | `ith.edit.rename`, through the command's prompt (below) |
| Delete, Delete with children | `ith.edit.delete`, `ith.edit.delete_with_children` |
| Enabled check box | `ith.entity.set_enabled`, for the whole selection when the row is selected |
| Drag and drop | `ith.entity.attach` or `ith.entity.detach` with `before`: one undo entry per drop |

Dragging a selected row drags the whole selection, without the entities below another dragged one
(they move with it), in Outliner order. Where a drop lands depends on where the mouse is over the
row under it:

- top quarter: before that row, as its sibling;
- bottom quarter: after it;
- middle: inside it, as its last child;
- empty space below the rows: at the end of the roots.

A drop onto a dragged entity or below one is refused (`editor.outliner.invalid_drop`); a drop
where the entity already is runs nothing.

### Details

`DetailsModel` shows the selected entities' components as rows generated from reflection:

- **Rows.** Each component is a group, LocalTransform first, then by name. Its fields follow,
  grouped by their `Category` attribute. A struct, array or optional that isn't shown inline
  continues with the rows of its parts.
  - Labels come from `DisplayName`, else the name spelled as words (`despawnWithParent` becomes
    "Despawn With Parent"). Tooltips come from `Tooltip`, else the field's name.
  - Inline values: numbers, strings, enums, entity references, Uuids, the math vectors, `Quat`,
    asset references, fields with `Meta(Editor = ...)`, and optionals of those.
  - Expansion is kept by property path. Components, categories and structs start expanded;
    arrays start collapsed.
- **Not listed:**
  - Transient components;
  - `StableId`, `Children` and `DisabledInHierarchy`, which the World keeps;
  - `EditorLabel` and `Disabled`, which the header shows as the name field and the Enabled check
    box.

  The name field is editable with one entity selected, as in Unreal.
- **Multi-select.** Only the components every selected entity has are listed. A row whose values
  differ is `mixed` ("Multiple Values"), and an edit writes one value to all of them. A list whose
  sizes differ shows no element rows.
- **Working copy.** The model draws from its own copy of the components, never from the world.
  It refreshes the copy when the selection, the structure or the document changed, or when
  `touchedSince` names one of its entities, but never while its own interaction is open.
- **Edits.** These are commands: `setValue` (`ith.entity.set_property`), `resetToDefault`,
  `setPresent` for optionals, `addElement`, `removeElement` and `clearElements` for lists,
  `addComponent` (only to the entities that lack the component), `removeComponent`, `rename` and
  `setEnabled`. Numbers are clamped to the field's `Min` and `Max` before they are written
  (ADR-0008 rule 5). `addableComponents()` lists the listed component types that not every
  selected entity has, without `ChildOf`, which the Outliner sets.
- **Interactions.** A slider drag is `beginEdit(row)`, `previewValue(value)` every frame (applied
  at once, the live preview), then `commitEdit()`. That makes one Set Property undo entry. Esc
  (the keymap's `cancelOpen`) or `cancelEdit()` puts the values back. After Esc, previews fail
  with `editor.details.edit_cancelled` until the widget ends the edit. Read-only fields, Play In
  Editor and another open interaction are refused as the commands refuse them.
- **Entity references.** `entityChoices(filter)` lists the labelled entities for a picker;
  `entityLabel` shows a reference.
- **Rotation.** `eulerDegrees` and `quatFromEulerDegrees` convert between a quaternion and X, Y
  and Z in degrees: pitch, yaw and roll about X, Y and Z, applied as yaw, then pitch, then roll.
- **Scale lock.** `lockedScale(start, axis, value)` is the scale `start` with `axis` set to `value`
  and the other two scaled by `value / start[axis]`, for Details' scale lock. When `start[axis]` is
  zero, or the factor or a scaled axis isn't finite, only that axis changes. Setting an axis to
  zero zeroes all three, and a later call can't restore them.

### Content Browser

`session.content()` is the `ContentBrowserModel`
([ADR-0049](../decisions/0049-editor-content-browser-v1.md), the
[spec](../specs/content-browser.md)), the view model the Content Browser panel and the content
drawer share: browsing (ADR-0049 rule 27) and the file operation and import commands (rule 28). The
panel draws their prompts (the inline rename, the delete and conflict dialogs) and turns drops and
the file dialog's results into `ith.content.import` ([editor UI](editor-ui.md#content-browser)).

```cpp
session.execute("ith.content.rescan");                                 // scan Content/, build the items
session.execute("ith.content.navigate", json(R"({"folder": "Meshes"})"));
for (const ith::ContentItem* item : session.content().shown()) { ... }  // display order
```

- **Items.** Every folder of `AssetDatabase::folders()`, every asset of the database (labels:
  native assets without `.ithasset` or `.ithmap`, imported files with their full name), and a
  problem entry for each file the last scan found wrong that is not an asset (a file without a
  sidecar, an orphan sidecar, an unresolved duplicate id, an unreadable or leftover temporary
  file). Problems about folders and assets are badges on them (case conflicts on both sides, format
  mismatches); a duplicate the scan resolved is one info line in the log. Items are keyed by asset
  id for assets and by content path otherwise (`ContentKey`), so a selected asset stays selected
  when Rescan finds it renamed.
- **Type categories.** `contentTypeOf(type)` is the table of spec 3.2: `ith.level` is a Level,
  `gltf` a Model, the input action and context formats Data; a type the table doesn't know is
  Other, shown by its raw type. The module that brings a format or an importer adds its row.
- **Shown items.** Without a search or filter, the current folder's own items; with one, the
  matching assets and problem entries of the current folder and every folder below it. Search
  words all have to be in the label, ASCII without case; the type filter combines categories with
  OR and Problems, and the search with AND. Folders come first; the rest sorts by name in natural
  order (`naturalCompare`: `Rock2` before `Rock10`, `Rock7` before `Rock07`) or by type, either
  way ascending or descending. Each item's name rank is computed once per refresh, so sorting what
  is shown compares numbers.
- **Selection.** An ordered list (the last is primary), an anchor and a focus item, changed by
  `ith.content.select` with a mode: `replace` (a click; no items clears), `add`, `toggle`,
  `remove`, `range` (Shift: from the anchor, which stays) and `add_range` (Ctrl + Shift). Items
  that are no longer shown leave it. It never touches the level, its history or its entity
  selection.
- **Nothing per frame.** Every change rebuilds what it affects at once and bumps `generation()`;
  `viewBuilds()` counts the rebuilds of the shown items for tests. Rescan is the only way outside
  changes come in (no watcher, ADR-0035 rule 9); a save into `Content/` of a file the database
  doesn't know under the level's id (a level's first save, a Save As copy, an overwritten file the
  database hasn't scanned) rescans by itself, so the level shows at once. A Save, or a Save As over a
  level the database knows by its path, needs no Rescan: the id it holds is unchanged.
- **Session state** in `<project>/Saved/Editor/ContentBrowser.json` (`ith.content_browser_state`,
  version 1, written atomically when it changes): the current folder, the view mode and sort, the
  expanded folders, the tree's width and the drawer's height. A missing file means the defaults; an
  unreadable one means the defaults and one warning; a saved folder that is gone falls back to its
  nearest ancestor. Search, filter, selection and the drawer's open state start empty.

The commands are Actions, so they record no undo entry and never make the level dirty. Without an
asset database every one fails with `editor.document.no_asset_database`; the queries then show an
empty browser.

| Id | Arguments | What it does |
|---|---|---|
| `ith.content.navigate` | `folder` | Makes the folder current, expands its ancestors, clears the search and the selection; `editor.content.not_found` for anything else |
| `ith.content.navigate_up` | | The parent folder (Alt + Up); nothing at the root |
| `ith.content.select` | `items` (`{"id"}` or `{"path"}` each), `mode` | Changes the selection; an item not shown is `editor.content.not_found`. Returns `selection`, `primary` |
| `ith.content.select_all` | | Every shown item (Ctrl + A in the browser) |
| `ith.content.dismiss` | | Clears the selection; with nothing selected, closes the drawer (Escape in the browser) |
| `ith.content.set_view` | `mode` (`grid`, `list`), `sortBy` (`name`, `type`), `descending` | The view settings |
| `ith.content.set_filter` | `search` (at most `kMaxContentSearchSize` bytes, cut at a UTF-8 character), `categories` (`level` … `other`, which match assets only, and `problems`) | Returns `shown` |
| `ith.content.rescan` | | Refused while a save is written (`editor.document.save_in_progress`). Scans the disk and rebuilds; the open level follows (not a dirty change, `EditorSession::syncLevelWithAssets`): it takes the id of the record at its path and keeps its path; only when its file is gone does the id find it at a new path (moved outside the editor), else a warning says the file is gone. Returns `assets`, `problems` |
| `ith.content.open` | `item` (else the primary item), `unsaved` | A folder becomes current; a level opens through `ith.file.open_level` by id, with its unsaved-changes rule, refused while playing (`editor.command.playing`), and closes the drawer; other items do nothing |
| `ith.content.toggle_drawer` | `open` | Opens or closes the drawer; while the panel is in the layout, focuses it instead (`target`: `panel`), unless `open` is false |
| `ith.query.content` | | The current folder, search, categories, view, the shown items (kind, path, id, label, type, the category of an asset, problems), the problem count, selection, primary, anchor, focus, `prompt` (the pending prompt: `kind` `rename`, `delete` or `import_conflicts` with what the command returned, and the renamed `item`; null when none) and `drawerOpen` |
| `ith.query.content_tree` | | `current` and the tree's rows (path, name, depth, children, expanded) |
| `ith.query.content_problems` | | Every problem of the last scan |

#### File operations

The file operations (`ContentFileCommands.cpp`: new folder, rename, move, duplicate, delete;
`ContentImportCommands.cpp`: import, reimport, fix) act on disk at once through the asset database.
They are Actions too: not undoable ([ADR-0049](../decisions/0049-editor-content-browser-v1.md)
rule 2), no undo entry, never a dirty level. Commands that take `items` act on the content selection
when it is missing, so F2, Delete and Ctrl + D (the Content context) run them without arguments;
with nothing to act on they return null. Content paths and their helpers (`contentFileOf`, the one wrapper of `fs::pathInside`;
`isInContentFolder`, `isAtOrBelow`, `contentParent`, `contentName`, `contentChild`; the root is
`""`) are in the internal `ContentPaths.h`, shared by the model, the commands and the session.

- **Prompts.** A command that needs an answer (a rename without `name`, a delete without
  `confirmed`, an import with unresolved conflicts) changes nothing on disk, sets the model's
  `prompt()` (`ContentPrompt`: the kind, the renamed item, and what the command returned) and
  returns it. Running the command with the answer ends it, and so does `ith.content.dismiss`, which
  the UI's Cancel and Escape issue: it ends a prompt first, then clears the selection, then closes
  the drawer (spec 3.16). A pending rename follows its item through `movedPath`, and `refresh` drops
  one whose item is gone. A caller that passes a prompt's details back as arguments copies them
  first, since the command replaces the prompt.
- **Names.** `checkContentName` is the rule that needs no disk (spec 3.8; the reason is in the
  message, for the rename field); a name is taken when `findCaseVariant` finds any entry in the
  folder without ASCII case (`editor.content.exists`); a case-only rename of the item itself is
  allowed for ASCII letters. One outside ASCII (`été` to `Été`) names the same file on Windows and
  is refused with a message that says the file system treats them as the same name. A rename edits
  `nameParts(item).editable`; the extension stays. New folders, duplicates and Keep Both take the
  first free `<base>_<n>` from n = 2 (`numberedNameBase` drops a trailing `_<digits>`), the base cut
  at a UTF-8 character when the name would pass `kMaxContentNameSize`.
- **Bookkeeping without a Rescan.** After each operation the model is rebuilt from the database
  (`refresh`); before that, `movedPath` moves the current folder, the expansion, the selection
  (folders and problem entries are keyed by path), the pending rename and the problems along with a
  rename or a move, dropping a case conflict that the move ended; `removedPath` drops the problems
  of deleted or fixed paths, and `addProblems` adds the ones an operation caused (a sidecar left
  behind, a copy whose import failed). What moved despite a failure (a file whose sidecar could
  neither follow nor the file go back) is shown where it is.
- **The open level.** `EditorSession::levelContentPath` compares paths as the operating system does
  (`fs::pathInside`: another case or a short name on Windows, links). Renaming or moving its file, or
  a folder holding it, moves the document's path (`EditorSession::followContentMove`, given the
  level's content path from before the operation, so a document opened under another spelling
  follows too), as `Content/<path>` (an absolute path stays absolute), without a dirty change; its
  id and cameras stay. Deleting it, or a folder holding it, is `editor.content.level_open`.
- **While a save is written**, every file operation is refused (`editor.document.save_in_progress`):
  a Save As writes a file that is not the document's path yet (a rename onto that name would be
  overwritten), and the save's completion rescans and sets the path it wrote.
- **Import.** Files are worked out before anything is written: dropped folders are walked (links
  inside them are skipped; a link given on its own is imported), names on POSIX that hold `\` are
  skipped (`fs::hasUnusableName`), at most 4096 entries count (`editor.content.too_many_files`,
  missing files included), and a dropped folder whose name is there in another case merges into the
  folder already there, on every system; folders of one import that differ only in case merge into
  the spelling chosen first. Only the items given in `files` are compared with Content as the
  operating system sees paths; a dropped folder's tree is placed by name from that (links in it are
  not followed, so nothing below it leads elsewhere). A file that a copy refers to but that is
  missing beside the source, or lies outside the copy's folder, is listed in `skipped`.
- **Windows file locks.** A file another program holds open without delete sharing can't be
  renamed, moved, replaced or deleted. Replace, and renaming, moving or deleting a folder that holds
  such a file, fail with `asset.io` naming it.

| Id | Arguments | What it does |
|---|---|---|
| `ith.content.new_folder` | `parent` (else the current folder), `name` | Creates the folder (`New Folder`, `New Folder_2`, … without `name`) and selects it; without `name` also starts its inline rename (`prompt`: `rename`). Returns `path` |
| `ith.content.rename` | `item` (else the current folder when the folder tree has the focus, `ContentBrowserModel::treeFocus`, else the primary item), `name` | Without `name`: the rename prompt, `{path, name, extension}`. With it: renames an asset (id and sidecar kept), a folder (one move, ids inside kept) or a problem entry's file; the same name does nothing. Refuses the root (`editor.content.root`), sidecars (`editor.content.invalid_target`), invalid names (`editor.content.invalid_name`) and taken ones. Returns `path` (and `id`). A gesture with no item selected, outside the folder tree, is disabled (`canInvoke`) |
| `ith.content.move` | `items`, `folder` | All or nothing first: no problem entries, no folder into itself or below (`editor.content.invalid_target`), every name free in the target (`editor.content.exists`, listing them). Items already there are left out. Moves in order; a failure stops it. Returns `moved`, `failed` (with `code` and `message`) and `skipped` (not tried after the failure) |
| `ith.content.duplicate` | `items` | Copies each asset to `<base>_<n>` with a new id and selects the copies; folders and problem entries are `skipped` with the reason; a failure stops it. Duplicating the dirty open level copies its saved file and logs it. Returns `created`, `skipped`, `failed` |
| `ith.content.delete` | `items` (else the current folder when the folder tree has the focus, else the selection), `confirmed` | Without `confirmed`: `{deleted: false, preview}`, the preview listing the `items` (folders with their `assets` and `otherFiles`, the files the browser doesn't show), the totals, `uses` (each used asset with its users outside the deleted set: native assets and sidecars from `AssetDatabase::findUsers`, and the open level's current state, `openLevel` and `unsaved` when only it refers) and `unreadable` files. With it: files first, then folders from the deepest up, each failure listed and the rest going on; references in users stay and load as placeholders. Refuses the root (`editor.content.root`), also when the tree has the focus with the root current. Returns `deleted`, `failed` |
| `ith.content.import` | `files` (absolute, or relative to the project directory), `folder`, `conflict` (`replace`, `keep_both`, `skip`), `choices` (`{<file>: choice}`, the dialog's per-file answers) | Dropped folders are walked with their subfolders, which are created in the destination (at most 4096 entries: `editor.content.too_many_files`). Files inside Content are imported in place; files no importer reads and that are not native are skipped ("no importer for .ext") before any copy. With a taken name and no choice: nothing is copied, `{done: false, files, folder, conflicts: [{file, target, replace}]}`. Otherwise `copyIn`, then `import`, then the referenced files beside the original below the copy's folder; a native asset keeps its id unless taken (`newId`). Replace is allowed only over an imported asset of the same extension. A failed import leaves the copy as a "Not imported" entry. The destination becomes current, with the imported assets selected. Returns `imported`, `skipped`, `failed` |
| `ith.content.reimport` | `items` | Reimports each imported asset (`fromCache`, `missing` sub-asset keys); other items are `skipped`; none imported is `editor.content.not_imported`. Returns `reimported`, `skipped`, `failed` |
| `ith.content.fix` | `item` (else the primary item) | Imports a "Not imported" entry in place or gives an unresolved duplicate a new id (`assignNewId`); the entry becomes an asset and stays selected. Anything else is `editor.content.invalid_target`. Returns `path`, `id` |

## Prompts

A command that needs input from the user, such as Rename's new name, can have a **prompt**, set by
the module that brings the UI:

```cpp
session.commands().setPrompt("ith.edit.rename",
                             [&outliner](ith::EditorSession&) { return outliner.beginRename(); });
```

Shortcuts and menus call `registry.invoke(session, id)`, a user's gesture. It runs the command's
checks and its `canInvoke` (so F2 with nothing selected starts no rename), then its prompt, which
starts gathering the input (inline rename) and later runs the
command with its arguments. A prompt that returns false, or no prompt at all, runs the command
without arguments. Automation calls `execute` with arguments and never prompts.

The prompts set today: Rename (the Outliner's inline rename), `ith.content.open` (the Content
Browser's unsaved-changes question), Keep Simulation Changes (its notice), and the File commands
(`editor_ui`'s `registerFilePrompts`: the Open Level and Save Level As dialogs, and the
unsaved-changes question before New Level; see the editor UI guide's File dialogs). Their rules
without UI are in `LevelFiles.h`: `levelSavePath(folder, name)` builds the path Save Level As passes
to `ith.file.save_as` ("Content/Levels" and "Main" give "Content/Levels/Main.ithmap"; it refuses
an empty name, a folder outside Content and names `checkContentName` refuses, with the reason the
dialog shows), and `findLevels(assets, search)` lists the asset database's levels whose path holds
the search, ignoring ASCII case, sorted by path. A command that
a gesture can't give its arguments, such as `ith.selection.set`, belongs in no menu.

## Panels and layouts

The panel list, the layout model and the layout commands live here, headless
([ADR-0040](../decisions/0040-editor-docking-panels-and-layouts.md)). Only applying a layout to
ImGui's dock space and reading it back are in `editor_ui` (`DockLayout.cpp`).

### Panels

`session.panels()` is the `PanelRegistry`. Each module that brings a panel's view registers it:
an id `ith.<name>`, a display name, a default dock place (`Center`, `Left`, `Right`, `Bottom` or
`Floating`), a number of instances and a `draw` function, which `editor_core` never calls.

| Id | Name | Default dock | Instances | Registered by |
|---|---|---|---|---|
| `ith.outliner` | Outliner | Right | 1 | `editor_ui` (`registerOutliner`) |
| `ith.details` | Details | Right | 1 | `editor_ui` (`registerDetails`) |
| `ith.output_log` | Output Log | Bottom | 1 | `editor_ui` (`registerOutputLog`) |
| `ith.viewport` | Viewport | Center | 4 | the viewport step |
| `ith.content_browser` | Content Browser | Bottom | 1 | `editor_ui` (`registerContentBrowser`) |

A single panel's instance id is its id. A multi-instance panel's instances are `<id>.<n>`
(`ith.viewport.2`), shown as "Viewport 2". ImGui window names end in `###<instance id>`, so a
renamed or translated title keeps its place.

### Layouts

An `EditorLayout` holds three parts:

- the main dock tree, as split nodes (`left_right` or `top_bottom`, a ratio, two children) and tab
  stacks (instance ids, the active one, and one `central` stack);
- floating groups, each a tree in a rectangle given as fractions of the dock space;
- the sub-layouts of P3's asset editors, kept unchanged until then.

It is stored as an `ith.editor_layout` document:

```json
{"format": "ith.editor_layout", "version": 1, "data": {
  "root": {"split": "left_right", "ratio": 0.78,
           "first": {"tabs": [], "central": true},
           "second": {"tabs": ["ith.outliner"], "active": "ith.outliner"}},
  "floating": [], "editors": {}}}
```

Loading validates the document and loads it with warnings:

- an unknown panel, or a repeated one, is dropped;
- an emptied stack gives its place to its sibling, except the central stack, which stays;
- ratios and rectangles are clamped;
- a registered panel the document doesn't name starts closed.

A document that can't be read fails, and the next default applies.

The engine's `Layouts/Default.json` is ADR-0008's layout, limited to the panels registered so far:

- the Outliner above Details in a full-height right column;
- the Output Log under the central area, where the Content Browser joins it later and the
  viewport fills the centre.

`builtInDefaultLayout()` is the whole layout as a constant; a test compares the two.

### The layout session and commands

`session.layouts()` keeps the current layout and its generation. The generation changes when a
command replaces the layout, so the UI rebuilds its dock space. `DockLayout` hands back what the
user arranges with `observe()`, which doesn't change the generation. The session writes
`<project>/Saved/Editor/Layout.json` whenever the layout differs from it, and `restore()` loads that
file at start-up.

The Window commands are Actions: no undo entry, allowed while playing.

- `ith.window.open_panel` and `ith.window.close_panel`;
- `ith.window.load_layout`, `ith.window.save_layout_as` (user layer only),
  `ith.window.set_default_layout`, `ith.window.delete_layout` (user layouts only) and
  `ith.window.reset_layout`;
- the queries `ith.query.layout` and `ith.query.layouts`.

Layouts are whole files in the configuration layers (`Layouts/<name>.json`), and a name resolves
to the highest layer that has it. Reset Layout tries these in order, taking the first that loads:

1. the user's default;
2. the default of the layers below the user's;
3. `Default`;
4. the built-in layout.

Open Panel docks a closed panel next to a panel of the same default place, else in a new split on
that side.

## Level files

- **Save** serializes the level on the main thread (`saveLevel` reads the world), moves the saved
  marker, and writes the file durably on the background lane; the result comes back through the
  job system's main-thread queue. A failed write puts the marker back, so the level stays dirty,
  and `lastFileError()` (and `ith.query.document`'s `lastError`) says why. Editing goes on while
  the file is written; another save or an open waits (`editor.document.save_in_progress`).
- **The level id after Save As** ([ADR-0050](../decisions/0050-editor-content-browser-browse-slice-as-built.md)
  item 9). `ith.file.save_as` replaces an existing file without asking; the overwrite prompt
  belongs to the Save As dialog when it lands. Save As to the level's own path (after resolving it)
  is a Save and keeps the id. Otherwise the file at the target is read on the background lane just
  before the write (at most `serialization::kMaxTextSize` bytes): over another level file the saved
  level takes that file's id, so references to the overwritten level keep working; nothing there,
  or a file that is not a level document, gives the copy a new random id, so the original file
  keeps its own. A level that has no file yet keeps its id on its first file. Any other read error
  (busy, access denied, too large, a directory, a FIFO or a device) fails the save without writing.
  Another spelling of the own path (letter case, a link) counts as a Save As and reads back the
  level's own id. The document takes the resulting id and the path only when the write succeeds; a
  failed write changes neither. When the save's own rescan gives the file another id (a copy of a
  known level made outside the editor), the document takes it. The viewport cameras stay as they
  are and are kept under the resulting id when the level closes.
- **Open** reads the file on the background lane and loads it on the main thread, all or
  nothing; until then the document is busy. A failed read or load keeps the open level. A level
  that opened is logged at Info in the category `Editor` ("Opened level Main
  (Content/Levels/Main.ithmap)").
- **The level's name** (`EditorDocument::name()`) is its file name without the extension
  (`Main` for `Content/Levels/Main.ithmap`), or "Untitled"; the Outliner's level row and the log
  show it.
- **New** and **Open** on a dirty level fail with `editor.document.unsaved_changes` unless the
  arguments say `"unsaved": "save"` (saved first, waiting for the write) or `"discard"`. The UI
  asks Save / Don't Save / Cancel and runs the command again with the answer. Both clear the
  history; Save keeps it.
- `waitIdle()` returns once no file operation runs; the session's destructor calls it.

## Keymap

`Keymap::load(config, registry, warnings)` reads the `commands` section of `Keymap.json` from
each configuration layer: a command id maps to chords such as `"Ctrl+Keyboard.Z"`, the highest
layer that lists a command decides its chords, and `[]` or `null` unbinds it. Invalid chords,
unknown command ids and conflicts are warnings; in a conflict the command bound in the higher
layer wins, and within one layer the lower id. Conflicts are checked per context. There are three
contexts, each command in one, chosen by its id
([ADR-0049](../decisions/0049-editor-content-browser-v1.md) rule 3, amending ADR-0037 rule 4):

- **Play In Editor**: `ith.play.stop`, `ith.play.free_mouse`, `ith.play.possess_or_eject`, handled by
  the Play In Editor consumer while a game runs;
- **Content**: every `ith.content.*` command except `ith.content.toggle_drawer`, looked up first
  while the Content Browser had the keyboard focus in the UI's last frame
  (`ContentBrowserModel::keyboardFocus`, which `editor_ui` reports), and never otherwise. With the
  focus in the browser's folder tree (`ContentBrowserModel::treeFocus`, also reported by
  `editor_ui`), F2 and Delete rename and delete the current folder instead of the selection;
- **Editor**: everything else, Play (Alt + P), Simulate (Alt + S) and Keep Simulation Changes (K)
  included, so while a session runs they act only with the mouse free.

So Escape stops play, clears the content selection with the focus in the browser, and clears the
entity selection elsewhere; F2, Delete, Ctrl + D and Ctrl + A work the same way. Ctrl + Space
(`ith.content.toggle_drawer`) works with the focus anywhere except in a text field. With the focus
in the browser, the asset view's widget keys (`kContentWidgetChords`: the arrows, Home and End,
alone and with Shift, and Ctrl + F) are consumed without running anything, so End never also runs
Snap to Floor; F2, Delete and Ctrl + D rename, delete (after the preview) and duplicate content, and
when a layer unbinds those content commands the keys are consumed without running anything, so they
never reach the level (`kContentOwnedChords`); rebinding them to other chords works. The
focus flag also follows a mouse press (none while a popup is open) and `ith.content.toggle_drawer`
between frames, so keys in the same batch of events reach the right context.

In P2, a user remaps keys by editing `Keymap.json` in their user configuration folder
([configuration layers](config.md#layers)), an `ith.config` document like the engine's
`engine/config/Keymap.json`. Only the commands it lists change, and their chords replace the
engine's; for example `"commands": { "ith.edit.redo": ["Ctrl+Keyboard.Y", "Ctrl+Shift+Keyboard.Z"] }`
binds Redo to Ctrl + Y and Ctrl + Shift + Z. The editor loads the keymap once at start-up, so a
change applies at the next start. There is no key-binding UI in the editor yet.

`KeymapConsumer` is the keymap consumer of an editor window's input stack (ADR-0029 rule 7). It
invokes the bound command of a key press (`CommandRegistry::invoke`, so a prompt can ask for
input); letter keys follow the user's layout, so Ctrl + Z is the key that prints Z. While an
interaction holds a transaction open, in the editor world or the game world, Escape cancels it
(`Transactions::cancelOpen`) and other keys go on to the consumers below. While a Play In Editor
session runs it yields every key to the game while the mouse is captured, and keeps every key and
mouse event from the game while it is free
([Views and input while playing](#views-and-input-while-playing)).

## Preferences

`ith::EditorPreferences` (`EditorPreferences.h`) is the `preferences` section of `Editor.json` in
the layered configuration, read with `config.get(ith::kEditorPreferences)`. Today it holds the
idle rates of the [editor UI](editor-ui.md#idle-policy): `idleFramesPerSecond` (10) and
`idleFramesPerSecondUnfocused` (2).

## Automation

```cpp
ith::Automation automation(session);
automation.run("ith.entity.create", args);
ith::Expected<ith::ScriptReport> report = automation.runScriptFile("build_and_save.json");
```

A script is an `ith.automation_script` document whose `data.steps` are commands with `args`, an
optional `expect` (a subset of the result: object keys, whole arrays, numbers by value) or
`expectError` (an error code), and `{"wait": "idle"}` steps. There are no variables: commands that
create things take their ids. The runner stops at the first failing step and names it. The same
runner serves the headless tests and the editor's `--automation` run.

## Tests

`tests/editor_core` holds:

- the camera tests: the speed table and all fly axes, speed-step clamping, pitch limits and yaw
  wrapping, pivot tracking, orbit direction and precedence, dolly and pan, transformed world-bounds
  focus and its computed distance at several aspect ratios, and the view and reversed-Z projection
  conventions;
- the axis triad tests: each axis's screen direction and depth looking along the axes, down and
  from the default camera, and the far-to-near order;
- the transaction and history tests, and the command tests (every command with undo and redo,
  refusals, argument errors);
- the file tests (save and reopen with and without a job system, failed writes and opens, unsaved
  changes, busy refusals, opening by asset id) and the query tests;
- the viewport tests: the store's defaults and the default camera, the viewports file's round trip
  per level, writing only when changed, a missing file (silent) and unreadable ones (one warning),
  the session keeping a level's cameras when it closes and at exit, the tool, gizmo-space, per-tool
  snap (units, defaults, `"tool"` and invalid arguments), game-view and grid commands, Focus (the
  selection's world bounds at the viewport's aspect, disabled with an empty selection, not
  undoable) and Snap to Floor (the ground, stacked shapes, a plane, hanging
  below every support, entities without bounds, disabled shapes, children following their roots
  under scaled, rotated, stretched and collapsed parents, one undo entry and none for a second
  End), and the WorldTransforms an opened level gets without an undo entry;
- the keymap tests: chords, layers and conflicts, the Content context beside the Editor's, the
  engine's `Keymap.json` (every id registered, the Play In Editor ones too, K bound to Keep
  Simulation Changes in the Editor context only and in conflict with nothing; the viewport keys
  resolve; Ctrl + Grave bound to the gizmo space only, toggling it through the consumer), and the
  consumer;
- the Content Browser tests (`ContentBrowserTests.cpp`, spec requirements 1 to 15, 50 to 52, 54,
  55, 57 and 58) in a temporary project with an asset database: folders, assets, hidden files and
  the tree; every scan problem as an entry or a badge (case conflicts where the file system keeps
  case); the type table and natural order; sorting by name and type in both directions; search and
  filter over the subtree, ASCII without case; every selection mode with its anchor; selecting
  leaving the level alone; navigation; no asset database; Rescan after outside changes, the open
  level following its file; opening levels with the unsaved-changes answer and while playing; the
  drawer and the panel's focus; the Content keymap context; the session state, a deleted folder and
  an unreadable file; nothing rebuilt without a change; the widget keys running nothing with the
  browser focused (End is not Snap to Floor); Ctrl + Space giving the focus at once and the
  press hit test; a new level showing after its first save; Rescan refused during a save; the
  search limit at a UTF-8 boundary; categories for assets only; Keypad Enter; and the state reader.
  F2, Delete and Ctrl + D with the browser focused run the content file operations, never the
  entity commands, also with those commands unbound in a user layer, and rebinding still works;
- the Content Browser file operation tests (`ContentFileOperationTests.cpp`, spec requirements 13's
  F2 half, 15 to 34, 36 to 39, 41 to 49 and 57): the naming helpers; New Folder numbering, its
  prompt and refusals; rename's invalid and taken names, a case-only rename, ids and sidecars kept,
  folders, problem entries, orphan sidecars refused and case conflicts ended (where the file system
  keeps case); the open level following renames and moves without becoming dirty; the refusals while
  a save is written; move's refused targets, all-or-nothing names, folders with hidden files and a
  failure in the middle; duplicate numbering, new ids, a name cut to the limit and the dirty open
  level; the delete preview with users outside the deleted set and the open level's unsaved
  references, folder counts, the root, the open level, orphan sidecars and problem entries; import
  with dependencies, referenced files, in-place files, files no importer reads, conflicts with Skip,
  Keep Both, Replace (ids of matching sub-assets kept) and per-file choices, dropped folders, native
  ids, failed imports and argument errors; reimport and fix; the keymap's F2, Delete and Ctrl + D;
  every operation refused while a Save As is written (a real job system holding the background
  lane); dismiss's order; a pending rename following a move and ending with its item; the entry
  limit; a dropped folder merging into another case; links in a dropped folder skipped and a link
  given alone imported (where links can be made); a missing referenced file reported; a POSIX name
  holding `\`; a deleted asset's user still loading with the reference kept; folders of one import
  differing only in case merging into the first spelling; `choices` keys for files inside dropped
  folders, absolute, relative and with `\`; on Windows the `été` to `Été` rename refused and a
  junction inside a dropped folder skipped while one dropped alone is imported; a level opened under
  another spelling following its folder's rename; and no asset
  database;
- the Content Browser benchmark (`ContentBrowserBenchmark.cpp`, CTest `content_browser_benchmark`,
  label `benchmark`): 10 000 assets in 500 folders; the view model of a 1 000-item folder and a
  search over every item, each against its 5 ms target (spec requirement 59);
- the viewport input tests, through a real `Input` with the keymap and viewport consumers: RMB + W
  flies at the step's speed without running `translate_tool`, all fly keys by physical key, W alone
  runs it, Ctrl + Z still undoes during fly and other keys are swallowed, releases go to the
  consumers that saw the press, the mouse outside every image isn't consumed, a drag that leaves the
  image stays held until its release and swallows other presses, the wheel with and without RMB
  (fractions kept, the step clamped), pan, orbit, dolly and look, the click candidate, and losing
  focus ending fly; the first fly frame clamped to `kMaxFlyStepSeconds` and later ones not; an
  orbit at pixel density 2 matching density 1; clicks: the press's position and modifiers (Ctrl,
  Shift, both), one per viewport, a newer one replacing the last, the slop (a drag past it, even
  back at the press, and a far release don't click; 4 pixels at display scale 1, 8 at 2, the
  pixel density not counting), focus loss with LMB held dropped by `focusLost()` before routing
  (also a real release in the same batch), and RMB,
  MMB, the Alt gestures, presses during another drag and presses outside every image never clicking;
- the gizmo math tests (`GizmoTests.cpp`): the pick ray and the projection against the viewport's
  matrices and the horizontal field of view at wide and tall aspects; nearly parallel and behind
  rays on axes and planes; the world and local frames (scale removed, a zero scale falling back);
  the arrows' constant length on screen at any distance; end-on axes and edge-on planes hidden,
  ungrabbable and fading in; the hit test's order, tolerance and empty centre; axis and plane
  drags; the reach clamp toward the horizon; snapping in world and local frames;
- the translate gizmo tests (`ViewportGizmoTests.cpp`), through a real `Input` with the keymap and viewport
  consumers: where the gizmo shows (the primary's world position, display scale 2) and where not
  (game view, playing, no image, no selection); local space; a drag
  previewed once per frame and one "Translate" entry on the release, with undo and redo; a press
  and release without a move recording nothing; Esc restoring the world and recording nothing;
  Alt duplicating and dragging the copies in one entry, and Esc removing them; presses off the
  handles still clicking or orbiting, and the pivot clicking; a handle's place clicking in game
  view, during another interaction and from a consumer without the gizmo; snapping on and off, untouched
  by the rotate and scale settings; plane drags; a child under a rotated, scaled parent and a
  selected child of a selected parent; a drag
  released outside the image; the gizmo hidden during another interaction; an Alt press without a
  move leaving no copy or entry (also repeated), and an Alt drag of a primary without a
  `LocalTransform` recording nothing; redo of an Alt drag; several roots; focus loss cancelling a
  plain and an Alt drag; waiting clicks dropped when a drag begins; after Esc, a new transaction, a
  duplicate or an undo before the release left alone; a NaN root and an overflowing root skipping
  the whole frame; a tiny-scale parent moving and a zero-scale one skipped; and `GizmoDrag`'s
  refusals, its unchanged deltas and its cancel-on-destruction;
- the rotate gizmo math tests (`GizmoRotateTests.cpp`): the rings' constant radius on screen, at
  display scale 2 too; front, back, edge-on and behind-the-camera segments; the layout's refusals;
  the hit test; drags right-handed about every axis in world and local space, the yaw ring at eye
  level and both arcs of an edge-on ring; the grab's refusals; angle snapping; and the swept arc,
  empty at whole turns, also those float misses by a hair;
- the rotate gizmo tests (`ViewportGizmoTests.cpp`, `editor_core.viewport_rotate`): where the rings
  show and not; one "Rotate" entry with exact undo; negative drags and drags past half a turn;
  local space; several roots orbiting the primary's pivot; exact results under rotated, mirrored
  and tiny uniform parents, the approximation under a non-uniform one, and a zero-scale parent's
  root skipped; snapping by the rotate step only; Esc and focus loss; the Alt duplicate; releases
  that change nothing; the pivot picking; the drag keeping its tool and frame; what a held drag
  gives to draw; and `beginRotate`'s refusals;
- the scale gizmo math tests (`GizmoScaleTests.cpp`): the layout matching translate's handles with
  the cube and centre sizes at display scale 1 and 2, and its refusals; the hit order (the centre
  square first, also over an axis's start; an axis by its line or its cube, the nearest of two;
  hidden axes and edge-on planes never; planes after axes); the grab's direction per axis, plane
  and centre, and no grab for None, an end-on axis or a layout without an arrow length; the factor
  for axis, plane and centre travel, at display scale 2, clamped at the minimum and not finite for
  a non-finite pixel; snapping relative to the press, its clamp to one step, steps that don't
  divide 1 or exceed it, and bad steps asserting; the per-axis factors of every handle; a mirrored
  scale keeping its sign;
- the scale gizmo tests (`ViewportGizmoTests.cpp`, `editor_core.viewport_scale`): the gizmo in the
  primary's own axes whatever the space, at display scale 2, and hidden while playing, in game
  view, while opening, without an image or a selection and during another interaction (the pivot
  then clicks); an axis drag previewed once per frame, the state the panel reads, one "Scale"
  entry, undo exact and redo; plane and centre drags, the pivot scaling without a click; several
  roots scaling about their own origins with a selected child left to follow; rotated
  non-uniform, mirrored, tiny and zero-scale parents, where only the local scale changes and no
  root is skipped; the clamp with and without snapping on a mirrored scale; snapping by the scale
  step only; Esc and focus loss; the Alt duplicate; releases that change nothing (the pivot, an Alt
  press, there and back, a move that snaps to 1); the drag keeping its tool and frame; a NaN or
  overflowing root skipping the frame; and `beginScale`'s refusals;
- the picking tests (`ViewportPickTests.cpp`): an entity's texel and back (slot 0, the largest
  generation, the empty texel), replace, toggle and add on hits, empty space with each mode, and
  stale hits (a despawned entity, its reused slot, an unused slot) and entities without a stable id
  changing nothing;
- the automation tests: the matcher, script errors, every script in `tests/editor_core/scripts`
  run in a fresh project with an asset database (`content_browser.json` browses the levels it
  saves, then creates, renames, duplicates, moves, deletes and imports content; `play_in_editor.json`
  starts a paused session, steps it, runs every play command and query, keeps an edited value and
  undoes it after Stop), and the **coverage
  test**, which fails when a registered command is run by no script. A new command therefore comes
  with a script step;
- the view-model tests: the tree's rows, filter, expansion and ranges; the Outliner's order,
  selection, rename and the F2 prompt, Delete, Enabled and drag and drop; Details' rows,
  multi-select, clamping, reset, lists, optionals, components, entity references, a drag with live
  preview as one undo entry, Esc and the refresh rule; and a 3,000-step random test of both models
  against the world;
- the Play In Editor tests (`PlaySessionTests.cpp`, spec requirements 1 to 4, 7 to 17, 28 to 31a,
  34, 35 and 45; 32 for the selection commands): the play query in every state; every refusal with
  its code, also through `canExecute`; Play refused while a level opens, during an interaction and
  with a cyclic game-system list (logged); the game world's entities, hierarchy, order, enabled
  state and remapped references without `EditorLabel` under another world id; an untitled level
  playing without touching the disk; game systems running only on the game world and first seeing
  every value as added; fresh `Time` and resources per session; Step's exact `Time` with a dilation
  applied the next tick and the same `Time` in every stage; Step's argument limits; the fake clock
  (the first call after a start or resume, the clamp, a clock going back, pause); a paused edit
  propagating; the selection commands, queries and labels on the game world with `world`; spawned
  rows and the Outliner rebuilding only on structure; Play and Stop rebuilding the view models; the
  four value commands and a Details drag (Step and Play during it, Esc through the keymap
  consumer, `ith.play.stop` while it is open) changing only the game world; Play, Simulate and Stop
  refused from inside another command; the registry's flag asserts; a system despawning a dragged
  entity before Esc and Stop; Details refreshing on a tick only when a shown value changed, and
  reporting nothing from stale handles after Play and Stop; a reused slot giving a spawned row a
  new key; the structural, history and file refusals writing nothing;
  the content file operations working during play; Stop restoring the editor world, history, dirty
  state and selection, and the next Play getting a fresh world; and `bumpAllValues`;
- the Play In Editor views and input tests (`PlayInputTests.cpp`, spec requirements 1, 18 to 27,
  32 to 35, 42a), through a real `Input` with the editor's consumers in ADR-0053's order and the
  engine's `Keymap.json`: the selected viewport and the play viewport it gives; Simulate flying the play
  viewport's own camera, restored bit for bit at Stop and never written to `Viewports.json` (also
  by a save during the session); the spectator turning with captured motion and flying with W on
  the Game layer; Eject and Possess with one saved pose, and Simulate possessing at the camera;
  capture on click on the play viewport only, picking nothing and reaching no game consumer; keys
  while captured reaching the game and running no shortcut; Shift + F1, F8 and Escape; the keymap
  gate with the mouse free (an unbound key, the mouse, a press outside the play viewport, gamepads
  only while possessed); Escape yielding to a reported text field and popup and to a Details drag,
  then stopping; focus loss; Simulate's editor controls; picks against the drawn world changing
  the play selection (spawned entities and ids the game world lost changing nothing), the hidden
  gizmo and Focus in the drawn world; Stop dropping the play viewport's click and ending capture;
  a headless session without a bound `Input`; the session destroyed during a possessed session
  leaving the `Input` uncaptured; binding during a session asserting; another window's capture
  surviving Stop, Eject and Shift + F1; the spectator still after Shift + F1 and Eject with W held;
  motion that is not finite moving no camera; Possess after an Eject in a Simulate session; and the
  gate passing the capturing press only with capture on click on; K keeping the play selection's
  changes with the mouse free, reaching the game while captured, and refused with no session
  (42a);
- the Keep Simulation Changes tests (`KeepSimulationChangesTests.cpp`, spec requirements 2 (its
  refusal), 37 to 42): kept values in the editor world at once, its value counter moved and the
  game world unchanged, one dirtying entry undone in one step after Stop; Transient and EditorOnly
  components left out; ids only one world has skipped with their reasons; added and removed
  components, a reparent, a child made a root and `Disabled` added or removed reported and not
  applied; entity references kept as editor twins, or null with a warning; nothing recorded when
  nothing differs; the play selection as the default and repeated ids; an immutable component
  kept as a replacing Add; refused with no session, with bad ids, during a game-world Details
  drag and from inside a command holding an editor transaction open; a reparented entity's
  `LocalTransform` reported, not kept, with the parent off the origin; an immutable Add whose hook
  writes another component applied before the sets; a reference to an editor entity without a
  stable id kept; no warning for an equal value or a `ChildOf`;
- the Play In Editor benchmark (`PlaySessionBenchmark.cpp`, CTest `play_session_benchmark`, label
  `benchmark`): start and Stop on 10 000 entities against 100 ms and 50 ms, the session's own work
  per tick against 0.25 ms, allocations per tick and the Outliner and Details work per tick (spec
  requirements 46 to 48), and Keep Simulation Changes on every entity, report-only;
- a randomized model test: thousands of random commands mixed with undo and redo, checked against
  the level text after each entry, plus the P2 step 7 sequence (create, rename, reparent, edit,
  delete, undo all, redo all) compared by level text.
