#include "crossing.h"

#include <stdlib.h>
#include <string.h>

#include <weivel/c/standard.h>
#include <weivel/events.h>
#include <weivel/library.h>

#define END_OF(type, field) (offsetof(type, field) + sizeof(((type *)0)->field))
#define WHOLE_PROVIDER_SIZE END_OF(weivel_standard_host, release_refusal)
#define WHOLE_SCOPES_SIZE END_OF(weivel_standard_scopes, release_refusal)

/** How long a run in a process that nothing ends waits for the host's destroy before it leaves the host unfreed. */
#define DESTROY_BOUND_MILLIS 30000

/** How soon the run looks again at a mirror whose release waits behind a dispatch, whose end wakes nobody. */
#define RELEASE_POLL_MILLIS 10

/** What a tick answered: when to tick next, not by itself, or that the run ends. */
typedef enum tick_answer { TICK_AT, TICK_NEVER, TICK_ENDS } tick_answer;

void program_reach(program_run *run, uint32_t plugins_readable) {
    program_signal_lock(run->signal);
    run->reached = 1;
    run->plugins_readable = plugins_readable;
    program_signal_wake(run->signal);
    program_signal_unlock(run->signal);
}

/** Whether the library serves the definition `id`, which its text then describes. */
static uint32_t serves(const weivel_standard_library *declaration, const char *id) {
    size_t at;
    for (at = 0; at < declaration->service_count; at++) {
        if (strcmp(declaration->services[at].id, id) == 0) {
            return declaration->services[at].function_count == 0;
        }
    }
    return 0;
}

/** Frees what the run copied of the library's declaration. */
static void free_declared(run_library *library) {
    size_t at;
    for (at = 0; at < library->contract_count; at++) {
        free(library->contracts[at]);
    }
    for (at = 0; at < library->service_count; at++) {
        free(library->services[at].id);
    }
    free(library->contracts);
    free(library->services);
    library->contracts = NULL;
    library->contract_count = 0;
    library->services = NULL;
    library->service_count = 0;
}

/** Copies the capabilities the declaration publishes a contract for. Answers 1, or 0 once memory ran out. */
static int copies_contracts(run_library *library, const weivel_standard_library *declaration) {
    size_t at;
    library->contracts = calloc(declaration->contract_count + 1, sizeof *library->contracts);
    if (library->contracts == NULL) {
        return 0;
    }
    for (at = 0; at < declaration->contract_count; at++) {
        library->contracts[at] = program_copy_text(declaration->contracts[at].capability);
        if (library->contracts[at] == NULL) {
            return 0;
        }
        library->contract_count++;
    }
    return 1;
}

