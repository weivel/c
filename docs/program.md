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
| `weivel_c_program_main` | the `weivel-host` binary's command line, `weivel-host [--core <path>] <host library> [arguments...]`, the core's shared library found beside the binary unless named, each terminate signal of the platform a stop request |
| `weivel_c_program_process_exit_code` | a run's exit code modulo 256, the byte a process's exit status holds on every platform |

## One run

The program loads the core by path and makes a host whose description check is the standard module's
`weivel_c_standard_check_description`. It reads the declaration beside the library it was started with through the
standard, loads that library with `weivel_c_host_load_library_withholding`, withholding `weivel.host`,
`weivel.scope` and `weivel.events`, takes the definition of `weivel.host` it declares described (`weivel_c_library_definition`) as its
provider, and calls `start` with its arguments. A `start` that does not answer OK ends the run with exit code 1 and
nothing else called. Otherwise, whatever happens next, it calls `stop` last, once, and exits with the code `stop`
answered, or 1 when `stop` does not answer OK.

A plan whose mode is neither SERVE nor ACTION, or an ACTION plan naming `action_service` without `action_method`, the
other way round, or either one empty, is malformed and ends the run before any library is loaded. The plan's libraries
are loaded in order, each withholding the same three ids, and the first that will not load ends the run. Scopes are
asked of the first loaded library whose declaration describes `weivel.scope`, the one the program was started with
first; with none, every plugin's scope opens empty.

Each plugin of the plan is then taken in turn. Its manifest is read and validated through the standard
(`weivel_c_standard_register_manifest`) and registered with the entry its plan names, read by `weivel_c_entry_load`,
before anything else of it, and one that cannot be read or is refused is told as REFUSED and gets no scope. Its scope
is opened immediately before its activation, each definition the scope answers offered to that plugin alone under the
standard's id for it with `weivel_c_host_offer_to_plugin`, and then, when the scope's `size` holds them, each further
service it lists under that service's own id, once `weivel_standard_description_check` alone passed its description
(a definition made for one plugin has no `answered_by` to call). A scope refused, or one that cannot be offered, is
released again, every offer already made withdrawn, and the plugin is told as REFUSED, not activated: a further service
under one of the standard's seven ids, or an id another plugin of the plan has registered, or with no description or one
the check refuses, or a NULL list beside a count above zero, is refused before anything is offered, and a NULL or empty
id, a NULL definition, an id given twice, or an id a loaded library declares, as one of the four may be, when its
offer is refused, the core's refusal in the detail when it gave one. A plugin refused is told so even when the detail
saying why cannot be made, a fixed detail in its place. A plugin later in the plan that provides such an id has not
registered it when the scope opens, so it is that later plugin whose activation fails, told as FAILED; one registering
it between the judgement and the offer leaves the offer standing beside it, and the scope's plugin then fails its
activation, told as FAILED rather than REFUSED. Its activation, `weivel_c_host_activate` of that plugin alone, is then
waited out before the next plugin's scope is opened: active is ACTIVATED, the core's refusal to open or plan it is
REFUSED, and anything else is FAILED, its detail the outcome's refusal or the reason the core's ledger keeps.
`started` is told every outcome in the plan's order.

The run holds one event bus of the standard's (`weivel/event_bus.h`), made once the libraries loaded, its queues
holding the plan's `event_queue_capacity`; a capacity the bus refuses ends the run as a malformed plan does. A plugin
whose manifest declares any event, as its ledger row shows, gets its own `weivel.events` from the bus under the
identity the core registered it with, once its scope was offered and before its activation, offered to it alone; one
that cannot be offered is refused as a scope that cannot be offered is, and a plugin declaring no event is offered
none. Being offered follows from declaring, as the four follow from the scope, whatever the plugin consumes. A plugin
whose activation is not ACTIVATED has its events withdrawn and closed at once, so its subscriptions hear nothing more.
The bus wakes the run through its stop request, and the program delivers on its own thread, once at each point: after
each plugin's activation, after an action and before `finished`, before each tick, and whenever the bus wakes a
serving run, a tick that has come going before a wake so listeners waking the run without end never hold a tick back.

A stop requested before `started` returned takes effect then, with no tick and no action. In SERVE mode the program
ticks at once, then at each time a tick answered, reading its clock again before each tick and waiting again while it
still reads before that time, until a stop is requested; a tick answering no next time is followed by a wait for the
stop request alone, and a `has_next` of neither 0 nor 1 ends the run. In ACTION mode it never ticks; it runs the
method or the action as below, and tells `finished` how it ended, a failure with a fixed detail when one it cannot
find has no detail that could be made. A stop requested while the action runs takes effect once `finished` returned.

