#ifndef WEIVEL_C_PROGRAM_PROGRAM_H
#define WEIVEL_C_PROGRAM_PROGRAM_H

/**
 * @file
 * What the sources of the `program` module share. None of it is exported from the library.
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <weivel/c/context/operations.h>
#include <weivel/c/host.h>
#include <weivel/c/host/library.h>
#include <weivel/c/program.h>
#include <weivel/event_bus.h>
#include <weivel/host.h>
#include <weivel/scope.h>
#include <weivel/standard.h>

#include "platform.h"

/** How far a run is: at its plan, leaving its plugins, or past `stop`. */
typedef enum run_stage { RUN_AT_ITS_PLAN, RUN_LEAVING, RUN_STOPPED } run_stage;

struct weivel_c_stop_request {
    program_signal *signal;
    /** Guarded by the signal's lock. */
    uint32_t requested;
    /**
     * Guarded by the signal's lock: 1 once the run's event bus or its crossing woke it, until the serving run looks at
     * both. It lives beside the stop because a serving run waits on the stop's signal alone.
     */
    uint32_t woken;
    /** Guarded by the signal's lock: how far the run is, for whoever bounds its end. */
    run_stage stage;
    /** Guarded by the signal's lock: what the run waits on that may never end, one line of its own; NULL for none. */
    char *holding;
    /** Guarded by the signal's lock: what the run ends with, once it is RUN_STOPPED. */
    uint32_t exit_code;
    /** Guarded by the signal's lock: how many terminate signals had arrived when it became RUN_STOPPED. */
    uint32_t signals_until_stopped;
    /** 1 when a thread ends the process at a bound, set before the run starts. */
    uint32_t ends_the_process;
    /** Guarded by the signal's lock: has what the run's thread waits in give up once a stop is requested, or NULL. */
    void (*gives_up)(void *context);
    void *gives_up_context;
};

/** Tells whoever waits on `stop` that its run left its plan and ends, by a request or by itself. */
void program_stop_tell_leaving(weivel_c_stop_request *stop);

/**
 * Notes on `stop` what the run waits on that may never end, a line made by program_format that `stop` takes, or NULL
 * for nothing any more.
 */
void program_stop_note_holding(weivel_c_stop_request *stop, char *line);

/** Notes the same on `stop` for a line of the program's own, which stays the caller's. */
void program_stop_note_waiting(weivel_c_stop_request *stop, const char *line);

/** Notes on `stop` that `stop` answered, or never will, and the code the run ends with. */
void program_stop_note_stopped(weivel_c_stop_request *stop, uint32_t exit_code);

/**
 * Forwards the terminate signals to `stop`, then ends this process once `millis` passed since the stop was requested or
 * the run began to leave, wherever a plugin holds the program's threads: it says on standard error what has not ended,
 * writes out what the process's streams still hold, and exits with the run's code once it is known, with
 * WEIVEL_C_PROGRAM_FAILED_RUN_EXIT before. A terminate signal that arrives after the run ends the process at once.
 * `stop` lives as long as the process. Answers 0 when no thread could be started.
 *
 * @implNote A signal's handler may only count, so the thread reads the count and makes the request. It runs from before
 * `start` is called, so a signal that arrives before `start` answered is kept as weivel/host.h asks.
 */
int program_bound_the_end(weivel_c_stop_request *stop, uint32_t millis);

/**
 * Has the request itself call `gives_up` while the run's own thread waits where it hears no stop, at once when a stop
 * is requested already; NULL ends that, after which no call of it runs. It is called under the request's lock.
 */
void program_stop_have_give_up(weivel_c_stop_request *stop, void (*gives_up)(void *context), void *context);

/** 1 once the stop is requested, else 0. */
int program_stop_is_requested(weivel_c_stop_request *stop);

/** What ended a wait of a serving run. */
typedef enum program_wait_end { WAIT_TIMED_OUT, WAIT_STOPPED, WAIT_WOKEN } program_wait_end;

/**
 * Waits until the stop is requested, or the clock reads `until` (milliseconds since the Unix epoch; negative for no
 * time), or the event bus or an import wakes the run, which it answers as WAIT_WOKEN after clearing the wake, so the
 * caller looks at both. A stop requested meanwhile wins, and then a time that has come, which leaves the wake set, so
 * listeners waking the run without end never hold back a tick that is due.
 */
