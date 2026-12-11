/**
 * @file
 * The implementations the run serves: each activated plugin's implementation of a capability an export names is
 * provided to the engine once the plan's activation ended, served by the engine through its C definition, and withdrawn
 * before its plugin is deactivated, which waits until the engine says the provider is idle.
 */

#include "crossing.h"

#include <stdlib.h>
#include <string.h>

/** The identity the core keeps for a plugin, its import name when it was given none. */
static char *identity_of(program_run *run, const run_plugin *plugin) {
    weivel_ledger_row row = WEIVEL_INIT(weivel_ledger_row);
    char *identity = NULL;
    if (weivel_c_host_ledger_row(run->host, plugin->handle, &row, NULL) == WEIVEL_C_STATUS_OK) {
        identity = program_copy_text(row.identity != NULL ? row.identity : row.import_name);
        weivel_c_host_ledger_row_release(run->host, &row);
    }
    return identity;
}

static void keeps_provider(crossing *crossing, uint64_t id, weivel_handle plugin) {
    crossing_provider *grown;
    program_signal_lock(crossing->signal);
    grown = realloc(crossing->providers, (crossing->provider_count + 1) * sizeof *grown);
    if (grown != NULL) {
        crossing->providers = grown;
        memset(&grown[crossing->provider_count], 0, sizeof *grown);
        grown[crossing->provider_count].id = id;
        grown[crossing->provider_count].plugin = plugin;
        crossing->provider_count++;
    }
    program_signal_unlock(crossing->signal);
    if (grown == NULL) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "A provider cannot be kept: out of memory");
        crossing->api->withdraw(crossing->engine, id);
    }
}

/** Provides the implementation `plugin` has of `capability` to the export, when it is activated and has one. */
static void provides(crossing *crossing, uint64_t export_id, const char *capability, const run_plugin *plugin) {
    weivel_standard_wire_engine_provider provider = WEIVEL_INIT(weivel_standard_wire_engine_provider);
    program_run *run = crossing->run;
    void *implementation = NULL;
    uint64_t id = 0;
    char *identity;
    if (!plugin->activated || plugin->import_name == NULL ||
        weivel_c_host_plugin_implementation(run->host, plugin->handle, capability, &implementation) !=
            WEIVEL_C_STATUS_OK) {
        return;
    }
    identity = identity_of(run, plugin);
    provider.capability = capability;
    provider.import_name = plugin->import_name;
    provider.identity = identity;
    provider.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    provider.definition = implementation;
    if (identity == NULL ||
        crossing->api->provide(crossing->engine, export_id, &provider, &id) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "%s's %s cannot be served: the engine refused it",
                    plugin->import_name, capability);
    } else {
        keeps_provider(crossing, id, plugin->handle);
    }
    free(identity);
}

static void provides_export(crossing *crossing, const weivel_standard_host_export *planned, uint64_t export_id) {
    program_run *run = crossing->run;
    size_t capability;
    uint32_t plugin;
    for (capability = 0; capability < planned->capability_count; capability++) {
        const char *named = planned->capabilities[capability];
        if (named == NULL || !crossing_took_contract(crossing, named)) {
            continue;
        }
        for (plugin = 0; plugin < run->plugin_count; plugin++) {
            provides(crossing, export_id, named, &run->plugins[plugin]);
        }
    }
}

void program_provide_exports(program_run *run) {
    crossing *crossing = run->crossing;
    size_t at;
    if (crossing == NULL) {
        return;
    }
    for (at = 0; at < crossing->export_count; at++) {
        if (crossing->export_ids[at] != 0 && run->plan.exports[at].capabilities != NULL) {
            provides_export(crossing, &run->plan.exports[at], crossing->export_ids[at]);
        }
    }
}

/** Withdraws each provider of `plugin`, or of every plugin for 0, not withdrawn yet. Under the crossing's lock. */
static void withdraws(crossing *crossing, weivel_handle plugin) {
    size_t at;
    for (at = 0; at < crossing->provider_count; at++) {
        crossing_provider *provider = &crossing->providers[at];
        if (!provider->withdrawn && (plugin == 0 || provider->plugin == plugin)) {
            provider->withdrawn = 1;
            crossing->api->withdraw(crossing->engine, provider->id);
            crossing_step(crossing, 'X');
        }
    }
}

/** 1 while a withdrawn provider of `plugin`, or of any plugin for 0, is not idle. Under the crossing's lock. */
static int awaits_idle(const crossing *crossing, weivel_handle plugin) {
    size_t at;
    for (at = 0; at < crossing->provider_count; at++) {
        const crossing_provider *provider = &crossing->providers[at];
        if (provider->withdrawn && !provider->idle && (plugin == 0 || provider->plugin == plugin)) {
            return 1;
        }
    }
    return 0;
}

void program_withdraw_providers(program_run *run, weivel_handle plugin) {
    crossing *crossing = run->crossing;
    if (crossing == NULL) {
        return;
    }
    program_signal_lock(crossing->signal);
    withdraws(crossing, plugin);
    while (awaits_idle(crossing, plugin)) {
        program_signal_wait(crossing->signal, -1);
    }
    program_signal_unlock(crossing->signal);
}

void crossing_on_provider_idle(void *context, uint64_t id) {
    crossing *crossing = context;
    size_t at;
    program_signal_lock(crossing->signal);
    for (at = 0; at < crossing->provider_count; at++) {
        if (crossing->providers[at].id == id) {
            crossing->providers[at].idle = 1;
            crossing_step(crossing, 'I');
        }
    }
    program_signal_wake(crossing->signal);
    program_signal_unlock(crossing->signal);
}
