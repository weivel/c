/**
 * @file
 * The implementations the run serves: each activated plugin's implementation of a capability an export names is
 * provided to the engine once the plan's activation ended, served by the engine through its C definition, and withdrawn
 * before its plugin is deactivated; at the run's end the run waits for the provider to be idle once its plugin was
 * deactivated, and mid-run before. A provider whose plugin
 * leaves ACTIVE without the run deactivating it, quarantined or released, is withdrawn as the core reports its
 * implementation gone, so the engine refuses every later call into it.
 */

#include "crossing.h"

#include <stdlib.h>
#include <string.h>

/** How long a wait for idle providers runs before it names the provider still in flight, and how often after. */
#define IDLE_FIRST_WARNING_MILLIS 5000
#define IDLE_LATER_WARNING_MILLIS 60000

#if defined(WEIVEL_C_TESTING)
int64_t weivel_c_testing_idle_warning_millis = -1;

static int64_t first_idle_warning_millis(void) {
    return weivel_c_testing_idle_warning_millis >= 0 ? weivel_c_testing_idle_warning_millis
                                                     : IDLE_FIRST_WARNING_MILLIS;
}
#else
static int64_t first_idle_warning_millis(void) {
    return IDLE_FIRST_WARNING_MILLIS;
}
#endif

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

/** The capabilities a plugin provides to one export, each with its implementation, as one provide call names them. */
typedef struct provided_set {
    const char **capabilities;
    const void **definitions;
    size_t count;
} provided_set;

/** Keeps a provider the engine took, taking the set's definitions as its implementations. Answers 0 out of memory. */
static int keeps_provider(crossing *crossing, uint64_t id, const run_plugin *plugin, provided_set *set) {
    crossing_provider *grown;
    char *import_name = program_copy_text(plugin->import_name);
    program_signal_lock(crossing->signal);
    grown = import_name == NULL ? NULL
                                : realloc(crossing->providers, (crossing->provider_count + 1) * sizeof *grown);
    if (grown != NULL) {
        crossing->providers = grown;
        memset(&grown[crossing->provider_count], 0, sizeof *grown);
        grown[crossing->provider_count].id = id;
        grown[crossing->provider_count].plugin = plugin->handle;
        grown[crossing->provider_count].import_name = import_name;
        grown[crossing->provider_count].implementations = (void **)set->definitions;
        grown[crossing->provider_count].implementation_count = set->count;
        set->definitions = NULL;
        crossing->provider_count++;
    }
    program_signal_unlock(crossing->signal);
    if (grown == NULL) {
        free(import_name);
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "A provider cannot be kept: out of memory");
        crossing->api->withdraw(crossing->engine, id);
    }
    return grown != NULL;
}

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
        keeps_provider(crossing, id, plugin, &set);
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

/** Withdraws one provider not withdrawn yet. Under the crossing's lock. */
static void withdraws_one(crossing *crossing, crossing_provider *provider) {
    provider->withdrawn = 1;
    crossing->api->withdraw(crossing->engine, provider->id);
    crossing_step(crossing, 'X');
}

static int serves_implementation(const crossing_provider *provider, const void *implementation) {
    size_t at;
    for (at = 0; at < provider->implementation_count; at++) {
        if (provider->implementations[at] == implementation) {
            return 1;
        }
    }
    return 0;
}

/**
 * Withdraws the provider of an implementation the core says left, its plugin no longer ACTIVE: quarantined, or
 * released without the run withdrawing it first.
 *
 * @implNote Runs in the host's dispatch, outside every lock of the host's, so it takes the crossing's lock itself.
 */
static weivel_c_status hears_implementation(void *data, const weivel_c_capability_change *change) {
    crossing *crossing = data;
    size_t at;
    if (change->change != WEIVEL_CAPABILITY_WITHDRAWN) {
        return WEIVEL_C_STATUS_OK;
    }
    program_signal_lock(crossing->signal);
    for (at = 0; crossing->driver != NULL && at < crossing->provider_count; at++) {
        crossing_provider *provider = &crossing->providers[at];
        if (!provider->withdrawn && serves_implementation(provider, change->implementation)) {
            withdraws_one(crossing, provider);
        }
    }
    program_signal_unlock(crossing->signal);
    return WEIVEL_C_STATUS_OK;
}