program_wait_end program_stop_wait_or_wake(weivel_c_stop_request *stop, int64_t until);

/** Marks the stop request `stop` woken and wakes whoever waits on it: the event bus's `wake`, and the crossing's. */
void program_stop_wake(void *stop);

/** Writes one line of the program's own, of a weivel_log_level, to the run's log. */
void program_log(const weivel_c_log *log, uint32_t level, const char *format, ...);

/** A service a loaded library offers every plugin, the id the run's own copy, and the revision its declaration states. */
typedef struct run_service {
    char *id;
    uint32_t revision;
} run_service;

/** The library a run loaded, and whether it serves each of the two services the program binds. */
typedef struct run_library {
    weivel_c_library *library;
    uint32_t serves_host;
    uint32_t serves_scope;
    /** The capabilities its declaration publishes a contract for, the run's own copies. */
    char **contracts;
    size_t contract_count;
    /** The services it offers plugins, those withheld from every plugin left out. */
    run_service *services;
    size_t service_count;
} run_library;

/** A plugin's scope once opened: its definitions offered to it alone, until released. */
typedef struct run_scope {
    weivel_standard_scope scope;
    /** 1 while `scope` holds what the provider answered, so it is handed back to the provider. */
    uint32_t held;
    /** Room for the four standard definitions and every further service; NULL until the scope is offered. */
    weivel_c_plugin_offer **offers;
    size_t offer_count;
} run_scope;

/** One plugin of the plan, as the run takes it. */
typedef struct run_plugin {
    /** The plan's, valid until the plan is released. */
    const weivel_standard_host_plugin *planned;
    weivel_handle handle;
    /** Its manifest as the standard read it, for the whole run; NULL for one that could not be read. */
    weivel_standard_manifest *manifest;
    /** Why its manifest could not be read, the run's own copy, or NULL. */
    char *unread;
    /** 1 once its outcome is known. */
    uint32_t told;
    /** 1 once the host registered it. */
    uint32_t registered;
    /** 1 once its activation was told as ACTIVATED. */
    uint32_t activated;
    /** Its manifest's import name, the run's own copy; NULL until it is registered. */
    char *import_name;
    run_scope scope;
    /** What it is offered but for what other plugins provide, its ids those of the run's libraries and its open scope. */
    weivel_contracts offered;
    /** Its own `weivel.events`, made when its manifest declares any event; NULL otherwise or once forgotten. */
    const weivel_standard_events *events;
    /** The offer of `events` to it alone, until withdrawn. */
    weivel_c_plugin_offer *events_offer;
    /** What became of it, as `started` is told; `detail` the run's own copy, or NULL. */
    uint32_t state;
    char *detail;
    /** A static detail told in place of `detail` when the run's own copy could not be made; NULL for none. */
    const char *unmade_detail;
} run_plugin;

/** The options of a run, its own copy of everything it reads after weivel_c_program_start returned. */
typedef struct run_options {
    char *host_library;
    char *host_declaration;
    char *core_library;
    char **arguments;
    uint32_t argument_count;
    char *entry_symbol;
    weivel_c_stop_request *stop;
    uint32_t owns_stop;
    weivel_c_log log;
    weivel_c_error_sink error_sink;
} run_options;

/** One run, from `start` to `stop`. */
typedef struct program_run {
    run_options options;
    weivel_c_host *host;
    run_library *libraries;
    uint32_t library_count;
    const weivel_standard_host *provider;
    const weivel_standard_scopes *scopes;
    /** The description of `scopes`, which holds those of the four definitions a scope answers; NULL without scopes. */
    const struct weivel_standard_description *scopes_description;
    /** The run's one event bus, from the plan's capacity, until the plugins are released. */
    weivel_standard_event_bus *bus;
    weivel_standard_host_plan plan;
    /** 1 while `plan` holds what `start` answered. */
    uint32_t plan_held;
    run_plugin *plugins;
    uint32_t plugin_count;
    /** Its calls to and from programs in other processes, from its listen until the host is gone; NULL for none. */
    struct crossing *crossing;
    /** Guards every field below. */
    program_signal *signal;
    /** 1 once `started` was told, or the run ended without getting that far. */
    uint32_t reached;
    /** 1 once the run's plugins may be read by weivel_c_running_program_service, until they are released. */
    uint32_t plugins_readable;
    /** How many readers are inside the run's plugins now. */
    uint32_t readers;
    uint32_t ended;
    uint32_t exit_code;
} program_run;

