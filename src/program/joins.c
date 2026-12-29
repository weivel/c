/**
 * @file
 * The joins of a serving run on its own thread: those a tick answered checked and taken, each connecting on a thread
 * of its own, the provider told how far each is once the crossing noted it, and every connect given up at the run's
 * end.
 */

#include "crossing.h"

#include <stdlib.h>
#include <string.h>

#define SHORTEST_SECRET 32
#define LONGEST_SECRET 256

static size_t join_count_of(const weivel_standard_host_next *next) {
    return WEIVEL_STANDARD_HOLDS(weivel_standard_host_next, next, join_count) ? next->join_count : 0;
}

/** Whether a join of the answer before `at`, or one that has not ended, has the id of the one at `at`. */
static int id_is_taken(const program_run *run, const weivel_standard_host_next *next, size_t at) {
    const crossing_import *import;
    size_t earlier;
    for (earlier = 0; earlier < at; earlier++) {
        if (next->joins[earlier].id == next->joins[at].id) {
            return 1;
        }
    }
    for (import = run->crossing == NULL ? NULL : run->crossing->imports; import != NULL; import = import->next) {
        if (import->id == next->joins[at].id) {
            return 1;
        }
    }
    return 0;
}

static int is_well_formed(const program_run *run, const weivel_standard_host_next *next, size_t at) {
    const weivel_standard_host_join *join = &next->joins[at];
    const weivel_c_log *log = &run->options.log;
    unsigned long long id = join->id;
    if (join->id == 0) {
        program_log(log, WEIVEL_LOG_ERROR, "The run ends: tick answered a join without an id");
        return 0;
    }
    if (id_is_taken(run, next, at)) {
        program_log(log, WEIVEL_LOG_ERROR, "The run ends: tick answered the join %llu, whose id is taken", id);
        return 0;
    }
    if (join->endpoint == NULL) {
        program_log(log, WEIVEL_LOG_ERROR, "The run ends: tick answered the join %llu without an endpoint", id);
        return 0;
    }
    if (join->secret == NULL || join->secret_length < SHORTEST_SECRET || join->secret_length > LONGEST_SECRET) {
        program_log(log, WEIVEL_LOG_ERROR,
                    "The run ends: tick answered the join %llu without a secret of %d to %d bytes", id, SHORTEST_SECRET,
                    LONGEST_SECRET);
        return 0;
    }
    return 1;
}

static int are_well_formed(const program_run *run, const weivel_standard_host_next *next) {
    size_t count = join_count_of(next);
    size_t at;
    if (count > 0 && next->joins == NULL) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "The run ends: tick answered %llu joins and no list of them",
                    (unsigned long long)count);
        return 0;
    }
    if (count > 0 && !WEIVEL_STANDARD_OFFERS(weivel_standard_host, run->provider, joined)) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR,
                    "The run ends: tick answered joins, but the provider has no `joined` to be told of them");
        return 0;
    }
    for (at = 0; at < count; at++) {
        if (!is_well_formed(run, next, at)) {
            return 0;
        }
    }
    return 1;
}

/** Tells the provider one state, unless a stop was requested. Answers 0 when the run ends. */
static int tells(program_run *run, const weivel_standard_host_joined *change) {
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    if (program_stop_is_requested(run->options.stop)) {
        return 0;
    }
    if (run->provider->joined(run->provider->context, change, &refusal) != WEIVEL_STATUS_OK) {
        program_log(&run->options.log, WEIVEL_LOG_WARNING, "The run ends: joined refused: %s",
                    program_refusal_text(&refusal));
        run->provider->release_refusal(run->provider->context, &refusal);
        return 0;
    }
    return 1;
}

/** Starts connecting to where a join says. Answers 0, nothing of it kept, when there was no memory or thread. */
static int opens(program_run *run, const weivel_standard_host_join *join) {
    crossing *crossing = crossing_opened(run);
    crossing_import *import =
        crossing == NULL ? NULL
                         : crossing_add_import(crossing, join->id, join->endpoint, join->secret, join->secret_length);
    if (import == NULL) {
        return 0;
    }
    if (!crossing_start_connecting(import)) {
        crossing_drop_import(import);
        return 0;
    }
    return 1;
}

static int takes(program_run *run, const weivel_standard_host_join *join) {
    weivel_standard_host_joined change = WEIVEL_INIT(weivel_standard_host_joined);
    change.id = join->id;
    change.state = WEIVEL_STANDARD_HOST_JOIN_CONNECTING;
    if (!opens(run, join)) {
        change.state = WEIVEL_STANDARD_HOST_JOIN_NOT_OPENED;
        change.why = WEIVEL_STANDARD_HOST_JOIN_NO_RESOURCES;
        change.detail = "this program had no memory or no thread for it";
    }
    return tells(run, &change);
}

joins_told program_take_joins(program_run *run, const weivel_standard_host_next *next) {
    size_t at;
    if (!are_well_formed(run, next)) {
        return JOINS_END_THE_RUN;
    }
    for (at = 0; at < join_count_of(next); at++) {
        if (program_stop_is_requested(run->options.stop) || !takes(run, &next->joins[at])) {
            return JOINS_END_THE_RUN;
        }
    }
    return at == 0 ? JOINS_UNCHANGED : JOINS_TOLD;
}

