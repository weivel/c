# `program`

The host program, as the core's `docs/contract/program.md` asks of a language's `program` module: it carries out the
standard's `weivel/host.h` and nothing more, every decision the provider's. It is a library of its own,
`weivel_c_program`, standing on the host and on the optional [`standard`](standard.md) module, through which it reads
every file, and the `weivel-host` binary, its command line. It holds no interface of its own to draw; a program with one
starts a run with `weivel_c_program_start` and draws while the run goes on. Its files are listed in
[its source doc](source/src/program/README.md).

## Its surface

`include/weivel/c/program.h` declares it:

| item | what it is |
|---|---|
| `weivel_c_program_options` | a run of the provider library at `host_library`, its declaration the `library.json` beside it, over the core at `core_library`; `arguments` are handed to `start`, `stop` is the run's stop request (one of the run's own when NULL), `log` receives what went wrong and every log record of the host, `error_sink` the failures of plugins' callbacks, and `entry_symbol` names the symbol each plugin's library exports its entry provider under, `weivel_c_plugin_entry` when NULL |
| `weivel_c_program_start` | starts the run on a thread of its own and answers once `started` has been told every plugin's outcome, or once the run ended without getting that far |
| `weivel_c_running_program_service` | the object the plugin whose manifest's `importName` is the one named itself registered under an id, and still has; none for a registration of another plugin or of the host, and once the run has begun to end |
| `weivel_c_running_program_stop`, `weivel_c_running_program_wait` | the stop request, and waiting for the exit code the run ends with |
| `weivel_c_running_program_free` | frees a run, waiting for its end first |
| `weivel_c_program_run` | the run from start to end, answering its exit code |
| `weivel_c_stop_request_make`, `_request`, `_is_requested`, `_free` | a stop request a caller shares with a run: once requested it stays requested |
| `weivel_c_program_main` | the `weivel-host` binary's command line, `weivel-host [--core <path>] [--end-within <milliseconds>] <host library> [arguments...]`, the core's shared library found beside the binary unless named, each terminate signal of the platform a stop request, the process ended within a bound (below) |
| `weivel_c_program_process_exit_code` | a run's exit code modulo 256, the byte a process's exit status holds on every platform |

## One run

The program loads the core by path and makes a host that reads a library's text through the standard module's
`weivel_c_standard_contracts_reader`. It reads the declaration beside the library it was started with through the
standard, loads that library with `weivel_c_host_load_library_withholding`, withholding `weivel.host`, `weivel.scope`
and `weivel.events`, takes the definition of `weivel.host` it serves (`weivel_c_library_definition`) as
its provider, and calls `start` with its arguments. A `start` that does not answer OK ends the run with exit code 1
and nothing else called. Otherwise, whatever happens next, it calls `stop` last, once, and exits with the code `stop`
answered, or 1 when `stop` does not answer OK.

A plan whose mode is neither SERVE nor ACTION, or an ACTION plan naming `action_service` without `action_method`, the
other way round, or either one empty, is malformed and ends the run before any library is loaded. The plan's libraries
are loaded in order, each withholding the same three ids, and the first that will not load ends the run. Scopes are
asked of the first loaded library that serves `weivel.scope`, the one the program was started with
first; with none, every plugin's scope opens empty.

Every plugin of the plan is then admitted, in its order and before the first is activated. Its manifest is read and
validated through the standard (`weivel_standard_load_manifest`) and registered with the entry its plan names, read by
`weivel_c_entry_load`, before anything else of it, and one that cannot be read or is refused is told as REFUSED and
gets no scope. Its scope is then opened, each definition the scope answers offered to that plugin alone under the
standard's id for it with `weivel_c_host_offer_to_plugin`, and then, when the scope's `size` holds them, each further
service it lists under that service's own id, once `weivel_standard_description_check` passed its description. A scope refused, or one that cannot be offered, is
released again, every offer already made withdrawn, and the plugin is told as REFUSED, not activated: a further
service under one of the standard's seven ids, or an id the manifest of another plugin of the plan provides, or with
no description or one the check refuses, or a NULL list beside a count above zero, is refused before anything is
offered, and a NULL or empty id, a NULL definition, an id given twice, or an id a loaded library declares, as one of
the four may be, when its offer is refused, the core's refusal in the detail when it gave one. A plugin refused is
told so even when the detail saying why cannot be made, a fixed detail in its place. A plugin that registers such an
id without listing it fails its own activation, told as FAILED. Then each admitted plugin is activated in the plan's
order: its activation, `weivel_c_host_activate` of that plugin alone, is waited out before the next one's begins:
active is ACTIVATED, the core's refusal to open or plan it is REFUSED, and anything else is FAILED, its detail the
outcome's refusal or the reason the core's ledger keeps. `started` is told every outcome in the plan's order.

