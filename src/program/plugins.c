#include "crossing.h"

#include <stdlib.h>
#include <string.h>

#include <weivel/c/standard.h>
#include <weivel/standard.h>

#define DEFAULT_ENTRY_SYMBOL "weivel_c_plugin_entry"

/** One activation's outcome, as the outcome listener hears it, and what the program waits on until it is heard. */
typedef struct outcome_wait {
    program_signal *signal;
    /** Guarded by the signal's lock, as every field below. */
    uint32_t heard;
    uint32_t kind;
    char *detail;
} outcome_wait;

static weivel_c_status hear_outcome(void *data, const weivel_c_outcome *outcome) {
    outcome_wait *wait = data;
    const char *detail = outcome->refusal.detail;
    char *copy = detail != NULL && detail[0] != '\0' ? program_copy_text(detail) : NULL;
    program_signal_lock(wait->signal);
    wait->kind = outcome->kind;
    wait->detail = copy;
    wait->heard = 1;
    program_signal_wake(wait->signal);
    program_signal_unlock(wait->signal);
    return WEIVEL_C_STATUS_OK;
}

static void tell(run_plugin *plugin, uint32_t state, char *detail) {
    plugin->state = state;
    plugin->told = 1;
    if (detail != NULL && detail[0] == '\0') {
        free(detail);
        detail = NULL;
    }
    plugin->detail = detail;
}

static char *validation_text(const weivel_standard_validation *validation) {
    const char *detail = validation->refusal.detail;
    if (detail != NULL && detail[0] != '\0') {
        return program_copy_text(detail);
    }
    if (validation->paths.count > 0 && validation->paths.items != NULL) {
        return program_format("the field %s is not valid", validation->paths.items[0]);
    }
    return program_copy_text("it does not validate");
}

static char *core_refusal_text(const weivel_c_refusal *refusal, weivel_c_status status) {
    if (refusal->detail != NULL && refusal->detail[0] != '\0') {
        return program_copy_text(refusal->detail);
    }
    return program_format("status %u", (unsigned)status);
}

/** Copies the import name the core keeps for a plugin it registered. */
static char *import_name_of(program_run *run, weivel_handle handle) {
    weivel_ledger_row row = WEIVEL_INIT(weivel_ledger_row);
    char *name = NULL;
    if (weivel_c_host_ledger_row(run->host, handle, &row, NULL) == WEIVEL_C_STATUS_OK) {
        name = program_copy_text(row.import_name);
        weivel_c_host_ledger_row_release(run->host, &row);
    }
    return name;
}

/** Tells the plugin REFUSED with `why`, or with a fixed detail when `why` could not be made. */
static void tell_refused(run_plugin *plugin, char *why) {
    tell(plugin, WEIVEL_STANDARD_HOST_REFUSED, why);
    if (why == NULL) {
        plugin->unmade_detail = PROGRAM_UNMADE_DETAIL;
    }
}

/** The program names no well-known service, so a manifest providing an id outside its own namespace is refused by V2. */
static void keep_manifest(run_plugin *plugin, const char *json, size_t length) {
    static const weivel_strings no_well_known = {NULL, 0};
    weivel_standard_validation_options options = WEIVEL_INIT(weivel_standard_validation_options);
    weivel_standard_validation validation = WEIVEL_INIT(weivel_standard_validation);
    weivel_status status;
    options.well_known_services = &no_well_known;
    status = weivel_standard_load_manifest(json, length, &options, &plugin->manifest, &validation);
    if (status != WEIVEL_STATUS_OK) {
        char *text = validation_text(&validation);
        plugin->unread = program_detail("the standard refused its manifest %s: %s", plugin->planned->manifest,
                                        text == NULL ? "" : text);
        free(text);
    }
    weivel_standard_validation_release(&validation);
}

/** Keeps the plugin's manifest as the standard read it, or why it could not be read, for its turn in the plan. */
static void reads_manifest(run_plugin *plugin) {
    size_t length = 0;
    char *json;
    if (plugin->planned->manifest == NULL || plugin->planned->entry == NULL) {
        plugin->unread = program_detail("the plan names no manifest or no entry for it");
        return;
    }
    json = program_read_file(plugin->planned->manifest, &length);
    if (json == NULL) {
        plugin->unread = program_detail("its manifest %s could not be read", plugin->planned->manifest);
        return;
    }
    keep_manifest(plugin, json, length);
    free(json);
}

/** Answers 1 once the manifest registered, or 0 with `*why` the detail, or NULL when none could be made. */
static int registers_with(program_run *run, run_plugin *plugin, const weivel_c_entry *entry, char **why) {
    weivel_c_refusal refusal = WEIVEL_INIT(weivel_c_refusal);
    weivel_c_status status = weivel_c_host_register(run->host, weivel_standard_manifest_view(plugin->manifest), entry,
                                                    &plugin->handle, &refusal);
    if (status != WEIVEL_C_STATUS_OK) {
        char *text = core_refusal_text(&refusal, status);
        *why = program_detail("the core refused to register it: %s", text == NULL ? "" : text);
        free(text);
    }
    weivel_c_refusal_release(&refusal);
    return status == WEIVEL_C_STATUS_OK;
}

