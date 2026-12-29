/**
 * @file
 * The run's crossing from its opening to its end: the standard's driver made from the plan, its exports registered and
 * listened at and its imports connected before the plan's plugins are activated, the wait for each import's list, and
 * the run's end in the order revs 48 and 59 give: providers withdrawn, the exports' connections ended and their drops'
 * cancels run before the plugins are deactivated, the providers idle after, imports ended once the plan's plugins were
 * released, every mirror forgotten, and the driver destroyed while the libraries whose contracts it holds are still
 * loaded.
 */

#include "crossing.h"

#include <stdlib.h>
#include <string.h>

/** How often the wait for the imports' lists looks at the run's stop request. */
#define LIST_POLL_MILLIS 50

/** How long the wait for the drops' cancels runs before it says so, and how often after. */
#define CANCELS_FIRST_WARNING_MILLIS 5000
#define CANCELS_LATER_WARNING_MILLIS 60000

#if defined(WEIVEL_C_TESTING)
void (*weivel_c_testing_crossing_step)(void *log_data, char step);

void crossing_step(const crossing *crossing, char step) {
    if (weivel_c_testing_crossing_step != NULL) {
        weivel_c_testing_crossing_step(crossing->run->options.log.data, step);
    }
}
#else
void crossing_step(const crossing *crossing, char step) {
    (void)crossing;
    (void)step;
}
#endif

static const char *endpoint_text(const char *endpoint) {
    return endpoint == NULL ? "(no endpoint)" : endpoint;
}

static crossing_import *import_on(crossing *crossing, uint64_t connection) {
    size_t at;
    for (at = 0; at < crossing->import_count; at++) {
        if (crossing->imports[at].connection == connection) {
            return &crossing->imports[at];
        }
    }
    return NULL;
}

static void logs_import_end(crossing *crossing, const crossing_import *import, uint32_t why, const char *detail) {
    const char *said = detail == NULL || detail[0] == '\0' ? "no detail" : detail;
    if (why == WEIVEL_STANDARD_WIRE_ENGINE_WHY_HANDSHAKE) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "The import from %s was refused: %s",
                    endpoint_text(import->planned->endpoint), said);
    } else if (why != WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_WARNING, "The import from %s ended: %s",
                    endpoint_text(import->planned->endpoint), said);
    }
}

/** Removes `connection` from `ids`; 1 when it was there. Under the crossing's lock. */
static int removes_id(uint64_t *ids, size_t *count, uint64_t connection) {
    size_t at;
    for (at = 0; at < *count; at++) {
        if (ids[at] == connection) {
            ids[at] = ids[--*count];
            return 1;
        }
    }
    return 0;
}

/** Appends `connection` to `ids`; 0 when there was no memory. Under the crossing's lock. */
static int adds_id(uint64_t **ids, size_t *count, uint64_t connection) {
    uint64_t *grown = realloc(*ids, (*count + 1) * sizeof *grown);
    if (grown == NULL) {
        return 0;
    }
    grown[(*count)++] = connection;
    *ids = grown;
    return 1;
}

/**
 * @implNote A report the run does not await yet is kept until its connection's ENDED, which always follows it, so a
 * connection that reported before the run's end listed it is not waited on again; without memory to keep it, that wait
 * ends at the ENDED instead, later but never lost.
 */
static void on_cancels_ran(void *context, uint64_t connection) {
    crossing *crossing = context;
    int kept = 1;
    program_signal_lock(crossing->signal);
    if (!removes_id(crossing->awaiting_cancels, &crossing->awaiting_count, connection)) {
        kept = adds_id(&crossing->cancels_reported, &crossing->reported_count, connection);
    }
    program_signal_wake(crossing->signal);
    program_signal_unlock(crossing->signal);
    if (!kept) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_WARNING,
                    "A connection's cancels ran but cannot be noted: out of memory, so the run's end waits for its end");
    }
}