/** Runs `run` from the loading of the core to the destroy of the host, and answers the code it ends with. */
uint32_t program_run_to_the_end(program_run *run);

/** Tells whoever waits for the run to reach `started`, once. */
void program_reach(program_run *run, uint32_t plugins_readable);

/**
 * Loads a C library from its binary and the declaration the standard reads, withholding `weivel.host` and
 * `weivel.scope` from every plugin, and keeps it on the run's list. Answers 1, or 0 with the log told why.
 */
int program_load_library(program_run *run, const char *binary, const char *declaration);

/** Reads a whole file into a buffer of its own, NUL-terminated. Answers NULL when it cannot. */
char *program_read_file(const char *path, size_t *length);

/** Copies a text into memory of its own; NULL for NULL, or when memory ran out. */
char *program_copy_text(const char *text);

/** A text made by a format, in memory of its own; NULL when memory ran out. */
char *program_format(const char *format, ...);

/** program_format over a list of arguments. */
char *program_format_list(const char *format, va_list listed);

/**
 * A detail saying why the program refused something, made by a format; NULL when memory ran out. A caller judges
 * the refusal apart from its detail, so a detail that could not be made never reads as success.
 */
char *program_detail(const char *format, ...);

/** The detail told in place of one that could not be made. */
#define PROGRAM_UNMADE_DETAIL "it was refused, and the detail saying why could not be made"

/** Activates the plan's plugins in order, each told to a run_plugin of the run. */
void program_activate_every_plugin(program_run *run);

/** Releases every plugin the run registered, the last first, and then its scope. */
void program_release_every_plugin(program_run *run);

/** The handle of the plugin whose import name is `import_name`, among those the run registered; 0 for none. */
weivel_handle program_plugin_named(program_run *run, const char *import_name);

#if defined(WEIVEL_C_TESTING)
#define WEIVEL_C_TESTING_SCOPE_STEPS 64
/** While nonzero, every program_detail answers NULL, as when memory runs out. */
extern uint32_t weivel_c_testing_details_refused;
/**
 * The steps of every scope's release, in order: `w` for an offer withdrawn, `r` for the scope handed back, and `e` for
 * a plugin's events withdrawn.
 */
extern char weivel_c_testing_scope_steps[WEIVEL_C_TESTING_SCOPE_STEPS];
/** Appends one step to weivel_c_testing_scope_steps. */
void program_record_scope_step(char step);
/**
 * Called, when set, at each decision of a run's crossing, with the `data` of the run's log and the decision's letter:
 * `M` a mirror registered, `A` and `R` its activation reported active and refused, `r` a refused mirror's plugin
 * released, `W` a withdrawn mirror released,
 * `F` it forgotten, `c` once per capability a registered mirror provides, `X` a provider withdrawn, `C` the run ending
 * its exports' connections, `I` a provider idle, `D` the run having released its plan's plugins, `E` the run ending
 * its imports, and `Z` the driver destroyed.
 */
extern void (*weivel_c_testing_crossing_step)(void *log_data, char step);
/** Called, when set, as a MIRROR record reaches the run, before the run acts on it, so a test can hold the record. */
extern void (*weivel_c_testing_before_a_mirror)(void);
/** Called, when set, before a mirror's plugin is released, on the thread that found the mirror refused or withdrawn. */
extern void (*weivel_c_testing_before_a_mirrors_release)(void);
/** While nonzero, a mirror's registration is refused as the core would refuse it, and the count falls by one. */
extern uint32_t weivel_c_testing_mirrors_to_refuse;
/** While nonzero, a registered mirror's activation fails, so the core quarantines it, and the count falls by one. */
extern uint32_t weivel_c_testing_mirror_activations_to_fail;
/** Called, when set, as a connect of an import answered, before the run notes it, so a test can hold the answer. */
extern void (*weivel_c_testing_after_a_connect)(void);
/** While nonzero, a thread for a join's connect is refused as the platform would, and the count falls by one. */
extern uint32_t weivel_c_testing_connecting_threads_to_refuse;
/** While nonzero, there is no memory to hand a contract to the engine, and the count falls by one. */
extern uint32_t weivel_c_testing_contracts_to_lose;
/** The capability whose contract reaches the engine without a description, so the engine refuses it; NULL for none. */
extern const char *weivel_c_testing_contract_to_refuse;
/** Called, when set, each time a serving run is about to wait, on the run's thread. */
extern void (*weivel_c_testing_before_a_wait)(void);
/** Called, when set, with an import's copy of its secret as that copy is about to be freed. */
extern void (*weivel_c_testing_before_a_secret_goes)(const uint8_t *secret, size_t length);
/** How many mirrors, records of early news and reports of cancels the run of `running` keeps. */
size_t weivel_c_testing_crossing_keeps(weivel_c_running_program *running);
/** When not negative, how long the run's end waits for cancels or for an idle provider before it says so. */
extern int64_t weivel_c_testing_first_warning_millis;
/**
 * Called, when set, with the run's log data before the wire's word that cancels ran or a provider is idle is noted, and
 * once it is, outside the lock.
 */
