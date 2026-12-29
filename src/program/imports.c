/**
 * @file
 * The imports of a run, the plan's and those a tick answered: each connected, its records noted by whichever comes
 * first, the record or the answer of the connect that made the connection, and ended at the run's end.
 */

#include "crossing.h"

#include <stdlib.h>
#include <string.h>

/** How often the wait for the imports' lists looks at the run's stop request. */
#define LIST_POLL_MILLIS 50

#if defined(WEIVEL_C_TESTING)
void (*weivel_c_testing_after_a_connect)(void);
uint32_t weivel_c_testing_connecting_threads_to_refuse;
uint32_t weivel_c_testing_early_records_to_lose;

static void passes_a_connect(void) {
    if (weivel_c_testing_after_a_connect != NULL) {
        weivel_c_testing_after_a_connect();
    }
}

static int is_made_to_fail(uint32_t *times) {
    if (*times == 0) {
        return 0;
    }
    (*times)--;
    return 1;
}

static int thread_is_refused(void) {
    return is_made_to_fail(&weivel_c_testing_connecting_threads_to_refuse);
}

static int record_is_lost(void) {
    return is_made_to_fail(&weivel_c_testing_early_records_to_lose);
}
#else
static void passes_a_connect(void) {
}

static int thread_is_refused(void) {
    return 0;
}

static int record_is_lost(void) {
    return 0;
}
#endif

static const char *said(const char *detail) {
    return detail == NULL || detail[0] == '\0' ? "no detail" : detail;
}

static const char *endpoint_of(const crossing_import *import) {
    return import->endpoint == NULL ? "(no endpoint)" : import->endpoint;
}

/** The level an import's failure is logged at: the provider is told of a join's and decides what it means. */
static uint32_t level_of(const crossing_import *import, uint32_t of_the_plan) {
    return import->id == 0 ? of_the_plan : (uint32_t)WEIVEL_LOG_INFO;
}

/** @implNote The writes are volatile, since no compiler has to keep a write to memory that is freed next. */
static void wipes_secret(crossing_import *import) {
    volatile uint8_t *byte = import->secret;
    size_t at;
    for (at = 0; import->secret != NULL && at < import->secret_length; at++) {
        byte[at] = 0;
    }
    free(import->secret);
    import->secret = NULL;
    import->secret_length = 0;
}

static void frees_import(crossing_import *import) {
    wipes_secret(import);
    free(import->endpoint);
    free(import->detail);
    free(import);
}

/** Copies what the import names. Answers 0 when memory ran out. */
static int copies(crossing_import *import, const char *endpoint, const uint8_t *secret, size_t secret_length) {
    import->endpoint = program_copy_text(endpoint);
    if (endpoint != NULL && import->endpoint == NULL) {
        return 0;
    }
    if (secret == NULL || secret_length == 0) {
        return 1;
    }
    import->secret = malloc(secret_length);
    if (import->secret == NULL) {
        return 0;
    }
    memcpy(import->secret, secret, secret_length);
    import->secret_length = secret_length;
    return 1;
}

crossing_import *crossing_add_import(crossing *crossing, uint64_t id, const char *endpoint, const uint8_t *secret,
                                     size_t secret_length) {
    crossing_import *import = calloc(1, sizeof *import);
    crossing_import **last;
    if (import == NULL || !copies(import, endpoint, secret, secret_length)) {
        if (import != NULL) {
            frees_import(import);
        }
        return NULL;
    }
    import->crossing = crossing;
    import->id = id;
    program_signal_lock(crossing->signal);
    for (last = &crossing->imports; *last != NULL; last = &(*last)->next) {
    }
    *last = import;
    program_signal_unlock(crossing->signal);
    return import;
}

void crossing_await_connect(crossing_import *import) {
    if (import->connecting != NULL) {
        program_thread_join(import->connecting);
        import->connecting = NULL;
    }
}

void crossing_drop_import(crossing_import *import) {
    crossing *crossing = import->crossing;
    crossing_import **at;
    crossing_await_connect(import);
    program_signal_lock(crossing->signal);
    for (at = &crossing->imports; *at != import; at = &(*at)->next) {
    }
    *at = import->next;
    program_signal_unlock(crossing->signal);
    frees_import(import);
}

static crossing_import *import_on(crossing *crossing, uint64_t connection) {
    crossing_import *import;
    for (import = crossing->imports; import != NULL && import->connection != connection; import = import->next) {
    }
    return import;
}

