#ifndef WEIVEL_C_PROGRAM_CROSSING_H
#define WEIVEL_C_PROGRAM_CROSSING_H

/**
 * @file
 * What the sources carrying calls between host programs share. The wire is the standard's: its driver
 * (`weivel/wire_driver.h`) runs the engine (`weivel/wire_engine.h`), which encodes, frames, counts and calls; the run
 * is the glue around it. It hands in the contracts its libraries publish, registers its plan's exports and provides
 * each implementation once its plugin is active, and acts on the records a C host acts on: it registers a mirror
 * plugin for each listed entry and reports its activation, releases a withdrawn one, and deactivates a provider's
 * plugin only once the engine said the provider is idle. None of it is exported.
 */

#include <stddef.h>
#include <stdint.h>

#include <weivel/wire_driver.h>
#include <weivel/wire_engine.h>

#include "program.h"

/** What a run notes as holding it while it closes its calls between programs. */
#define CROSSING_CLOSES "the calls between programs have not been closed"

typedef struct crossing crossing;

/**
 * One import: the plan's, from the crossing's opening until the run is freed, or a join a tick answered, until its end
 * was told. It stays where it was made, and only the run's thread adds or frees one, so that thread reads the list and
 * what no comment guards without the lock.
 */
typedef struct crossing_import {
    struct crossing_import *next;
    crossing *crossing;
    /** The join's own id; 0 for the plan's, of which nothing is told. */
    uint64_t id;
    /** The import's own copies, NULL for none; the secret is wiped once the connect returned. */
    char *endpoint;
    uint8_t *secret;
    size_t secret_length;
    /** The thread a join connects on, until it is joined; NULL for the plan's. */
    program_thread *connecting;
    /** Guarded by the crossing's signal, as every field below: the driver's connection, 0 until there is one. */
    uint64_t connection;
    /** 1 once the engine said its list was read whole. */
    uint32_t listed;
    /** 1 once, before it ended, its list was read whole and each of its mirrors settled. */
    uint32_t stood;
    /** 1 once `stood` was told, or passed over. */
    uint32_t standing_told;
    /** 1 once its connection ended, or none came about. */
    uint32_t ended;
    /** Why it ended, a weivel_standard_host_join_why, and the import's own copy of what was said of it, or NULL. */
    uint32_t why;
    char *detail;
} crossing_import;

/**
 * What the engine said of an import's connection before the connect that made it had answered its number, 0 until it
 * said anything. Each import is made with one, so none is ever missing.
 */
typedef struct crossing_early_record {
    struct crossing_early_record *next;
    uint64_t connection;
    uint32_t listed;
    uint32_t ended;
    /** The engine's reason. */
    uint32_t why;
    char *detail;
} crossing_early_record;

/** One implementation the run provides to an export. Its flags are guarded by the crossing's signal. */
typedef struct crossing_provider {
    uint64_t id;
    weivel_handle plugin;
    /** Its plugin's import name, the crossing's own copy, which a wait for it names. */
    char *import_name;
    /** The implementations it serves, the plugin's own pointers, which a watch hears leave. */
    void **implementations;
    size_t implementation_count;
    uint32_t withdrawn;
    /** 1 once the engine said nothing of it is held or in flight any more. */
    uint32_t idle;
} crossing_provider;

/**
 * A mirror plugin standing for one provider of another program's list, every capability of it, from its MIRROR record
 * until the end of its join was told, or for an import of the plan until the run is freed.
 */
typedef struct crossing_mirror {
    struct crossing_mirror *next;
    crossing *crossing;
    uint64_t id;
    uint64_t connection;
    char *import_name;
    char *identity;
    /** The capabilities the mirror plugin provides, each by the engine's stand-in for its entry. */
    char **capabilities;
    const void **definitions;
    size_t capability_count;
    weivel_handle plugin;
    /** Guarded by the crossing's signal, as every field below. */
    uint32_t registered;
    /** 1 once its activation's outcome was reported through `mirrored`, or it never got that far. */
    uint32_t settled;
    uint32_t forgotten;
    /** 1 once its plugin is being released, or was. */
    uint32_t released;
    /** 1 while its activation reported active. */
    uint32_t active;
    /** 1 when the last steps of its release waited behind a dispatch as the host's release returned. */
    uint32_t leaves_later;
    /** How many of the crossing's functions are working on it. */
    uint32_t users;
    /** 1 from the start of its activation until its outcome was heard, which reads the mirror. */
    uint32_t awaits_outcome;
} crossing_mirror;

/** What became of a contract: still to be handed to the engine, taken by it, or refused for good. */
typedef enum crossing_contract_state { CONTRACT_WAITS, CONTRACT_TAKEN, CONTRACT_REFUSED } crossing_contract_state;

/** A contract a loaded library publishes, its capability the run's text until the host is gone. */
typedef struct crossing_contract {
    weivel_c_library *library;
    const char *capability;
    crossing_contract_state state;
} crossing_contract;

