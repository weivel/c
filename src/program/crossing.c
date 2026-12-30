/**
 * @file
 * The run's crossing from its opening to its end: the standard's driver, made for the plan or for the first join of a
 * run whose plan had no crossing, the plan's exports registered and listened at, and the run's end in the order revs 48
 * and 59 give: providers withdrawn, the exports' connections ended and their drops'
 * cancels run before the plugins are deactivated, the providers idle after, imports ended once the plan's plugins were
 * released, every mirror forgotten, and the driver destroyed while the libraries whose contracts it holds are still
 * loaded.
 */

#include "crossing.h"

#include <stdlib.h>
#include <string.h>

/** How long a wait at the run's end runs before it says what it waits for, and how often after. */
#define FIRST_WARNING_MILLIS 5000
#define LATER_WARNING_MILLIS 60000

#if defined(WEIVEL_C_TESTING)
void (*weivel_c_testing_crossing_step)(void *log_data, char step);
void (*weivel_c_testing_around_a_note)(void *log_data, int is_noted);
int64_t weivel_c_testing_first_warning_millis = -1;

int64_t crossing_first_warning_at(void) {
    int64_t millis = weivel_c_testing_first_warning_millis;
    return program_awake_millis() + (millis >= 0 ? millis : FIRST_WARNING_MILLIS);
}

void crossing_passes_a_note(const crossing *crossing, int is_noted) {
    if (weivel_c_testing_around_a_note != NULL) {
        weivel_c_testing_around_a_note(crossing->run->options.log.data, is_noted);
    }
}

void crossing_step(const crossing *crossing, char step) {
    if (weivel_c_testing_crossing_step != NULL) {
        weivel_c_testing_crossing_step(crossing->run->options.log.data, step);
    }
}
#else
int64_t crossing_first_warning_at(void) {
    return program_awake_millis() + FIRST_WARNING_MILLIS;
}

void crossing_passes_a_note(const crossing *crossing, int is_noted) {
    (void)crossing;
    (void)is_noted;
}

void crossing_step(const crossing *crossing, char step) {
    (void)crossing;
    (void)step;
}
#endif

const char *crossing_endpoint_text(const char *endpoint) {
    return endpoint == NULL ? "(no endpoint)" : endpoint;
}

const char *crossing_detail_text(const char *detail) {
    return detail == NULL || detail[0] == '\0' ? "no detail" : detail;
}

int crossing_remove_id(uint64_t *ids, size_t *count, uint64_t connection) {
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
    crossing_passes_a_note(crossing, 0);
    program_signal_lock(crossing->signal);
    if (!crossing_remove_id(crossing->awaiting_cancels, &crossing->awaiting_count, connection)) {
        kept = adds_id(&crossing->cancels_reported, &crossing->reported_count, connection);
    }
    program_signal_wake(crossing->signal);
    program_signal_unlock(crossing->signal);
    crossing_passes_a_note(crossing, 1);
    if (!kept) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_WARNING,
                    "A connection's cancels ran but cannot be noted: out of memory, so the run's end waits for its end");
    }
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
        if (!crossing_remove_id(crossing->cancels_reported, &crossing->reported_count, (*ending)[at]) &&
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

void crossing_wait_or_warn(crossing *crossing, int64_t *warns_at, const char *awaited, const char *why) {
    int64_t now = program_awake_millis();
    if (now < *warns_at) {
        program_signal_wait_for(crossing->signal, *warns_at - now);
        return;
    }
    program_signal_unlock(crossing->signal);
    program_log(&crossing->run->options.log, WEIVEL_LOG_WARNING, "The run waits for %s%s", awaited, why);
    program_signal_lock(crossing->signal);
    *warns_at = program_awake_millis() + LATER_WARNING_MILLIS;
}

void crossing_await_cancels_ran(crossing *crossing) {
    int64_t warns_at = crossing_first_warning_at();
    program_signal_lock(crossing->signal);
    while (crossing->awaiting_count > 0) {
        crossing_wait_or_warn(crossing, &warns_at, "a provider's cancel of a call a dropped connection was serving",
                              "");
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
    callbacks.ended = crossing_on_ended;
    callbacks.log = on_log;
    callbacks.listed = crossing_on_listed;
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
                        crossing_endpoint_text(planned->endpoint), planned->capabilities[at]);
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
                    crossing_endpoint_text(planned->endpoint));
        return 0;
    }
    if (weivel_standard_wire_driver_listen(crossing->driver, id, planned->endpoint, planned->secret,
                                           planned->secret_length, &refusal) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR, "The export at %s could not listen: %s",
                    planned->endpoint, crossing_detail_text(refusal.detail));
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

static int plan_crosses(const weivel_standard_host_plan *plan) {
    return (WEIVEL_STANDARD_HOLDS(weivel_standard_host_plan, plan, export_count) && plan->export_count > 0) ||
           (WEIVEL_STANDARD_HOLDS(weivel_standard_host_plan, plan, import_count) && plan->import_count > 0);
}

static crossing *makes_crossing(program_run *run) {
    crossing *made = calloc(1, sizeof *made);
    if (made == NULL || (made->signal = program_signal_make()) == NULL) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "Calls between programs cannot be carried: out of memory");
        free(made);
        return NULL;
    }
    made->run = run;
    return made;
}

crossing *crossing_opened(program_run *run) {
    if (run->crossing == NULL) {
        run->crossing = makes_crossing(run);
    }
    if (run->crossing == NULL || (run->crossing->driver == NULL && !makes_driver(run->crossing))) {
        return NULL;
    }
    return run->crossing;
}

void program_open_crossing(program_run *run) {
    crossing *opened = plan_crosses(&run->plan) ? crossing_opened(run) : NULL;
    if (opened != NULL) {
        crossing_hand_in_contracts(opened);
        opens_exports(opened);
        crossing_connect_the_plans_imports(opened);
    }
}

void program_end_crossing(program_run *run) {
    crossing *crossing = run->crossing;
    if (crossing == NULL || crossing->driver == NULL) {
        return;
    }
    program_stop_note_waiting(run->options.stop, CROSSING_CLOSES);
    crossing_end_imports(crossing);
    crossing_release_mirrors(crossing);
    weivel_standard_wire_driver_destroy(crossing->driver);
    crossing->driver = NULL;
    crossing->engine = NULL;
    crossing_step(crossing, 'Z');
    program_stop_note_holding(run->options.stop, NULL);
}

void program_free_crossing(program_run *run) {
    crossing *crossing = run->crossing;
    if (crossing == NULL) {
        return;
    }
    crossing_free_mirrors(crossing);
    free(crossing->contracts);
    free(crossing->export_ids);
    crossing_free_imports(crossing);
    crossing_free_providers(crossing);
    free(crossing->awaiting_cancels);
    free(crossing->cancels_reported);
    program_signal_free(crossing->signal);
    free(crossing);
    run->crossing = NULL;
}