static void on_ended(void *context, uint64_t connection, uint32_t why, const char *detail) {
    crossing *crossing = context;
    crossing_import *import;
    program_signal_lock(crossing->signal);
    import = import_on(crossing, connection);
    if (import != NULL) {
        import->ended = 1;
    }
    removes_id(crossing->awaiting_cancels, &crossing->awaiting_count, connection);
    removes_id(crossing->cancels_reported, &crossing->reported_count, connection);
    program_signal_wake(crossing->signal);
    program_signal_unlock(crossing->signal);
    if (import != NULL) {
        logs_import_end(crossing, import, why, detail);
    } else if (why != WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_WARNING, "A connection to an export ended: %s",
                    detail == NULL || detail[0] == '\0' ? "no detail" : detail);
    }
}

static void on_listed(void *context, uint64_t connection, uint32_t providers) {
    crossing *crossing = context;
    crossing_import *import;
    (void)providers;
    program_signal_lock(crossing->signal);
    import = import_on(crossing, connection);
    if (import != NULL) {
        import->listed = 1;
    }
    program_signal_wake(crossing->signal);
    program_signal_unlock(crossing->signal);
}

/** Appends to `*ending` every connection the driver accepted for `export_id`; 0 when memory ran out. */
static int lists_accepted(crossing *crossing, uint64_t export_id, uint64_t **ending, size_t *count) {
    size_t listed = 0;
    size_t room = 0;
    uint64_t *grown;
    do {
        room = listed;
        grown = realloc(*ending, (*count + room + 1) * sizeof *grown);
        if (grown == NULL) {
            return 0;
        }
        *ending = grown;
        weivel_standard_wire_driver_accepted(crossing->driver, export_id, *ending + *count, room, &listed);
    } while (listed > room);
    *count += listed;
    return 1;
}

/**
 * Lists every connection the driver accepted for the run's exports and awaits the report of each that has not
 * reported, under the lock the reports take, so none slips between the two. Under the crossing's lock.
 */
static int awaits_every_accepted(crossing *crossing, uint64_t **ending, size_t *count) {
    size_t export;
    size_t at;
    for (export = 0; export < crossing->export_count; export++) {
        uint64_t export_id = crossing->export_ids[export];
        if (export_id != 0 && !lists_accepted(crossing, export_id, ending, count)) {
            return 0;
        }
    }
    for (at = 0; at < *count; at++) {
        if (!removes_id(crossing->cancels_reported, &crossing->reported_count, (*ending)[at]) &&
            !adds_id(&crossing->awaiting_cancels, &crossing->awaiting_count, (*ending)[at])) {
            return 0;
        }
    }
    return 1;
}

void crossing_end_accepted(crossing *crossing) {
    uint64_t *ending = NULL;
    size_t count = 0;
    size_t at;
    int listed;
    program_signal_lock(crossing->signal);
    listed = awaits_every_accepted(crossing, &ending, &count);
    program_signal_unlock(crossing->signal);
    if (!listed) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR,
                    "The run's exports' connections cannot all be listed: out of memory, so some end only with the run");
    }
    for (at = 0; at < count; at++) {
        weivel_standard_wire_driver_end(crossing->driver, ending[at]);
    }
    free(ending);
    crossing_step(crossing, 'C');
}

void crossing_await_cancels_ran(crossing *crossing) {
    int64_t warns_at = program_awake_millis() + CANCELS_FIRST_WARNING_MILLIS;
    program_signal_lock(crossing->signal);
    while (crossing->awaiting_count > 0) {
        if (program_awake_millis() >= warns_at) {
            program_log(&crossing->run->options.log, WEIVEL_LOG_WARNING,
                        "The run waits for a provider's cancel of a call a dropped connection was serving");
            warns_at = program_awake_millis() + CANCELS_LATER_WARNING_MILLIS;
        }
        program_signal_wait_for(crossing->signal, warns_at - program_awake_millis());
    }
    program_signal_unlock(crossing->signal);
    crossing_step(crossing, 'K');
}

static void on_log(void *context, uint32_t level, const char *text) {
    crossing *crossing = context;
    program_log(&crossing->run->options.log,
                level == WEIVEL_STANDARD_WIRE_ENGINE_INFO ? WEIVEL_LOG_INFO : WEIVEL_LOG_WARNING, "%s", text);
}