At each plugin's turn, before anything else of its activation, the program asks the core whether the plugin can be
given what it was built with (`weivel_c_host_supports`, in `compatibility.c`): the `contracts` its manifest names are
compared with `weivel.c` at `WEIVEL_C_CONTRACT_REVISION`, every service a loaded library offers plugins at the
revision its declaration states, `weivel.events`, and what the plugin's own scope answers. The revision of a scope's
four definitions is read from the description of `weivel.scope`, which nests theirs, so it is the revision its
provider was built with and not the one this program was; a further service's is its description's. A plugin the core
refuses is told as REFUSED with the core's detail, its scope released. A service it only wishes for that is offered at
an earlier revision is withheld from it alone (`weivel_c_host_withhold_from_plugin`) and logged as a warning, so a get
of it answers none. It names every other plugin that is activated or still to come beside that, with what that one is
offered itself, and the core judges which of them will bring what they provide. That is everything the run has, so a
needed service nobody brings refuses the plugin, a later contract of its name is named, and the order of the plan
decides nothing but for a plugin whose activation fails. A capability of another plugin is not compared yet.

The run holds one event bus of the standard's (`weivel/event_bus.h`), made once the libraries loaded, its queues
holding the plan's `event_queue_capacity`; a capacity the bus refuses ends the run as a malformed plan does. A plugin
whose manifest declares any event, as its ledger row shows, gets its own `weivel.events` from the bus under the
identity the core registered it with, once its scope was offered and before its activation, offered to it alone; one
that cannot be offered is refused as a scope that cannot be offered is, and a plugin declaring no event is offered
none. Being offered follows from declaring, as the four follow from the scope, whatever the plugin consumes. A plugin
whose activation is not ACTIVATED has its events withdrawn and closed at once, so its subscriptions hear nothing more.
The bus wakes the run through its stop request, and the program delivers on its own thread, once at each point: after
each plugin's activation, after an action and before `finished`, before each tick, and whenever something wakes a
serving run. The bus and the calls between programs share that one wake, and after each the program delivers and tells
of its joins, so neither hides the other; a tick that has come goes before a wake, so listeners waking the run without
end never hold a tick back.

A stop requested before `started` returned takes effect then, with no tick and no action. In SERVE mode the program
ticks at once, then at each time a tick answered, reading its clock again before each tick and at least each second
while it waits, so a clock set forward or a machine that slept is noticed, and waiting again while it still reads
before that time, until a stop is requested. Before each tick it tells the provider what became of its joins (below),
and a state told is followed by a tick at once; a tick answering no next time is followed by a wait for that or for
the stop request alone, and a `has_next` of neither 0 nor 1 ends the run. In ACTION mode it never ticks; it runs the
method or the action as below, and tells `finished` how it ended, a failure with a fixed detail when one it cannot
find has no detail that could be made. A stop requested while the action runs takes effect once `finished` returned.

Before `stop` the program gives up every connect still under way, withdraws every provider it serves, ends its
exports' connections and waits until each provider is idle (below), releases every
plugin it registered, the last first, then that plugin's scope, and then withdraws and forgets its events, each whatever
became of the one before, then ends its imports and destroys the wire's driver, and then destroys the bus; after `stop`
it releases the plan and destroys the host, which unloads every library.
A text in C cannot hold a NUL, so nothing the program tells the provider needs one written out.

## Calls between programs

A plan's `exports` and `imports` (`weivel/host.h`) cross calls to and from host programs in other processes. The wire
is the standard's, all of it: its driver (`weivel/wire_driver.h`) runs the engine (`weivel/wire_engine.h`), which holds
the handshake, the codec, the frames, the list, every table and bound and the calls themselves, made through libffi on
the driver's pool, so C writes no codec, frame or call of its own (the standard's `docs/wire.md`). The program is the
glue around it: it makes the driver once the plan's libraries are loaded, or with the first join of a run whose plan
named no export and no import, and acts on the records a C host acts on. An export or an import that fails, refused or
broken, is logged and left out; the run goes on.
**The program connects no import again by itself**, also when only a loaded computer let the handshake's five seconds
pass. What an import of the plan provided is missing until the provider answers a join to the same program; a join that
ended is told to the provider, which decides whether to answer another. The log names a deadline that passed, and says
nothing when the other program closed the connection or died.

- Every contract a loaded library publishes (`weivel_c_library_contract`) is handed to the engine, no two libraries
  publishing one under a capability, since the host refuses the later load; the engine checks it and fingerprints it,
  and one it refuses is logged and never crosses. An export serves, and an import mirrors, only a capability whose
  contract the engine took. One there was no memory to hand in is handed in again with the next join.