void crossing_wake(crossing *crossing) {
    program_signal_wake(crossing->signal);
    program_stop_wake_for_joins(crossing->run->options.stop);
}

void crossing_note_standing(crossing *crossing) {
    crossing_import *import;
    for (import = crossing->imports; import != NULL; import = import->next) {
        if (import->listed && !import->ended && crossing_mirrors_settled(crossing, import->connection)) {
            import->stood = 1;
        }
    }
}

void crossing_note_end(crossing_import *import, uint32_t why, const char *detail) {
    if (import->why == 0) {
        import->why = why;
        import->detail = program_copy_text(detail);
    }
}

static uint32_t why_of_a_connect(weivel_standard_wire_engine_outcome outcome) {
    switch (outcome) {
    case WEIVEL_STANDARD_WIRE_ENGINE_NOT_TRUSTED:
        return WEIVEL_STANDARD_HOST_JOIN_OTHER_USER;
    case WEIVEL_STANDARD_WIRE_ENGINE_REFUSED:
        return WEIVEL_STANDARD_HOST_JOIN_TOO_LATE;
    case WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY:
        return WEIVEL_STANDARD_HOST_JOIN_NO_RESOURCES;
    default:
        return WEIVEL_STANDARD_HOST_JOIN_NO_ENDPOINT;
    }
}

static uint32_t why_of_an_end(uint32_t why) {
    switch (why) {
    case WEIVEL_STANDARD_WIRE_ENGINE_WHY_HANDSHAKE:
        return WEIVEL_STANDARD_HOST_JOIN_NOT_TRUSTED;
    case WEIVEL_STANDARD_WIRE_ENGINE_WHY_DEADLINE:
        return WEIVEL_STANDARD_HOST_JOIN_TOO_LATE;
    case WEIVEL_STANDARD_WIRE_ENGINE_WHY_CLOSED:
        return WEIVEL_STANDARD_HOST_JOIN_CLOSED;
    case WEIVEL_STANDARD_WIRE_ENGINE_WHY_MEMORY:
        return WEIVEL_STANDARD_HOST_JOIN_NO_RESOURCES;
    default:
        return WEIVEL_STANDARD_HOST_JOIN_BROKEN;
    }
}

/** Whether an end is one side's own, by its choice or its death, of which nothing is said. */
static int ends_in_silence(uint32_t why) {
    return why == WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST || why == WEIVEL_STANDARD_WIRE_ENGINE_WHY_CLOSED;
}

static void logs_an_exports_end(crossing *crossing, uint32_t why, const char *detail) {
    if (!ends_in_silence(why)) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_WARNING, "A connection to an export ended: %s",
                    said(detail));
    }
}

/** Logs and notes the end of an import's connection. Under the crossing's lock. */
static void ends(crossing_import *import, uint32_t why, const char *detail) {
    const weivel_c_log *log = &import->crossing->run->options.log;
    if (why == WEIVEL_STANDARD_WIRE_ENGINE_WHY_HANDSHAKE) {
        program_log(log, level_of(import, WEIVEL_LOG_ERROR), "The import from %s was refused: %s", endpoint_of(import),
                    said(detail));
    } else if (!ends_in_silence(why)) {
        program_log(log, level_of(import, WEIVEL_LOG_WARNING), "The import from %s ended: %s", endpoint_of(import),
                    said(detail));
    }
    crossing_note_end(import, why_of_an_end(why), detail);
    import->ended = 1;
}

/** The record kept of `connection`, made when there is none; NULL when memory ran out. Under the crossing's lock. */
static crossing_early_record *early_record_of(crossing *crossing, uint64_t connection) {
    crossing_early_record *record;
    for (record = crossing->early; record != NULL && record->connection != connection; record = record->next) {
    }
    if (record != NULL) {
        return record;
    }
    record = record_is_lost() ? NULL : calloc(1, sizeof *record);
    if (record == NULL) {
        crossing->early_lost = 1;
        program_log(&crossing->run->options.log, WEIVEL_LOG_WARNING,
                    "What became of a connection cannot be noted: out of memory, so each import connecting is ended");
        return NULL;
    }
    record->connection = connection;
    record->next = crossing->early;
    crossing->early = record;
    return record;
}

static void keeps_an_early_end(crossing *crossing, uint64_t connection, uint32_t why, const char *detail) {
    crossing_early_record *record = early_record_of(crossing, connection);
    if (record != NULL) {
        record->ended = 1;
        record->why = why;
        record->detail = program_copy_text(detail);
    }
}