static int names(const weivel_standard_host_joined *change, const char *capability) {
    size_t at;
    for (at = 0; at < change->capability_count; at++) {
        if (strcmp(change->capabilities[at], capability) == 0) {
            return 1;
        }
    }
    return 0;
}

static size_t capabilities_at_most(const crossing_import *import) {
    const crossing_mirror *mirror;
    size_t most = 0;
    for (mirror = import->crossing->mirrors; mirror != NULL; mirror = mirror->next) {
        most += mirror->connection == import->connection ? mirror->capability_count : 0;
    }
    return most;
}

/**
 * Fills in what the active mirrors of an import provide, each capability once, in an array the caller frees. Answers 0
 * when memory ran out. Under the crossing's lock.
 */
static int lists_capabilities(const crossing_import *import, weivel_standard_host_joined *change) {
    const crossing_mirror *mirror;
    const char **capabilities = malloc((capabilities_at_most(import) + 1) * sizeof *capabilities);
    size_t at;
    if (capabilities == NULL) {
        return 0;
    }
    change->capabilities = capabilities;
    for (mirror = import->crossing->mirrors; mirror != NULL; mirror = mirror->next) {
        int stands = mirror->active && mirror->connection == import->connection;
        for (at = 0; stands && at < mirror->capability_count; at++) {
            if (!names(change, mirror->capabilities[at])) {
                capabilities[change->capability_count++] = mirror->capabilities[at];
            }
        }
    }
    return 1;
}

static void fills_in_the_end(const crossing_import *import, weivel_standard_host_joined *change) {
    change->state = WEIVEL_STANDARD_HOST_JOIN_ENDED;
    change->why = import->why;
    change->was_listed = import->stood;
    change->detail = import->detail;
}

/** The state an import reached and was not told, 0 for none. Under the crossing's lock. */
static uint32_t untold_state_of(const crossing_import *import) {
    int releasing;
    if (import->id == 0) {
        return 0;
    }
    if (import->ended) {
        return crossing_mirrors_gone(import->crossing, import->connection, &releasing) ? WEIVEL_STANDARD_HOST_JOIN_ENDED
                                                                                      : 0;
    }
    return import->stood && !import->standing_told ? WEIVEL_STANDARD_HOST_JOIN_LISTED : 0;
}

/**
 * Notes an import's untold state as told and fills it in; its `state` stays 0 for none. Answers 0 when there was no
 * memory for what it lists, and its connection is to be ended.
 */
static int reads_change(crossing_import *import, weivel_standard_host_joined *change) {
    int filled = 1;
    uint32_t state;
    program_signal_lock(import->crossing->signal);
    state = untold_state_of(import);
    if (state == WEIVEL_STANDARD_HOST_JOIN_ENDED) {
        fills_in_the_end(import, change);
    } else if (state == WEIVEL_STANDARD_HOST_JOIN_LISTED) {
        import->standing_told = 1;
        filled = lists_capabilities(import, change);
        change->state = filled ? state : 0;
    }
    if (!filled) {
        crossing_note_end(import, WEIVEL_STANDARD_HOST_JOIN_NO_RESOURCES, "out of memory");
    }
    program_signal_unlock(import->crossing->signal);
    return filled;
}

static joins_told tells_change_of(program_run *run, crossing_import *import) {
    weivel_standard_host_joined change = WEIVEL_INIT(weivel_standard_host_joined);
    crossing *crossing = import->crossing;
    int goes_on;
    change.id = import->id;
    if (!reads_change(import, &change)) {
        weivel_standard_wire_driver_end(crossing->driver, import->connection);
    }
    if (change.state == 0) {
        return JOINS_UNCHANGED;
    }
    goes_on = tells(run, &change);
    free((void *)change.capabilities);
    if (change.state == WEIVEL_STANDARD_HOST_JOIN_ENDED) {
        crossing_free_mirrors_of(crossing, import->connection);
        crossing_drop_import(import);
    }
    return goes_on ? JOINS_TOLD : JOINS_END_THE_RUN;
}

joins_told program_tell_joins(program_run *run) {
    crossing_import *import = run->crossing == NULL ? NULL : run->crossing->imports;
    joins_told all = JOINS_UNCHANGED;
    while (import != NULL) {
        crossing_import *next = import->next;
        joins_told one = tells_change_of(run, import);
        if (one == JOINS_END_THE_RUN) {
            return one;
        }
        all = one == JOINS_TOLD ? one : all;
        import = next;
    }
    return all;
}

int program_joins_wait_for_a_release(program_run *run) {
    crossing *crossing = run->crossing;
    crossing_import *import;
    int waits = 0;
    if (crossing == NULL) {
        return 0;
    }
    program_signal_lock(crossing->signal);
    for (import = crossing->imports; import != NULL && !waits; import = import->next) {
        if (import->id != 0 && import->ended) {
            crossing_mirrors_gone(crossing, import->connection, &waits);
        }
    }
    program_signal_unlock(crossing->signal);
    return waits;
}

void program_stop_joining(program_run *run) {
    crossing *crossing = run->crossing;
    crossing_import *import;
    if (crossing == NULL || crossing->driver == NULL) {
        return;
    }
    weivel_standard_wire_driver_stop_connecting(crossing->driver);
    for (import = crossing->imports; import != NULL; import = import->next) {
        crossing_await_connect(import);
    }
}
