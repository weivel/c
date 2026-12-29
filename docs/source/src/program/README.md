The `program` module: the host program, its own library `weivel_c_program` and the `weivel-host` binary. One run goes from `run.c`'s loading of the host library to its destroy of the host; `plugins.c` takes each plugin of the plan in turn, `scopes.c` gives it its scope, `compatibility.c` asks the core whether it can be given what it was built with, `events.c` its events and the run's deliveries, and `actions.c` runs an ACTION plan's method or action; `crossing.c` drives the standard's wire driver for the plan's exports, `imports.c` connects the plan's imports and those a tick answers, which `joins.c` takes and tells the provider of, `contracts.c` hands it the loaded libraries' contracts, `providers.c` provides and withdraws the plan's implementations and `mirrors.c` stands a mirror plugin for each entry another program lists, sharing `crossing.h`; `running.c` starts a run on its own thread for a caller, and `command_line.c` is the binary's command line. What a run does, step by step, is [the program doc](../../../program.md)'s. The platform's lock and condition, thread, clock, own directory and terminate signals are `platform.h`'s, one source per platform.

<!-- generated: source-children -->
- [actions.c](../../../../src/program/actions.c) - choosing the method or the entry's action an ACTION plan names, calling it, and telling `finished`
- [command_line.c](../../../../src/program/command_line.c) - the `weivel-host` command line and the exit code
- [compatibility.c](../../../../src/program/compatibility.c) - the contracts a plugin is offered, the core's answer to them, and the optional services withheld for it
- [contracts.c](../../../../src/program/contracts.c) - the contracts the loaded libraries publish, handed to the wire's engine
- [crossing.c](../../../../src/program/crossing.c) - the wire's driver made for the plan or for the first join, the exports and their connections, and the crossing's end in order
- [crossing.h](../../../../src/program/crossing.h) - what the crossing sources share: the run's driver, its imports, providers and mirrors
- [ending.c](../../../../src/program/ending.c) - the terminate signals forwarded as the stop request, and the process ended once its run took too long to leave
- [events.c](../../../../src/program/events.c) - the run's event bus: making it, giving a plugin that declares events its own, delivering, and closing and forgetting them
- [imports.c](../../../../src/program/imports.c) - each import connected, the plan's in turn and a join on a thread of its own, its records noted whichever comes first, the wait for the plan's lists, and every import ended
- [joins.c](../../../../src/program/joins.c) - the joins a tick answered: checked, taken, the provider told how far each is, and every connect given up at the run's end
- [main.c](../../../../src/program/main.c) - the `weivel-host` binary's `main`
- [mirrors.c](../../../../src/program/mirrors.c) - one mirror plugin for each provider another program lists: registered, activated and reported, released at once when refused, then released and forgotten once withdrawn
- [platform.h](../../../../src/program/platform.h) - what the module needs of its platform: a lock and condition, a thread, the clock, the process's end, its directory and the signals
- [platform_posix.c](../../../../src/program/platform_posix.c) - the platform on POSIX systems
- [platform_windows.c](../../../../src/program/platform_windows.c) - the platform on Windows
- [plugins.c](../../../../src/program/plugins.c) - registering, scoping and activating each plugin of the plan alone, and releasing them the last first
- [program.h](../../../../src/program/program.h) - what the module's sources share: the run, its plugins and scopes, and their steps
- [providers.c](../../../../src/program/providers.c) - each activated plugin's implementation provided to an export, withdrawn until idle before its plugin is released, and withdrawn at once when the core says its plugin left
- [run.c](../../../../src/program/run.c) - one run: the host made, the host library bound, start, the plan carried out, ticks, stop and the destroy
- [running.c](../../../../src/program/running.c) - a run on its own thread: copying its options, waiting for `started`, the stop, the wait and a plugin's service
- [scopes.c](../../../../src/program/scopes.c) - opening a plugin's scope, judging its further services, offering each definition to it alone, and releasing it
- [texts.c](../../../../src/program/texts.c) - the module's texts, its log, reading a file, and the stop request
<!-- end generated -->