- **Before the plan's plugins are activated**, each export is registered with the engine and listened at with its
  secret, and each import connected with its own. The run then waits until the engine's LISTED record says each
  import's list was read whole and every mirror of it settled, or its connection ended, so the plan's plugins find what
  is imported when they are activated. The wait has no time of its own: an empty list is told read at once, and the
  engine's list deadline ends a connection that never lists. A stop requested while they connect has the driver give up
  every connect (`weivel_standard_wire_driver_stop_connecting`), so a busy endpoint, which is waited for up to five
  seconds, holds up no stop; the log tells each as given up, not as failed.
- **A join**, one more import a tick answers while the run serves, holds nothing of the run up. Each is copied and
  connected on a thread of its own, since a busy endpoint takes no connection for up to five seconds, and its list and
  its mirrors go the way of the plan's. The provider is told each state on the run's own thread, between ticks:
  CONNECTING once the thread runs, or NOT_OPENED when there was no memory, for a contract of a loaded library included,
  or no thread for it; LISTED once the list was read whole and every mirror of it settled, with what the active ones
  provide; and ENDED once the connection is over and each mirror plugin has left the core, a release that had to wait
  behind a dispatch included, so the names are free for the next join. A mirror whose name still stands is refused as
  any plugin's is, so its capability is missing from what LISTED names. What the engine says of a connection before the
  connect that made it returned is kept until then, in a record made with the join, so it never lacks memory. The
  program logs a join's failure as INFO, since the provider is told of it, and logs each import's before it notes it and
  outside its lock, since the log is the embedder's code and may wait for the run. It overwrites its copy of a join's
  secret once the connect answered. A malformed answer ends the run with none of its joins taken.
- **Each provider another program lists** reaches the run as one MIRROR record carrying every capability of it whose
  contract the engine took alike: the run registers one mirror plugin with the provider's import name and identity,
  providing each capability with the engine's stand-in for it, starts its activation alone, and reports its outcome
  through `mirrored` once it is heard, never waiting for it inside the record's handler. A mirror reported refused is
  forgotten by that report and never called; its plugin, when one was registered, is released as soon as the refusal
  is known. A mirror withdrawn, by a LIST_UPDATE or its connection's
  end, reaches the run as WITHDRAWN: its plugin is released, so its holders hear it revoked, and the mirror is
  forgotten, after which its stand-in answers REFUSED.
- **Once the plan's plugins were activated**, each activated plugin's implementations of the capabilities an export
  names (`weivel_c_host_plugin_implementation`) are provided to the engine in one call, as one provider an importer
  stands one mirror for, which the engine serves through their C definitions; a mirror is never provided.
- **A provider is withdrawn before its plugin is released, and the run waits for it to be idle.** Mid-run, which only
  a test does, the run releases the plugin after the engine's PROVIDER_IDLE: every connection that listed it answered
  the withdrawal or ended, every call in flight into it returned, and everything it answered was released. At the end
  it releases the plugin first, which is the plugin's signal to stop the work a call into it still does, and waits for
  PROVIDER_IDLE after (weivel rev 48); the wait names the provider it waits on, once after five seconds and every minute
  after, and lets go of its lock to log that, as the wait for the cancels does. A provider whose plugin leaves ACTIVE without the run deactivating it, quarantined or released, is
  withdrawn as the core reports its implementation gone, through a watch of each capability the run serves, so the
  engine refuses every later call into it.
- **At the end** the run first has every connect under way answer (`weivel_standard_wire_driver_stop_connecting`) and
  waits for its thread, and tells nothing of a join any more; then it withdraws its providers, ends every connection
  the driver accepted for its exports
  (`weivel_standard_wire_driver_accepted`, one whose CONNECTED record is still queued included), so a call waiting on
  one ends at once, its outcome unknown to its caller unless the call never left, and waits for the driver's
  `cancels_ran` on each, the engine's word that every cancel that drop queued has run (weivel rev 59), so no cancel reaches a deactivated plugin and nothing waits for a time; then it
  releases its plan's plugins, waits for each provider to be idle, ends each import, whose mirrors are withdrawn and
  forgotten in the engine's order, waits until every import ended and every mirror was forgotten, and destroys the
  driver while the libraries whose contracts it holds are still loaded.
- The core's ledger shows a mirror as the plugin it is registered as, under the provider's import name and identity;
  it carries no field marking it remote, so the program's log says which plugins are mirrors and where they stand for.

## Methods and actions in C

`weivel/host.h` leaves the realisation of a service's methods and an entry's actions to each binding with a host
program. In C both are a `weivel_c_operation` (`include/weivel/c/context/operations.h`): a name, a function and the
data it is called with. The function takes the action's arguments as a value tree of the standard's and answers
`WEIVEL_C_STATUS_OK` with its result in a `weivel_c_operation_answer`, kind NONE for nothing, or any other status with
a reason; the answer carries a `release` the caller calls once it has read it. It runs on the program's thread for as
long as it takes.