/** The run's crossing, from the driver's making until the run is freed. */
struct crossing {
    program_run *run;
    weivel_standard_wire_driver *driver;
    weivel_standard_wire_engine *engine;
    const weivel_standard_wire_engine_functions *api;
    /** Every contract the loaded libraries publish, listed as the first is handed in. */
    crossing_contract *contracts;
    size_t contract_count;
    /** The engine's id of each export of the plan, in the plan's order; 0 for one it refused. */
    uint64_t *export_ids;
    size_t export_count;
    /** Guards every field below and the flags above. */
    program_signal *signal;
    crossing_import *imports;
    /** One for each import whose connect has not answered. */
    crossing_early_record *early;
    crossing_provider *providers;
    size_t provider_count;
    /** The host's watches of the capabilities its providers serve, until the run stops serving. */
    weivel_handle *watches;
    size_t watch_count;
    /** The connections the run's end ended whose drop's cancels have not all run, and that have not ended. */
    uint64_t *awaiting_cancels;
    size_t awaiting_count;
    /** The connections whose cancels ran while the run did not await them, until each ends. */
    uint64_t *cancels_reported;
    size_t reported_count;
    crossing_mirror *mirrors;
};

/** Answers the run's crossing, making it or its driver when missing; NULL when one could not be, which is logged. */
crossing *crossing_opened(program_run *run);

/**
 * Makes the driver and hands it every contract the loaded libraries publish, registers and listens at each export of
 * the plan, and connects to each import, before the plan's plugins are activated. What fails is logged and left out.
 */
void program_open_crossing(program_run *run);

/**
 * Waits until the engine said each import's list was read whole and every mirror of it settled, or its connection
 * ended, so the plan's plugins find the capabilities imported when they are activated. The engine's list deadline ends
 * a connection that never lists, so the wait has no time of its own.
 */
void program_await_imports(program_run *run);

/**
 * Provides each export's capabilities from the run's activated plugins, once their activation ended, and watches each
 * capability so a provider whose plugin leaves ACTIVE mid-run, quarantined or released, is withdrawn on the core's word.
 */
void program_provide_exports(program_run *run);

/**
 * Withdraws every provider of the plugin `plugin`, and waits until the engine says each is idle, so its plugin is
 * deactivated only after nothing of it is held or in flight across. Only a test releases one plugin mid-run.
 */
void program_withdraw_providers(program_run *run, weivel_handle plugin);

/**
 * At the run's end, before its plugins are deactivated: withdraws every provider, ends every connection the run's
 * exports accepted, so a call waiting on one fails at once rather than at the withdrawal's deadline, and waits until
 * the driver says every cancel each drop queued has run, so no cancel reaches a deactivated plugin (rev 59).
 */
void program_stop_serving(program_run *run);

/**
 * At the run's end, once its plugins were deactivated, which tells each to stop the work a call into it still does:
 * waits until each provider is idle (rev 48).
 */
void program_await_idle_providers(program_run *run);

#if defined(WEIVEL_C_TESTING)
/** Withdraws every provider of `plugin` and provides the plugin to each export again, waiting for nothing. */
void program_testing_provide_again(program_run *run, weivel_handle plugin);
#endif

/** How a round of telling the provider what became of its joins came out. */
typedef enum joins_told { JOINS_UNCHANGED, JOINS_TOLD, JOINS_END_THE_RUN } joins_told;

/**
 * Takes the joins a tick answered: connects each on a thread of its own and tells it as CONNECTING, or as NOT_OPENED
 * when there was no memory or no thread for it. A malformed answer is logged and ends the run with none of them taken.
 * On the run's thread.
 */
joins_told program_take_joins(program_run *run, const weivel_standard_host_next *next);

/**
 * Tells the provider each state a join reached since the last call, and frees each join told as ENDED. It ends the run
 * when the provider refused one or a stop was requested. On the run's thread.
 */
joins_told program_tell_joins(program_run *run);

/** 1 while an ended join waits only for a plugin whose release has steps left, which nothing wakes the run for. */
int program_joins_wait_for_a_release(program_run *run);

/**
 * At the run's end: gives up every connect under way and waits for its thread, so nothing connects while the run's
 * plugins leave.
 */
void program_stop_joining(program_run *run);

/**
 * Adds an import with copies of what it names, for the caller to connect or to start connecting. Answers NULL when
 * memory ran out.
 */
crossing_import *crossing_add_import(crossing *crossing, uint64_t id, const char *endpoint, const uint8_t *secret,
                                     size_t secret_length);

/** Waits for the thread the import connects on, and takes the import out of the crossing and frees it. */
void crossing_drop_import(crossing_import *import);

/** Connects an import on a thread of its own. Answers 0 when none could be started, the import still to be dropped. */
int crossing_start_connecting(crossing_import *import);

/** Waits for the thread the import connects on, when it has one. */
void crossing_await_connect(crossing_import *import);

/** Connects the plan's imports, one after another, on the run's thread. */
void crossing_connect_the_plans_imports(crossing *crossing);