static int is_among(const char *const *ids, uint32_t count, const char *id) {
    uint32_t at;
    for (at = 0; at < count; at++) {
        if (strcmp(ids[at], id) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Copies the services the declaration offers plugins, all but the `withheld`. Answers 1, or 0 once memory ran out. */
static int copies_services(run_library *library, const weivel_standard_library *declaration, const char *const *withheld,
                           uint32_t withheld_count) {
    size_t at;
    library->services = calloc(declaration->service_count + 1, sizeof *library->services);
    if (library->services == NULL) {
        return 0;
    }
    for (at = 0; at < declaration->service_count; at++) {
        run_service *kept = &library->services[library->service_count];
        if (declaration->services[at].host_only || is_among(withheld, withheld_count, declaration->services[at].id)) {
            continue;
        }
        kept->id = program_copy_text(declaration->services[at].id);
        if (kept->id == NULL) {
            return 0;
        }
        kept->revision = declaration->services[at].revision;
        library->service_count++;
    }
    return 1;
}

static int keep_library(program_run *run, weivel_c_library *loaded, const weivel_standard_library *declaration,
                        const char *const *withheld, uint32_t withheld_count) {
    run_library *grown = realloc(run->libraries, (run->library_count + 1) * sizeof *grown);
    if (grown == NULL) {
        return 0;
    }
    run->libraries = grown;
    memset(&grown[run->library_count], 0, sizeof *grown);
    if (!copies_contracts(&grown[run->library_count], declaration) ||
        !copies_services(&grown[run->library_count], declaration, withheld, withheld_count)) {
        free_declared(&grown[run->library_count]);
        return 0;
    }
    grown[run->library_count].library = loaded;
    grown[run->library_count].serves_host = serves(declaration, weivel_standard_service_host());
    grown[run->library_count].serves_scope = serves(declaration, weivel_standard_service_scope());
    run->library_count++;
    return 1;
}

static void tell_load_failure(program_run *run, const char *binary, const char *path, weivel_c_status status,
                              const weivel_c_library_load_failure *failure) {
    if (failure->refused_text != NULL) {
        const weivel_standard_refusal *refusal = failure->refusal;
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "%s, declared by %s, could not be loaded: %s%s%s", binary, path,
                    refusal->detail == NULL ? "its text cannot be read" : refusal->detail,
                    refusal->fix == NULL ? "" : ". Fix: ", refusal->fix == NULL ? "" : refusal->fix);
        return;
    }
    if (failure->missing_table != NULL) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR,
                    "%s, declared by %s, could not be loaded: it exports no function its text names for %s", binary, path,
                    failure->missing_table);
        return;
    }
    if (failure->missing_symbol != NULL) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "%s, declared by %s, could not be loaded: it exports no %s",
                    binary, path, failure->missing_symbol);
        return;
    }
    if (failure->taken_id != NULL) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR,
                    "%s, declared by %s, could not be loaded: %s is listed twice or taken already", binary, path,
                    failure->taken_id);
        return;
    }
    program_log(&run->options.log, WEIVEL_LOG_ERROR, "%s, declared by %s, could not be loaded: status %u", binary,
                path, (unsigned)status);
}

static int load_declared(program_run *run, const char *binary, const char *path,
                         const weivel_standard_library *declaration) {
    const char *withheld[3];
    weivel_c_library *loaded = NULL;
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_c_status status;
    failure.refusal = &refusal;
    withheld[0] = weivel_standard_service_host();
    withheld[1] = weivel_standard_service_scope();
    withheld[2] = weivel_standard_service_events();
    status = weivel_c_host_load_library_withholding(run->host, binary, declaration, withheld, 3, &loaded, &failure,
                                                    NULL);
    if (status != WEIVEL_C_STATUS_OK) {
        tell_load_failure(run, binary, path, status, &failure);
        weivel_standard_refusal_release(&refusal);
        return 0;
    }
    if (!keep_library(run, loaded, declaration, withheld, 3)) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "%s could not be kept: out of memory", binary);
        weivel_c_host_unload_library(run->host, loaded);
        return 0;
    }
    return 1;
}

int program_load_library(program_run *run, const char *binary, const char *path) {
    weivel_standard_library declaration = WEIVEL_INIT(weivel_standard_library);
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    size_t length = 0;
    char *json = program_read_file(path, &length);
    int loaded;
    if (json == NULL) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "The declaration %s could not be read", path);
        return 0;
    }
    if (weivel_standard_read_library(json, length, &declaration, &refusal) != WEIVEL_STATUS_OK) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "The standard refused the declaration %s: %s", path,
                    refusal.detail == NULL ? "no detail" : refusal.detail);
        weivel_standard_refusal_release(&refusal);
        free(json);
        return 0;
    }
    free(json);
    loaded = load_declared(run, binary, path, &declaration);
    weivel_standard_library_release(&declaration);
    return loaded;
}

/** The first loaded library's definition of `id`, or NULL. */
static const void *first_served(program_run *run, const char *id, int scope) {
    const void *definition = NULL;
    uint32_t at;
    for (at = 0; at < run->library_count && definition == NULL; at++) {
        if (scope ? run->libraries[at].serves_scope : run->libraries[at].serves_host) {
            weivel_c_library_definition(run->libraries[at].library, id, &definition);
        }
    }
    return definition;
}

static int binds_the_provider(program_run *run) {
    const weivel_standard_host *provider = first_served(run, weivel_standard_service_host(), 0);
    if (provider == NULL || provider->size < WHOLE_PROVIDER_SIZE) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR,
                    "The host program could not run: the host library %s serves no %s",
                    run->options.host_library, weivel_standard_service_host());
        return 0;
    }
    run->provider = provider;
    return 1;
}