static int makes_driver(crossing *crossing) {
    weivel_standard_wire_driver_callbacks callbacks = WEIVEL_INIT(weivel_standard_wire_driver_callbacks);
    weivel_standard_wire_driver_options options = WEIVEL_INIT(weivel_standard_wire_driver_options);
    weivel_standard_wire_engine_outcome outcome;
    callbacks.context = crossing;
    callbacks.mirror = crossing_on_mirror;
    callbacks.withdrawn = crossing_on_withdrawn;
    callbacks.provider_idle = crossing_on_provider_idle;
    callbacks.ended = on_ended;
    callbacks.log = on_log;
    callbacks.listed = on_listed;
    callbacks.cancels_ran = on_cancels_ran;
    options.callbacks = &callbacks;
    outcome = weivel_standard_wire_driver_create(&options, &crossing->driver);
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR,
                    "Calls between programs cannot be carried: the wire's driver could not be made: outcome %u",
                    (unsigned)outcome);
        return 0;
    }
    crossing->engine = weivel_standard_wire_driver_engine(crossing->driver);
    crossing->api = weivel_standard_wire_driver_api();
    return 1;
}

static void logs_unserved_capabilities(crossing *crossing, const weivel_standard_host_export *planned) {
    size_t at;
    for (at = 0; at < planned->capability_count; at++) {
        if (planned->capabilities[at] != NULL && !crossing_took_contract(crossing, planned->capabilities[at])) {
            program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR,
                        "The export at %s cannot serve %s: no contract of it crosses",
                        endpoint_text(planned->endpoint), planned->capabilities[at]);
        }
    }
}

/** Registers an export with the engine and listens at its endpoint. Answers its id, or 0 when either was refused. */
static uint64_t listens(crossing *crossing, const weivel_standard_host_export *planned) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    uint64_t id = 0;
    if (planned->endpoint == NULL ||
        crossing->api->export_capabilities(crossing->engine, planned, &id) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "The export at %s could not be registered",
                    endpoint_text(planned->endpoint));
        return 0;
    }
    if (weivel_standard_wire_driver_listen(crossing->driver, id, planned->endpoint, planned->secret,
                                           planned->secret_length, &refusal) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "The export at %s could not listen: %s",
                    planned->endpoint, refusal.detail == NULL ? "no detail" : refusal.detail);
        weivel_standard_refusal_release(&refusal);
        return 0;
    }
    logs_unserved_capabilities(crossing, planned);
    return id;
}

static void opens_exports(crossing *crossing) {
    const weivel_standard_host_plan *plan = &crossing->run->plan;
    size_t at;
    if (!WEIVEL_STANDARD_HOLDS(weivel_standard_host_plan, plan, export_count) || plan->exports == NULL ||
        plan->export_count == 0) {
        return;
    }
    crossing->export_ids = calloc(plan->export_count, sizeof *crossing->export_ids);
    if (crossing->export_ids == NULL) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "The exports could not be made: out of memory");
        return;
    }
    crossing->export_count = plan->export_count;
    for (at = 0; at < plan->export_count; at++) {
        crossing->export_ids[at] = listens(crossing, &plan->exports[at]);
    }
}

/**
 * Connects an import.
 *
 * @implNote The connection's id is kept under the crossing's lock, held across the connect, so a MIRROR or ENDED
 * record of it, which the drain thread may dispatch before the connect returns, finds the import.
 */
static void connects(crossing *crossing, crossing_import *import) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    const weivel_standard_host_import *planned = import->planned;
    weivel_standard_wire_engine_outcome outcome = WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    program_signal_lock(crossing->signal);
    if (planned->endpoint != NULL) {
        outcome = weivel_standard_wire_driver_connect(crossing->driver, planned->endpoint, planned->secret,
                                                      planned->secret_length, &import->connection, &refusal);
    }
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        import->connection = 0;
    }
    program_signal_unlock(crossing->signal);
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "The import from %s could not connect: %s",
                    endpoint_text(planned->endpoint), refusal.detail == NULL ? "no detail" : refusal.detail);
        weivel_standard_refusal_release(&refusal);
    }
}

