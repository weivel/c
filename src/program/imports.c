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
void (*weivel_c_testing_before_a_secret_goes)(const uint8_t *secret, size_t length);

static void passes_a_connect(void) {
    if (weivel_c_testing_after_a_connect != NULL) {
        weivel_c_testing_after_a_connect();
    }
}

static int thread_is_refused(void) {
    if (weivel_c_testing_connecting_threads_to_refuse == 0) {
        return 0;
    }
    weivel_c_testing_connecting_threads_to_refuse--;
    return 1;
}

static void passes_a_secret(const uint8_t *secret, size_t length) {
    if (secret != NULL && weivel_c_testing_before_a_secret_goes != NULL) {
        weivel_c_testing_before_a_secret_goes(secret, length);
    }
}
#else
static void passes_a_connect(void) {
}

static int thread_is_refused(void) {
    return 0;
}

static void passes_a_secret(const uint8_t *secret, size_t length) {
    (void)secret;
    (void)length;
}
#endif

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
    passes_a_secret(import->secret, import->secret_length);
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

static void frees_record(crossing_early_record *record) {
    if (record != NULL) {
        free(record->detail);
        free(record);
    }
}

crossing_import *crossing_add_import(crossing *crossing, uint64_t id, const char *endpoint, const uint8_t *secret,
                                     size_t secret_length) {
    crossing_import *import = calloc(1, sizeof *import);
    crossing_early_record *early = calloc(1, sizeof *early);
    crossing_import **last;
    if (import == NULL || early == NULL || !copies(import, endpoint, secret, secret_length)) {
        if (import != NULL) {
            frees_import(import);
        }
        frees_record(early);
        return NULL;
    }
    import->crossing = crossing;
    import->id = id;
    program_signal_lock(crossing->signal);
    for (last = &crossing->imports; *last != NULL; last = &(*last)->next) {
    }
    *last = import;
    early->next = crossing->early;
    crossing->early = early;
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
    program_stop_wake(crossing->run->options.stop);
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

uint32_t crossing_why_of_a_connect(weivel_standard_wire_engine_outcome outcome) {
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

uint32_t crossing_why_of_an_end(uint32_t why) {
    switch (why) {
    case WEIVEL_STANDARD_WIRE_ENGINE_WHY_HANDSHAKE:
        return WEIVEL_STANDARD_HOST_JOIN_NOT_TRUSTED;
    case WEIVEL_STANDARD_WIRE_ENGINE_WHY_VERSION:
        return WEIVEL_STANDARD_HOST_JOIN_OTHER_VERSION;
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
                    crossing_detail_text(detail));
    }
}

static void logs_an_imports_end(const crossing_import *import, uint32_t why, const char *detail) {
    const weivel_c_log *log = &import->crossing->run->options.log;
    if (why == WEIVEL_STANDARD_WIRE_ENGINE_WHY_HANDSHAKE || why == WEIVEL_STANDARD_WIRE_ENGINE_WHY_VERSION) {
        program_log(log, level_of(import, WEIVEL_LOG_ERROR), "The import from %s was refused: %s",
                    crossing_endpoint_text(import->endpoint), crossing_detail_text(detail));
    } else if (!ends_in_silence(why)) {
        program_log(log, level_of(import, WEIVEL_LOG_WARNING), "The import from %s ended: %s",
                    crossing_endpoint_text(import->endpoint), crossing_detail_text(detail));
    }
}

/**
 * Logs and then notes the end of an import's connection.
 *
 * @implNote Logged before it is noted, since the import lives until its end was noted, and outside the lock, since the
 * log is the caller's code and may wait for what takes that lock.
 */
static void ends(crossing_import *import, uint32_t why, const char *detail) {
    crossing *crossing = import->crossing;
    logs_an_imports_end(import, why, detail);
    program_signal_lock(crossing->signal);
    crossing_note_end(import, crossing_why_of_an_end(why), detail);
    import->ended = 1;
    crossing_wake(crossing);
    program_signal_unlock(crossing->signal);
}

/**
 * Where the record of `connection` stands, else one of no connection yet, of which 0 asks for one alone. Under the
 * crossing's lock.
 *
 * @implNote Each import adds one before it connects and takes one once that answered, so as many stand as there are
 * connections whose number is still to be heard, and one is always found.
 */
static crossing_early_record **early_record_of(crossing *crossing, uint64_t connection) {
    crossing_early_record **unused = NULL;
    crossing_early_record **at;
    for (at = &crossing->early; *at != NULL; at = &(*at)->next) {
        if ((*at)->connection == connection) {
            return at;
        }
        if ((*at)->connection == 0) {
            unused = at;
        }
    }
    return unused;
}

/** Takes the record of `connection` out, which the caller frees. Under the crossing's lock. */
static crossing_early_record *takes_early_record(crossing *crossing, uint64_t connection) {
    crossing_early_record **at = early_record_of(crossing, connection);
    crossing_early_record *record = *at;
    *at = record->next;
    return record;
}

static void keeps_an_early_end(crossing *crossing, uint64_t connection, uint32_t why, const char *detail) {
    crossing_early_record *record = *early_record_of(crossing, connection);
    record->connection = connection;
    record->ended = 1;
    record->why = why;
    record->detail = program_copy_text(detail);
}

static void hears_an_imports_end(crossing *crossing, uint64_t connection, uint32_t why, const char *detail) {
    crossing_import *import;
    program_signal_lock(crossing->signal);
    import = import_on(crossing, connection);
    if (import == NULL) {
        keeps_an_early_end(crossing, connection, why, detail);
    }
    program_signal_unlock(crossing->signal);
    if (import != NULL) {
        ends(import, why, detail);
    }
}

void crossing_on_ended(void *context, uint64_t connection, uint64_t export_id, uint32_t why, const char *detail) {
    crossing *crossing = context;
    program_signal_lock(crossing->signal);
    crossing_remove_id(crossing->awaiting_cancels, &crossing->awaiting_count, connection);
    crossing_remove_id(crossing->cancels_reported, &crossing->reported_count, connection);
    program_signal_wake(crossing->signal);
    program_signal_unlock(crossing->signal);
    if (export_id == 0) {
        hears_an_imports_end(crossing, connection, why, detail);
    } else {
        logs_an_exports_end(crossing, why, detail);
    }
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
        crossing_wake(crossing);
    } else {
        crossing_early_record *record = *early_record_of(crossing, connection);
        record->connection = connection;
        record->listed = 1;
    }
    program_signal_unlock(crossing->signal);
}

