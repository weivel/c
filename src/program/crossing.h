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

/** One import of the plan, from its connect until the run ends. Its flags are guarded by the crossing's signal. */
typedef struct crossing_import {
    const weivel_standard_host_import *planned;
    /** The driver's connection; 0 when the connect was refused. */
    uint64_t connection;
    /** 1 once a list entry of it was heard. */
    uint32_t listed;
    /** 1 once its connection ended. */
    uint32_t ended;
} crossing_import;

/** One implementation the run provides to an export. Its flags are guarded by the crossing's signal. */
typedef struct crossing_provider {
    uint64_t id;
    weivel_handle plugin;
    uint32_t withdrawn;
    /** 1 once the engine said nothing of it is held or in flight any more. */
    uint32_t idle;
} crossing_provider;

typedef struct crossing crossing;

/** A mirror plugin standing for one entry of another program's list, from its MIRROR record until the run is freed. */
typedef struct crossing_mirror {
    struct crossing_mirror *next;
    crossing *crossing;
    uint64_t id;
    uint64_t connection;
    char *capability;
    char *import_name;
    char *identity;
    /** The engine's stand-in for the entry, which the mirror plugin provides. */
    const void *definition;
    weivel_handle plugin;
    /** Guarded by the crossing's signal, as every field below. */
    uint32_t registered;
    /** 1 once its activation's outcome was reported through `mirrored`, or it never got that far. */
    uint32_t settled;
    uint32_t forgotten;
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
    crossing_mirror *mirrors;
};

/**
 * Makes the driver and hands it every contract the loaded libraries publish, registers and listens at each export of
 * the plan, and connects to each import, before the plan's plugins are activated. What fails is logged and left out.
 */
void program_open_crossing(program_run *run);

/**
 * Waits until each import listed an entry and every mirror heard so far settled, or its connection ended, at most the
 * engine's five seconds for a list, so the plan's plugins find the capabilities imported when they are activated.
 */
void program_await_imports(program_run *run);

/** Provides each export's capabilities from the run's activated plugins, once their activation ended. */
void program_provide_exports(program_run *run);

/**
 * Withdraws every provider of the plugin `plugin`, or of every plugin for 0, and waits until the engine says each is
 * idle, so its plugin is deactivated only after nothing of it is held or in flight across.
 */
void program_withdraw_providers(program_run *run, weivel_handle plugin);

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

/** The driver's MIRROR callback: registers a mirror plugin for the entry and starts its activation, never waiting. */
void crossing_on_mirror(void *context, uint64_t connection, uint64_t mirror, uint32_t verdict, const char *capability,
                        const char *import_name, const char *identity);

/** The driver's WITHDRAWN callback: releases the mirror plugin, then forgets the mirror. */
void crossing_on_withdrawn(void *context, uint64_t mirror);

/** The driver's PROVIDER_IDLE callback. */
void crossing_on_provider_idle(void *context, uint64_t provider);

/** Frees every mirror record. */
void crossing_free_mirrors(crossing *crossing);

/** Records one decision of the crossing for the tests; a no-op outside them. */
void crossing_step(const crossing *crossing, char step);

#endif
