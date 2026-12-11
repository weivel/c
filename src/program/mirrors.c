/**
 * @file
 * The mirror plugins: one registered for each entry another program's list names, providing the engine's stand-in for
 * it, activated alone and reported through `mirrored` once its outcome is heard, and released when the engine says the
 * entry was withdrawn, after which the mirror is forgotten. Each callback runs on the driver's drain thread and never
 * waits for an outcome, a record or a call.
 */

#include "crossing.h"

#include <stdlib.h>
#include <string.h>

static crossing_import *import_of(crossing *crossing, uint64_t connection) {
    size_t at;
    for (at = 0; at < crossing->import_count; at++) {
        if (crossing->imports[at].connection == connection) {
            return &crossing->imports[at];
        }
    }
    return NULL;
}

static crossing_mirror *mirror_of(crossing *crossing, uint64_t id) {
    crossing_mirror *mirror;
    for (mirror = crossing->mirrors; mirror != NULL && mirror->id != id; mirror = mirror->next) {
    }
    return mirror;
}

/** Marks the entry's import listed, so the run waiting for its list hears it; a list of another verdict counts too. */
static void hears_listed(crossing *crossing, uint64_t connection) {
    crossing_import *import;
    program_signal_lock(crossing->signal);
    import = import_of(crossing, connection);
    if (import != NULL) {
        import->listed = 1;
    }
    program_signal_wake(crossing->signal);
    program_signal_unlock(crossing->signal);
}

/**
 * Reports what became of a mirror's activation, unless it was forgotten meanwhile, and marks it settled.
 *
 * @implNote Reported under the crossing's lock, which a `forget` is made under too, so no report follows a forget.
 */
static void settles(crossing_mirror *mirror, uint32_t outcome) {
    crossing *crossing = mirror->crossing;
    program_signal_lock(crossing->signal);
    if (!mirror->forgotten && !mirror->settled) {
        crossing->api->mirrored(crossing->engine, mirror->id, outcome);
        crossing_step(crossing, outcome == WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE ? 'A' : 'R');
    }
    mirror->settled = 1;
    program_signal_wake(crossing->signal);
    program_signal_unlock(crossing->signal);
}

static weivel_c_status hears_outcome(void *data, const weivel_c_outcome *outcome) {
    settles(data, outcome->kind == WEIVEL_C_OUTCOME_ACTIVE ? WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE
                                                           : WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED);
    return WEIVEL_C_STATUS_OK;
}

static uint32_t activates_mirror(void *data, weivel_c_context *context, weivel_c_completion *completion,
                                 const char **reason) {
    crossing_mirror *mirror = data;
    (void)completion;
    if (weivel_c_context_provide_capability(context, mirror->capability, (void *)mirror->definition, NULL, NULL) !=
        WEIVEL_C_STATUS_OK) {
        *reason = "the mirror could not provide the capability it stands for";
        return WEIVEL_C_ENTRY_FAILED;
    }
    return WEIVEL_C_ENTRY_DONE;
}

static int registers(crossing_mirror *mirror) {
    crossing *crossing = mirror->crossing;
    weivel_manifest manifest = WEIVEL_INIT(weivel_manifest);
    weivel_c_entry entry = WEIVEL_INIT(weivel_c_entry);
    weivel_c_refusal refusal = WEIVEL_INIT(weivel_c_refusal);
    const char *provided[1];
    weivel_c_status status;
    provided[0] = mirror->capability;
    manifest.import_name = mirror->import_name;
    manifest.api = 1;
    manifest.identity = mirror->identity;
    manifest.capabilities.provides.items = provided;
    manifest.capabilities.provides.count = 1;
    entry.activate = activates_mirror;
    entry.data = mirror;
    status = weivel_c_host_register(crossing->run->host, &manifest, &entry, &mirror->plugin, &refusal);
    if (status != WEIVEL_C_STATUS_OK) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "The mirror of %s's %s could not be registered: %s",
                    mirror->import_name, mirror->capability,
                    refusal.detail != NULL ? refusal.detail : "the core refused it");
    }
    weivel_c_refusal_release(&refusal);
    program_signal_lock(crossing->signal);
    mirror->registered = status == WEIVEL_C_STATUS_OK;
    program_signal_unlock(crossing->signal);
    return status == WEIVEL_C_STATUS_OK;
}