extern void (*weivel_c_testing_around_a_note)(void *log_data, int is_noted);
/**
 * Releases the plan's plugin of `import_name` while the run serves, as a release mid-run would: its providers are
 * withdrawn first, and it is released once each is idle.
 */
weivel_c_status weivel_c_testing_release_plugin(weivel_c_running_program *running, const char *import_name);
/**
 * Releases the plan's plugin of `import_name` while the run serves without withdrawing its providers first, as the
 * core quarantining it would, so only the core's word that its implementations left withdraws them.
 */
weivel_c_status weivel_c_testing_release_plugin_alone(weivel_c_running_program *running, const char *import_name);
/** Withdraws the providers of the plan's plugin of `import_name` and provides it again at once, without waiting. */
weivel_c_status weivel_c_testing_provide_again(weivel_c_running_program *running, const char *import_name);
#endif

/**
 * Opens the scope of a registered plugin and offers its definitions to it alone. Answers 1 when it was offered, or
 * there is no scope to open; 0 when it was refused, `*why` then the detail, or NULL when none could be made.
 */
int program_open_scope(program_run *run, run_plugin *plugin, char **why);

/**
 * Notes what a plugin whose scope is open is offered by its language, the run's libraries and that scope. Answers 1,
 * or 0 when it cannot be judged by them, `*why` then the detail, or NULL when none could be made.
 */
int program_gather_offers(program_run *run, run_plugin *plugin, char **why);

/**
 * Asks the core whether a plugin can be given the contracts it was built with, by what it is offered and by the
 * plugins of the plan that are activated or still to come. Answers 1 when it can, every optional service offered at
 * an earlier revision then withheld from it and logged; 0 when it was refused, `*why` then the detail, or NULL when
 * none could be made.
 */
int program_supports(program_run *run, run_plugin *plugin, char **why);

/** Withdraws a plugin's offers and hands its scope back, each whatever became of the one before. */
void program_release_scope(program_run *run, run_plugin *plugin);

/** Makes the run's event bus from the plan's capacity, waking the run's stop request. Answers 1, or 0 logged. */
int program_make_bus(program_run *run);

/** Destroys the run's event bus, once every plugin's events were forgotten. */
void program_end_bus(program_run *run);

/**
 * Makes a registered plugin its own `weivel.events` when its manifest declares any event, and offers it to that
 * plugin alone. Answers 1 when it was offered, or nothing was to be; 0 when it was refused, `*why` then the detail,
 * or NULL when none could be made.
 */
int program_open_events(program_run *run, run_plugin *plugin, char **why);

/**
 * Withdraws a plugin's `weivel.events` and closes it, so its subscriptions hear nothing more, as for a plugin whose
 * activation was not ACTIVATED; the definition stays valid, a late call refused, until program_forget_events.
 */
void program_close_events(program_run *run, run_plugin *plugin);

/** Withdraws a plugin's `weivel.events` if it is still offered, and forgets it, once the plugin was deactivated. */
void program_forget_events(program_run *run, run_plugin *plugin);

/** Delivers on the run's thread what the event bus holds, at the points the standard's weivel/host.h names. */
void program_deliver(program_run *run);

/** Runs the plan's action and tells `finished` how it ended. Answers what `finished` answered. */
weivel_status program_run_the_action(program_run *run);

/** The provider's refusal's detail, as a run's log line names it. */
const char *program_refusal_text(const weivel_standard_service_refusal *refusal);

#endif
