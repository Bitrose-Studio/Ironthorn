- The editor no longer prints the engine version, the project and the GPU adapter to standard
  output; they are in the log's start-up summary instead. Its configuration, keymap and session
  warnings go through the log (category `Editor`), so they show in the Output Log and on stderr
  in the log's format.
- The platform layer has `ith::localTimeOfDay`, the time of day in the user's time zone, callable
  from any thread without a `Platform`.