static void frees_record(crossing_early_record *record) {
    free(record->detail);
    free(record);
}

/** Notes on an import whose connect just answered what the engine had said before. Under the crossing's lock. */
static void takes_early_record(crossing_import *import) {
    crossing_early_record **at = &import->crossing->early;
    crossing_early_record *record;
    while (*at != NULL && (*at)->connection != import->connection) {
        at = &(*at)->next;
    }
    record = *at;
    if (record == NULL) {
        return;
    }
    *at = record->next;
    import->listed = record->listed;
    crossing_note_standing(import->crossing);
    if (record->ended) {
        ends(import, record->why, record->detail);
    }
    frees_record(record);
}

/** Once no connect is under way, every record left is of a connection an export accepted. Under the crossing's lock. */
static void settles_early_records(crossing *crossing) {
    while (crossing->connecting_count == 0 && crossing->early != NULL) {
        crossing_early_record *record = crossing->early;
        crossing->early = record->next;
        if (record->ended) {
            logs_an_exports_end(crossing, record->why, record->detail);
        }
        frees_record(record);
    }
    if (crossing->connecting_count == 0) {
        crossing->early_lost = 0;
    }
}

void crossing_on_ended(void *context, uint64_t connection, uint32_t why, const char *detail) {
    crossing *crossing = context;
    crossing_import *import;
    program_signal_lock(crossing->signal);
    import = import_on(crossing, connection);
    if (import != NULL) {
        ends(import, why, detail);
    } else if (crossing->connecting_count > 0) {
        keeps_an_early_end(crossing, connection, why, detail);
    } else {
        logs_an_exports_end(crossing, why, detail);
    }
    crossing_remove_id(crossing->awaiting_cancels, &crossing->awaiting_count, connection);
    crossing_remove_id(crossing->cancels_reported, &crossing->reported_count, connection);
    crossing_wake(crossing);
    program_signal_unlock(crossing->signal);
}

void crossing_on_listed(void *context, uint64_t connection, uint32_t providers) {
    crossing *crossing = context;
    crossing_import *import;
    (void)providers;
    program_signal_lock(crossing->signal);
    import = import_on(crossing, connection);
    if (import != NULL) {
        import->listed = 1;
        crossing_note_standing(crossing);
    } else if (crossing->connecting_count > 0) {
        crossing_early_record *record = early_record_of(crossing, connection);
        if (record != NULL) {
            record->listed = 1;
        }
    }
    crossing_wake(crossing);
    program_signal_unlock(crossing->signal);
}

static void notes_a_failed_connect(crossing_import *import, weivel_standard_wire_engine_outcome outcome,
                                   const char *detail) {
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_ENDED) {
        program_log(&import->crossing->run->options.log, level_of(import, WEIVEL_LOG_ERROR),
                    "The import from %s could not connect: %s", endpoint_of(import), said(detail));
        crossing_note_end(import, why_of_a_connect(outcome), detail);
    }
    import->ended = 1;
}

/**
 * Ends a connection of which a record was lost.
 *
 * @implNote An ENDED that was lost is not told again, so an end the driver answers as made already is noted here.
 */
static void ends_an_unheard(crossing_import *import) {
    crossing *crossing = import->crossing;
    int ended;
    program_signal_lock(crossing->signal);
    crossing_note_end(import, WEIVEL_STANDARD_HOST_JOIN_NO_RESOURCES, "out of memory");
    program_signal_unlock(crossing->signal);
    ended = weivel_standard_wire_driver_end(crossing->driver, import->connection) != WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    program_signal_lock(crossing->signal);
    import->ended |= (uint32_t)ended;
    crossing_wake(crossing);
    program_signal_unlock(crossing->signal);
}

static void begins_connecting(crossing *crossing) {
    program_signal_lock(crossing->signal);
    crossing->connecting_count++;
    program_signal_unlock(crossing->signal);
}

/** Connects an import begins_connecting counted, and notes what came of it. */
static void connects(crossing_import *import) {
    crossing *crossing = import->crossing;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_standard_wire_engine_outcome outcome = WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    uint64_t connection = 0;
    int unheard = 0;
    if (import->endpoint != NULL) {
        outcome = weivel_standard_wire_driver_connect(crossing->driver, import->endpoint, import->secret,
                                                      import->secret_length, &connection, &refusal);
    }
    passes_a_connect();
    wipes_secret(import);
    program_signal_lock(crossing->signal);
    crossing->connecting_count--;
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        import->connection = connection;
        takes_early_record(import);
        unheard = crossing->early_lost && !import->ended;
    } else {
        notes_a_failed_connect(import, outcome, refusal.detail);
    }
    settles_early_records(crossing);
    crossing_wake(crossing);
    program_signal_unlock(crossing->signal);
    weivel_standard_refusal_release(&refusal);
    if (unheard) {
        ends_an_unheard(import);
    }
}

