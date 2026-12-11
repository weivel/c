/**
 * @file
 * The mirror plugins: one registered for each provider another program's list names, providing every capability of it
 * by the engine's stand-ins, activated alone and reported through `mirrored` once its outcome is heard, and released
 * when the engine says the provider was withdrawn, after which the mirror is forgotten. A mirror reported refused is
 * forgotten by that report, and its plugin, when one was registered, is released as soon as the refusal is known.
 * Each callback runs on the driver's drain thread and never waits for an outcome, a record or a call.
 */

#include "crossing.h"

#include <stdlib.h>
#include <string.h>

#if defined(WEIVEL_C_TESTING)
void (*weivel_c_testing_before_a_mirror)(void);
uint32_t weivel_c_testing_mirrors_to_refuse;
uint32_t weivel_c_testing_mirror_activations_to_fail;

static int registration_is_refused(void) {
    if (weivel_c_testing_mirrors_to_refuse == 0) {
        return 0;
    }
    weivel_c_testing_mirrors_to_refuse--;
    return 1;
}

static int activation_fails(void) {
    if (weivel_c_testing_mirror_activations_to_fail == 0) {
        return 0;
    }
    weivel_c_testing_mirror_activations_to_fail--;
    return 1;
}
#else
static int registration_is_refused(void) {
    return 0;
}

static int activation_fails(void) {
    return 0;
}
#endif

static crossing_mirror *mirror_of(crossing *crossing, uint64_t id) {
    crossing_mirror *mirror;
    for (mirror = crossing->mirrors; mirror != NULL && mirror->id != id; mirror = mirror->next) {
    }
    return mirror;
}

/** Releases a mirror's plugin once, when one was registered. Answers 1 when this call released it. */
static int releases_plugin(crossing_mirror *mirror) {
    crossing *crossing = mirror->crossing;
    int releasing;
    program_signal_lock(crossing->signal);
    releasing = mirror->registered && !mirror->released;
    mirror->released = 1;
    program_signal_unlock(crossing->signal);
    if (releasing) {
        weivel_c_host_release(crossing->run->host, mirror->plugin, NULL);
    }
    return releasing;
}

/**
 * Reports what became of a mirror's activation, unless it was forgotten meanwhile, and marks it settled; a refused
 * report forgets it and releases its plugin at once.
 *
 * @implNote Reported under the crossing's lock, which a `forget` is made under too, so no report follows a forget.
 */
static void settles(crossing_mirror *mirror, uint32_t outcome) {
    crossing *crossing = mirror->crossing;
    int refused = outcome != WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE;
    program_signal_lock(crossing->signal);
    if (!mirror->forgotten && !mirror->settled) {
        crossing->api->mirrored(crossing->engine, mirror->id, outcome);
        crossing_step(crossing, refused ? 'R' : 'A');
        mirror->forgotten = refused;
    }
    mirror->settled = 1;
    program_signal_wake(crossing->signal);
    program_signal_unlock(crossing->signal);
    if (refused && releases_plugin(mirror)) {
        crossing_step(crossing, 'r');
    }
}

static weivel_c_status hears_outcome(void *data, const weivel_c_outcome *outcome) {
    settles(data, outcome->kind == WEIVEL_C_OUTCOME_ACTIVE ? WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE
                                                           : WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED);
    return WEIVEL_C_STATUS_OK;
}

static uint32_t activates_mirror(void *data, weivel_c_context *context, weivel_c_completion *completion,
                                 const char **reason) {
    crossing_mirror *mirror = data;
    size_t at;
    (void)completion;
    if (activation_fails()) {
        *reason = "the mirror's activation was made to fail";
        return WEIVEL_C_ENTRY_FAILED;
    }
    for (at = 0; at < mirror->capability_count; at++) {
        if (weivel_c_context_provide_capability(context, mirror->capabilities[at], (void *)mirror->definitions[at],
                                                NULL, NULL) != WEIVEL_C_STATUS_OK) {
            *reason = "the mirror could not provide a capability it stands for";
            return WEIVEL_C_ENTRY_FAILED;
        }
    }
    return WEIVEL_C_ENTRY_DONE;
}