/** Starts the mirror's activation alone; its outcome arrives through hears_outcome. Answers 0 when none started. */
static int starts_activation(crossing_mirror *mirror) {
    weivel_c_activation activation = WEIVEL_INIT(weivel_c_activation);
    weivel_activation_plan plan = WEIVEL_INIT(weivel_activation_plan);
    int started;
    activation.plugins = &mirror->plugin;
    activation.count = 1;
    activation.edge_source = WEIVEL_EDGES_CAPABILITIES;
    activation.listener.hear = hears_outcome;
    activation.listener.data = mirror;
    if (weivel_c_host_activate(mirror->crossing->run->host, &activation, &plan, NULL) != WEIVEL_C_STATUS_OK) {
        return 0;
    }
    started = plan.order_count > 0 && plan.refusal_count == 0;
    weivel_c_host_plan_release(mirror->crossing->run->host, &plan);
    return started;
}

static crossing_mirror *made_mirror(crossing *crossing, uint64_t connection, uint64_t id, const char *capability,
                                    const char *import_name, const char *identity) {
    crossing_mirror *mirror = calloc(1, sizeof *mirror);
    if (mirror == NULL) {
        return NULL;
    }
    mirror->crossing = crossing;
    mirror->id = id;
    mirror->connection = connection;
    mirror->capability = program_copy_text(capability);
    mirror->import_name = program_copy_text(import_name);
    mirror->identity = program_copy_text(identity);
    if (mirror->capability == NULL || mirror->import_name == NULL || mirror->identity == NULL) {
        free(mirror->capability);
        free(mirror->import_name);
        free(mirror->identity);
        free(mirror);
        return NULL;
    }
    program_signal_lock(crossing->signal);
    mirror->next = crossing->mirrors;
    crossing->mirrors = mirror;
    program_signal_unlock(crossing->signal);
    return mirror;
}

void crossing_on_mirror(void *context, uint64_t connection, uint64_t id, uint32_t verdict, const char *capability,
                        const char *import_name, const char *identity) {
    crossing *crossing = context;
    crossing_mirror *mirror;
#if defined(WEIVEL_C_TESTING)
    if (weivel_c_testing_before_a_mirror != NULL) {
        weivel_c_testing_before_a_mirror();
    }
#endif
    hears_listed(crossing, connection);
    if (verdict != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK) {
        return;
    }
    mirror = made_mirror(crossing, connection, id, capability, import_name, identity);
    if (mirror == NULL) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR,
                    "The mirror of %s's %s could not be made: out of memory", import_name, capability);
        crossing->api->mirrored(crossing->engine, id, WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED);
        return;
    }
    if (crossing->api->stand_in(crossing->engine, id, &mirror->definition) != WEIVEL_STANDARD_WIRE_ENGINE_DONE ||
        !registers(mirror)) {
        settles(mirror, WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED);
        return;
    }
    crossing_step(crossing, 'M');
    if (!starts_activation(mirror)) {
        settles(mirror, WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED);
    }
}

void crossing_on_withdrawn(void *context, uint64_t id) {
    crossing *crossing = context;
    crossing_mirror *mirror;
    uint32_t registered;
    program_signal_lock(crossing->signal);
    mirror = mirror_of(crossing, id);
    registered = mirror != NULL && mirror->registered;
    program_signal_unlock(crossing->signal);
    if (registered) {
        weivel_c_host_release(crossing->run->host, mirror->plugin, NULL);
        crossing_step(crossing, 'W');
    }
    program_signal_lock(crossing->signal);
    crossing->api->forget(crossing->engine, id);
    if (mirror != NULL) {
        mirror->forgotten = 1;
    }
    crossing_step(crossing, 'F');
    program_signal_wake(crossing->signal);
    program_signal_unlock(crossing->signal);
}

void crossing_free_mirrors(crossing *crossing) {
    while (crossing->mirrors != NULL) {
        crossing_mirror *mirror = crossing->mirrors;
        crossing->mirrors = mirror->next;
        free(mirror->capability);
        free(mirror->import_name);
        free(mirror->identity);
        free(mirror);
    }
}