static int watches_already(const crossing *crossing, const weivel_standard_host_export *planned, size_t export,
                           size_t capability) {
    size_t at;
    for (at = 0; at <= export; at++) {
        const weivel_standard_host_export *earlier = &crossing->run->plan.exports[at];
        size_t until = at == export ? capability : earlier->capability_count;
        size_t named;
        for (named = 0; crossing->export_ids[at] != 0 && earlier->capabilities != NULL && named < until; named++) {
            if (earlier->capabilities[named] != NULL &&
                strcmp(earlier->capabilities[named], planned->capabilities[capability]) == 0) {
                return 1;
            }
        }
    }
    return 0;
}

/** Watches one capability the run serves, from the host's own context. */
static void watches(crossing *crossing, weivel_c_context *context, const char *capability) {
    weivel_c_capability_watcher watcher;
    weivel_handle watch = 0;
    weivel_handle *grown = realloc(crossing->watches, (crossing->watch_count + 1) * sizeof *grown);
    if (grown == NULL) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR,
                    "%s cannot be watched: out of memory, so a provider of it is withdrawn only at the run's end",
                    capability);
        return;
    }
    crossing->watches = grown;
    watcher.hear = hears_implementation;
    watcher.data = crossing;
    if (weivel_c_context_watch_capability(context, capability, &watcher, &watch, NULL) != WEIVEL_C_STATUS_OK) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR,
                    "%s cannot be watched, so a provider of it is withdrawn only at the run's end", capability);
        return;
    }
    crossing->watches[crossing->watch_count++] = watch;
}

/** Watches each capability an export of the run names and the engine took the contract of, once each. */
static void watches_exports(crossing *crossing) {
    weivel_c_context *context = NULL;
    size_t export;
    if (weivel_c_host_context(crossing->run->host, &context) != WEIVEL_C_STATUS_OK) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR,
                    "The run's exports cannot be watched, so a provider is withdrawn only at the run's end");
        return;
    }
    for (export = 0; export < crossing->export_count; export++) {
        const weivel_standard_host_export *planned = &crossing->run->plan.exports[export];
        size_t at;
        for (at = 0; crossing->export_ids[export] != 0 && planned->capabilities != NULL &&
                     at < planned->capability_count;
             at++) {
            if (planned->capabilities[at] != NULL && crossing_took_contract(crossing, planned->capabilities[at]) &&
                !watches_already(crossing, planned, export, at)) {
                watches(crossing, context, planned->capabilities[at]);
            }
        }
    }
}

void program_provide_exports(program_run *run) {
    crossing *crossing = run->crossing;
    size_t at;
    if (crossing == NULL || crossing->driver == NULL) {
        return;
    }
    watches_exports(crossing);
    for (at = 0; at < crossing->export_count; at++) {
        if (crossing->export_ids[at] != 0 && run->plan.exports[at].capabilities != NULL) {
            provides_export(crossing, &run->plan.exports[at], crossing->export_ids[at]);
        }
    }
}

/** Stops every watch, so no provider is withdrawn on the core's word once the run itself withdraws them all. */
static void stops_watching(crossing *crossing) {
    weivel_c_context *context = NULL;
    size_t at;
    if (weivel_c_host_context(crossing->run->host, &context) == WEIVEL_C_STATUS_OK) {
        for (at = 0; at < crossing->watch_count; at++) {
            weivel_c_context_stop_watching(context, crossing->watches[at], NULL);
        }
    }
    free(crossing->watches);
    crossing->watches = NULL;
    crossing->watch_count = 0;
}

/** Withdraws each provider of `plugin`, or of every plugin for 0, not withdrawn yet. Under the crossing's lock. */
static void withdraws(crossing *crossing, weivel_handle plugin) {
    size_t at;
    for (at = 0; at < crossing->provider_count; at++) {
        crossing_provider *provider = &crossing->providers[at];
        if (!provider->withdrawn && (plugin == 0 || provider->plugin == plugin)) {
            withdraws_one(crossing, provider);
        }
    }
}

