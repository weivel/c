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

/** The capabilities a plugin provides to one export, each with its implementation, as one provide call names them. */
typedef struct provided_set {
    const char **capabilities;
    const void **definitions;
    size_t count;
} provided_set;

/** Collects each capability the export names, crossing and implemented by the plugin. Answers 0 once memory ran out. */
static int collects(crossing *crossing, const weivel_standard_host_export *planned, const run_plugin *plugin,
                    provided_set *set) {
    size_t at;
    set->count = 0;
    set->capabilities = calloc(planned->capability_count + 1, sizeof *set->capabilities);
    set->definitions = calloc(planned->capability_count + 1, sizeof *set->definitions);
    if (set->capabilities == NULL || set->definitions == NULL) {
        return 0;
    }
    for (at = 0; at < planned->capability_count; at++) {
        const char *named = planned->capabilities[at];
        void *implementation = NULL;
        if (named != NULL && crossing_took_contract(crossing, named) &&
            weivel_c_host_plugin_implementation(crossing->run->host, plugin->handle, named, &implementation) ==
                WEIVEL_C_STATUS_OK) {
            set->capabilities[set->count] = named;
            set->definitions[set->count++] = implementation;
        }
    }
    return 1;
}

/** Provides every capability `plugin` implements of the export in one call, so an importer stands one mirror for it. */
static void provides(crossing *crossing, uint64_t export_id, const weivel_standard_host_export *planned,
                     const run_plugin *plugin) {
    weivel_standard_wire_engine_provider provider = WEIVEL_INIT(weivel_standard_wire_engine_provider);
    program_run *run = crossing->run;
    provided_set set = {NULL, NULL, 0};
    uint64_t id = 0;
    char *identity;
    if (!plugin->activated || plugin->import_name == NULL || !collects(crossing, planned, plugin, &set) ||
        set.count == 0) {
        free(set.capabilities);
        free(set.definitions);
        return;
    }
    identity = identity_of(run, plugin);
    provider.import_name = plugin->import_name;
    provider.identity = identity;
    provider.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    provider.capabilities = set.capabilities;
    provider.definitions = set.definitions;
    provider.capability_count = set.count;
    if (identity == NULL ||
        crossing->api->provide(crossing->engine, export_id, &provider, &id) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "%s cannot be served: the engine refused it",
                    plugin->import_name);
    } else {
        keeps_provider(crossing, id, plugin->handle);
    }
    free(identity);
    free(set.capabilities);
    free(set.definitions);
}

static void provides_export(crossing *crossing, const weivel_standard_host_export *planned, uint64_t export_id) {
    uint32_t plugin;
    for (plugin = 0; plugin < crossing->run->plugin_count; plugin++) {
        provides(crossing, export_id, planned, &crossing->run->plugins[plugin]);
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

/** Waits until each withdrawn provider of `plugin`, or of any plugin for 0, is idle. Under the crossing's lock. */
static void awaits_every_idle(crossing *crossing, weivel_handle plugin) {
    while (awaits_idle(crossing, plugin)) {
        program_signal_wait(crossing->signal, -1);
    }
}

void program_withdraw_providers(program_run *run, weivel_handle plugin) {
    crossing *crossing = run->crossing;
    if (crossing == NULL) {
        return;
    }
    program_signal_lock(crossing->signal);
    withdraws(crossing, plugin);
    awaits_every_idle(crossing, plugin);
    program_signal_unlock(crossing->signal);
}

void program_stop_serving(program_run *run) {
    crossing *crossing = run->crossing;
    if (crossing == NULL || crossing->driver == NULL) {
        return;
    }
    program_signal_lock(crossing->signal);
    withdraws(crossing, 0);
    program_signal_unlock(crossing->signal);
    crossing_end_accepted(crossing);
    program_signal_lock(crossing->signal);
    awaits_every_idle(crossing, 0);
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