/** The driver's LISTED and ENDED callbacks. */
void crossing_on_listed(void *context, uint64_t connection, uint32_t providers);
void crossing_on_ended(void *context, uint64_t connection, uint64_t export_id, uint32_t why, const char *detail);

/** The weivel_standard_host_join_why of a connect that answered `outcome`, and of an ENDED for the engine's `why`. */
uint32_t crossing_why_of_a_connect(weivel_standard_wire_engine_outcome outcome);
uint32_t crossing_why_of_an_end(uint32_t why);

/** Notes each import that now stands, its list read whole and its mirrors settled. Under the crossing's lock. */
void crossing_note_standing(crossing *crossing);

/** Wakes whoever waits for the crossing, and the serving run, which looks at its joins. Under the crossing's lock. */
void crossing_wake(crossing *crossing);

/** Ends every import and waits until each ended and every mirror was forgotten. */
void crossing_end_imports(crossing *crossing);

/** Frees every import. */
void crossing_free_imports(crossing *crossing);

/** 1 when every mirror of `connection` heard so far has settled. Under the crossing's lock. */
int crossing_mirrors_settled(const crossing *crossing, uint64_t connection);

/**
 * 1 when every mirror of `connection` is gone: settled, forgotten and its plugin's name free again. `*releasing`
 * answers 1 when only the last steps of a release are missing, else 0. Under the crossing's lock, on the run's thread.
 */
int crossing_mirrors_gone(crossing *crossing, uint64_t connection, int *releasing);

/** Frees the mirrors of `connection`, all of them gone, but for one whose activation was never heard to end. */
void crossing_free_mirrors_of(crossing *crossing, uint64_t connection);

/** Notes that an import is over, for the first reason given. Under the crossing's lock. */
void crossing_note_end(crossing_import *import, uint32_t why, const char *detail);

/** Removes `connection` from `ids`; 1 when it was there. Under the crossing's lock. */
int crossing_remove_id(uint64_t *ids, size_t *count, uint64_t connection);

/** Frees what the crossing keeps of its providers. */
void crossing_free_providers(crossing *crossing);

/**
 * Ends every connection the driver accepted for the run's exports and has not heard end, one whose CONNECTED record is
 * still queued included, and awaits each one's report that its drop's cancels ran.
 */
void crossing_end_accepted(crossing *crossing);

/**
 * Waits until the driver said, for each connection `crossing_end_accepted` ended, that every cancel its drop queued has
 * run, saying so once after five seconds and every minute after. The engine's word, never a time: a cancel never
 * blocks by contract.
 */
void crossing_await_cancels_ran(crossing *crossing);

/**
 * Ends every import once the plan's plugins were released, waits until each ended and every mirror was forgotten, and
 * destroys the driver.
 */
void program_end_crossing(program_run *run);

/** Frees what the crossing kept, once the host is gone and no activation can hear of a mirror any more. */
void program_free_crossing(program_run *run);

/**
 * Hands the engine each contract the loaded libraries publish that it neither took nor refused yet. Answers 0 when
 * memory ran out for one, which the next call hands in again.
 */
int crossing_hand_in_contracts(crossing *crossing);

/** 1 when the engine took the contract of `capability`. */
int crossing_took_contract(const crossing *crossing, const char *capability);

/**
 * The driver's MIRROR callback: registers one mirror plugin providing every capability of the provider and starts its
 * activation, never waiting.
 */
void crossing_on_mirror(void *context, uint64_t connection, uint64_t mirror, const char *import_name,
                        const char *identity, size_t count, const weivel_standard_wire_driver_capability *capabilities);

/** Releases every mirror plugin still registered and not withdrawn, a refused one among them, at the run's end. */
void crossing_release_mirrors(crossing *crossing);

/** The driver's WITHDRAWN callback: releases the mirror plugin, then forgets the mirror. */
void crossing_on_withdrawn(void *context, uint64_t mirror);

/** The driver's PROVIDER_IDLE callback. */
void crossing_on_provider_idle(void *context, uint64_t provider);

/** Frees every mirror record. */
void crossing_free_mirrors(crossing *crossing);

/** The text an endpoint or a detail is logged as, NULL included. */
const char *crossing_endpoint_text(const char *endpoint);
const char *crossing_detail_text(const char *detail);

/** When a wait of the run's end that starts now says for the first time what it waits for. */
int64_t crossing_first_warning_at(void);

/**
 * Waits for the crossing's next wake, or, once `*warns_at` has come, logs that the run waits for `awaited`, `why` after
 * it. Under the crossing's lock, let go of while it logs, so the caller looks again at what it waits for.
 */
void crossing_wait_or_warn(crossing *crossing, int64_t *warns_at, const char *awaited, const char *why);

/** Lets a test follow the wire's word that cancels ran or a provider is idle; a no-op outside the tests. */
void crossing_passes_a_note(const crossing *crossing, int is_noted);

/** Records one decision of the crossing for the tests; a no-op outside them. */
void crossing_step(const crossing *crossing, char step);

#endif