Before `stop` the program stops serving its exports, releases every plugin it registered, the last first, then that
plugin's scope, and then withdraws and forgets its events, each whatever became of the one before, then waits out the
calls its exports still make and ends its imports, releasing every mirror, and then destroys the bus; after `stop` it
releases the plan and destroys the host, which unloads every library.
A text in C cannot hold a NUL, so nothing the program tells the provider needs one written out.

## Calls between programs

A plan's `exports` and `imports` (`weivel/host.h`) cross calls to and from host programs in other processes, over the
standard's wire (`weivel/wire.h`, `weivel/wire_endpoint.h`), in the frames the standard's `docs/wire.md` defines
beside the codec's. Both happen once the plan's libraries are loaded: the program listens at each export's endpoint and
connects to each import's before it activates the plan's plugins, and serves an export's capabilities once those are
activated. An export or an import that fails, refused or broken, is logged and left out; the run goes on.

- A capability crosses by the contract the first loaded library publishing one under it publishes
  (`weivel_c_library_contract`), checked by the standard, made ready by `weivel_standard_wire_contract_make` and
  fingerprinted. One the wire refuses, a CONTEXT, a DEFINITION or a description reached from an operation, does not
  cross, and neither does one beyond this binding: a definition holding no context, more than 16 operations, an
  operation of more than six parameters after its context, or a `double` input, since C passes every input that
  crosses in one 64-bit word through a typed call per count of words (`invoke.c`).
- **The export** listens with the export's secret, and on each connection that proved it writes the list: every
  implementation an activated plugin of the plan itself provides (`weivel_c_host_plugin_implementation`) of each
  capability the export names, with that plugin's import name and identity. A mirror is never in it. A thread per
  connection reads its calls: an operation the description lists as blocking runs on a thread of its own, and every
  other one, a release or `cancel` among them, on the reader itself, so a `cancel` reaches a call in flight. Each call
  is decoded, made with an empty answer for each answer and the refusal, its answers encoded, and each released at once
  through the provider's own release. A handle answered is kept under an id, per connection, until a one-way release
  of it, or until the connection ends, which releases every handle it holds; a handle a call in flight reads, and one
  whose answer is still being released, is released once that call is done with it, so the provider releases each
  handle once.
- The export calls a provider only while the run serves and the providing plugin is active; otherwise it refuses the
  call itself, saying the plugin no longer provides the capability. Once the run stops serving, before its plugins are
  released, nothing is called into a provider, and what a call still in flight answers is dropped without the
  provider's release, which the plugin's deactivate owns. An operation that lies past the `size` the provider's
  definition begins with is never called: a call of it is refused, and an answer needing a release past it is not
  released. At most 16 blocking calls are in flight on one connection and 64 on one export; a call past either is
  refused with that reason rather than given a thread.
- **The import** connects with the import's secret, waits at most the handshake's five seconds for the list, refuses a
  connection that has not listed by then and a list of another wire version, and for each
  entry whose contract a loaded library publishes alike, the same fingerprint, stands a mirror plugin: registered with
  the provider's import name and identity, providing each capability that provider exports with a stand-in definition
  laid out by the contract's description, then activated alone. Each operation of a stand-in is a trampoline that makes
  the call in the other program and blocks its caller until the answer comes, as C's binding makes every call on the
  caller's thread; a handle the other side answered stands as its id, a release of a handle crosses as a one-way frame,
  and a release of an answer or refusal frees what its decode allocated. When the connection ends, every call still
  waiting answers REFUSED, with a detail of the binding's own in an operation's refusal when it takes one, never a new
  status of the core's, and every mirror is released, so its holders hear it revoked. A connection that ends while the
  import is still standing its mirrors stands no more of them, and the import releases each it stood before the plan's
  plugins are activated, so no plugin of the run finds one. A run lists only after its own imports and activation, so
  two runs importing from each other each wait out the list's deadline and go on without the other's mirrors: a plan
  doing so never hangs, and serves nothing across that pair, so a provider plans each import from a program started
  earlier.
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
so that a signal arriving before `start` answered is kept, reads the flag and turns it into the stop request.
`sigaction` rather than `signal`, because under strict POSIX glibc's `signal` resets the handler once it ran.

## What differs from the other host programs

- The command line takes no `--standard`: the C program links the standard, as the `standard` module does, so a path
  could only name a second copy it would never call, and it refuses the option rather than ignore it.
- A plugin of the program is a C plugin. One that calls its context links the layer's shared library, `weivel_c`,
  which the binary links too, so the plugin and the program share one copy of the layer.
- The program gives its host no scheduler, so a plugin's want that needs the time is refused as the caller's mistake.
