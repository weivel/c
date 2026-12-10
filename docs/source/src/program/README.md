The `program` module: the host program, its own library `weivel_c_program` and the `weivel-host` binary. One run goes from `run.c`'s loading of the host library to its destroy of the host; `plugins.c` takes each plugin of the plan in turn, `scopes.c` gives it its scope, `events.c` its events and the run's deliveries, and `actions.c` runs an ACTION plan's method or action; `exports.c` and `export_calls.c` serve the plan's exports, `imports.c` and `mirrors.c` stand mirrors for its imports, sharing `crossing.h`, `contracts.c` and `invoke.c`; `running.c` starts a run on its own thread for a caller, and `command_line.c` is the binary's command line. What a run does, step by step, is [the program doc](../../../program.md)'s. The platform's lock and condition, thread, clock, own directory and terminate signals are `platform.h`'s, one source per platform.

<!-- generated: source-children -->
- [actions.c](../../../../src/program/actions.c) - choosing the method or the entry's action an ACTION plan names, calling it, and telling `finished`
- [command_line.c](../../../../src/program/command_line.c) - the `weivel-host` command line, the terminate signals forwarded as the stop request, and the exit code
- [contracts.c](../../../../src/program/contracts.c) - a capability's contract read from a loaded library and made ready to cross, the description's lookups, and the bytes of the frames beside the codec's
- [crossing.h](../../../../src/program/crossing.h) - what the crossing sources share: the contract, the native call, the list and call frames, and the export and import a run makes
- [events.c](../../../../src/program/events.c) - the run's event bus: making it, giving a plugin that declares events its own, delivering, and closing and forgetting them
- [export_calls.c](../../../../src/program/export_calls.c) - one call an export serves: decoded, made, answered, its answers released at once, and the handles a connection keeps
- [exports.c](../../../../src/program/exports.c) - the export: its listen, the list, each connection's reader, and stopping and freeing it
- [exports.h](../../../../src/program/exports.h) - what the export's sources share: an export, its connections, handles and workers
- [imports.c](../../../../src/program/imports.c) - the import: its connect, the reader handing answers over, the list read into mirrors, and its end
- [imports.h](../../../../src/program/imports.h) - what the import's sources share: an import, its waiting calls and its mirrors
- [invoke.c](../../../../src/program/invoke.c) - the native call of a described operation, one typed call per count of words
- [main.c](../../../../src/program/main.c) - the `weivel-host` binary's `main`
- [mirrors.c](../../../../src/program/mirrors.c) - a mirror's stand-in definition: its trampolines, each call made across and answered, and its releases
- [platform.h](../../../../src/program/platform.h) - what the module needs of its platform: a lock and condition, a thread, the clock, its directory and the signals
- [platform_posix.c](../../../../src/program/platform_posix.c) - the platform on POSIX systems
- [platform_windows.c](../../../../src/program/platform_windows.c) - the platform on Windows
- [plugins.c](../../../../src/program/plugins.c) - registering, scoping and activating each plugin of the plan alone, and releasing them the last first
- [program.h](../../../../src/program/program.h) - what the module's sources share: the run, its plugins and scopes, and their steps
- [run.c](../../../../src/program/run.c) - one run: the host made, the host library bound, start, the plan carried out, ticks, stop and the destroy
- [running.c](../../../../src/program/running.c) - a run on its own thread: copying its options, waiting for `started`, the stop, the wait and a plugin's service
- [scopes.c](../../../../src/program/scopes.c) - opening a plugin's scope, judging its further services, offering each definition to it alone, and releasing it
- [texts.c](../../../../src/program/texts.c) - the module's texts, its log, reading a file, and the stop request
<!-- end generated -->