static void release_refusal(program_run *run, weivel_standard_service_refusal *refusal) {
    run->provider->release_refusal(run->provider->context, refusal);
}

static int starts(program_run *run) {
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_status status;
    run->plan = (weivel_standard_host_plan)WEIVEL_INIT(weivel_standard_host_plan);
    status = run->provider->start(run->provider->context, (const char *const *)run->options.arguments,
                                  run->options.argument_count, &run->plan, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        program_log(&run->options.log, WEIVEL_LOG_WARNING, "The run ends: start refused: %s",
                    program_refusal_text(&refusal));
        release_refusal(run, &refusal);
        return 0;
    }
    run->plan_held = 1;
    return 1;
}

static int is_set(const char *text) {
    return text != NULL;
}

/** Whether an ACTION plan sets only one of `action_service` and `action_method`, or sets either to an empty text. */
static int names_its_method_malformedly(const weivel_standard_host_plan *plan) {
    return (is_set(plan->action_service) && plan->action_service[0] == '\0') ||
           (is_set(plan->action_method) && plan->action_method[0] == '\0') ||
           is_set(plan->action_service) != is_set(plan->action_method);
}

static int plan_is_well_formed(program_run *run) {
    uint32_t mode = run->plan.mode;
    if (mode != WEIVEL_STANDARD_HOST_SERVE && mode != WEIVEL_STANDARD_HOST_ACTION) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR,
                    "The run ends: start answered the mode %u, which this program does not run", (unsigned)mode);
        return 0;
    }
    if ((run->plan.libraries == NULL && run->plan.library_count > 0) ||
        (run->plan.plugins == NULL && run->plan.plugin_count > 0)) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "The run ends: start answered a list with no items");
        return 0;
    }
    if (mode == WEIVEL_STANDARD_HOST_ACTION && names_its_method_malformedly(&run->plan)) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR,
                    "The run ends: start answered an action service without its method, a method without its "
                    "service, or either empty");
        return 0;
    }
    return 1;
}

static int loads_every_library(program_run *run) {
    size_t at;
    for (at = 0; at < run->plan.library_count; at++) {
        const weivel_standard_host_library *library = &run->plan.libraries[at];
        if (library->binary == NULL || library->declaration == NULL ||
            !program_load_library(run, library->binary, library->declaration)) {
            return 0;
        }
    }
    return 1;
}

static void ask_scopes(program_run *run) {
    const weivel_standard_scopes *scopes = first_served(run, weivel_standard_service_scope(), 1);
    uint32_t at;
    run->scopes = scopes != NULL && scopes->size >= WHOLE_SCOPES_SIZE ? scopes : NULL;
    for (at = 0; run->scopes != NULL && run->scopes_description == NULL && at < run->library_count; at++) {
        if (run->libraries[at].serves_scope) {
            weivel_c_library_description(run->libraries[at].library, weivel_standard_service_scope(),
                                         &run->scopes_description);
        }
    }
}

static int tells_started(program_run *run) {
    weivel_standard_host_outcome *outcomes = calloc(run->plugin_count + 1, sizeof *outcomes);
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_status status;
    uint32_t at;
    if (outcomes == NULL) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "The run ends: the outcomes could not be made");
        return 0;
    }
    for (at = 0; at < run->plugin_count; at++) {
        outcomes[at].manifest = run->plugins[at].planned->manifest;
        outcomes[at].state = run->plugins[at].state;
        outcomes[at].detail =
            run->plugins[at].detail != NULL ? run->plugins[at].detail : run->plugins[at].unmade_detail;
    }
    status = run->provider->started(run->provider->context, outcomes, run->plugin_count, &refusal);
    free(outcomes);
    if (status != WEIVEL_STATUS_OK) {
        program_log(&run->options.log, WEIVEL_LOG_WARNING, "The run ends: started refused: %s",
                    program_refusal_text(&refusal));
        release_refusal(run, &refusal);
        return 0;
    }
    return 1;
}

/**
 * Takes the joins a tick answered. Answers `answer`, or TICK_AT for a time that has come once any was told of, since a
 * tick then follows at once.
 */