static char *load_failure_detail(const char *path, weivel_c_status status, const weivel_c_entry_load_failure *failure) {
    if (failure->reason != NULL) {
        return program_detail("its entry %s could not be loaded: %s", path, failure->reason);
    }
    return program_detail("its entry %s could not be loaded: status %u", path, (unsigned)status);
}

/**
 * Registers a plugin's manifest, read before, with its entry. Answers 1 once it is registered, or 0 with `*why` the
 * detail, or NULL when none could be made.
 */
static int registers(program_run *run, run_plugin *plugin, char **why) {
    const weivel_standard_host_plugin *planned = plugin->planned;
    const char *symbol = run->options.entry_symbol != NULL ? run->options.entry_symbol : DEFAULT_ENTRY_SYMBOL;
    weivel_c_entry entry = WEIVEL_INIT(weivel_c_entry);
    weivel_c_entry_load_failure failure = WEIVEL_INIT(weivel_c_entry_load_failure);
    weivel_c_status status;
    if (plugin->manifest == NULL) {
        *why = plugin->unread;
        plugin->unread = NULL;
        return 0;
    }
    status = weivel_c_entry_load(planned->entry, symbol, &entry, &failure);
    if (status != WEIVEL_C_STATUS_OK) {
        *why = load_failure_detail(planned->entry, status, &failure);
        return 0;
    }
    if (!registers_with(run, plugin, &entry, why)) {
        weivel_c_entry_unload(&entry);
        return 0;
    }
    plugin->registered = 1;
    plugin->import_name = import_name_of(run, plugin->handle);
    return 1;
}

/** The detail a plugin quarantined for a reason of the host's carries in its ledger row, not its outcome. */
static char *ledger_reason(program_run *run, weivel_handle handle) {
    weivel_ledger_row row = WEIVEL_INIT(weivel_ledger_row);
    char *reason = NULL;
    if (weivel_c_host_ledger_row(run->host, handle, &row, NULL) == WEIVEL_C_STATUS_OK) {
        if (row.refusal.detail != NULL && row.refusal.detail[0] != '\0') {
            reason = program_copy_text(row.refusal.detail);
        }
        weivel_c_host_ledger_row_release(run->host, &row);
    }
    return reason;
}

static void tell_heard(program_run *run, run_plugin *plugin, outcome_wait *wait) {
    if (wait->kind == WEIVEL_C_OUTCOME_ACTIVE) {
        free(wait->detail);
        tell(plugin, WEIVEL_STANDARD_HOST_ACTIVATED, NULL);
        plugin->activated = 1;
    } else if (wait->kind == WEIVEL_C_OUTCOME_REFUSED) {
        tell(plugin, WEIVEL_STANDARD_HOST_REFUSED, wait->detail);
    } else {
        tell(plugin, WEIVEL_STANDARD_HOST_FAILED,
             wait->detail != NULL ? wait->detail : ledger_reason(run, plugin->handle));
    }
    wait->detail = NULL;
}

/**
 * Answers 1 when the plan refused the plugin, `*why` then the plan's refusal as its detail, or NULL when none could
 * be made; 0 when the plan refused it nothing.
 */
static int planned_refusal(const weivel_activation_plan *plan, weivel_handle handle, char **why) {
    uint32_t at;
    for (at = 0; at < plan->refusal_count; at++) {
        if (plan->refusals[at].plugin == handle) {
            const char *detail = plan->refusals[at].refusal.detail;
            *why = program_detail("%s", detail != NULL && detail[0] != '\0' ? detail : "the core refused to plan it");
            return 1;
        }
    }
    if (plan->order_count == 0) {
        *why = program_detail("the core planned no activation of it");
        return 1;
    }
    return 0;
}

static void waits_for(outcome_wait *wait) {
    program_signal_lock(wait->signal);
    while (!wait->heard) {
        program_signal_wait(wait->signal);
    }
    program_signal_unlock(wait->signal);
}

