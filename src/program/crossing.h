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

/** One import of the plan, from its connect until the run ends. Its flags are guarded by the crossing's signal. */
typedef struct crossing_import {
    const weivel_standard_host_import *planned;
    /** The driver's connection; 0 when the connect was refused. */
    uint64_t connection;
    /** 1 once the engine said its list was read whole. */
    uint32_t listed;
    /** 1 once its connection ended. */
    uint32_t ended;
} crossing_import;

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

typedef struct crossing crossing;

/**
 * A mirror plugin standing for one provider of another program's list, every capability of it, from its MIRROR record
 * until the run is freed.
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
    /** 1 once its plugin was released. */
    uint32_t released;
} crossing_mirror;

/** The run's crossing, from the driver's making until the run is freed. */
struct crossing {
    program_run *run;
    weivel_standard_wire_driver *driver;
    weivel_standard_wire_engine *engine;
    const weivel_standard_wire_engine_functions *api;
    /** The capabilities whose contract the engine took, each the run's own copy. */
    char **contracts;
    size_t contract_count;
    /** The engine's id of each export of the plan, in the plan's order; 0 for one it refused. */
    uint64_t *export_ids;
    size_t export_count;
    /** Guards every field below and the flags above. */
    program_signal *signal;
    crossing_import *imports;
    size_t import_count;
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

/** Hands the engine the contract of each capability the loaded libraries publish one for, the first library winning. */
void crossing_hand_in_contracts(crossing *crossing);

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

/** Records one decision of the crossing for the tests; a no-op outside them. */
void crossing_step(const crossing *crossing, char step);

#endif
