- The editor shell phase (P2) is complete. Its exit gate, the `editor_exit_gate_*` tests, builds a
  scene in one editor run and saves it, then reopens, checks and plays it in a second run, with no
  file edited by hand, on the null device and on the software GPU. Every editor command is run by
  an automation script in the tests. Prefabs with overrides come next
  ([ADR-0059](docs/decisions/0059-prefabs-follow-the-p2-exit-gate.md)).
