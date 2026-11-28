# Mandate of War GDExtension

`gd_extension.cpp` is the one file that includes godot-cpp. It defines
`RtsExtension`, which converts between Godot types and the Godot-free bridge code
in `src/bridge/`, `src/content/` and the simulation in `sim/`.

- Build: it is the `rts_gdextension` target of the root CMake project (on Windows,
  `tools/build_windows.ps1`). The build copies the library into
  `godot/project/bin/`. The simulation is linked into it statically.
- Descriptor: `godot/project/rts.gdextension`. GDScript creates the object with
  `ClassDB.instantiate("RtsExtension")`.
- Every bound method is listed and classified in `bridge_methods.txt` (command,
  query, driver, IO or debug). `tools/check_bridge_methods.py` checks the list.
  Add a method there when you bind one.
- A frame calls `advance(real_seconds)` once, then `presentation_poses(ids)`.
  Orders are queued as commands and apply on the next tick.

See `docs/architecture/README.md` for the layers and what is not yet as intended.