- A service with methods is a `weivel_c_methods`, a list of operations, which a plugin registers with
  `weivel_c_context_register_methods`; a consumer of the service is answered the `weivel_c_methods` itself. An ACTION
  plan naming `action_service` and `action_method` calls the method of that name of the methods the plugin itself
  registered under that id (`weivel_c_host_plugin_methods`); a service the plugin did not register as methods, one
  another plugin registered, or a name the methods do not list is told to `finished` as a failure, and never falls back
  to the entry's actions.
- An entry's actions are the `actions` the entry appends to its first shape (`include/weivel/c/host/entry.h`). An ACTION
  plan naming neither calls the action `action_name` of the plugin's entry (`weivel_c_host_entry_action`); an entry that
  offers none of that name is told to `finished` as a failure.

## Stop requests and signals

A run's stop request is a `weivel_c_stop_request`, shared by the run and whoever started it, and once requested it
stays requested; `weivel_c_running_program_stop` and the options' `stop` are the same request. The command line hooks
SIGINT and SIGTERM on POSIX systems with `sigaction`, and Ctrl+C and Ctrl+Break on Windows with
`SetConsoleCtrlHandler`, each handler only setting a flag. A thread of the program's, started before `start` is called
so that a signal arriving before `start` answered is kept, reads the flag, turns it into the stop request and then
bounds the end.
`sigaction` rather than `signal`, because under strict POSIX glibc's `signal` resets the handler once it ran.

## The end is bounded

A plugin whose release never returns, or a library whose unloading never does, would keep a program that was asked to
end. So the command line's process ends within `--end-within` milliseconds, a whole number from 1 to 2147483647, 15000
(`WEIVEL_C_PROGRAM_END_WITHIN_MILLIS`) unless a program's caller says otherwise, the same option and the same default in
every language's host program (`src/program/ending.c`).

- The time counts once, on a clock no change of the system's time moves and that stands still while the machine sleeps,
  from the stop request, whatever the run was doing then, or, when none came, from the moment the run left its plan: a
  tick refused, an action finished, a failure. It goes on past `stop` and past the end of `main`, until the process is
  gone.
- A request counts during an activation and during an action too, since one that hangs has to end as well. Whichever
  outlasts the bound is cut off, and `started`, `finished` and `stop` are then never called. A program whose actions or
  activations take long after a request passes a longer bound.
- A run that ends in time is not touched, and it ends as soon as it can: the bound is no wait.
- When the time is over, the program says on standard error what has not ended: the plugin being activated or released
  by its manifest, the action by its name, the imports that have not been connected or have not settled, the calls
  other programs made into this one, or the closing of the calls between programs. It writes out what its C streams
  still hold, for at most a second more, and ends the process where it stands. It exits with the code `stop` answered,
  or with 1 when `stop` had not answered, as it was then never called or never returned.
- A terminate signal that arrives once the run ended, while something a plugin or a library left still holds the
  process, ends it at once in the same way. A further one that arrives before the run ended changes nothing.
- On Windows a library that hangs as it is loaded or unloaded holds the loader's lock, and a terminate signal is heard
  on a new thread that waits for that lock. Such a signal goes unheard; a bound that counts already still ends the
  process.
- Whoever writes a plugin has that long from the stop request, together with every other plugin of the run, to leave.
  What must not be lost is saved in `deactivate` first, before anything that can wait. A thread a plugin leaves behind
  holds nothing up, and ends with the process.
- On Linux a plugin's library stays loaded until the process ends ([the entry doc](host/entry.md)), so its destructors run
  past the end of `main`, within the same bound.
- A host library that ends its plugins itself, with a shorter time of its own, comes first and can still log and clean
  up. Whatever it leaves for `stop` to remove stays when the program's time is over before.
- Only the command line does this, since the process is its own. A program that starts a run with
  `weivel_c_program_start` keeps its process: it asks the run to stop, waits as long as it likes on a thread of its own,
  and ends its process itself.
- A host whose destroy never finishes, as when a plugin never releases a library's answer, holds the process until the
  bound. A run started with `weivel_c_program_start` leaves such a host unfreed after 30 seconds.
- On Windows, once `main` returned, the system ends every other thread before it tells each library still loaded that
  the process ends. A library that hangs there, one a plugin kept loaded, is out of the bound's reach.

## What differs from the other host programs

- The command line takes no `--standard`: the C program links the standard, as the `standard` module does, so a path
  could only name a second copy it would never call, and it refuses the option rather than ignore it.
- A plugin of the program is a C plugin. One that calls its context links the layer's shared library, `weivel_c`,
  which the binary links too, so the plugin and the program share one copy of the layer.
- The program gives its host no scheduler, so a plugin's want that needs the time is refused as the caller's mistake.