static void connects_on_its_thread(void *import) {
    connects(import);
}

int crossing_start_connecting(crossing_import *import) {
    crossing *crossing = import->crossing;
    begins_connecting(crossing);
    import->connecting = thread_is_refused() ? NULL : program_thread_start(connects_on_its_thread, import);
    if (import->connecting != NULL) {
        return 1;
    }
    program_signal_lock(crossing->signal);
    crossing->connecting_count--;
    settles_early_records(crossing);
    program_signal_unlock(crossing->signal);
    return 0;
}

static void connects_to(crossing *crossing, const weivel_standard_host_import *planned) {
    crossing_import *import =
        crossing_add_import(crossing, 0, planned->endpoint, planned->secret, planned->secret_length);
    if (import == NULL) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR,
                    "The import from %s could not be made: out of memory",
                    planned->endpoint == NULL ? "(no endpoint)" : planned->endpoint);
        return;
    }
    begins_connecting(crossing);
    connects(import);
}

void crossing_connect_the_plans_imports(crossing *crossing) {
    const weivel_standard_host_plan *plan = &crossing->run->plan;
    size_t at;
    if (!WEIVEL_STANDARD_HOLDS(weivel_standard_host_plan, plan, import_count) || plan->imports == NULL ||
        plan->import_count == 0) {
        return;
    }
    program_stop_note_waiting(crossing->run->options.stop, "the imports from other programs have not been connected");
    for (at = 0; at < plan->import_count; at++) {
        connects_to(crossing, &plan->imports[at]);
    }
    program_stop_note_holding(crossing->run->options.stop, NULL);
}

/** 1 when every import stood or ended. Under the crossing's lock. */
static int imports_settled(const crossing *crossing) {
    const crossing_import *import;
    for (import = crossing->imports; import != NULL; import = import->next) {
        if (!import->ended && !import->stood) {
            return 0;
        }
    }
    return 1;
}

void program_await_imports(program_run *run) {
    crossing *crossing = run->crossing;
    if (crossing == NULL || crossing->driver == NULL) {
        return;
    }
    program_stop_note_waiting(run->options.stop, "the imports from other programs have not settled");
    program_signal_lock(crossing->signal);
    while (!imports_settled(crossing) && !program_stop_is_requested(run->options.stop)) {
        program_signal_wait_for(crossing->signal, LIST_POLL_MILLIS);
    }
    program_signal_unlock(crossing->signal);
    program_stop_note_holding(run->options.stop, NULL);
}

/** 1 once every import ended and every mirror was forgotten. Under the crossing's lock. */
static int crossing_is_quiet(const crossing *crossing) {
    const crossing_import *import;
    const crossing_mirror *mirror;
    for (import = crossing->imports; import != NULL; import = import->next) {
        if (!import->ended) {
            return 0;
        }
    }
    for (mirror = crossing->mirrors; mirror != NULL; mirror = mirror->next) {
        if (!mirror->forgotten) {
            return 0;
        }
    }
    return 1;
}

/** The import's connection, or 0 when there is none to end. */
static uint64_t living_connection_of(crossing_import *import) {
    uint64_t connection;
    program_signal_lock(import->crossing->signal);
    connection = import->ended ? 0 : import->connection;
    program_signal_unlock(import->crossing->signal);
    return connection;
}

void crossing_end_imports(crossing *crossing) {
    crossing_import *import;
    crossing_step(crossing, 'E');
    for (import = crossing->imports; import != NULL; import = import->next) {
        uint64_t connection = living_connection_of(import);
        if (connection != 0) {
            weivel_standard_wire_driver_end(crossing->driver, connection);
        }
    }
    program_signal_lock(crossing->signal);
    while (!crossing_is_quiet(crossing)) {
        program_signal_wait(crossing->signal);
    }
    program_signal_unlock(crossing->signal);
}

void crossing_free_imports(crossing *crossing) {
    while (crossing->imports != NULL) {
        crossing_import *import = crossing->imports;
        crossing->imports = import->next;
        frees_import(import);
    }
    while (crossing->early != NULL) {
        crossing_early_record *record = crossing->early;
        crossing->early = record->next;
        frees_record(record);
    }
}