/** Notes the connection a connect made, and what the engine said of it before. */
static void notes_a_connection(crossing_import *import, uint64_t connection) {
    crossing *crossing = import->crossing;
    crossing_early_record *early;
    program_signal_lock(crossing->signal);
    early = takes_early_record(crossing, connection);
    import->connection = connection;
    import->listed = early->listed;
    crossing_note_standing(crossing);
    crossing_wake(crossing);
    program_signal_unlock(crossing->signal);
    if (early->ended) {
        ends(import, early->why, early->detail);
    }
    frees_record(early);
}

static void logs_a_failed_connect(const crossing_import *import, int is_given_up, const char *detail) {
    const weivel_c_log *log = &import->crossing->run->options.log;
    if (is_given_up) {
        program_log(log, WEIVEL_LOG_INFO, "The import from %s was given up, since the run was asked to stop",
                    crossing_endpoint_text(import->endpoint));
    } else {
        program_log(log, level_of(import, WEIVEL_LOG_ERROR), "The import from %s could not connect: %s",
                    crossing_endpoint_text(import->endpoint), crossing_detail_text(detail));
    }
}

/** Logs and then notes that no connection came about, which is no failure when a stop gave it up. */
static void notes_a_failed_connect(crossing_import *import, weivel_standard_wire_engine_outcome outcome,
                                   const char *detail) {
    crossing *crossing = import->crossing;
    int is_given_up = outcome == WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    crossing_early_record *early;
    logs_a_failed_connect(import, is_given_up, detail);
    program_signal_lock(crossing->signal);
    early = takes_early_record(crossing, 0);
    if (!is_given_up) {
        crossing_note_end(import, crossing_why_of_a_connect(outcome), detail);
    }
    import->ended = 1;
    crossing_wake(crossing);
    program_signal_unlock(crossing->signal);
    frees_record(early);
}

/** Connects an import and notes what came of it. */
static void connects(crossing_import *import) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_standard_wire_engine_outcome outcome = WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    uint64_t connection = 0;
    if (import->endpoint != NULL) {
        outcome = weivel_standard_wire_driver_connect(import->crossing->driver, import->endpoint, import->secret,
                                                      import->secret_length, &connection, &refusal);
    }
    passes_a_connect();
    wipes_secret(import);
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        notes_a_connection(import, connection);
    } else {
        notes_a_failed_connect(import, outcome, refusal.detail);
    }
    weivel_standard_refusal_release(&refusal);
}

static void connects_on_its_thread(void *import) {
    connects(import);
}

int crossing_start_connecting(crossing_import *import) {
    crossing *crossing = import->crossing;
    crossing_early_record *early;
    import->connecting = thread_is_refused() ? NULL : program_thread_start(connects_on_its_thread, import);
    if (import->connecting != NULL) {
        return 1;
    }
    program_signal_lock(crossing->signal);
    early = takes_early_record(crossing, 0);
    program_signal_unlock(crossing->signal);
    frees_record(early);
    return 0;
}

static void connects_to(crossing *crossing, const weivel_standard_host_import *planned) {
    crossing_import *import =
        crossing_add_import(crossing, 0, planned->endpoint, planned->secret, planned->secret_length);
    if (import == NULL) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR,
                    "The import from %s could not be made: out of memory",
                    crossing_endpoint_text(planned->endpoint));
        return;
    }
    connects(import);
}

static void stops_connecting(void *driver) {
    weivel_standard_wire_driver_stop_connecting(driver);
}

/** @implNote They connect on the run's own thread, so whoever requests the stop is who has them give up. */
void crossing_connect_the_plans_imports(crossing *crossing) {
    const weivel_standard_host_plan *plan = &crossing->run->plan;
    size_t at;
    if (!WEIVEL_STANDARD_HOLDS(weivel_standard_host_plan, plan, import_count) || plan->imports == NULL ||
        plan->import_count == 0) {
        return;
    }
    program_stop_note_waiting(crossing->run->options.stop, "the imports from other programs have not been connected");
    program_stop_have_give_up(crossing->run->options.stop, stops_connecting, crossing->driver);
    for (at = 0; at < plan->import_count; at++) {
        connects_to(crossing, &plan->imports[at]);
    }
    program_stop_have_give_up(crossing->run->options.stop, NULL, NULL);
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
}
