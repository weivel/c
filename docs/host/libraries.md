# C libraries as host services

How a C host offers a library's functions to plugins as services. What a library declaration is, and the text a library
carries its contracts in, are the standard's `docs/library.md` and `docs/contracts.md`; the rules a host keeps for one
in any language are the core's `docs/contract/host.md`.

`weivel_c_host_load_library` (`include/weivel/c/host/library.h`) loads a C library from a declaration value, the
standard's published `weivel_standard_library`, whether the standard read it or the caller built it, and a path the
caller gives, since a declaration names none. The host binds the declared release symbol, which a library of definitions
alone need not declare, and each declared function, and registers each declared service under `WEIVEL_HOST`: a service
of bytes functions as one `weivel_c_library_service`, the service id, the declared function names in order, and a `call`
that takes the object, a function's index, the input and an answer; and a service without functions, a definition's, as
that definition. A consumer that resolves the service is answered that very object.

- A declaration may list no service and only contracts, for plugins to implement or made at run time. Such
  a library loads, its binary opened and its release symbol bound when it declares one, and registers nothing. It
  unloads as any library does.
- A library with a definition or a contract carries a text that describes them, answered by the function its declaration
  names in `described_by`. The host never links the standard, so what reads the text is the caller's to give, the
  `contracts_reader` of the host's options, a `weivel_c_contracts_reader` of five functions; the `standard` module's
  `weivel_c_standard_contracts_reader` answers the standard's own. The host has the text read, the declaration compared
  with it, then calls the function the text names for each definition once and has each table held to its text, before
  it looks up the release symbol or a declared function or builds anything. It keeps what was read until the library's
  binary closes, whatever its caller lets go of, so a table bound through `weivel_c_library_description` stays bound
  while it is held. It binds nothing itself, since a C plugin casts a definition to its header's struct, and registers
  the very pointer the function answered, with no wrapper, count or copy, through
  `weivel_c_context_register_service_awaiting_releases`, so a consumer's call through it is a plain call into the
  library.
- A text that is NULL, that the host was given no reader for, or that the reader refuses, alone, beside the declaration
  or beside a table, refuses the load as the caller's mistake with nothing registered and the binary closed again. The
  failure's `refused_text` is then the declaration's `described_by`, and the caller's own empty `refusal`, when it gave
  one in the failure, says why; one that still holds an earlier refusal is left alone, and the load goes as without it.
  A library that lacks the text's function or one the text names answers `WEIVEL_C_STATUS_MISSING_SYMBOL`, the latter
  naming the service in `missing_table`. A reader that runs out of memory answers `WEIVEL_C_STATUS_OUT_OF_MEMORY`. A
  definition or a contract in a declaration without `described_by` is refused before the library is opened.
- A call crosses no core call and takes no lock: the input is the caller's own pointer and length, handed to the
  library for the call, and the output is answered in place, as a `weivel_c_bytes` holding the library's own
  pointer. `weivel_c_bytes_release`, also reachable as the object's `release_bytes` for a plugin that links nothing of
  the layer's, hands it to the library's release symbol once and empties it; releasing the emptied struct again does
  nothing.
- A status other than 0 answers `WEIVEL_C_STATUS_FAILED` with the status and the body, and `body_is_utf8` says
  whether the body is well-formed UTF-8, so it reads as the text saying why; an empty body counts as UTF-8.
- A declaration the caller built is refused as the caller's mistake, `WEIVEL_C_STATUS_MISUSE` told to nobody else,
  when it has a function of another kind (named), neither a service nor a contract, an id it lists twice, or an
  id a registration under the host already holds, a plugin's, another live library's or the host's own (the id
  named): registering under `WEIVEL_HOST` replaces a registration, so loading it would silently take that service
  over. The id is looked for in the layer's own records of every registration, never by a get, so a refused load
  leaves the host holding nothing it would later hear revoked. The refusal holds against every registration made
  before the load call; a plugin registering the same id on another thread while the load runs can still be
  replaced, and closing that window needs a register-if-absent call for `WEIVEL_HOST` in the core, which it does not
  have. The host's own registrations are held in the layer both ways, on whichever thread each runs:
  `weivel_c_host_register_service` claims its id on the host's list under the host's lock before it asks the core,
  refusing, `WEIVEL_C_STATUS_MISUSE`, an id a live library declares, and a load kept while that claim stands is
  refused naming the id. A library that is none, or lacks its release symbol or a function's, is answered as a value
  naming what is missing.
- The library's record is kept on the host's list before any service is registered, so a load that does not finish
  once one is (the destroy begun meanwhile, or a later service's registration refused) is undone as an unload is: an
  object a consumer was told of meanwhile answers `WEIVEL_C_STATUS_UNLOADED`, nothing stays registered, and the binary
  closes once nothing holds it.
- `weivel_c_host_load_library_withholding` loads a library as the load above does but registers none of the ids it
  names, so no plugin reaches those and only the caller does, through `weivel_c_library_definition`, which answers the
  pointer a service's function answered at the load, withheld or not: how a host program binds the
  standard's `weivel.host` and `weivel.scope` for itself ([the program doc](../program.md)). A withheld id is no id the
  library holds under the host, so another library may declare it too, and the host may register or offer it.
- A `contracts` entry registers nothing. Its contract is published to the plugins' contexts until the unload, so every
  provide of its capability is checked against it ([the context doc](../context.md)); a contract of no capability is the
  caller's mistake, and so is a capability the declaration lists twice, or another live library publishes a contract
  for, named in `taken_id`. `weivel_c_library_contract` answers the description for a capability, by which a host
  program crosses it between programs ([the program doc](../program.md)).
- `weivel_c_host_unload_library` unregisters every service of the library at once, and every later call through a
  bytes object a consumer still holds answers `WEIVEL_C_STATUS_UNLOADED`. A definition is called directly, so no call
  to it can be refused: its unregistration revokes every holding of it, and each holder lets go with
  `weivel_c_context_release_holding`. Its binary closes only once no call runs in it, no bytes it answered are held and
  the host's own context has heard `WEIVEL_C_PLUGIN_EVENT_HOLDINGS_RELEASED` for every one of its definitions, on
  whichever of them ends last, so nothing ever calls into a closed library and bytes still held stay readable. A call,
  each held body and each definition not yet released count themselves on one atomic word per library, which is also
  how an unload is seen; the host's own lock guards only its list of libraries. A holding the core ends with its
  holder, released, quarantined or forgotten, counts as released.
- The destroy unloads every library, the last loaded first, after every plugin release and its events and steps,
  before the core is destroyed, and `weivel_c_host_free` refuses while bytes a library answered are still held. A
  definition whose release the core never told, its holder never letting go or its service still registered as the
  destroy began, keeps its binary open until `weivel_c_host_free`, which closes it. A close refused once the host is
  destroyed, when the last body held across the destroy is released, is told to nobody.
- A library whose binary closed is unmapped, on every system, also when it had the system run its code as a thread ends,
  as one written in Rust does. A thread that ran its code and ends later would crash, so such a library has to keep
  itself loaded ([the entry doc](entry.md)): on Linux and macOS by a `dlopen` of itself with `RTLD_NODELETE`.