static void opens_imports(crossing *crossing) {
    const weivel_standard_host_plan *plan = &crossing->run->plan;
    size_t at;
    if (!WEIVEL_STANDARD_HOLDS(weivel_standard_host_plan, plan, import_count) || plan->imports == NULL ||
        plan->import_count == 0) {
        return;
    }
    crossing->imports = calloc(plan->import_count, sizeof *crossing->imports);
    if (crossing->imports == NULL) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "The imports could not be made: out of memory");
        return;
    }
    for (at = 0; at < plan->import_count; at++) {
        crossing->imports[at].planned = &plan->imports[at];
    }
    crossing->import_count = plan->import_count;
    program_stop_note_waiting(crossing->run->options.stop, "the imports from other programs have not been connected");
    for (at = 0; at < plan->import_count; at++) {
        connects(crossing, &crossing->imports[at]);
    }
    program_stop_note_holding(crossing->run->options.stop, NULL);
}

static int plan_crosses(const weivel_standard_host_plan *plan) {
    return (WEIVEL_STANDARD_HOLDS(weivel_standard_host_plan, plan, export_count) && plan->export_count > 0) ||
           (WEIVEL_STANDARD_HOLDS(weivel_standard_host_plan, plan, import_count) && plan->import_count > 0);
}

void program_open_crossing(program_run *run) {
    crossing *made;
    if (!plan_crosses(&run->plan)) {
        return;
    }
    made = calloc(1, sizeof *made);
    if (made == NULL || (made->signal = program_signal_make()) == NULL) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "Calls between programs cannot be carried: out of memory");
        free(made);
        return;
    }
    made->run = run;
    run->crossing = made;
    if (!makes_driver(made)) {
        return;
    }
    crossing_hand_in_contracts(made);
    opens_exports(made);
    opens_imports(made);
}

/** 1 when every mirror of `connection` heard so far has settled. Under the crossing's lock. */
static int mirrors_settled(const crossing *crossing, uint64_t connection) {
    const crossing_mirror *mirror;
    for (mirror = crossing->mirrors; mirror != NULL; mirror = mirror->next) {
        if (mirror->connection == connection && !mirror->settled) {
            return 0;
        }
    }
    return 1;
}

/** 1 when every import has listed and settled its mirrors, or ended. Under the crossing's lock. */
static int imports_settled(const crossing *crossing) {
    size_t at;
    for (at = 0; at < crossing->import_count; at++) {
        const crossing_import *import = &crossing->imports[at];
        if (import->connection != 0 && !import->ended &&
            !(import->listed && mirrors_settled(crossing, import->connection))) {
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
    const crossing_mirror *mirror;
    size_t at;
    for (at = 0; at < crossing->import_count; at++) {
        if (crossing->imports[at].connection != 0 && !crossing->imports[at].ended) {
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

static void ends_imports(crossing *crossing) {
    size_t at;
    crossing_step(crossing, 'E');
    for (at = 0; at < crossing->import_count; at++) {
        uint64_t connection;
        uint32_t ended;
        program_signal_lock(crossing->signal);
        connection = crossing->imports[at].connection;
        ended = crossing->imports[at].ended;
        program_signal_unlock(crossing->signal);
        if (connection != 0 && !ended) {
            weivel_standard_wire_driver_end(crossing->driver, connection);
        }
    }
    program_signal_lock(crossing->signal);
    while (!crossing_is_quiet(crossing)) {
        program_signal_wait(crossing->signal);
    }
    program_signal_unlock(crossing->signal);
}

void program_end_crossing(program_run *run) {
    crossing *crossing = run->crossing;
    if (crossing == NULL || crossing->driver == NULL) {
        return;
    }
    program_stop_note_waiting(run->options.stop, CROSSING_CLOSES);
    ends_imports(crossing);
    crossing_release_mirrors(crossing);
    weivel_standard_wire_driver_destroy(crossing->driver);
    crossing->driver = NULL;
    crossing->engine = NULL;
    crossing_step(crossing, 'Z');
    program_stop_note_holding(run->options.stop, NULL);
}

void program_free_crossing(program_run *run) {
    crossing *crossing = run->crossing;
    size_t at;
    if (crossing == NULL) {
        return;
    }
    crossing_free_mirrors(crossing);
    for (at = 0; at < crossing->contract_count; at++) {
        free(crossing->contracts[at]);
    }
    free(crossing->contracts);
    free(crossing->export_ids);
    free(crossing->imports);
    crossing_free_providers(crossing);
    free(crossing->awaiting_cancels);
    free(crossing->cancels_reported);
    program_signal_free(crossing->signal);
    free(crossing);
    run->crossing = NULL;
}
