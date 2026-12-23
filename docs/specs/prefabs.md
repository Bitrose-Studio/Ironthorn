# Spec: Prefabs

- **Status:** Accepted by the owner on 2026-12-23. The binding rules are
  [ADR-0015](../decisions/0015-asset-identity-and-reimport.md) rules 13 to 17 and
  [ADR-0061](../decisions/0061-prefab-assets-instances-and-overrides.md), which records the engine
  design and the owner's answers (section 6). Several documents and the active document (R36, R37),
  the prefab tab (R38 to R41) and the Content Browser additions (3.20) also need the follow-on ADR
  that ADR-0061 rule 25 names, before they are built
- **Date:** 2026-12-23
- **Builds on:** [ADR-0003](../decisions/0003-clean-room.md) (clean room),
  [ADR-0004](../decisions/0004-modules-and-layering.md) (layers),
  [ADR-0005](../decisions/0005-reference-hardware.md) (Low tier),
  [ADR-0008](../decisions/0008-editor-familiar-to-unreal-developers.md) (familiar workflow),
  [ADR-0014](../decisions/0014-ecs-storage-and-world.md) rule 15 (prefabs are not an ECS feature),
  [ADR-0015](../decisions/0015-asset-identity-and-reimport.md) rules 4, 12, 13 to 17 and 20,
  [ADR-0016](../decisions/0016-gameplay-model-on-the-ecs.md) rule 11 (spawning uses prefabs),
  [ADR-0017](../decisions/0017-runtime-and-editor-separation.md) rules 8, 10 and 13,
  [ADR-0024](../decisions/0024-asset-document-envelope-and-extension.md) (`.ithasset`),
  [ADR-0032](../decisions/0032-entity-references-stable-ids-and-world-copy.md) (stable ids, the
  entity walker),
  [ADR-0033](../decisions/0033-reflection-property-paths-and-patches.md) (paths, patches, override
  records, rule 15),
  [ADR-0034](../decisions/0034-level-documents.md) (level records, rule 5),
  [ADR-0037](../decisions/0037-editor-commands-transactions-selection-and-automation.md) (commands,
  transactions, selection, automation),
  [ADR-0040](../decisions/0040-editor-docking-panels-and-layouts.md) (panels, layouts, rule 7's
  documents),
  [ADR-0042](../decisions/0042-editor-viewport.md) (viewport instances and cameras),
  [ADR-0041](../decisions/0041-editor-amendments-after-outliner-and-details.md) (selection holds
  entities only),
  [ADR-0049](../decisions/0049-editor-content-browser-v1.md) and the
  [Content Browser spec](content-browser.md),
  [ADR-0053](../decisions/0053-play-in-editor-and-simulate.md) and the
  [Play In Editor spec](play-in-editor.md),
  [ADR-0059](../decisions/0059-prefabs-follow-the-p2-exit-gate.md) (prefabs come first after P2),
  [ADR-0060](../decisions/0060-editor-gesture-checks-and-menu-commands-as-built.md) (`canInvoke`,
  prompts, menus)

This is a clean-room behavioural spec (ADR-0003). It was written from public documentation; the
sources are listed at the end. The implementation is built from this spec and Ironthorn's
architecture, never from another engine's code.

Each choice is a numbered **rule** (R1 to R58), so reviews and ADRs can name it. Bullets without a
number in section 3 are rules too, cited by their section (for example "3.7").

## 1. Purpose and scope

A level is built from repeated groups of entities: a street lamp with its light, a door with its
frame and trigger. A **prefab** is such a group saved once as an asset. Each **instance** of it in
a level shows the prefab's current state plus the instance's own **overrides**, so a change to the
prefab reaches every instance that hasn't overridden it. The user can push an instance's
overrides into the prefab (**Apply**), drop them (**Revert**, **Revert all**), or cut the link
(**Unpack**). Prefabs can contain instances of other prefabs.

### In scope (P3 slice 1)

The owner accepted this boundary on 2026-12-23 (section 6, Q1).

- The prefab asset (`ith.prefab`) and instance records in levels (ADR-0034 rule 5).
- Create Prefab from a selection; placing instances by command, by dragging from the Content
  Browser and from its context menu.
- The Outliner and Details markings, the per-property revert arrow, the instance bar with Apply,
  Revert all and the list of overrides.
- Apply (all, or chosen overrides), Revert (all, or chosen overrides), Unpack.
- Editing an instance's inner entities: what becomes an override and what is refused.
- Nested prefabs, with Apply into the outermost prefab only.
- The prefab tab: opening, editing, saving, and the update of every open document.
- Unresolved overrides, missing and broken prefabs.
- Undo and redo of every action; Play In Editor with instances.
- `ith.prefab.*` commands and queries, all scriptable headless.

### Out of scope (deferred)