static tick_answer takes_joins(program_run *run, const weivel_standard_host_next *next, tick_answer answer,
                               int64_t *next_at) {
    joins_told told = answer == TICK_ENDS ? JOINS_UNCHANGED : program_take_joins(run, next);
    if (told == JOINS_TOLD) {
        *next_at = 0;
        return TICK_AT;
    }
    return told == JOINS_END_THE_RUN ? TICK_ENDS : answer;
}

static tick_answer tick(program_run *run, int64_t *next_at) {
    weivel_standard_host_next next = WEIVEL_INIT(weivel_standard_host_next);
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_status status;
    tick_answer answer;
    status = run->provider->tick(run->provider->context, program_now_millis(), &next, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        program_log(&run->options.log, WEIVEL_LOG_WARNING, "The run ends: tick refused: %s",
                    program_refusal_text(&refusal));
        release_refusal(run, &refusal);
        return TICK_ENDS;
    }
    answer = next.has_next == 1 ? TICK_AT : next.has_next == 0 ? TICK_NEVER : TICK_ENDS;
    if (answer == TICK_ENDS) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR,
                    "The run ends: tick answered has_next %u, which is neither 0 nor 1", (unsigned)next.has_next);
    }
    *next_at = next.next;
    answer = takes_joins(run, &next, answer, next_at);
    run->provider->release_next(run->provider->context, &next);
    return answer;
}

#if defined(WEIVEL_C_TESTING)
void (*weivel_c_testing_before_a_wait)(void);

static void tell_wait_for_testing(void) {
    if (weivel_c_testing_before_a_wait != NULL) {
        weivel_c_testing_before_a_wait();
    }
}
#else
static void tell_wait_for_testing(void) {
}
#endif

/** Waits as program_stop_wait_or_wake does, and answers WAIT_WOKEN when a release it cannot hear is to be looked at. */
static program_wait_end waits(program_run *run, int64_t until) {
    int64_t looks_at = program_now_millis() + RELEASE_POLL_MILLIS;
    program_wait_end end;
    tell_wait_for_testing();
    if ((until >= 0 && until <= looks_at) || !program_joins_wait_for_a_release(run)) {
        return program_stop_wait_or_wake(run->options.stop, until);
    }
    end = program_stop_wait_or_wake(run->options.stop, looks_at);
    return end == WAIT_TIMED_OUT ? WAIT_WOKEN : end;
}

/** Delivers the events, tells of the joins, and ticks when the wait's `end` or something told calls for it. */
static tick_answer goes_on(program_run *run, program_wait_end end, tick_answer answer, int64_t *at) {
    joins_told told;
    program_deliver(run);
    told = program_tell_joins(run);
    if (told == JOINS_END_THE_RUN || program_stop_is_requested(run->options.stop)) {
        return TICK_ENDS;
    }
    return end == WAIT_WOKEN && told == JOINS_UNCHANGED ? answer : tick(run, at);
}

/**
 * Ticks at once, then at each time a tick answered and after each state told of a join, until a stop is requested or
 * the provider ends the run, delivering whenever the event bus wakes it meanwhile.
 */
static void serve(program_run *run) {
    int64_t at = 0;
    tick_answer answer = goes_on(run, WAIT_TIMED_OUT, TICK_AT, &at);
    while (answer != TICK_ENDS && !program_stop_is_requested(run->options.stop)) {
        program_wait_end end = waits(run, answer == TICK_NEVER ? -1 : at);
        if (end == WAIT_STOPPED) {
            return;
        }
        answer = goes_on(run, end, answer, &at);
    }
}

/**
 * @implNote Activation is one phase, as weivel/host.h says: a stop requested while it runs takes effect once
 * `started` has been told every plugin's outcome, so the request is read only after that call.
 */
static void carry_out_the_plan(program_run *run) {
    if (!plan_is_well_formed(run) || !loads_every_library(run) || !program_make_bus(run)) {
        return;
    }
    ask_scopes(run);
    program_open_crossing(run);
    program_await_imports(run);
    program_activate_every_plugin(run);
    program_provide_exports(run);
    if (!tells_started(run)) {
        return;
    }
    program_reach(run, 1);
    if (program_stop_is_requested(run->options.stop)) {
        return;
    }
    if (run->plan.mode == WEIVEL_STANDARD_HOST_SERVE) {
        serve(run);
    } else {
        program_run_the_action(run);
    }
}

