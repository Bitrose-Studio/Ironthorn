# ADR-0061: Prefab assets, instances and overrides

- **Status:** Accepted
- **Date:** 2026-12-23
- **Related:** completes [ADR-0015](0015-asset-identity-and-reimport.md) rules 13-17 (prefabs);
  amends ADR-0015 rule 14 (instance-own data),
  [ADR-0032](0032-entity-references-stable-ids-and-world-copy.md) rule 7,
  [ADR-0033](0033-reflection-property-paths-and-patches.md) rule 15 (records without a target),
  [ADR-0034](0034-level-documents.md) rules 2, 5 and 14,
  and [ADR-0037](0037-editor-commands-transactions-selection-and-automation.md) rule 10
  (history across prefab updates);
  [ADR-0004](0004-modules-and-layering.md), [ADR-0014](0014-ecs-storage-and-world.md) rule 15,
  [ADR-0016](0016-gameplay-model-on-the-ecs.md) rule 11, [ADR-0017](0017-runtime-and-editor-separation.md)
  rules 8-13, [ADR-0024](0024-asset-document-envelope-and-extension.md),
  [ADR-0059](0059-prefabs-follow-the-p2-exit-gate.md);
  the behaviour spec [docs/specs/prefabs.md](../specs/prefabs.md) (cited as R1-R58 and its
  sections)

## Context

ADR-0015 rules 13-17 decide what a prefab is, and they are binding:
- a native asset with one root and prefab-local entity ids;
- an instance in a level stored as the prefab id, the root's placement and **override records**
  addressed by prefab-local ids;
- loading builds the instance from the prefab's current state and then applies the records;
- instance entities get stable ids derived from the instance and the prefab entity ids;
- prefabs nest, and a prefab that contains itself is refused;
- a missing prefab leaves a placeholder that keeps its records.

ADR-0033 rule 15 fixes the record names and marks Details by path prefix. ADR-0034 rule 5 reserves
the instance record and level version 2. The prefab spec turns all of this into editor behaviour.
This ADR records the engine design under it.

Constraints found in the code:
- `World::applyPatches` spawns, despawns and changes entities as one checked step and returns the
  inverse. Editor transactions and undo are built on it, keyed by `StableId`.
- `Commands` only spawns and adds typed values.
- `ith::Uuid` only makes random version 4 ids. `foundation` takes no third-party code, and the
  XXH3-128 hash is private to the tools-only `asset_database`.
- The level reader and writer are private to `Level.cpp`. `level` keeps unreadable components in
  the Transient `UnresolvedComponents`, which world copies keep.
- ADR-0017 rule 8 asserts when an EditorOnly type is registered from a runtime module.
- No runtime asset manager exists; `asset_database` (id to path) is tools-only.

Measured in a scratch build, not added to the repository: a transaction that replaces its own
targets' `StableId`s (Create, Apply) works when each entity's new id comes in the **same or
earlier** `apply` as its other changes.
- Undo, redo, the selection before and after, and older entries that name the old ids all
  resolve.
- The selection is pruned by the apply, so the command must select the new ids itself.
- If a value of an entity is changed in an earlier `apply` of the transaction and its id in a
  later one, undo hits the assert in `Transactions::replay` ("an undo entry no longer applies").
  The inverse names the entity by an id that no entity has when the replay maps placeholders.

Lessons from earlier prototypes by the same maintainer:
- Overrides kept per command broke for every case a command forgot. A deleted prefab entity came
  back on the next update.
- Instances saved as full copies played stale until the scene was saved again.

