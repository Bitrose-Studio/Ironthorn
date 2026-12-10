# ADR-0057: Platform local time of day (amends 0012)

- **Status:** Accepted
- **Date:** 2026-12-10
- **Related:** amends [ADR-0012](0012-windowing-and-event-loop.md) (scope of `platform`, rule 9);
  [ADR-0001](0001-cpp-language-and-safety-rules.md) (no exceptions);
  [ADR-0004](0004-modules-and-layering.md) (layers);
  [ADR-0017](0017-runtime-and-editor-separation.md) (module kinds)

## Context

The editor's Output Log shows each record's wall-clock time in the user's time zone. Log records
carry a `std::chrono::system_clock` time, so something must convert it to a local time of day.
Converting to local time is an operating-system service (time zone and daylight saving rules),
and the engine keeps OS code in the platform layer.

ADR-0012 scopes `platform` to windows and the event loop, and its rule 9 makes every call main
thread only. A log view may format records on any thread, and the conversion has no window or
event state.

## Options considered

- **`std::chrono::current_zone()` and the tz database.** Standard, no engine code. Rejected: it
  reports failures (no database, unknown zone) by throwing, which ADR-0001 forbids; and libstdc++
  only added time zones in GCC 13, the oldest supported toolchain, where its behaviour was not
  verified.
- **Our own conversion per OS** (`localtime_r` on POSIX, the Win32 time zone functions on Windows)
  in a runtime module. Works on a dedicated server too, but duplicates what SDL already wraps, for
  a need only the editor has today.
- **A free function in `platform` on SDL's `SDL_TimeToDateTime` (chosen).** `platform` already
  links SDL 3.4.20 privately, so this is a few lines and no new dependency.

## Decision

1. **`ith::localTimeOfDay(std::chrono::system_clock::time_point)`** in `platform` returns an
   `ith::TimeOfDay` (hour, minute, second) in the user's time zone, daylight saving time included,
   through `SDL_TimeToDateTime`. It is `noexcept` and exposes no SDL type.
2. **Exception to ADR-0012 rule 9.** It is the one documented `platform` function that is
   thread-safe and needs no `Platform` object or SDL initialization. Every other rule-9 call stays
   main thread only.
3. **Failure.** If the OS conversion fails, it returns the UTC time of day. It never fails to the
   caller.
4. **Range.** A time outside what SDL's signed 64-bit nanosecond time can hold (about the years
   1677 to 2262) is clamped to that range before conversion.
5. **Behaviour inherited from the OS**, documented rather than corrected:
   - Linux (glibc): `localtime_r` reads the time zone once per process, so a zone change while
     the process runs is not seen until restart.
   - Windows: the current zone's current daylight saving rules are applied to every date, not the
     rules that were in force at that date, so past times across a rule change may be off by an
     hour.

## Consequences

- The Output Log shows local timestamps without exceptions, a tz database or new dependencies.
- `platform`'s header and the architecture row name the exception, so the rule-9 assert is not
  expected on this function.
- `platform` is a `client` module, so a dedicated server can't use this. When a server-side log
  needs local timestamps, the function moves to a `runtime` module in the platform layer, on the
  OS calls above, behind the same signature.
- ADR-0012 is marked as amended by this ADR in its header and in the index.
- **Revisit when:** a dedicated server or other `runtime` code needs local time; times far in the
  past must be exact (historical zone rules); the zone must follow changes while the process runs;
  the supported standard libraries all provide non-throwing time zone lookup.
