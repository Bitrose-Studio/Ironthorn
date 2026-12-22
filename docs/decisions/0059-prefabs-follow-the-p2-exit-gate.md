# ADR-0059: Prefabs with overrides follow the P2 exit gate

- **Status:** Accepted
- **Date:** 2026-12-22
- **Related:** [ADR-0015](0015-asset-identity-and-reimport.md) rules 13-17 (prefabs);
  [ADR-0032](0032-entity-references-stable-ids-and-world-copy.md) (stable ids);
  [ADR-0033](0033-reflection-property-paths-and-patches.md) (property paths and patches);
  [ADR-0034](0034-level-documents.md) rule 5 (prefab instances in levels, after P2);
  [ADR-0016](0016-gameplay-model-on-the-ecs.md) rule 11 (spawning uses prefabs);
  [ADR-0037](0037-editor-commands-transactions-selection-and-automation.md) (P2 exit criterion);
  [roadmap](../architecture.md#roadmap)

## Context

The roadmap lists prefabs in P2, the editor shell. The P2 exit gate is about one workflow:
build, save, reload and play a scene in the editor without touching files by hand, with every
action scripted in tests (ADR-0037).

Prefabs with overrides, as ADR-0015 rules 13-17 define them, are a large feature of their own:
the prefab asset, instances stored as a reference plus override records, nested prefabs with
chained override addresses, the Details markings with per-property reset, Apply, Revert all and
Unpack, a prefab editor tab whose saves update open levels, and missing-prefab placeholders.
None of it is needed to build, save, reload and play a scene.

The groundwork is already in place: stable ids (ADR-0032), property paths and entity patches
(ADR-0033), and level documents that reserve the instance record (ADR-0034, which already places
prefab instances after P2).

## Options considered

- **Keep prefabs in the P2 exit gate.** The roadmap row stays true, but the gate waits on the
  largest remaining editor feature, which the gate's workflow doesn't use.
- **Move prefabs out of the gate and make them the first item after P2** (chosen). P2 closes on
  the workflow it is meant to prove, and prefabs are built next on the finished editor shell.
- **Defer prefabs to a later phase.** Rejected: they are core to how levels are authored and
  how gameplay spawns entities (ADR-0016 rule 11), and their groundwork is fresh.

## Decision

The owner decided this on 2026-11-22, in the P2 scope review; this ADR records it.

1. **Prefabs with overrides are not part of the P2 exit gate.** P2 ends when build, save,
   reload and play pass in CI without them.
2. **They are the first item after P2**, before other post-P2 editor work, and are built as
   ADR-0015 rules 13-17 specify. Those rules are unchanged; ADR-0015 never tied them to a phase.
3. **The roadmap row for P2 drops "prefabs"** once the P2 exit gate passes in CI.

## Consequences

- The P2 gate depends only on the editor features its workflow uses.
- Until prefabs land, levels hold plain entities only, and spawning a prefab (ADR-0016 rule 11)
  is not available.
- No accepted ADR changes; ADR-0034 rule 5 already places prefab instances after P2.
- **Revisit when:** the P2 exit gate needs a prefab to prove its workflow, or other work is put
  ahead of prefabs after P2.