Prior art:
- **Unreal:** a property differing from the Blueprint's default shows a reset arrow (observed
  editor behaviour). A saved Level Instance changes every instance, and Break can't be undone
  ([Level Instancing](https://dev.epicgames.com/documentation/en-us/unreal-engine/level-instancing-in-unreal-engine)).
- **Godot:** values set on an instance override the scene's, with a revert button
  ([Creating instances](https://docs.godotengine.org/en/stable/getting_started/step_by_step/instancing.html)).
- **RFC 9562:** name-based ids are UUIDv5, SHA-1 over a namespace id and a name, with a published
  test vector (A.4) ([RFC 9562](https://www.rfc-editor.org/rfc/rfc9562.html)).

## Options considered

### What an override is, and undo across prefab changes

- **Records are the state** (chosen, the owner's decision; spec R9 and R44). The root holds the records. Every
  edit of an inner entity updates the records of the leaves it touched, inside its own
  transaction:
  - a leaf left different from the prefab is recorded;
  - a leaf left equal to the prefab is cleared.

  An instance always shows its saved prefab plus its records. It is rebuilt outside the history
  after a prefab update, and after an undo or redo that touched it.
  - Pros:
    - histories survive prefab saves;
    - a record keeps its value when the prefab later reaches the same value (R9);
    - saving writes the records with no diff pass;
    - Details marks by path prefix, exactly as ADR-0033 rule 15 already says.
  - An undone Apply is consistent:
    - an added entity whose id is now a prefab entity's id takes that entity's place (R57);
    - a stale `-` or removed-entity record is satisfied and dropped (R45, R58).
  - Cost: one record-update step in `editor_core`, fed by the patches each transaction applies.
    It is written once, not per command, which avoids the prototype's per-command bookkeeping.
- **Overrides are differences, found by diff against the prefab when saving and marking** (the
  owner's default). Nothing is kept per edit. But:
  - an override equal to the new prefab value disappears at the next save, so R9 can't hold;
  - Details needs a changed marking rule (an amendment of ADR-0033 rule 15);
  - undo can't stay consistent across a prefab file that undo doesn't rewrite. Every prefab
    save and Apply would have to clear the open level's history.

### Module

- **Prefab code in `level`** (chosen, the owner's decision; spec Q4). A prefab document holds level records, and
  `loadLevel` must expand instances. With the code in one module there is no cycle and no new
  public record API.
- **A `prefab` module above `level`** (the owner's default). `loadLevel` would call back up into
  it, and the private record reader would become a public API.
- **A `prefab` module below `level`.** The reader and writer move down into it, and `level`
  keeps only an envelope.

### Derived ids

- **UUIDv5 applied recursively** (chosen): `derive(parent, name)` = SHA-1 over the parent id's 16
  bytes and the 16 bytes of the local id. The function is in `foundation` and is about a hundred
  lines.
  - No text form of keys and no namespace constant need freezing.
  - A nested instance's id falls out as its root's id.
  - SHA-1's collision weakness doesn't matter: ids aren't a security boundary, and duplicates are
    refused on load.
- **UUIDv5 over a fixed namespace and the key text** (spec Q3's draft): the same strength, but the
  key's text form becomes part of the file format.
- **UUIDv8 over XXH3-128:** the hash is already pinned, but it is tools-only and can't go into
  `foundation`.

### Link components

- **Transient components owned by `level`** (chosen). ADR-0017 rule 8 forbids EditorOnly types in
  a runtime module, and `UnresolvedComponents` sets the precedent. The Play In Editor copy carries
  them, and nothing in a game reads them.
- **EditorOnly components in `editor_core`.** The runtime `level` reader couldn't create them, so
  loading would need a callback into the editor.

## Decision

### Documents

1. **A prefab is an `.ithasset` asset document, format `ith.prefab`, version 1.** This follows
   ADR-0024 rule 5: every native asset except levels is `.ithasset`. Its `data` is
   `{"entities": [...]}`, which holds level records (ADR-0034 rules 2 and 3):
   - each record's `id` is the prefab entity id, in Outliner order, with the root first;
   - the root's transform is saved as the identity and it never has `ith::Disabled` (R2);
   - references point only inside the prefab (R3).
2. **The instance record** (completes ADR-0034 rule 5) is spec R6:
   - `id`: the instance id;
   - `prefab`: an `AssetRef`;
   - `components` and `editor`: the root's instance-own components (rule 7);
   - `overrides` and `editorOverrides`: record key to value, with `null` for `-` records;
   - `added`: full records; a top one carries a `parent` entity key, so it survives a missing
     prefab;
   - `removed`: entity keys.

   Record keys and `removed` are sorted bytewise, and empty members are left out.
3. **Level version.** A level is written as version 2 only when it holds an instance record; a
   level without one is still written as version 1 (spec R6).
   - Existing levels and the level tests keep their bytes.
   - The reader takes both versions, through a no-op 1→2 migration
     (`DocumentFormat{version = 2, minimumVersion = 1}`).
   - An older editor refuses only the files it can't read.

### Ids

4. **`Uuid::derive(const Uuid& parent, const Uuid& name)`** returns the RFC 9562 UUIDv5 of
   namespace `parent` and the 16 bytes of `name`. It is frozen, and its tests include the RFC's
   A.4 vector.
5. **Entity keys and ids** (spec R7, R55):
   - an inner entity's key chains prefab entity ids through nested instances;
   - a nested instance's root is keyed by its record id `q` in the enclosing prefab;
   - its entities are keyed `q/<id in Q>`;
   - the stable id of key `k1/…/kn` in instance `I` is `derive(…derive(I, k1)…, kn)`;
   - the root's id is `I`, and a nested root's id is therefore its instance id.

   A reference to an instance root survives a missing prefab.
6. **Duplicates fail validation.** A derived id equal to another id of the document is
   `level.duplicate_id` before anything is built (ADR-0034 rule 12).

### Records

7. **Instance-own data** (amends ADR-0015 rule 14, spec R5, C1): the root's `ith::ChildOf`,
   `ith::LocalTransform`, `ith::EditorLabel` and `ith::Disabled`. They are stored on the record
   and are never overrides.
8. **Records are the state of an instance.** One step in `editor_core` updates them after every
   apply of a transaction, from the patches that apply carried, by spec R9-R11 and R21:
   - leaves (R10): structs and fixed arrays are stepped into; everything else is a leaf,
     including math types, a whole optional and a whole vector (ADR-0033 rule 15);
   - a leaf left different from the prefab is recorded, and a leaf left equal is cleared;
   - an Add or Remove of a component gives `+` or `-`;
   - a Despawn of an inner entity gives a removed key;
   - a Spawn under an instance entity is an added entity.

   The records sit on the root's link component (rule 14), and are changed in the same
   transaction as the values, so undo restores them exactly. Keep Simulation Changes,
   commands and drags all go through this step.
9. **Records without a target** (spec R45, C3; amends ADR-0033 rule 15's reference to ADR-0015
   rule 10):
   - **unresolved:** a property or `+` record whose entity key, path or value no longer
     resolves. It is kept as raw JSON, written back, and removed only by Revert. It is a cook
     error;
   - **satisfied:** a `-` or removed-entity record with nothing left to remove. It does nothing
     and is not written again.
10. **Marks and the arrow** (spec R18, R19):
    - Details marks a row when a record path is a prefix of the row path, or the reverse.
    - On an inner entity, the row arrow reverts to the prefab, so the prefab's value is the
      default there (spec C7). Details' Reset to Default is in code; no ADR records it.
    - Plain entities and instance-own components keep Reset to Default.

### Templates and building

11. **`ith::PrefabTemplate`** is a prefab read once, flattened and immutable:
    - nested instances expanded, with their records applied (innermost first, outer wins, R8);
    - per entity: its key, its parent index and its components as `OwnedValue`s, with `Entity`
      values as template-index placeholders;
    - EditorOnly values kept apart.

    It is shared through `std::shared_ptr<const PrefabTemplate>` and safe to read from any
    thread. It is not a scratch `World`, because worlds are limited to 255.
12. **Building a template** takes the document text and a **prefab source**: a function pointer
    and context that return a nested prefab's template. The caller owns files and caching.
    - A function lists the prefab ids that a document references, so that callers read those
      files first, on the background lane.
    - These leave a placeholder instead of failing: `prefab.cycle`, naming the chain;
      `prefab.too_deep` past 16 levels (R33); a missing or invalid nested prefab.
13. **Building an instance** copies the template values, then applies the records to the copies
    in R4's order. It then spawns the final values in one step, so hooks run once:
    - `loadLevel`'s build step when loading a level;
    - one `World::applyPatches` for editor commands;
    - `Commands` for game spawns (rule 20).

    An added entity whose id equals a prefab entity id replaces that entity and its subtree
    (R57).
14. **Two Transient components in `level`** link entities to their prefab:
    - `ith::PrefabInstance`, on each outermost root: the prefab id, the records, the removed keys,
      and a missing prefab's raw record;
    - `ith::PrefabMember`, on every built entity: its entity key.

    `loadLevel` adds them only when `LevelLoadOptions` asks (the editor). Runtime loads give
    plain entities with derived ids.
15. **A missing or unbuildable prefab** is one placeholder entity (R47): the instance id, the
    instance-own data and the whole record kept verbatim. References into its inner entities
    load as null with `level.unknown_reference` (ADR-0034 rule 8).

### Rebuilds and history

16. **An instance always shows its saved prefab plus its records.**
    - **When it is rebuilt:** after a prefab file changes (save, Apply, delete, Rescan; R43) in
      every open document, and after an undo or redo touches it (R44).
    - **How:** template plus records gives the wanted state, which is diffed against the world
      into one `applyPatches` outside the history. The document doesn't become dirty.
    - Surviving entities keep their handles.
    - An added entity whose parent is gone moves under the root and keeps its `LocalTransform`
      value, with a warning (R46).
    - **Test:** a rebuild must equal saving the level and loading it again.
17. **Histories survive prefab updates** (amends ADR-0037 rule 10). One exception: an undo entry
    that names an entity the update removed no longer applies.
    - Today `Transactions::replay` asserts on such an entry, and in builds without asserts it
      clears the history.
    - The prefab update must make that case a reported `editor.undo.failed` that clears the
      history. Without that, rebuilds break the assert's precondition "the world changed outside
      the transactions".
18. **Play In Editor** (spec R52-R54):
    - every `ith.prefab.*` command except queries is refused while playing, saving included;
    - a content operation during play (delete, rename, Rescan) updates the open documents at
      Stop;
    - the play world is never rebuilt.

### Editor operations

19. **Commands** are those of spec 3.21, in `editor_core`.
    - **Create and Apply replace `StableId`s in place**, so handles and the references held in
      the world stay valid. Each entity's new id goes in the first `apply` of the transaction
      that touches that entity. The command then selects the new ids (scratch result above).
    - Prefab files are written durably and synchronously before any world change. They are
      never undone (ADR-0049 rule 2).
    - Apply targets the outermost prefab (R27).

### Runtime spawning

20. **`spawnPrefab(Commands&, const PrefabTemplate&, transform, parent)`** records a spawn and
    returns the reserved root handle (ADR-0016 rule 11). `Commands` gains a type-erased spawn of
    `OwnedValue`s. Game spawns get **no `StableId`** and no link components, so they cost no
    hashing or lookup entries (amends ADR-0032 rule 7, which named prefab instantiation among
    the id-assigning paths). Loading a prefab by `AssetRef` waits for the runtime asset manager.

### Module

21. **The prefab code is in `level`**, which becomes the module for entity documents and gains a
    dependency on `assets`. It holds documents, templates, the prefab source, building,
    records, the link components and `spawnPrefab`.
    - `kPrefabFormat` is in its own header, so the asset database scan needs no ECS.
    - The commands, the record-update step, the template cache and rebuilds are in
      `editor_core`.

### Performance (lowest tier, ADR-0005)

22. **Spawning and loading never parse.**
    - Templates are built once per prefab per load (in the editor, once until the file changes).
    - A spawn copies values, remapping only types with `containsEntities`.
    - Derived ids cost one SHA-1 of 32 bytes per inner entity, in levels and the editor only.
    - Budgets, targets until the first benchmark confirms them: spec 4.10 (requirements 56-59), plus
      1,000 spawns of a 10-entity prefab at most 1.5× the same entities spawned through typed
      `Commands`.

### Play In Editor and cooking

23. `copyWorld` copies the Transient link components, and nothing in the play world reads them. Keep Simulation Changes skips Transient components (ADR-0033 rule 16). Its values
    become records through rule 8.
24. **The cooker flattens instances** into ordinary entities with derived ids, dropping `editor`
    and `editorOverrides`. Spawnable prefabs are cooked as binary templates. These are cook
    errors:
    - a missing prefab;
    - an unresolved record;
    - a cycle;
    - an unresolved component.

    The binary forms are defined with the cooker (ADR-0034 rule 10).

### Deferred to a follow-on ADR, before slices 3 and 4

25. These spec parts are editor integration and are not decided here:
    - several documents and the active document (spec R36, R37; ADR-0037 rule 14 and rule 10's
      per-document history, C4);
    - the prefab tab, its docking and viewports (R38-R41; ADR-0040 rule 7, ADR-0042 rules 1, 3
      and 4, C9);
    - the Content Browser additions (3.20; ADR-0049, C6).

    Until then, prefabs are edited by Create and Apply from the level.

## Consequences

- **Easier:**
  - Levels store only references and records.
  - Prefab changes reach every instance at once, and histories survive them.
  - Details marks are prefix tests, as ADR-0033 rule 15 accepted.
  - At run time, instances are plain entities; cooked games never build level prefabs.
- **Harder:**
  - Every transaction that touches an instance runs the record-update step.
  - Undo and redo of instance edits trigger a rebuild.
  - An undo entry that names a removed prefab entity clears the history.
  - Reparenting and reordering prefab entities need Unpack in v1 (R24, R25).
  - `level` grows.
  - The id function can never change.
- **Follow-up work:**
  - `Uuid::derive` with SHA-1 and the RFC vector;
  - the type-erased `Commands` spawn;
  - in `level`: the shared record code, templates, instance records, v2 with its migration, the
    link components and `spawnPrefab`;
  - scanning `ith.prefab`;
  - in `editor_core`: the record-update step, rebuilds, the commands, the marks, and the
    reported undo failure of rule 17;
  - a fuzz target;
  - a prefab guide;
  - the benchmarks;
  - the follow-on ADR of rule 25.

  The tests are the spec's section 4, plus a rebuild equal to save and reload, and the scratch
  `StableId` cases above.
- **Decided here from accepted ADRs or the spec, not owner questions:**
  - `.ithasset` (ADR-0024 rule 5);
  - the id function (spec Q3; `foundation` takes no dependency);
  - the root's enabled state is instance-own (spec Q5, ADR-0015 rule 14's placement);
  - Apply targets the outermost prefab in slice 1 (spec Q6);
  - several roots get a new root at the primary's position (spec Q9);
  - no new chords (spec Q10);
  - synchronous prefab writes (spec Q11; prefabs are small and the commands need the result);
  - the level version rule (rule 3);
  - refusing prefab commands during play (rule 18).
- **Owner's answers at acceptance (2026-12-23):**
  1. Overrides are records kept by each edit; histories survive prefab saves (spec Q2).
  2. The prefab code lives in `level` (spec Q4).
  3. Slice 1 is the spec's section 1 (spec Q1).
  4. Picking drills down from the instance root (spec Q7).
  5. References into a placeholder's inner entities are written as nil with a warning (spec Q8).
  6. The performance budgets of rule 22 are targets until the first benchmark (spec Q12).

  The rest follows the engineer's recommendation, accepted by the owner.
- **Revisit when:**
  - content needs reordering or reparenting inside instances;
  - the record update or rebuilds show in profiles;
  - the runtime asset manager lands;
  - networking needs ids on runtime spawns;
  - the open-world ADR splits levels.