static int registers(crossing_mirror *mirror) {
    crossing *crossing = mirror->crossing;
    weivel_manifest manifest = WEIVEL_INIT(weivel_manifest);
    weivel_c_entry entry = WEIVEL_INIT(weivel_c_entry);
    weivel_c_refusal refusal = WEIVEL_INIT(weivel_c_refusal);
    weivel_c_status status;
    manifest.import_name = mirror->import_name;
    manifest.api = 1;
    manifest.identity = mirror->identity;
    manifest.capabilities.provides.items = (const char **)mirror->capabilities;
    manifest.capabilities.provides.count = (uint32_t)mirror->capability_count;
    entry.activate = activates_mirror;
    entry.data = mirror;
    status = registration_is_refused()
                 ? WEIVEL_C_STATUS_REFUSED
                 : weivel_c_host_register(crossing->run->host, &manifest, &entry, &mirror->plugin, &refusal);
    if (status != WEIVEL_C_STATUS_OK) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "The mirror of %s could not be registered: %s",
                    mirror->import_name, refusal.detail != NULL ? refusal.detail : "the core refused it");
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

static void free_mirror(crossing_mirror *mirror) {
    size_t at;
    for (at = 0; mirror->capabilities != NULL && at < mirror->capability_count; at++) {
        free(mirror->capabilities[at]);
    }
    free(mirror->capabilities);
    free(mirror->definitions);
    free(mirror->import_name);
    free(mirror->identity);
    free(mirror);
}

/** Copies the provider's capabilities into the mirror, each with the engine's stand-in for its entry. */
static int takes_capabilities(crossing_mirror *mirror, size_t count,
                              const weivel_standard_wire_driver_capability *capabilities) {
    crossing *crossing = mirror->crossing;
    size_t at;
    mirror->capabilities = calloc(count == 0 ? 1 : count, sizeof *mirror->capabilities);
    mirror->definitions = calloc(count == 0 ? 1 : count, sizeof *mirror->definitions);
    if (mirror->capabilities == NULL || mirror->definitions == NULL) {
        return 0;
    }
    for (at = 0; at < count; at++) {
        mirror->capabilities[at] = program_copy_text(capabilities[at].capability);
        mirror->capability_count++;
        if (mirror->capabilities[at] == NULL ||
            crossing->api->stand_in(crossing->engine, capabilities[at].entry, &mirror->definitions[at]) !=
                WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
            return 0;
        }
    }
    return count > 0;
}

static crossing_mirror *made_mirror(crossing *crossing, uint64_t connection, uint64_t id, const char *import_name,
                                    const char *identity) {
    crossing_mirror *mirror = calloc(1, sizeof *mirror);
    if (mirror == NULL) {
        return NULL;
    }
    mirror->crossing = crossing;
    mirror->id = id;
    mirror->connection = connection;
    mirror->import_name = program_copy_text(import_name);
    mirror->identity = program_copy_text(identity);
    if (mirror->import_name == NULL || mirror->identity == NULL) {
        free_mirror(mirror);
        return NULL;
    }
    program_signal_lock(crossing->signal);
    mirror->next = crossing->mirrors;
    crossing->mirrors = mirror;
    program_signal_unlock(crossing->signal);
    return mirror;
}

void crossing_on_mirror(void *context, uint64_t connection, uint64_t id, const char *import_name,
                        const char *identity, size_t count, const weivel_standard_wire_driver_capability *capabilities) {
    crossing *crossing = context;
    crossing_mirror *mirror;
    size_t at;
#if defined(WEIVEL_C_TESTING)
    if (weivel_c_testing_before_a_mirror != NULL) {
        weivel_c_testing_before_a_mirror();
    }
#endif
    mirror = made_mirror(crossing, connection, id, import_name, identity);
    if (mirror == NULL) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "The mirror of %s could not be made: out of memory",
                    import_name);
        crossing->api->mirrored(crossing->engine, id, WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED);
        return;
    }
    if (!takes_capabilities(mirror, count, capabilities) || !registers(mirror)) {
        settles(mirror, WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED);
        return;
    }
    crossing_step(crossing, 'M');
    for (at = 0; at < mirror->capability_count; at++) {
        crossing_step(crossing, 'c');
    }
    if (!starts_activation(mirror)) {
        settles(mirror, WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED);
    }
}

void crossing_on_withdrawn(void *context, uint64_t id) {
    crossing *crossing = context;
    crossing_mirror *mirror;
    program_signal_lock(crossing->signal);
    mirror = mirror_of(crossing, id);
    program_signal_unlock(crossing->signal);
    if (mirror != NULL && releases_plugin(mirror)) {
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

void crossing_release_mirrors(crossing *crossing) {
    crossing_mirror *mirror;
    program_signal_lock(crossing->signal);
    mirror = crossing->mirrors;
    program_signal_unlock(crossing->signal);
    for (; mirror != NULL; mirror = mirror->next) {
        releases_plugin(mirror);
    }
}

void crossing_free_mirrors(crossing *crossing) {
    while (crossing->mirrors != NULL) {
        crossing_mirror *mirror = crossing->mirrors;
        crossing->mirrors = mirror->next;
        free_mirror(mirror);
    }
}