| Deferred | Why, or where it goes |
|---|---|
| Prefab variants (a prefab based on another, like Godot's inherited scenes) | A second kind of base; nesting covers composition first |
| Apply into an inner prefab (a choice of target) | R27: the outermost only; open the inner prefab's tab instead (Q6) |
| Editing a prefab in context (the level shown around it) | Its own tab is simpler and enough (R36) |
| Live update of instances from unsaved prefab edits | Instances follow the saved prefab (R42) |
| Replacing an instance's prefab, with or without its overrides | Not needed to author levels; later |
| Runtime spawning of prefabs and the cooked prefab format | ADR-0016 rule 11, with the cooker |
| Overrides of single elements in a `std::vector` | ADR-0033 rule 15: the whole vector |
| Reordering a prefab's entities inside an instance; added entities between prefab siblings | R25 keeps prefab order fixed |
| Reloading prefabs changed outside the editor | No file watcher yet (ADR-0035 rule 9); reopen the level or the tab |
| A remap UI for broken references; replacing references on delete | ADR-0015 rules 7 and 20, later |
| Creating an empty prefab from the Content Browser; Save As for a prefab | Create Prefab and Duplicate cover them |
| Pivot choices for Create Prefab | R12 uses the primary entity's position |
| Thumbnails of prefabs | No asset previews yet |
| Several levels open at once | ADR-0037 rule 14: one level |
| Component selection in Details | ADR-0041 item 1 |
| Merging an instance into one optimized mesh | A renderer feature, not a prefab one |
| Default key chords for prefab commands | Q10 |

## 2. Concepts and terminology

| Ironthorn name | What it is |
|---|---|
| **Prefab** | An engine-native asset (`.ithasset`, format `ith.prefab`) holding a group of entities with exactly one root |
| **Prefab entity id** | The id of an entity inside its prefab, unique in that prefab (ADR-0015 rule 13) |
| **Instance** | The entities a level (or another prefab) gets from one prefab, built from the prefab's saved state and the instance's records |
| **Instance root** | The entity built from the prefab's root. Its stable id is the **instance id** |
| **Inner entity** | Any entity of an instance other than its root that comes from the prefab (not an added entity) |
| **Outermost instance** | An instance that is not inside another instance of the same document. Its record holds every override made in that document, nested ones included |
| **Nested instance** | An instance inside a prefab; inside a level it is part of the outermost instance around it |
| **Entity key** | How an override names an entity: a prefab entity id, or ids joined by `/` through nested instances (ADR-0033 rule 15) |
| **Derived id** | The stable id an inner entity gets in a level: a fixed function of the instance id and its entity key (R7) |
| **Instance-own data** | What belongs to the placement and is never an override: the instance root's parent, transform, label and enabled state (R5) |
| **Inherited value** | What an inner entity has where nothing is overridden: the prefab's value |
| **Override** | A record on the outermost instance that replaces inherited data: a property value, an added or removed component, an added or removed entity |
| **Override key** | The record's key: `<entity key>:<component path>`, `<entity key>:+<type>` or `<entity key>:-<type>` (ADR-0033 rule 15); added and removed entities are listed by id |
| **Added entity** | An entity placed under an instance's entity in the level; a plain entity stored in full in the instance record |
| **Removed entity** | A prefab entity the instance doesn't have, stored by entity key |
| **Unresolved override** | A record whose target no longer exists in the prefab, or whose value no longer reads; kept and reported (R45) |
| **Placeholder** | The entity an instance becomes when its prefab can't be built (R47) |
| **Apply** | Write an instance's overrides into its prefab asset |
| **Revert**, **Revert all** | Drop chosen overrides, or all of them, so the inherited values return |
| **Unpack** | Turn an instance into plain entities with the values it shows |
| **Document** | What the editor edits: the open level, or one open prefab. Each has its own world, history, selection and dirty state |
| **Prefab tab** | The dock tab in which one prefab document is edited |
| **Active document** | The document the Outliner, Details, Undo, Redo and Save act on (R37) |
| **Instance bar** | The strip at the top of Details for an instance: its prefab, its overrides and the instance commands |

"Prefab", "instance", "override", "Apply", "Revert all" and "Unpack" are generic editor vocabulary
(ADR-0008 rule 3). "Actor" stays the editor's word for an entity with a transform.

### 2.1 How engines differ, and what Ironthorn picks

From the pages listed in section 7. Where those pages say nothing, the cell says "not covered".

| Topic | Unity prefabs | Unreal Level Instances and Blueprints | Godot scene instances | Ironthorn | Why |
|---|---|---|---|---|---|
| Per-instance overrides | Yes; Apply and Revert per override, for a selection, or for all | Level Instances: none, an edit changes every instance. Details resets a changed property to its default | Per property, with a revert button; inherited scenes the same. Applying back: not covered | Yes, with Apply and Revert, and a reset arrow per property | ADR-0015 rule 16 |
| Root placement | Root position and rotation are never overrides | not covered | not covered | The root's whole transform, label, parent and enabled state are instance-own (R5) | ADR-0015 rule 14 stores the root's transform with the instance |
| Removing a prefab child from an instance | The 2022.3 manual refuses it; since 2022.2 it can be recorded as an override | Not per instance | Nodes from the base can't be removed in an inherited scene | A removed-entity override (R21) | ADR-0015 rule 14 already lists removed entities |
| Reparenting a prefab child | Refused | Not per instance | not covered | Refused (R24) | Keeps keys and order stable; Unpack is the way out |
| Collections | Overrides by position, which can shift | The whole array (ADR-0033's prior art) | not covered | The whole `std::vector` | ADR-0033 rule 15 |
| Creating from several selected objects | One prefab per selected object | One Level Instance from many actors, with a pivot choice; one Blueprint from a selection | not covered | One prefab; several roots get a new root (R12) | One asset per gesture, as Level Instances do |
| Editing the asset | Prefab Mode in isolation or in context, auto save | Edit in place, then Save or Cancel | Saving the scene updates its instances | Its own tab, explicit Save (R36 to R42) | ADR-0015 rule 16 |
| Nested Apply target | A choice: the nested asset or the outer one | n/a | n/a | The outermost prefab only (R27) | One predictable target in slice 1 (Q6) |
| Unpack | Unpack one level, or Unpack Completely | Break, with a depth | not covered | One level, or `completely` (R31) | The two common needs |

## 3. Behaviour

### 3.1 The prefab asset

- **R1. Format.** A prefab is an `.ithasset` file with the envelope `{"format": "ith.prefab",
  "version": 1, "id": <asset id>, "data": {"entities": [...]}}` (ADR-0010, ADR-0024). Its records
  are level records (ADR-0034 rules 2 and 3) whose `id` is the prefab entity id, in Outliner order,
  the root first. A nested instance is an instance record (R6) inside it. The same prefab always
  gives the same bytes (ADR-0034 rule 9).
- **R2. One root.** Exactly one record has no parent. The root's transform is saved as the identity
  and the root never has `ith::Disabled`, because every instance supplies both (R5).
- **R3. Self-contained.** References inside a prefab point only at its own entities. A reference to
  anything else is saved as the nil id (R13).

### 3.2 Instances

- **R4. Built from the saved prefab.** An instance is built from the prefab's **saved** file; then
  its records apply in this order: removed entities, removed components, added components,
  property overrides, added entities (ADR-0015 rule 14). So every change to the prefab reaches
  every value the instance doesn't override.
- **R5. Instance-own data.** The instance root's `ith::ChildOf`, `ith::LocalTransform` (all of it),
  `ith::EditorLabel` and `ith::Disabled` belong to the placement. They are stored in the instance
  record, are never overrides and are never applied. A new instance is labelled with the prefab's
  asset name. This reads ADR-0034 rule 5's "the instance root's components" as these four (section
  6, C1). Only the outermost instance has instance-own data: a nested instance's root data belongs
  to the prefab around it and is overridden like any property (R32).
- **R6. The record in a level** (completes ADR-0034 rule 5) is an entry of the `entities` array
  with:
  - `id`: the instance id;
  - `prefab`: an `AssetRef`, written `{"asset": <id>}` like every asset reference;
  - `components` and `editor`: only the instance-own components of R5;
  - `overrides`: an object from override key to value; a `-` key's value is null;
  - `editorOverrides`: the same, for records on EditorOnly component types (an inner entity's
    `ith::EditorLabel.name`, an added or removed editor-only component). They are kept apart, as
    ADR-0034 rule 2 keeps the `editor` section, so the cooker drops them without knowing their
    types and a player build never sees them as unresolved;
  - `added`: the added entities as records, in order; each one directly under an instance entity
    has a `parent` entity key (the instance id for the root), and the entities below it are
    ordinary records;
  - `removed`: entity keys.

  Empty members are left out, so an instance without overrides takes a few lines. A level with
  instance records is written as `ith.level` version 2 (ADR-0034 rule 5); a level without any is
  still written as version 1, so existing levels don't change on their next save.
- **R55. Keys of nested entities.** A nested instance's root is keyed by its own entity id in the
  enclosing prefab (`<q>`); an entity inside it by `<q>/<entity id in Q>`, and so on down.
- **R56. References inside an instance.** On build, a prefab's references to its own entities point
  at the instance's entities (their derived ids). When an instance is duplicated, record values and
  added entities that refer to entities of the instance are mapped to the copy's entities, so the
  copy refers to itself, not to the original.
- **R57. An added entity can take a prefab entity's place.** An added entity whose id equals the id
  of an entity of the instance's prefab replaces that entity and its subtree, which aren't built.
  This is what an Apply of an added entity leaves when the level isn't saved afterwards, and what
  its undo restores (R26, 3.18); the load logs `prefab.superseded` once per instance as info.
- **R7. Derived ids.** An inner entity's stable id is a fixed, documented function of the instance
  id and its entity key, the same on every platform and in every version, since levels store
  references to these ids. Nested entities use the chained key, so ids stay unique per level
  (ADR-0015 rule 14). The function is ADR-0061 rules 4 and 5: the RFC 9562 UUIDv5 applied once
  per key segment, `derive(…derive(instance id, k1)…, kn)`. An added entity keeps its own id.
- **R8. Precedence.** For an entity inside nested instances, the innermost prefab's value comes
  first, then each enclosing prefab's records, then the level's record: the outer wins.

### 3.3 What an override is

In Unity an edit on an instance is an override until it is reverted; Unreal finds overridden
properties by comparing them with the archetype (ADR-0033's prior art); Godot keeps the values set
on an instance. Ironthorn records edits, with one cleaning rule.

- **R9. An override is a recorded edit.** An edit of an inner entity (any command, a Details drag, a
  gizmo drag, Keep Simulation Changes) records an override for each **leaf** it leaves different
  from the inherited value, and removes the override of each leaf it leaves equal to it. So setting
  a value back to the prefab's by hand clears the mark, and no invisible overrides exist. A later
  change of the prefab never adds or removes records: an override keeps its value even when the
  prefab comes to the same value.
- **R10. Leaves.** Scalars, strings, enums, `Entity`, asset references, math types (vectors,
  quaternions, matrices), a whole `std::optional` and a whole `std::vector` (ADR-0033 rule 15) are
  leaves; structs and fixed arrays are stepped into. Editing one field of a `Vec3` overrides the
  whole `Vec3`.
- **R11. Components.**
  - Adding a component the prefab entity lacks records `+<type>` with its whole value; later edits
    of that component change the stored value, not separate records.
  - Removing an inherited component records `-<type>` and drops the property overrides inside it.
    Removing a component that a `+` added drops the `+` record.
  - Adding back a component the instance removed drops the `-` record and records the leaves that
    differ from the prefab's value (R9).
  - `add_component` of a type the entity already has replaces the value, recorded as property
    overrides (R9).

### 3.4 Creating a prefab

- **R12. From the selection.** `ith.prefab.create` takes the selected entities whose ancestors
  aren't selected too (the **selected roots**), each with its whole subtree.
  - **One selected root** becomes the prefab's root.
  - **Several** get a new root entity, labelled with the prefab's name, placed under the primary
    entity's parent just before it, at the primary entity's world position, with no rotation and
    unit scale. The selected roots are attached to it, keeping their world placement (ADR-0031).
  - Selected whole instances become nested instances, with their records.
  - An inner entity can't be taken out of its instance (R24): a selection holding one, other than
    as part of a whole instance, is refused with `editor.prefab.restructure`.
- **R13. References that leave the selection.** An `Entity` value that points outside the new
  prefab is saved as nil in the prefab. The instance keeps the reference as an override, so the
  level is unchanged. The result lists each one, with a `prefab.external_reference` warning.
- **R14. Where it is saved.** At the content path given. A gesture asks through a **Create Prefab**
  dialog: Name (default: the primary entity's label) and Folder (default `Content/Prefabs`, made
  when missing), checked as the user types with the Content Browser's name rule (content spec
  3.8). A taken name is refused with `editor.content.exists`; replacing an existing prefab is
  deferred.
- **R15. The selection becomes an instance**, in one undo entry "Create Prefab":
  - the prefab entity ids are the selected entities' stable ids (the new root's is `id`, or
    random), so a script makes the same file every run;
  - the root keeps its stable id, which becomes the instance id; every other entity gets its
    derived id (R7); references to it in the level follow, since in the world they are handles;
  - instance-own data comes from the root (R5); every other value equals the prefab's, except R13's
    references, which are overrides;
  - the instance root is selected.

  The prefab file is written durably first and registered in the asset database at once (as a new
  level's first save is), so a `place` by its id in the same script works; a failed write changes
  nothing.

### 3.5 Placing an instance

- **R16. `ith.prefab.place`** builds an instance in the active document, in one undo entry "Place
  Prefab", and selects its root.
  - **By default:** a root 2 m in front of the active document's camera along its view, at y = 0,
    with no rotation and unit scale (where Add Shape puts a shape, with the root on the floor). The
    level's camera is `ith.viewport.1`'s; a prefab document's is its tab's (R38). Add Shape and the
    Place menu follow the same rule in a prefab tab.
  - **Dropped from the Content Browser onto a viewport:** where the pointer's ray meets y = 0 within
    100 m, else 2 m along the ray.
  - **Dropped onto an Outliner row:** a child of that row's entity, at its origin; onto an inner
    entity's row the instance becomes an added entity of that instance (R23). **Onto empty
    Outliner space:** a root at the default place.
  - **The Content Browser's Place in Level:** the default place.
  - A prefab that can't be built is refused with `editor.prefab.missing` and the reason; a new
    placement never makes a placeholder.
  - Placing a prefab into its own tab, or into a prefab it contains, is refused (R34).

### 3.6 Selecting and picking

- **R17. Picking drills down.** A click in a viewport on an entity of an instance selects the
  outermost instance root. When that root, or a nested root on the way to the hit entity, is
  already selected, the click selects one step deeper: the next nested root, else the hit entity.
  Ctrl and Shift apply to that target as usual. So moving a whole instance, the common action, never
  overrides a part by accident. This is Ironthorn's choice (Q7).
- The Outliner selects any row directly. The selection still holds stable ids only (ADR-0041).

### 3.7 The Outliner

- An instance root shows the `package` icon; inner entities keep their own icons. The labels of an
  instance's root and inner entities, nested ones included, are in the theme's `prefab` colour.
- An added entity is drawn in the normal colour with a `plus` mark after its label, and the tooltip
  "Added to this instance".
- A placeholder shows `package-x` and its label in the `warning` colour, with the reason as its
  tooltip.
- A new instance's row starts collapsed. Removed entities aren't shown; the instance bar lists them.
- On inner rows, rename works (R22); dragging one shows "not allowed" with the reason; dropping
  entities onto one adds them (R23).
- The context menu gains **Create Prefab…** (any selection) and, on an instance's rows, **Open
  Prefab**, **Apply All**, **Revert All**, **Unpack** and **Unpack Completely**.
- The top row names the active document: the map icon and the level's name, or `package` and the
  prefab's name.

### 3.8 Details

- **The instance bar** shows when every selected entity belongs to an instance:
  - **One outermost instance:** `package` and the prefab's name (its content path as the tooltip),
    "<n> overrides" (and "<u> unresolved" in the `warning` colour when there are any), **Open
    Prefab**, **Apply All**, **Revert All** and **Overrides ▾**.
  - **Overrides ▾** lists every record of the instance: the entity's label, then the property
    path, "Added Light", "Removed Light", "Added entity <label>" or "Removed entity <label>". Each
    row has **Apply** and **Revert**. An unresolved row has a warning icon, Apply disabled with the
    reason, and Revert labelled **Remove**.
  - **Several instances:** "<n> instances", Revert All, and Apply All disabled with "Select one
    instance to apply".
  - **A placeholder:** "Prefab missing" with the reason, every button disabled with it.
- **R18. Marked properties.** A property row of an inner entity is marked when an override covers
  it (the override's path is a prefix of the row's) or lies inside it (the row's path is a prefix
  of the override's), so struct rows and component headers show that something below is
  overridden. The mark is a 2-pixel bar in the theme's `override` colour at the row's left edge and
  the name in SemiBold.
- **R19. One arrow per row.**
  - **On an inner entity** the row's arrow (`rotate-ccw`) means "revert to the prefab's value". It
    shows only on a marked row, reverts every override at or below the row (`ith.prefab.revert`
    with those keys), and its tooltip shows the prefab's value. Reset to Default isn't offered
    there: for an inner entity the prefab's value is the default.
  - **On plain entities and instance-own components** it stays Reset to Default, as today.
  - `ith.entity.reset_property` keeps its meaning (the type's default); on an inner entity it is an
    ordinary edit (R9).
- **Added and removed components.** An added component's header has a `plus` badge and an arrow
  that removes it. A removed component is a dimmed, closed header "<Type> (removed)" with a `minus`
  badge and an arrow that restores it; it has no fields.
- **The row's context menu**, on a marked row of one instance: **Apply to Prefab** and **Revert to
  Prefab**.
- **R20. Multi-selection.** A row is marked when it is marked on any selected entity; differing
  values show "Multiple Values" as today. An edit writes the value to every selected entity, each
  recording or clearing its own overrides (R9). The arrow shows when it applies to any selected
  entity and does, per entity, what R19 says, in one undo entry.

### 3.9 Editing an instance

Every existing command, on an instance in a level and on a nested instance in a prefab tab:

| Command | On the instance root | On an inner entity | On an added entity |
|---|---|---|---|
| `set_property`, `insert_element`, `erase_element`, Details and gizmo drags | Instance-own components: a plain edit. Others: override (R9) | Override (R9); a vector edit overrides the whole vector | Plain edit, stored in the record |
| `add_component`, `remove_component` | Override (R11); instance-own types as today | Override (R11) | Plain |
| `set_enabled` | Instance-own (R5) | Override `+ith::Disabled` or `-ith::Disabled` | Plain |
| `ith.edit.rename` | Instance-own label | **R22.** Override of `ith::EditorLabel.name` | Plain |
| `ith.edit.delete` | Removes the instance; its added entities are detached in place, as Delete does today | **R21.** Removes the entity **with its prefab subtree**, recorded as one removed entity; the subtree's overrides are dropped; added entities below are detached in place | Plain |
| `ith.edit.delete_with_children` | Removes the instance with its added entities | Removes it with its whole subtree, added entities included | Plain |
| `ith.edit.duplicate` | A new instance with equal records (added entities get new ids, R56), right after it | The copy is an added entity after the parent's last child; as today, its children are copied only when they are selected too | A plain copy, also added |
| `attach` of **other** entities under it; `ith.entity.create` with it as parent | **R23.** They become added entities of the instance, with their subtrees | Same (R23) | Plain |
| `attach`, `detach`, `move_before` **of** it | Instance-own: allowed | **R24.** Refused with `editor.prefab.restructure`: "An entity of a prefab instance stays in place; unpack the instance or edit the prefab" | **R25.** Allowed. Added entities come after the prefab children of their parent and reorder among themselves; moved out of the instance, one becomes a plain entity |
| Keep Simulation Changes | Instance-own values kept as today | Kept values become overrides (R9) | Plain |

- Plain Delete takes an inner entity's prefab subtree with it because detaching prefab children
  would move them (R24).
- An inner entity of one instance can't be attached into another instance (R24).
- A removed entity comes back by reverting its record (R29), with inherited state; undoing the
  delete brings back its overrides too.

### 3.10 Apply

- **R26. `ith.prefab.apply {id?, overrides?}`** writes records of one outermost instance into its
  prefab: all of them, or the listed keys. `id` is any entity of the instance; without it, the
  primary selection's.
  - **What goes in:** a property override sets the prefab entity's value; `+` adds and `-` removes
    the component; a removed entity is removed from the prefab with its subtree; an added entity
    becomes a prefab entity (its stable id as prefab entity id) with its subtree, and an added
    instance becomes a nested instance.
  - **Refused, all or nothing,** listing each offending key, when:
    - a record is unresolved (`editor.prefab.unresolved`);
    - a value refers to an entity outside the instance, or to an added entity not applied with it
      (`editor.prefab.external_reference`). Unity likewise can't apply references to scene objects;
    - an added instance's prefab contains this prefab (R34);
    - the instance is a placeholder (`editor.prefab.missing`);
    - the prefab is open in a tab with unsaved changes (`editor.prefab.unsaved`: "Save or close the
      prefab's tab first"; section 6, C5).
  - **Then, in order:** the prefab file is written durably; an open, clean tab of the prefab
    reloads (its history is cleared, as a reopened level's is); the applied records are dropped from
    the instance in one undo entry "Apply to Prefab"; every open document updates its instances
    (R43). An added entity that went into the prefab takes its derived id in this instance.
  - **R58. Apply writes two files at different times:** the prefab at once, the level only when
    it is saved. If the level is closed without saving, or the Apply is undone, the level's records
    meet a prefab that already has their values, and nothing is lost or shown twice:
    - a property or `+` record keeps its value: the instance looks the same and stays marked until
      a Revert or another Apply;
    - a `-` or removed-entity record finds nothing to remove: it is satisfied (R45);
    - an added entity takes the place of the prefab's copy of itself (R57).
- **R27. Nested target.** Apply always writes into the **outermost** instance's prefab. An override
  of a nested entity becomes that prefab's record on its nested instance, its key shortened by the
  outer segment. To change the inner prefab itself, open its tab (Open Prefab on a nested entity
  opens the nearest prefab, R38) and edit or Apply there (Q6).

### 3.11 Revert and Revert all

- **R28. `ith.prefab.revert {ids?, overrides?}`** drops records in one undo entry "Revert": the
  listed keys of one instance, or every record of each given instance (Revert all). Without `ids`,
  the instances of the selection.
- **R29. What comes back:** a property's inherited value; for `+`, the component is removed; for
  `-`, the prefab's component returns; a removed entity returns with its prefab subtree and
  inherited values; an added entity is deleted with its subtree; an unresolved record is just
  dropped. Revert all leaves instance-own data alone (R5).

### 3.12 Unpack

- **R30. `ith.prefab.unpack {ids?, completely?}`** turns outermost instances into plain entities
  with the values they show, in one undo entry "Unpack". Stable ids, hierarchy, order and
  references don't change; added entities become plain children; the root keeps its instance-own
  data as plain components.
- **R31. One level by default.** Nested instances become outermost instances of their own prefabs,
  taking the records that addressed them (keys shortened by one segment). With `completely: true`
  every level is unpacked.
- Unresolved records can't apply to plain entities: they are dropped, listed in the result and
  logged as warnings; undo brings them back.
- Refused on an instance nested inside another (`editor.prefab.restructure`: unpack the outer one
  first) and on a placeholder (`editor.prefab.missing`).

### 3.13 Nested prefabs

- **R32.** In prefab P's tab, placing prefab Q makes a nested instance whose record is in P's file;
  edits of Q's entities there are P's records. In a level instance of P, edits of Q's entities are
  the level record's, keyed through Q's instance (`<id of Q's root in P>/<entity id in Q>`), and
  the nested root's transform, label and enabled state are ordinary overrides there (R5).
- Details marks only the active document's records: values P sets on its Q instance show as
  inherited in the level.
- **R33. Depth.** Nesting is limited to 16 levels. A deeper prefab isn't built: its instance is a
  placeholder with `prefab.too_deep`.

### 3.14 Self-containment

- **R34.** A prefab never contains itself, directly or through other prefabs (ADR-0015 rule 15).
  Placing P into P's tab or into the tab of a prefab P contains, and applying an added instance that
  would close such a loop, are refused with `editor.prefab.cycle`, naming the chain ("Door contains
  Frame contains Door"). The check reads each prefab's open tab when it has one, else its saved
  file.
- **R35.** A file that contains itself anyway (edited by hand, merged) isn't built: the instance
  where the loop closes is a placeholder with `prefab.cycle`, and loading never recurses forever.

### 3.15 Documents and the prefab tab

ADR-0037 rule 14 has one document. Prefab tabs need more (section 6, C4).

- **R36. Documents.** The editor holds the open level and any number of open prefabs, at most one
  document per prefab asset. Each has its own world, history (each with ADR-0037 rule 9's limits),
  selection and dirty state. Several levels are still not supported.
- **R37. The active document** is the one whose viewport or prefab tab last got a mouse press, or
  the one `ith.document.activate` names. The Outliner and Details show it; Undo, Redo, Save,
  Delete, Duplicate and every `ith.entity.*`, `ith.edit.*` and `ith.prefab.*` command act on it.
  Its name is in the Outliner's top row, the status bar and the window title.
- **R38. Opening.** Double-click or Enter on a prefab in the Content Browser; Open Prefab in the
  instance bar or the Outliner, which opens the prefab of the nearest instance around the primary
  entity; or `ith.prefab.open`. A prefab tab opens in the central dock stack, beside the viewports,
  and becomes active. A prefab already open gets its tab focused. A prefab that can't be read is
  refused with its error.
- **The tab is a document window, not a panel.** It isn't registered in the panel registry, so
  Open Panel doesn't list it and the layout read-back, which matches panel windows only, ignores
  it (ADR-0040 rule 11): open documents are session state, not layout (ADR-0040 rule 7). Tabs are
  not reopened in the next run. This settles where documents dock, which ADR-0040 rule 7 left to
  P3 (section 6, C9).
- **The tab's viewport.** The tab has a toolbar (the prefab's name, `*` while dirty, Save) over a
  viewport that draws the prefab document's world, with every viewport control, gizmo and pick. Its
  state is one more entry in the `Viewports` store, beside `ith.viewport.1` to `.4`, which keep
  drawing the level (ADR-0042 rules 1 and 3). Its camera is remembered in `Viewports.json` keyed by
  the prefab's asset id, as a level's cameras are keyed by the level's (ADR-0042 rule 4); a prefab
  without one starts with the default camera looking at the root.
- **R39. Editing in the tab.** Every edit command works as in a level, plus:
  - the root can't be deleted, detached, attached under another entity or disabled, and its
    transform is read-only (Details shows it disabled with "An instance places the root"):
    `editor.prefab.root`;
  - a new entity without a parent, or a detached one, becomes a child of the root;
  - a nested instance follows 3.9 and 3.10 with this document as its level, so Apply there writes
    into the nested prefab.
- **R40. Saving.** `ith.prefab.save`, and File > Save or Ctrl + S with the tab active, write the file
  durably and synchronously inside the command, keep the tab's history and move its saved marker.
  Save As is refused for a prefab with `editor.prefab.no_save_as` (Duplicate it in the Content
  Browser instead).
- **R41. Closing** a dirty tab asks Save / Don't Save / Cancel (ADR-0037 rule 15's pattern, through
  `unsaved` on `ith.prefab.close`). Quitting with dirty prefabs follows the level's quit rule. New
  Level and Open Level leave prefab tabs open.
- **R42. Instances follow the saved prefab**, never a tab's unsaved state, as ADR-0015 rule 16 says:
  this keeps a level's history coherent and doesn't rebuild instances on every drag. Unity saves
  automatically instead.
- **R43. Updating open documents.** After a prefab file changes (Save, Apply, a delete, a Rescan),
  every other open document rebuilds its instances that contain it, directly or nested:
  - inherited values follow the new prefab; records and instance-own data are kept;
  - entities new in the prefab appear with their derived ids; entities gone from it disappear, and
    their records become unresolved or satisfied (R45);
  - the selection keeps every id that still exists;
  - nothing is recorded in any history and no document becomes dirty, since a level stores only
    references and records.
- **R44. Undo keeps instances current.** Undo and redo restore records and instance-own data, never
  inherited values: after an undo or redo, the instances it touched show the current saved prefab
  with the restored records. So a prefab save keeps every document's history (section 6, C5). One
  exception: an undo entry that names an entity a prefab update removed no longer applies; the undo
  fails with `editor.undo.failed` and the history is cleared (ADR-0061 rule 17).

### 3.16 Unresolved overrides

- **R45.** A property or `+` record is **unresolved** when its entity key names no entity of the
  prefab, its path no longer parses, or its value no longer reads. It is **kept** with its raw value
  and written back on save (ADR-0033 rule 15; section 6, C3). It is reported once per load or
  update as a `prefab.unresolved_override` warning naming the document, the instance and the keys,
  counted in the instance bar and listed in Overrides ▾. Revert, of that key or of all, removes it.
  - A `+` record whose component the prefab now has resolves as a replacing add.
  - A `-` record whose component the prefab entity no longer has, and a removed-entity record whose
    entity the prefab no longer has, are **satisfied**: there is nothing to remove, so they do
    nothing, aren't reported and aren't written on the next save.
  - Cooking a level with an unresolved record fails, as ADR-0015 rule 10 has it for imported assets,
    once the cooker exists.
- **R46.** An added entity whose parent key is gone is placed under the instance root, with a
  warning; its record names the root from the next save, so nothing is lost.

### 3.17 Missing or broken prefab

- **R47. Placeholder.** When an instance's prefab isn't in the asset database, can't be read, fails
  validation, has a newer version, or breaks R33 or R35, the instance is one placeholder entity:
  the instance id, its instance-own data, and its whole record kept verbatim (ADR-0015 rule 17).
  Nothing else is built.
- **R48. Log.** One error per prefab per document load or update: `prefab.missing` (or
  `prefab.invalid`, `prefab.cycle`, `prefab.too_deep`), naming the document, the prefab id, the
  reason and the number of instances.
- **R49. On a placeholder,** moving, renaming, enabling, reparenting, deleting and duplicating (the
  record is copied) work. Adding components, attaching entities under it, Apply, Revert, Unpack and
  Open Prefab are refused with `editor.prefab.missing`.
- **R50. Saving** writes the record back unchanged apart from instance-own data.
- **R51. Recovery.** A Rescan that finds the prefab again, or reopening the document, rebuilds the
  instance (R43).
- References from elsewhere in the level to a placeholder's inner entities find nothing: they load
  as null with `level.unknown_reference` (ADR-0034 rule 8), and a save writes them as nil with
  `level.unsaved_reference`. The status bar warns after such a load (Q8).
- Play In Editor plays a placeholder as an empty entity; cooking fails on it (ADR-0015 rule 12).

### 3.18 Undo and redo

| Action | Undo entry | What undo restores | What stays on disk |
|---|---|---|---|
| Create Prefab | "Create Prefab" | The plain entities with their old stable ids | The prefab file |
| Place Prefab | "Place Prefab" | No instance | n/a |
| Edit of an inner entity | The command's name | The value and its record, or its absence | n/a |
| Revert, Revert all | "Revert" | The records | n/a |
| Apply | "Apply to Prefab" | The records, exactly; an added entity takes the place of its copy in the prefab (R57), so it shows once (R58) | The prefab with the applied values |
| Unpack | "Unpack" | The instance and its records | n/a |
| Delete, duplicate, attach of instance parts | The command's name | As for plain entities, with the records | n/a |
| Edits in a prefab tab | One per edit, in the tab's own history | As in a level | The file as last saved |
| A prefab save, and the update of open documents (R43) | None | n/a | The file |

- File writes are not undoable, as content file operations aren't (content spec, section 1). A redo
  after the prefab was deleted gives a placeholder (R47).
- Each entry restores the document's own state exactly, so undoing back to the saved marker leaves
  a document that reloads from its file to the same world (ADR-0037 rule 15).
- Undo entries name entities by stable id (ADR-0037 rule 5). Create and Apply change ids only through
  recorded `StableId` replacements, so earlier entries resolve again once those are undone.

### 3.19 Play In Editor

- **R52.** Play copies the editor world, where instances are already built (ADR-0032 rule 9), so
  they play as plain entities. The link to the prefab is Transient data of the `level` module
  (ADR-0061 rule 14; ADR-0017 rule 8 keeps EditorOnly types out of runtime modules); the copy
  carries it, and nothing in the game world reads it.
- Play and Simulate run the level. Starting makes the level the active document; prefab tabs stay
  open and read-only until Stop.
- The game world shows no prefab marks: while playing, the Outliner and Details show the game
  world's entities as plain entities, with no instance bar, no marks and no revert arrows.
- **R53. Refused while playing:** every `ith.prefab.*` command except the queries, and
  `ith.document.activate` (`editor.command.playing`).
- Keep Simulation Changes on inner entities records overrides (R9); on an instance root it keeps the
  instance-own transform.
- **R54.** A prefab deleted, renamed or found by a Rescan during play (content operations are
  allowed then, ADR-0049) updates the open documents at Stop, so the frozen editor world doesn't
  change under the session.

### 3.20 Content Browser amendments

Each amends the [Content Browser spec](content-browser.md) and ADR-0049:

- **Type row:** `ith.prefab`, display name "Prefab", in a new category **Prefab** with the `package`
  icon (spec 3.2).
- **Opening:** double-click and Enter on a prefab run `ith.prefab.open` (spec 3.15, where they did
  nothing for assets other than levels).
- **Context menu** on a prefab: Open, Place in Level.
- **Dragging out:** a prefab can be dropped onto a viewport or the Outliner (R16). This lifts part of
  the spec's out-of-scope row "Dragging assets into the viewport, the Outliner or Details".
- **Delete:** users are found by the existing walk for `{"asset": <id>}` (spec 3.11), which finds
  instance records in levels and prefabs; the open level's and every open tab's current state
  count. **A prefab whose tab is open can't be deleted**: `editor.content.prefab_open`, "close its
  tab first", as for the open level. After a delete, instances in open documents become placeholders
  (R43, R47).
- **Rename and move** change no reference; an open tab follows the new path, as the open level does.
- **Duplicate** gives a prefab with a new id; existing instances keep the original.
- Prefab writes are synchronous inside their commands (R40), so no content file operation can run
  during one.

### 3.21 Commands and queries

Every action is a command (ADR-0037 rules 1 and 20). Creating commands take an optional `id` so
scripts stay deterministic (rule 19). Commands that fall back to the selection have a `canInvoke`
("Select a prefab instance first", or "Select an entity first"; ADR-0060 rule 6). Create asks for its
path through a prompt when a gesture gives none. Their category is "Prefab", which has no main menu
(ADR-0060 rule 7).

| Id | Kind | Arguments | Result | Gestures |
|---|---|---|---|---|
| `ith.prefab.create` | Edit | `{ids?, path?, id?, assetId?}`; without `path` a gesture gets the Create Prefab dialog | `{prefab, path, instance, externalReferences}` | Outliner menu |
| `ith.prefab.place` | Edit | `{prefab, id?, parent?, before?, transform?}` | `{id}` | Content Browser drag and menu |
| `ith.prefab.apply` | Edit | `{id?, overrides?: [key]}` | `{prefab, applied: [key]}` | Outliner menu, instance bar, Overrides ▾, row menu |
| `ith.prefab.revert` | Edit | `{ids?, overrides?: [key]}` (`overrides` with one id only) | `{reverted: [{id, keys}]}` | Outliner menu, instance bar, Overrides ▾, row arrow and menu |
| `ith.prefab.unpack` | Edit | `{ids?, completely?: false}` | `{ids, dropped: [{id, key}]}` | Outliner menu |
| `ith.prefab.open` | Action | `{prefab?}`: an asset id, else R38's prefab | `{prefab, path}` | Content Browser, instance bar, Outliner menu |
| `ith.prefab.save` | Action | `{prefab?}`, else the active prefab | `{prefab, path}` | Tab toolbar; File > Save and Ctrl + S on a prefab document |
| `ith.prefab.close` | Action | `{prefab?, unsaved?: "save" \| "discard"}` | `{closed}` | The tab's close button |
| `ith.document.activate` | Action | `{prefab?}`; none means the level | `{active}` | A press in a viewport or a tab |
| `ith.query.prefab_instance` | Query | `{id}`: any entity of an instance | `{instance, prefab, path, missing, reason?, overrides: [{key, kind, entity, resolved}], added: [id], removed: [key]}` | |
| `ith.query.documents` | Query | `{}` | `{active, level: {path, dirty}, prefabs: [{prefab, path, dirty, entities}]}` | |

- `kind` is `property`, `add_component`, `remove_component`, `add_entity` or `remove_entity`.
- `ith.query.entity` gains `instance` (the outermost instance id), `key` and `added` for entities of
  instances. `ith.query.document`, `history`, `selection`, `find` and `world_hash` read the active
  document.
- **Keys:** none new (Q10). Ctrl + S, Ctrl + Z, Ctrl + Y, Delete, F2 and Ctrl + D act on the active
  document through their existing commands. No chord is added to the Editor or Content contexts.
- **Commands that write a prefab** (create, apply, save) are refused with
  `editor.document.save_in_progress` while a level save is writing, and with
  `editor.document.no_asset_database` when no project is open.
- **Error codes:** `editor.prefab.restructure`, `editor.prefab.missing`, `editor.prefab.unresolved`,
  `editor.prefab.external_reference`, `editor.prefab.cycle`, `editor.prefab.unsaved`,
  `editor.prefab.root`, `editor.prefab.no_save_as`, `editor.content.prefab_open`, and the existing
  `editor.content.exists`, `editor.content.invalid_name`, `editor.command.playing`,
  `editor.command.invalid_args`, `editor.document.save_in_progress`,
  `editor.document.no_asset_database` and file system codes. Log codes: `prefab.missing`,
  `prefab.invalid`, `prefab.cycle`, `prefab.too_deep`, `prefab.unresolved_override`,
  `prefab.external_reference`, `prefab.superseded`.
- The script `tests/editor_core/scripts/prefabs.json` runs every command and query (ADR-0037
  rule 20).

### 3.22 Failure behaviour

- Every command is all or nothing: a refusal or a failed write changes no world and no file.
- A file is written before any world changes; if the write fails, the command fails and records
  nothing.
- Nothing asserts on file contents: bad prefab data gives a placeholder, an unresolved record or an
  error.

### 3.23 Multiplayer

None. Prefab editing is editor-only. Instances in played and cooked levels are plain entities;
networked spawning of prefabs belongs to ADR-0016 rule 11.

## 4. Requirements

Each requirement is an acceptance test. Unless stated otherwise, tests are headless: an
`EditorSession` on a temporary project, commands through `Automation::run`, files checked on disk.

### 4.1 Format and building

1. A prefab of three entities saves as `ith.prefab` with the root first, its transform the identity
   and no `ith::Disabled` on it; saving it twice gives the same bytes.
2. A level with one instance and no overrides saves a record with only `id`, `prefab` and the
   instance-own components, as `ith.level` version 2; a version 1 reader refuses it.
3. Inner entities have R7's derived ids, equal on Windows and Linux (a test vector), and a level
   entity referring to an inner entity reloads pointing at it.
4. Changing a prefab value and saving the prefab changes the value in an instance without an
   override, and not in an instance that overrides it.
5. A level with a record of every kind reloads to the same `world_hash` (R4's order).
5a. A level whose instance has an inner entity renamed and an editor-only component added keeps both
    in `editorOverrides`; it loads with no editor types registered, with no unresolved record and no
    warning about them.
5b. A level without instances is still written as version 1, byte for byte as before.

### 4.2 Overrides

6. `set_property` on an inner entity records one override per differing leaf; setting the value back
   to the prefab's removes it; a later prefab change to the override's value keeps it.
7. Editing `x` of a `Vec3` records the whole `Vec3`; `insert_element` records the whole vector.
8. `add_component`, `remove_component` and `set_enabled` on an inner entity record `+` and `-`;
   removing a component drops the property overrides inside it; removing an added component drops
   its `+`.
9. Renaming an inner entity records `ith::EditorLabel.name`; renaming, moving or disabling the root
   records nothing.
10. Delete on an inner entity records one removed entity and removes its prefab subtree; its added
    children become plain roots; Delete with Children removes them too.
11. `attach`, `detach` and `move_before` of an inner entity fail with `editor.prefab.restructure`
    and change nothing; a plain entity attached under an inner entity becomes an added entity after
    the prefab children; moved out again, it is plain.
12. Duplicating an instance root gives a new instance with equal records; duplicating an inner
    entity gives an added entity.
13. Keep Simulation Changes of a moved inner entity records a `LocalTransform` override.

### 4.3 Create and place

14. Create from one selected entity with two children: the file holds three entities; the root keeps
    its stable id and the children get derived ids; every value and world transform is unchanged;
    one undo entry; undo restores the old ids and plain entities, and the file stays.
15. Create from two selected roots under different parents makes a new root at the primary's
    position under the primary's parent, both attached with their world placement kept.
16. A selection holding an inner entity alone fails with `editor.prefab.restructure`; a selection
    holding a whole instance makes it nested.
17. A reference from the selection to an unselected entity is nil in the file, an override on the
    instance, and listed in `externalReferences` with a warning.
18. Create at a taken path fails with `editor.content.exists` and writes nothing.
19. The same create script in two fresh projects gives byte-identical prefab files.
20. `place` without `transform` puts the root 2 m in front of `ith.viewport.1`'s camera at y = 0;
    with `parent` it is a child at the parent's origin; the root is selected; one undo entry.
21. Panel test: dragging a prefab from the Content Browser onto the viewport places it where the ray
    meets y = 0, and onto an Outliner row as that entity's child.

### 4.4 Outliner, Details, picking

22. Panel test: the instance root shows `package`, inner labels use `prefab`, an added entity has
    its `plus` mark, a placeholder shows `package-x` in `warning`.
23. A Details row is marked when an override covers it or lies inside it; component headers above an
    override are marked; the element rows of a whole-vector override are marked.
24. The arrow on a marked inner row reverts the overrides at and below it in one entry; unmarked
    inner rows have no arrow; plain entities keep Reset to Default.
25. With two instances selected whose values differ, the row shows Multiple Values and is marked if
    either overrides it; an edit records on both; the arrow reverts both in one entry.
26. The instance bar shows the prefab, the counts and the commands; with two instances selected
    Apply All is disabled with its reason; Overrides ▾ lists each record with Apply and Revert.
27. A click on an inner entity selects the instance root; a second click selects the next nested
    root or the entity; Ctrl + click toggles that target.

### 4.5 Apply, Revert, Unpack

28. Apply All writes every record into the prefab, drops them from the instance and updates a second
    instance of the prefab in the level; one undo entry; undo restores the records and the file stays
    applied.
29. Apply of one key writes only that key.
30. Apply of an added entity adds it to the prefab with its stable id as prefab entity id, and the
    instance shows it with its derived id. After undo, the records equal those before the Apply and
    the added entity shows once (R57). Closing the level without saving after an Apply of each
    record kind, then reopening it, shows every entity once and logs no warning (R58).
31. Apply is refused, with nothing written, for an unresolved key, an external reference, a cycle, a
    placeholder and a dirty open tab; with a clean open tab it applies and the tab reloads.
32. In a level instance of P with nested Q, Apply of an override on a Q entity writes P's record on
    its Q instance, and Q's file is unchanged.
33. Revert of each kind of record restores what R29 says; Revert all of two instances is one entry;
    instance-own data is unchanged.
34. Unpack keeps every stable id, value, order and reference; nested instances stay instances with
    shortened records; `completely` leaves no instance; unresolved records are dropped and listed;
    undo restores the instance.
35. Unpack of an instance nested in another fails with `editor.prefab.restructure`.

### 4.6 Nesting and self-containment

36. With P containing Q, a level instance of P shows Q's value, P's override of it, then the level's
    override of that, in R8's order.
37. Placing P in P's tab, and P in Q's tab when P contains Q, fail with `editor.prefab.cycle` naming
    the chain.
38. A file edited to contain itself loads with a placeholder and `prefab.cycle`, without unbounded
    recursion; a chain 17 deep gives `prefab.too_deep`.

### 4.7 Documents and the prefab tab

39. `ith.prefab.open` opens a document; opening the same prefab again focuses it;
    `ith.query.documents` lists both documents and the active one.
40. With the prefab active, `ith.entity.create`, Undo and `ith.query.world_hash` act on the prefab
    and leave the level's history and hash unchanged.
41. In the tab, deleting or detaching the root and editing its transform fail with
    `editor.prefab.root`; a new entity without a parent becomes the root's child.
42. Saving the prefab updates the open level's instances at once: values follow, records stay, and
    the level's history, dirty state and selection are unchanged.
43. After a save that removes a prefab entity, the instance's records on it are unresolved and kept;
    an added entity under it moves to the instance root with a warning.
44. Unsaved tab edits don't reach the level; closing the dirty tab without `unsaved` fails with
    `editor.document.unsaved_changes`; `discard` closes it and the level is unchanged.
45. Undo in the level after a prefab save shows the restored records over the new prefab values
    (R44).
46. Save As on a prefab document fails with `editor.prefab.no_save_as`.

### 4.8 Missing and unresolved

47. A level whose instance names a deleted prefab loads with a placeholder and one `prefab.missing`
    error, and saves its record byte for byte.
48. On a placeholder, moving and renaming work; Apply, Revert, Unpack, Open Prefab, adding a
    component and attaching under it fail with `editor.prefab.missing`.
49. A Rescan after the prefab file is restored rebuilds the placeholder into an instance.
50. An override on a field renamed without `FormerName` loads unresolved, is reported once, is
    written back on save, and Revert removes it.

### 4.9 Content Browser, play and undo

51. Deleting a prefab used by the level lists the level as a user; deleting a prefab whose tab is
    open fails with `editor.content.prefab_open`; after a confirmed delete the level's instances are
    placeholders.
52. Renaming a prefab leaves instances unchanged, and the open tab's path follows.
53. During play every `ith.prefab.*` command but the queries fails with `editor.command.playing`;
    the game world holds the instance's entities, shown without prefab marks; a prefab deleted during play
    turns instances into placeholders at Stop, not before.
54. A randomized test of create, place, edit, apply, revert, unpack, undo and redo, with prefab saves
    between steps, ends with `world_hash` equal to that of the level rebuilt from its saved file and
    the prefab files.
55. Every `ith.prefab.*` command and query and `ith.document.activate` appear in `prefabs.json`; the
    Outliner context menu's prefab items, run without arguments with nothing selected, are disabled
    by `canInvoke`, not failing (ADR-0060).

### 4.10 Performance (Low tier, ADR-0005)

These budgets are proposals, to be confirmed by a first benchmark (Q12). For scale, the Play In
Editor spec allows 100 ms for a hook-free copy of 10,000 entities.

56. A level of 500 instances of a 20-entity prefab (10,000 entities, 5 overrides each) opens in at
    most 1.5 times the time of the same entities saved as plain entities, measured by a benchmark.
57. Saving that prefab with the level open updates all 500 instances, hooks included, in at most
    200 ms.
58. That level's file is at most 10 % of the plain level's size.
59. With nothing changing, Details and the Outliner rebuild nothing per frame; selecting an entity
    with 100 records builds its marks in at most 0.5 ms.

## 5. Fit with Ironthorn

### Layers and modules (ADR-0004)

- **`level`** (core, runtime) gains the prefab document (reader, writer, validation), instance
  records (format version 2), and building an instance from a prefab and its records, with derived
  ids. A resolver from prefab id to a read prefab is passed in by the caller, so the module needs
  no asset database. It reuses the level's records, entity mapping and unresolved-component
  handling, and the runtime spawn of ADR-0016 rule 11 can call it later. **`level` owns the link
  data** (the components that tie an instance's entities to their prefab and records), as it owns
  `UnresolvedComponents`: they are Transient, as ADR-0017 rule 8 keeps EditorOnly types out of
  runtime modules; the Play In Editor copy carries them unused, the cooker flattens instances, and
  the level writer turns them into records instead of saving them as components (ADR-0061 rule 14). `editor_core`
  reads and changes them; a runtime module never depends on the editor (ADR-0004). A separate
  `prefab` module above `level` is the alternative (Q4).
- **`editor_core`**: several documents and the active one; override bookkeeping on every edit of an
  instance entity, inside the command's transaction; the update of open documents (R43, R44);
  placeholders; the commands, queries and view-model additions (marks, instance bar, Outliner
  marks); the Content Browser type row and amendments.
- **`editor_ui`**: the prefab tab, the Create Prefab dialog, the Outliner and Details marks, the
  instance bar, dragging from the Content Browser, and the theme tokens `prefab` and `override`
  (inside the contrast test's rules).
- **`foundation`**: the derived-id function (Q3).

### Mapping onto the ECS

Prefabs are not an ECS feature (ADR-0014 rule 15).

| Concept | ECS form |
|---|---|
| Instance in a world | Plain entities, built by copying the prefab's entities and applying the records with `World::applyPatches` |
| Link to the prefab | Transient components of `level`: on the root, the prefab id and the records; on each inner entity, its entity key. Not saved as components (the writer turns them into the record); a play world copy carries them unused |
| Derived id | The `StableId` of each inner entity |
| Override | A component path, a `+`/`-` type or an entity key, with an `OwnedValue` (ADR-0033 rule 15) |
| Marks in Details | Prefix tests between override paths and row paths (`PropertyPath::isPrefixOf`) |
| Placeholder | One entity with the instance-own components and the raw record, like `UnresolvedComponents` |
| Update after a prefab save | One `applyPatches` per document, rebuilding the affected entities outside the history |

### Why this design is the simple one

- One record format, the level's, serves prefabs, instances and added entities.
- Instances are ordinary entities, so Play, picking, the gizmo and saving need no prefab case.
- Overrides are recorded by the commands that already exist; there is no diff pass over the world.
- One rule, "an instance shows its saved prefab plus its records", covers save, Apply, undo, redo,
  Rescan and missing files.
- Apply has one target, and the tab one save model, both explicit.

### Patents

No patent claims on prefab instancing, override records or nested instances are known to the
author. Nothing here relies on a specific vendor technique.

## 6. Conflicts with accepted ADRs, and open questions

### Conflicts and gaps

- **C1. Instance root data.** ADR-0015 rule 14 stores "the instance root's own transform";
  ADR-0034 rule 5 says "the instance root's components". R5 reads both as four instance-own
  components: parent, transform, label and enabled state. *Recommendation:* record R5 in the
  prefab ADR.
- **C2. Deleting inner entities.** ADR-0015 rule 14 already has removed-entity records, so R21
  allows the delete. Deferring it would need an amendment, not a refusal rule.
- **C3. Overrides without a target.** ADR-0033 rule 15 keeps them, citing ADR-0015 rule 10, which
  drops sidecar overrides on the next save. *Recommendation:* prefab records are kept (R45) and
  removed only by Revert; sidecar overrides keep ADR-0015 rule 10.
- **C4. Several documents.** ADR-0037 rule 14 has one document. R36 and R37 add prefab documents
  and an active document. *Recommendation:* an ADR amending rule 14, and rule 10's history lifetime
  per document, before implementation.
- **C5. Undo and the disk.** Content file operations aren't undoable, but Create, Apply and prefab
  Save write assets. The spec keeps file writes out of undo (3.18) and keeps level histories across
  prefab saves through R44. Apply refuses a dirty open tab and reloads a clean one, clearing its
  history (R26). *Recommendation:* accept; the alternative, Apply into the open tab as an undoable
  edit there, is larger.
- **C6. Content Browser v1** (ADR-0049): a type row and category, opening an asset other than a
  level, dragging out, and the `prefab_open` refusal (3.20). *Recommendation:* amend it in the
  prefab ADR.
- **C7. Reset arrow.** Details has Reset to Default; R19 makes the arrow revert to the prefab on
  inner entities. *Recommendation:* accept; it matches how Unreal compares an instance with its
  archetype (ADR-0033's prior art).
- **C8. Formats.** Level version 2 (with `editorOverrides`, R6), `ith.prefab` and R57 need an ADR
  completing ADR-0034 rule 5.
- **C9. Where documents dock, and what viewports draw.** ADR-0040 rule 7 leaves "where documents
  dock" to P3 and offers per-kind nested dock spaces whose panels belong to the editor kind (an
  Unreal-style asset editor with its own Outliner, Details and viewport). The spec instead shows
  the prefab in the shared Outliner and Details through the active document (R37) and gives only
  the viewport to the tab (R38), docked in the central stack. ADR-0042 rules 1, 3 and 4 have
  viewports draw the level, one state per `ith.viewport.n` and cameras keyed by level id; R38 adds
  a viewport state per prefab document and cameras keyed by prefab id, and R16 moves Add Shape's
  default place to the active document's camera. *Recommendation:* shared panels for prefabs,
  which are small levels; keep rule 7's nested dock spaces for asset editors whose panels differ
  (materials). Record this in the documents ADR (C4).

### Questions and their answers

The owner answered Q1, Q2, Q4, Q7, Q8 and Q12 on 2026-12-23; ADR-0061 decided the others.

1. **Slice 1's boundary.** *Owner's answer:* section 1, as listed.
2. **What an override is.** *Owner's answer:* recorded edits with "equal clears" (R9), not a
   comparison with the prefab; histories survive prefab saves (R44; ADR-0061 rules 8 and 17).
3. **Derived-id function.** Decided by ADR-0061 rules 4 and 5: RFC 9562 UUIDv5 applied once per
   key segment, with the parent id as namespace and the segment's 16 bytes as name, so no text form
   of keys is frozen; SHA-1 is a small in-house implementation in `foundation` with the RFC's test
   vector.
4. **Module.** *Owner's answer:* prefab documents in `level` (ADR-0061 rule 21).
5. **The root's enabled state.** Decided by ADR-0061 rule 7: instance-own (R5).
6. **Nested Apply target.** Decided by ADR-0061 rule 19: the outermost prefab only (R27) in slice 1.
7. **Picking.** *Owner's answer:* drill-down (R17).
8. **Saving a level with placeholders.** *Owner's answer:* references into a placeholder's inner
   entities are written as nil with a warning (3.17; ADR-0061 rule 15).
9. **Create with several roots.** Decided in ADR-0061 (its consequences): the primary entity's
   position (R12); pivot choices later.
10. **Chords.** Decided in ADR-0061 (its consequences): none in slice 1.
11. **Prefab writes.** Decided by ADR-0061 rule 19: synchronous in the command.
12. **Performance budgets** (4.10). *Owner's answer:* targets until the first benchmark, then fixed
    (ADR-0061 rule 22).

## 7. Sources

Public documentation only. Epic Games', Unity's and the Godot project's editors are named only to
identify the inspiration.

**Unity documentation:**

- [Overrides on prefab instances](https://docs.unity.com/en-us/engine/current/manual/working-with-gameobjects/prefabs/override/prefab-instance-overrides):
  what counts as an override; the Inspector and Hierarchy marks; root position and rotation not
  counted; collection overrides by position; Apply and Revert per override, for a selection or for
  all; applying to the nested or the outer asset.
- [Prefab instance overrides, 2022.3](https://docs.unity3d.com/2022.3/Documentation/Manual/PrefabInstanceOverrides.html):
  in that manual, a child of an instance can't be reparented or removed.
- [What's new for Prefabs in 2022.2](https://unity.com/blog/engine-platform/prefabs-whats-new-2022-2):
  deleting a child recorded as an override; overrides that can't be applied, such as references to
  scene objects.
- [Nested prefabs](https://docs.unity.com/en-us/engine/current/manual/working-with-gameobjects/prefabs/nested):
  a nested instance keeps its link, and adding one is an override of the outer prefab.
- [Create prefabs](https://docs.unity.com/en-us/engine/current/manual/working-with-gameobjects/prefabs/creating):
  one prefab per selected object; the original becomes an instance; replacing a prefab.
- [Editing in prefab mode](https://docs.unity.com/en-us/engine/6000.3/manual/working-with-gameobjects/prefabs/editing-in-prefab-mode):
  isolation and context, the breadcrumb, auto save, the root transform in context.
- [Unpacking prefab instances](https://docs.unity.com/en-us/engine/current/manual/working-with-gameobjects/prefabs/unpacking-prefab-instances):
  Unpack and Unpack Completely; nested instances kept by Unpack; overrides kept as values.

**Unreal Engine (Epic Games):**

- [Level Instancing](https://dev.epicgames.com/documentation/en-us/unreal-engine/level-instancing-in-unreal-engine):
  creating one from selected actors with a pivot; editing in place with Save or Cancel; every
  instance changing; nested instances; Break with a depth.
- [Creating Blueprint Classes](https://dev.epicgames.com/documentation/en-us/unreal-engine/creating-blueprint-classes-in-unreal-engine):
  converting a selection of actors into one asset.
- [Level Editor Details panel](https://dev.epicgames.com/documentation/en-us/unreal-engine/level-editor-details-panel-in-unreal-engine):
  the indicator on a property changed from its default, and resetting it from there.

**Godot Engine documentation:**

- [Creating instances](https://docs.godotengine.org/en/stable/getting_started/step_by_step/instancing.html):
  an instance's values override the scene's; the revert button; saving the scene updating its
  instances.
- [Design the GUI, 3.3](https://docs.godotengine.org/en/3.3/getting_started/step_by_step/ui_game_user_interface.html):
  inherited scenes; the parent's nodes greyed and not renamable; the reset icon; parent saves
  reaching inherited scenes.
- [Import configuration](https://docs.godotengine.org/en/stable/tutorials/assets_pipeline/importing_3d_scenes/import_configuration.html):
  in an inherited scene, the base scene's nodes stay, and new nodes may go anywhere.

**Standards:** [RFC 9562](https://www.rfc-editor.org/rfc/rfc9562), name-based UUIDs (Q3).

**Ironthorn:** ADR-0003, ADR-0004, ADR-0005, ADR-0008, ADR-0010, ADR-0014, ADR-0015, ADR-0016,
ADR-0017, ADR-0024, ADR-0031, ADR-0032, ADR-0033, ADR-0034, ADR-0035, ADR-0037, ADR-0040, ADR-0041,
ADR-0042, ADR-0049, ADR-0053 and ADR-0060 in [docs/decisions](../decisions/README.md); the
[Content Browser](content-browser.md) and [Play In Editor](play-in-editor.md) specs; the
[editor core](../development/editor-core.md) and [editor UI](../development/editor-ui.md) guides.