static uint32_t stops(program_run *run) {
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    uint32_t exit_code = 0;
    weivel_status status = run->provider->stop(run->provider->context, &exit_code, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        program_log(&run->options.log, WEIVEL_LOG_WARNING, "The run ends: stop refused: %s",
                    program_refusal_text(&refusal));
        release_refusal(run, &refusal);
        return WEIVEL_C_PROGRAM_FAILED_RUN_EXIT;
    }
    return exit_code;
}

static void free_plugins(program_run *run) {
    uint32_t at;
    for (at = 0; at < run->plugin_count; at++) {
        free(run->plugins[at].import_name);
        free(run->plugins[at].detail);
        free(run->plugins[at].unread);
        free((void *)run->plugins[at].offered.items);
        weivel_standard_manifest_release(run->plugins[at].manifest);
    }
    free(run->plugins);
    run->plugins = NULL;
    run->plugin_count = 0;
}

static uint32_t carry_out(program_run *run) {
    uint32_t exit_code;
    carry_out_the_plan(run);
    program_stop_tell_leaving(run->options.stop);
    program_stop_joining(run);
    program_reach(run, 0);
    program_stop_serving(run);
    program_release_every_plugin(run);
    program_await_idle_providers(run);
    program_end_crossing(run);
    program_end_bus(run);
    program_stop_note_waiting(run->options.stop, "its plugins left, but the run did not end");
    exit_code = stops(run);
    program_stop_note_holding(run->options.stop, NULL);
    run->provider->release_plan(run->provider->context, &run->plan);
    run->plan_held = 0;
    free_plugins(run);
    return exit_code;
}

static uint32_t run_on_the_host(program_run *run) {
    if (!program_load_library(run, run->options.host_library, run->options.host_declaration) ||
        !binds_the_provider(run) || !starts(run)) {
        return WEIVEL_C_PROGRAM_FAILED_RUN_EXIT;
    }
    return carry_out(run);
}

static int makes_the_host(program_run *run) {
    weivel_c_host_options options = WEIVEL_INIT(weivel_c_host_options);
    weivel_c_core_load_failure failure = WEIVEL_INIT(weivel_c_core_load_failure);
    weivel_c_status status;
    options.core_path = run->options.core_library;
    options.error_sink = run->options.error_sink;
    options.log = run->options.log;
    options.contracts_reader = weivel_c_standard_contracts_reader();
    status = weivel_c_host_create(&options, &run->host, &failure);
    if (status != WEIVEL_C_STATUS_OK) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR,
                    "The host program could not run: the core %s could not be loaded: status %u",
                    run->options.core_library, (unsigned)status);
        return 0;
    }
    return 1;
}

/**
 * Destroys the host, which unloads every library, and frees it once the destroy has finished.
 *
 * @implNote Where the end of the process is bounded only that bound ends the wait: on Windows a `main` that returned
 * leaves no thread that could end the process when a library still loaded hangs as it goes.
 */
static void ends_the_host(program_run *run) {
    int64_t bound = program_awake_millis() + DESTROY_BOUND_MILLIS;
    uint32_t at;
    weivel_c_host_destroy(run->host, NULL);
    while (weivel_c_host_free(run->host) != WEIVEL_C_STATUS_OK) {
        if (!run->options.stop->ends_the_process && program_awake_millis() >= bound) {
            program_log(&run->options.log, WEIVEL_LOG_ERROR,
                        "The host's destroy did not finish, so the host is left unfreed");
            break;
        }
        program_sleep_millis(1);
    }
    run->host = NULL;
    for (at = 0; at < run->library_count; at++) {
        free_declared(&run->libraries[at]);
    }
    free(run->libraries);
    run->libraries = NULL;
    run->library_count = 0;
}

uint32_t program_run_to_the_end(program_run *run) {
    uint32_t exit_code;
    if (!makes_the_host(run)) {
        return WEIVEL_C_PROGRAM_FAILED_RUN_EXIT;
    }
    exit_code = run_on_the_host(run);
    program_stop_note_stopped(run->options.stop, exit_code);
    ends_the_host(run);
    program_free_crossing(run);
    return exit_code;
}