/** Activates a registered plugin alone and waits its activation out, as the core's plan and outcome say. */
static void activates(program_run *run, run_plugin *plugin) {
    outcome_wait wait = {NULL, 0, 0, NULL};
    weivel_c_activation activation = WEIVEL_INIT(weivel_c_activation);
    weivel_activation_plan plan = WEIVEL_INIT(weivel_activation_plan);
    weivel_c_refusal refusal = WEIVEL_INIT(weivel_c_refusal);
    weivel_c_status status;
    char *why = NULL;
    int refused;
    wait.signal = program_signal_make();
    if (wait.signal == NULL) {
        tell(plugin, WEIVEL_STANDARD_HOST_FAILED, program_copy_text("the program ran out of memory"));
        return;
    }
    activation.plugins = &plugin->handle;
    activation.count = 1;
    activation.edge_source = WEIVEL_EDGES_CAPABILITIES;
    activation.listener.hear = hear_outcome;
    activation.listener.data = &wait;
    status = weivel_c_host_activate(run->host, &activation, &plan, &refusal);
    if (status != WEIVEL_C_STATUS_OK) {
        tell_refused(plugin, core_refusal_text(&refusal, status));
        weivel_c_refusal_release(&refusal);
        program_signal_free(wait.signal);
        return;
    }
    refused = planned_refusal(&plan, plugin->handle, &why);
    weivel_c_host_plan_release(run->host, &plan);
    if (refused) {
        tell_refused(plugin, why);
    } else {
        waits_for(&wait);
        tell_heard(run, plugin, &wait);
    }
    program_signal_free(wait.signal);
}

/** Registers the plugin, opens its scope and notes what it is offered, or tells it REFUSED, its scope released. */
static void admits(program_run *run, run_plugin *plugin) {
    char *why = NULL;
    if (!registers(run, plugin, &why) || !program_open_scope(run, plugin, &why)) {
        tell_refused(plugin, why);
    } else if (!program_gather_offers(run, plugin, &why)) {
        program_release_scope(run, plugin);
        tell_refused(plugin, why);
    }
}

/**
 * Activates one admitted plugin: what it was built with compared, then its events opened, then its activation waited out,
 * each step only once the one before it passed.
 */
static void activate_one(program_run *run, run_plugin *plugin) {
    char *why = NULL;
    if (!program_supports(run, plugin, &why) || !program_open_events(run, plugin, &why)) {
        program_release_scope(run, plugin);
        tell_refused(plugin, why);
        return;
    }
    activates(run, plugin);
    if (!plugin->activated) {
        program_close_events(run, plugin);
    }
}

static void notes_activation(program_run *run, const run_plugin *plugin) {
    program_stop_note_holding(run->options.stop, program_format("%s has not activated", plugin->planned->manifest));
}

/**
 * Every plugin is admitted before the first is activated, since whether one can be given what it needs depends on what
 * the others are offered, those later in the plan too.
 */
void program_activate_every_plugin(program_run *run) {
    size_t at;
    run->plugins = calloc(run->plan.plugin_count + 1, sizeof *run->plugins);
    if (run->plugins == NULL) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "The plugins could not be activated: out of memory");
        return;
    }
    run->plugin_count = (uint32_t)run->plan.plugin_count;
    for (at = 0; at < run->plugin_count; at++) {
        run->plugins[at].planned = &run->plan.plugins[at];
        reads_manifest(&run->plugins[at]);
    }
    for (at = 0; at < run->plugin_count; at++) {
        notes_activation(run, &run->plugins[at]);
        admits(run, &run->plugins[at]);
    }
    for (at = 0; at < run->plugin_count; at++) {
        if (!run->plugins[at].told) {
            notes_activation(run, &run->plugins[at]);
            activate_one(run, &run->plugins[at]);
        }
        program_stop_note_holding(run->options.stop, NULL);
        program_deliver(run);
    }
}

static void waits_for_no_reader(program_run *run) {
    program_signal_lock(run->signal);
    run->plugins_readable = 0;
    while (run->readers > 0) {
        program_signal_wait(run->signal);
    }
    program_signal_unlock(run->signal);
}

void program_release_every_plugin(program_run *run) {
    uint32_t at = run->plugin_count;
    waits_for_no_reader(run);
    while (at > 0) {
        run_plugin *plugin = &run->plugins[--at];
        program_stop_note_holding(run->options.stop, program_format("%s has not left", plugin->planned->manifest));
        if (plugin->registered) {
            weivel_c_status status = weivel_c_host_release(run->host, plugin->handle, NULL);
            if (status != WEIVEL_C_STATUS_OK && status != WEIVEL_C_STATUS_NONE) {
                program_log(&run->options.log, WEIVEL_LOG_ERROR, "%s could not be released: status %u",
                            plugin->planned->manifest, (unsigned)status);
            }
        }
        program_release_scope(run, plugin);
        program_forget_events(run, plugin);
    }
    program_stop_note_holding(run->options.stop, NULL);
    if (run->crossing != NULL) {
        crossing_step(run->crossing, 'D');
    }
}

weivel_handle program_plugin_named(program_run *run, const char *import_name) {
    uint32_t at;
    for (at = 0; at < run->plugin_count; at++) {
        if (run->plugins[at].import_name != NULL && strcmp(run->plugins[at].import_name, import_name) == 0) {
            return run->plugins[at].handle;
        }
    }
    return 0;
}
