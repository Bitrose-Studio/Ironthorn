- `ith::Uuid::derive(parent, name)` returns the RFC 9562 version 5 id of the parent id and the
  16 bytes of a second id. The same two ids always give the same result, on every platform, and
  the function will never change, so derived ids can be stored in files. Prefab instances use it
  to give their entities stable ids.