/** A withdrawn provider of `plugin`, or of any plugin for 0, not idle yet; NULL when none. Under the crossing's lock. */
static const crossing_provider *in_flight(const crossing *crossing, weivel_handle plugin) {
    size_t at;
    for (at = 0; at < crossing->provider_count; at++) {
        const crossing_provider *provider = &crossing->providers[at];
        if (provider->withdrawn && !provider->idle && (plugin == 0 || provider->plugin == plugin)) {
            return provider;
        }
    }
    return NULL;
}

/**
 * Waits until each withdrawn provider of `plugin`, or of any plugin for 0, is idle, naming the one still in flight once
 * after a few seconds and rarely after. Under the crossing's lock.
 *
 * @implNote The wait has no bound, as a plugin's deactivation waits for its last in-process caller: a call into the
 * provider, or a hold of what it handed across, ends only as the other side lets it, or its connection ends.
 */
static void awaits_every_idle(crossing *crossing, weivel_handle plugin) {
    int64_t warns_at = program_awake_millis() + first_idle_warning_millis();
    const crossing_provider *waiting;
    while ((waiting = in_flight(crossing, plugin)) != NULL) {
        if (program_awake_millis() >= warns_at) {
            program_log(&crossing->run->options.log, WEIVEL_LOG_WARNING,
                        "The run waits for %s to be idle: a call into it, or a hold of what it handed across, has "
                        "not ended",
                        waiting->import_name);
            warns_at = program_awake_millis() + IDLE_LATER_WARNING_MILLIS;
        }
        program_signal_wait_for(crossing->signal, warns_at - program_awake_millis());
    }
    crossing_step(crossing, 'I');
}

void program_withdraw_providers(program_run *run, weivel_handle plugin) {
    crossing *crossing = run->crossing;
    if (crossing == NULL || crossing->driver == NULL) {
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
    program_stop_note_waiting(run->options.stop, CROSSING_CLOSES);
    stops_watching(crossing);
    program_signal_lock(crossing->signal);
    withdraws(crossing, 0);
    program_signal_unlock(crossing->signal);
    crossing_end_accepted(crossing);
    crossing_await_cancels_ran(crossing);
    program_stop_note_holding(run->options.stop, NULL);
}

void program_await_idle_providers(program_run *run) {
    crossing *crossing = run->crossing;
    if (crossing == NULL || crossing->driver == NULL) {
        return;
    }
    program_stop_note_waiting(run->options.stop, "the calls other programs made into this one have not ended");
    program_signal_lock(crossing->signal);
    awaits_every_idle(crossing, 0);
    program_signal_unlock(crossing->signal);
    program_stop_note_holding(run->options.stop, NULL);
}

void crossing_on_provider_idle(void *context, uint64_t id) {
    crossing *crossing = context;
    size_t at;
    program_signal_lock(crossing->signal);
    for (at = 0; at < crossing->provider_count; at++) {
        if (crossing->providers[at].id == id) {
            crossing->providers[at].idle = 1;
        }
    }
    program_signal_wake(crossing->signal);
    program_signal_unlock(crossing->signal);
}

void crossing_free_providers(crossing *crossing) {
    size_t at;
    for (at = 0; at < crossing->provider_count; at++) {
        free(crossing->providers[at].import_name);
        free(crossing->providers[at].implementations);
    }
    free(crossing->providers);
    free(crossing->watches);
    crossing->providers = NULL;
    crossing->provider_count = 0;
}

#if defined(WEIVEL_C_TESTING)
void program_testing_provide_again(program_run *run, weivel_handle plugin) {
    crossing *crossing = run->crossing;
    uint32_t at;
    size_t export;
    if (crossing == NULL || crossing->driver == NULL) {
        return;
    }
    program_signal_lock(crossing->signal);
    withdraws(crossing, plugin);
    program_signal_unlock(crossing->signal);
    for (at = 0; at < run->plugin_count; at++) {
        for (export = 0; run->plugins[at].handle == plugin && export < crossing->export_count; export++) {
            if (crossing->export_ids[export] != 0 && run->plan.exports[export].capabilities != NULL) {
                provides(crossing, crossing->export_ids[export], &run->plan.exports[export], &run->plugins[at]);
            }
        }
    }
}
#endif
