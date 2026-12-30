/**
 * @file
 * The program's glue around the standard's wire driver, beside the kit's `host/wire/` vectors, each test running an
 * exporting and an importing program in process and reading the decisions each run's crossing made: the plan's plugins
 * find an import's mirror active, waiting for the engine's word that the list was read and never for a time; a
 * provider's capabilities stand in one mirror plugin; a refused mirror is reported refused; a run's end deactivates a
 * provider's plugin once the driver says its drops' cancels ran, and then waits for the engine's word that the
 * provider is idle; a withdrawn mirror is released and forgotten; a run ends
 * its crossing in order; a provider passes on what its own call was told; and an import the export refuses is said to
 * be refused. What the wire decides, the list, the handshake, the tables, the bounds and the calls, is the standard's
 * and tested there.
 */

#include "crossing_world.h"
#include "../threads.h"

/** How long a log that waits for the run's word waits, well above what that word takes. */
#define NOTE_MILLIS 3000

static char exporter[PATH];
static char importer[PATH];
static char endpoint[PATH];

static void forget_the_steps(void) {
    program_signal_lock(logged_lock);
    memset(steps_of_runs, 0, sizeof steps_of_runs);
    program_signal_unlock(logged_lock);
}

/** The manifest capabilities of a plugin providing the relay alone. */
#define ONE_RELAY "{\"provides\":[\"stub-host.relay\"]}"

/** The kit's declaration publishing the relay's contract under a second capability too. */
static char two_relays[PATH * 2];

/**
 * Starts the exporting program on a copy of the stub host: `alpha`, its manifest's capabilities `provided`, runs `steps`
 * and the export at `endpoint` names
 * `exported`, its libraries declared by `declaration`, the kit's relay declaration for NULL.
 */
static weivel_c_running_program *starts_exporting(const char *name, const char *provided, const char *steps,
                                                  const char *exported, const char *declaration) {
    char crossing[TEXT_CAPACITY];
    char host[PATH * 2];
    make_endpoint(endpoint, sizeof endpoint);
    make_run(exporter, name, "alpha", provided, steps);
    copy_the_stub_host(exporter, host, sizeof host);
    crossing_member(crossing, sizeof crossing, "exports", exported, endpoint, SECRET);
    write_stub_host_file(exporter, host, declaration, "alpha", crossing);
    return starts_on(exporter, host);
}

/** Starts the exporting program: `alpha` provides the relay, exported at `endpoint`. */
static weivel_c_running_program *starts_an_exporter(const char *name) {
    return starts_exporting(name, ONE_RELAY, "relay-provide\n", "\"capabilities\":[\"stub-host.relay\"],", NULL);
}

/** Starts the importing program, whose `plugin` runs `steps` as it activates, importing from `endpoint`. */
static weivel_c_running_program *starts_importing(const char *name, const char *plugin, const char *steps,
                                                  const char *secret, const char *declaration) {
    char crossing[TEXT_CAPACITY];
    make_run(importer, name, plugin, "{\"consumes\":[\"stub-host.relay\"]}", steps);
    crossing_member(crossing, sizeof crossing, "imports", "", endpoint, secret);
    write_stub_host_file(importer, stub_host_path, declaration, plugin, crossing);
    return starts_on(importer, stub_host_path);
}

/** Starts the importing program, whose `beta` runs `steps` as it activates. */
static weivel_c_running_program *starts_an_importer(const char *name, const char *steps, const char *secret) {
    return starts_importing(name, "beta", steps, secret, NULL);
}

/** Whether the run's crossing made exactly `expected` so far, saying nothing when it did not. */
static int holds_steps(const char *run, const char *expected) {
    int held = 0;
    size_t at;
    program_signal_lock(logged_lock);
    for (at = 0; at < MOST_RUNS && steps_of_runs[at].run != NULL; at++) {
        held |= steps_of_runs[at].run == run && strcmp(steps_of_runs[at].steps, expected) == 0;
    }
    program_signal_unlock(logged_lock);
    return held;
}

/** Waits until the run's crossing made `expected`, at most the test's bound. */
static int reaches_steps(const char *run, const char *expected) {
    unsigned waited;
    for (waited = 0; waited < BOUND_MILLIS && !holds_steps(run, expected); waited += POLL_MILLIS) {
        sleep_millis(POLL_MILLIS);
    }
    return steps_are(run, expected);
}

/** 1 while a MIRROR record is held; guarded by the log's lock, as the drain thread reads it. */
static int holding_mirrors;

static void hold_mirrors(int hold) {
    program_signal_lock(logged_lock);
    holding_mirrors = hold;
    program_signal_unlock(logged_lock);
}

/** Holds a MIRROR record a while, so a run that did not wait for its imports would activate its plugins first. */
static void holds_the_mirror(void) {
    int holding;
    program_signal_lock(logged_lock);
    holding = holding_mirrors;
    program_signal_unlock(logged_lock);
    if (holding) {
        sleep_millis(500);
    }
}

/**
 * The plan's plugins are activated only once the import's mirror was registered from its MIRROR record and reported
 * active, so `beta` greets through it as it activates; and each run ends its crossing in order: the importer releases
 * its plan's plugins, then ends its import, whose mirror is released and forgotten, then destroys the driver, and the
 * exporter withdraws its provider, ends its connection, releases its plugins once that drop's cancels ran, and then
 * waits for the provider to be idle.
 */
static void the_plan_finds_an_imported_capability_active(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    forget_the_steps();
    exporting = starts_an_exporter("greets-exporter");
    hold_mirrors(1);
    importing = starts_an_importer("greets-importer", "step greet beta\n", SECRET);
    hold_mirrors(0);
    CHECK(record_holds(importer, "log beta info \"greeted hello beta from alpha\"\n"));
    CHECK(steps_are(importer, "McA"));
    stops(importing);
    CHECK(steps_are(importer, "McACKDIEWFZ"));
    stops(exporting);
    CHECK(steps_are(exporter, "XCKDIEZ"));
}

/** What the importer given `stop_to_give` waited on at its last step of each letter; guarded by the log's lock. */
static char waited_on['z' + 1][PATH];

static void record_step_and_its_wait(void *log_data, char step) {
    record_step(log_data, step);
    if (stop_to_give == NULL || log_data != (void *)importer) {
        return;
    }
    program_signal_lock(logged_lock);
    program_signal_lock(stop_to_give->signal);
    snprintf(waited_on[(unsigned char)step], PATH, "%s",
             stop_to_give->holding == NULL ? "nothing" : stop_to_give->holding);
    program_signal_unlock(stop_to_give->signal);
    program_signal_unlock(logged_lock);
}

static int waits_on(char step, const char *what) {
    int same;
    program_signal_lock(logged_lock);
    same = strcmp(waited_on[(unsigned char)step], what) == 0;
    if (!same) {
        fprintf(stderr, "  at %c the run waits on \"%s\", not \"%s\"\n", step, waited_on[(unsigned char)step], what);
    }
    program_signal_unlock(logged_lock);
    return same;
}

/** Whoever bounds a run's end says what the run waits on, so each wait of its crossing is named. */
static void a_run_names_each_wait_of_its_crossing(void) {
    weivel_c_stop_request *stop = NULL;
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    exporting = starts_an_exporter("names-exporter");
    CHECK(weivel_c_stop_request_make(&stop) == WEIVEL_C_STATUS_OK);
    stop_to_give = stop;
    hold_mirrors(1);
    importing = starts_an_importer("names-importer", "step greet beta\n", SECRET);
    hold_mirrors(0);
    stops(importing);
    CHECK(waits_on('c', "the imports from other programs have not settled"));
    CHECK(waits_on('K', "the calls between programs have not been closed"));
    CHECK(waits_on('D', "nothing"));
    CHECK(waits_on('I', "the calls other programs made into this one have not ended"));
    CHECK(waits_on('Z', "the calls between programs have not been closed"));
    CHECK(stop->holding == NULL);
    stop_to_give = NULL;
    stops(exporting);
    CHECK(weivel_c_stop_request_free(stop) == WEIVEL_C_STATUS_OK);
}

/** A connect may take as long as whoever listens lets it, so a run that connects its imports says so. */
static void a_run_names_the_connecting_of_its_imports(void) {
    weivel_c_stop_request *stop = NULL;
    weivel_c_running_program *importing;
    make_endpoint(endpoint, sizeof endpoint);
    CHECK(weivel_c_stop_request_make(&stop) == WEIVEL_C_STATUS_OK);
    stop_to_give = stop;
    importing = starts_an_importer("connects-importer", "step greet beta\n", SECRET);
    stops(importing);
    CHECK(strcmp(waited_on_at_a_failed_connect, "the imports from other programs have not been connected") == 0);
    CHECK(stop->holding == NULL);
    stop_to_give = NULL;
    CHECK(weivel_c_stop_request_free(stop) == WEIVEL_C_STATUS_OK);
}

/**
 * An exporter stopping while the importer keeps a run of counts withdraws its provider, deactivates `alpha` once its
 * connection's cancels ran, and ends only once the engine says the provider is idle, which the run it kept across holds
 * until its release returned; that release may run after `alpha` was released (rev 48), when the core no longer takes
 * what `alpha` logs, so its line is not read.
 */
static void a_run_ends_only_once_its_provider_is_idle(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    forget_the_steps();
    exporting = starts_an_exporter("idle-exporter");
    importing = starts_an_importer("idle-importer", "step count 1 4 1\n", SECRET);
    CHECK(record_holds(importer, "log beta info \"counted 1\"\n"));
    stops(exporting);
    CHECK(steps_are(exporter, "XCKDIEZ"));
    CHECK(reaches_steps(importer, "McAWF"));
    stops(importing);
    CHECK(steps_are(importer, "McAWFCKDIEZ"));
}

typedef struct starting_importer {
    weivel_c_running_program *running;
} starting_importer;

/** Starts an importer whose `beta` holds a `wait 11` in flight into `alpha` as it activates. */
static void starts_a_waiting_importer(void *argument) {
    starting_importer *starting = argument;
    starting->running = starts_an_importer("waits-importer", "step wait 11\n", SECRET);
}

static int awaits_recorded(const char *run, const char *line) {
    unsigned waited;
    for (waited = 0; waited < BOUND_MILLIS && !record_holds(run, line); waited += POLL_MILLIS) {
        sleep_millis(POLL_MILLIS);
    }
    return record_holds(run, line);
}

/**
 * An exporter stopping while a call it serves still runs, its cancel and its plugin's stop notwithstanding, destroys
 * the engine only once that call returned and was answered: until then its crossing has not begun to end.
 */
static void a_run_ends_its_crossing_only_once_every_call_it_serves_returned(void) {
    weivel_c_running_program *exporting;
    starting_importer starting = {NULL};
    test_thread importer_thread;
    char returns[PATH * 2];
    forget_the_steps();
    exporting = starts_exporting("serves-exporter", ONE_RELAY, "relay-provide\nrelay-waits-linger-until returns\n",
                                 "\"capabilities\":[\"stub-host.relay\"],", NULL);
    snprintf(returns, sizeof returns, "%s/returns", exporter);
    remove(returns);
    CHECK(start_test_thread(&importer_thread, starts_a_waiting_importer, &starting));
    CHECK(awaits_recorded(exporter, "log alpha info \"waiting 11\"\n"));
    CHECK(weivel_c_running_program_stop(exporting) == WEIVEL_C_STATUS_OK);
    CHECK(reaches_steps(exporter, "XCKD"));
    sleep_millis(300);
    CHECK(steps_are(exporter, "XCKD"));
    write_file(returns, "", 0);
    stops(exporting);
    CHECK(steps_are(exporter, "XCKDIEZ"));
    join_test_thread(&importer_thread);
    CHECK(record_holds(importer, "log beta info \"waited 11 outcome-unknown\"\n"));
    stops(starting.running);
}

/**
 * A provider whose plugin is released mid-run is withdrawn first, so the importer hears its mirror withdrawn, releases
 * it and forgets it, and the plugin is released once the provider is idle.
 */
static void a_provider_released_mid_run_is_withdrawn_first(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    forget_the_steps();
    exporting = starts_an_exporter("released-exporter");
    importing = starts_an_importer("released-importer", "step greet beta\n", SECRET);
    CHECK(weivel_c_testing_release_plugin(exporting, "alpha") == WEIVEL_C_STATUS_OK);
    CHECK(steps_are(exporter, "XI"));
    CHECK(reaches_steps(importer, "McAWF"));
    stops(importing);
    stops(exporting);
    CHECK(steps_are(exporter, "XICKDIEZ"));
}

/**
 * An export listing no provider is told read at once, so the importer activates its plugins without waiting out a time:
 * `beta` finds the relay absent well within the engine's five seconds for a list.
 */
static void an_empty_list_starts_activation_at_once(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    int64_t started;
    forget_the_steps();
    exporting = starts_exporting("empty-exporter", ONE_RELAY, "", "\"capabilities\":[\"stub-host.relay\"],", NULL);
    started = program_now_millis();
    importing = starts_an_importer("empty-importer", "step greet beta\n", SECRET);
    CHECK(program_now_millis() - started < 2500);
    CHECK(record_holds(importer, "log beta info \"relay absent\"\n"));
    stops(importing);
    CHECK(steps_are(importer, "CKDIEZ"));
    stops(exporting);
}

/** A provider of two capabilities stands as one mirror plugin providing both, and `beta` greets through it. */
static void a_provider_of_two_capabilities_is_one_mirror_plugin(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    forget_the_steps();
    exporting = starts_exporting("two-exporter", "{\"provides\":[\"stub-host.relay\",\"stub-host.relay-also\"]}",
                                 "relay-provide\nrelay-provide-also stub-host.relay-also\n",
                                 "\"capabilities\":[\"stub-host.relay\",\"stub-host.relay-also\"],", two_relays);
    importing = starts_importing("two-importer", "beta", "step greet beta\n", SECRET, two_relays);
    CHECK(record_holds(importer, "log beta info \"greeted hello beta from alpha\"\n"));
    CHECK(steps_are(importer, "MccA"));
    stops(importing);
    stops(exporting);
    CHECK(steps_are(exporter, "XCKDIEZ"));
}

/**
 * A mirror whose plugin the core refuses is reported refused, which forgets it, so the plan's plugins are activated
 * rather than waiting on it, and `beta` finds no relay to call.
 */
static void a_refused_mirror_is_reported_refused(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    forget_the_steps();
    exporting = starts_an_exporter("refused-exporter");
    program_signal_lock(logged_lock);
    weivel_c_testing_mirrors_to_refuse = 1;
    program_signal_unlock(logged_lock);
    importing = starts_an_importer("refused-importer", "step greet beta\n", SECRET);
    CHECK(record_holds(importer, "log beta info \"relay absent\"\n"));
    CHECK(steps_are(importer, "R"));
    stops(importing);
    CHECK(steps_are(importer, "RCKDIEZ"));
    stops(exporting);
}

/**
 * A provider whose plugin leaves ACTIVE without the run withdrawing it, as a quarantine would, is withdrawn on the core's
 * word that its implementation left, so the importer releases and forgets its mirror and the engine calls it no more.
 */
static void a_provider_whose_plugin_leaves_is_withdrawn(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    forget_the_steps();
    exporting = starts_an_exporter("leaves-exporter");
    importing = starts_an_importer("leaves-importer", "step greet beta\n", SECRET);
    CHECK(record_holds(importer, "log beta info \"greeted hello beta from alpha\"\n"));
    CHECK(weivel_c_testing_release_plugin_alone(exporting, "alpha") == WEIVEL_C_STATUS_OK);
    CHECK(reaches_steps(exporter, "X"));
    CHECK(reaches_steps(importer, "McAWF"));
    stops(importing);
    stops(exporting);
    CHECK(steps_are(exporter, "XCKDIEZ"));
}

/** A mirror whose activation fails is reported refused and its plugin released at once, not at the run's end. */
static void a_refused_mirrors_plugin_is_released_at_once(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    forget_the_steps();
    exporting = starts_an_exporter("quarantined-exporter");
    program_signal_lock(logged_lock);
    weivel_c_testing_mirror_activations_to_fail = 1;
    program_signal_unlock(logged_lock);
    importing = starts_an_importer("quarantined-importer", "step greet beta\n", SECRET);
    CHECK(record_holds(importer, "log beta info \"relay absent\"\n"));
    CHECK(reaches_steps(importer, "McRr"));
    stops(importing);
    CHECK(steps_are(importer, "McRrCKDIEZ"));
    stops(exporting);
}

/**
 * A provider withdrawn and at once provided again stands a new mirror: the importer releases and forgets the old one
 * before the new one, of the same import name, is registered.
 */
static void a_provider_provided_again_stands_a_new_mirror(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    forget_the_steps();
    exporting = starts_an_exporter("again-exporter");
    importing = starts_an_importer("again-importer", "step greet beta\n", SECRET);
    CHECK(record_holds(importer, "log beta info \"greeted hello beta from alpha\"\n"));
    CHECK(weivel_c_testing_provide_again(exporting, "alpha") == WEIVEL_C_STATUS_OK);
    CHECK(reaches_steps(importer, "McAWFMcA"));
    stops(importing);
    stops(exporting);
}

typedef struct releasing_plugin {
    weivel_c_running_program *running;
    weivel_c_status status;
} releasing_plugin;

static void releases_alpha(void *argument) {
    releasing_plugin *releasing = argument;
    releasing->status = weivel_c_testing_release_plugin(releasing->running, "alpha");
}

static int awaits_logged(const char *text) {
    unsigned waited;
    for (waited = 0; waited < BOUND_MILLIS && !was_logged(text); waited += POLL_MILLIS) {
        sleep_millis(POLL_MILLIS);
    }
    return was_logged(text);
}

/** The line whose log waits, whether the wire's word waits for that line, and what came of both. */
static const char *line_that_waits;
static int notes_wait_for_the_line;
static unsigned notes_made;
static unsigned lines_waited_with;
static unsigned lines_that_held_the_run;

static unsigned notes_so_far(void) {
    unsigned made;
    program_signal_lock(logged_lock);
    made = notes_made;
    program_signal_unlock(logged_lock);
    return made;
}

static void follows_the_notes(void *log_data, int is_noted) {
    if (log_data != exporter) {
        return;
    }
    if (is_noted) {
        program_signal_lock(logged_lock);
        notes_made++;
        program_signal_unlock(logged_lock);
    } else if (notes_wait_for_the_line) {
        awaits_logged(line_that_waits);
    }
}

/** A log that, once it wrote `line_that_waits`, waits until the run noted what the line says it waits for. */
static weivel_c_status waits_for_a_note(void *data, const weivel_c_log_record *record) {
    unsigned before = notes_so_far();
    unsigned waited = 0;
    capture(data, record);
    if (strstr(record->text, line_that_waits) == NULL) {
        return WEIVEL_C_STATUS_OK;
    }
    while (waited < NOTE_MILLIS && notes_so_far() == before) {
        sleep_millis(POLL_MILLIS);
        waited += POLL_MILLIS;
    }
    program_signal_lock(logged_lock);
    lines_waited_with++;
    lines_that_held_the_run += waited >= NOTE_MILLIS;
    program_signal_unlock(logged_lock);
    return WEIVEL_C_STATUS_OK;
}

/** Has the next run's log wait with `line`, which its waits log at once, and the wire's word with it when `held`. */
static void waits_with(const char *line, int held) {
    forget_the_log();
    line_that_waits = line;
    notes_wait_for_the_line = held;
    notes_made = 0;
    lines_waited_with = 0;
    lines_that_held_the_run = 0;
    log_to_give = waits_for_a_note;
    weivel_c_testing_around_a_note = follows_the_notes;
    weivel_c_testing_first_warning_millis = 0;
}

/** Once every run ended, since a run's threads read what this resets. */
static void waits_with_no_line(void) {
    weivel_c_testing_around_a_note = NULL;
    weivel_c_testing_first_warning_millis = -1;
}

/** The log is the caller's code, so a run's end that says it waits for cancels hears of them while that is written. */
static void a_log_of_the_wait_for_cancels_holds_up_no_word_of_them(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    forget_the_steps();
    waits_with("The run waits for a provider's cancel of a call", 1);
    exporting = starts_an_exporter("cancels-exporter");
    log_to_give = capture;
    importing = starts_an_importer("cancels-importer", "step greet beta\n", SECRET);
    stops(exporting);
    CHECK(lines_waited_with == 1 && lines_that_held_the_run == 0);
    CHECK(steps_are(exporter, "XCKDIEZ"));
    stops(importing);
    waits_with_no_line();
}

/**
 * A run waiting for a provider with a call in flight names it, rather than waiting in silence: `alpha` is released
 * mid-run while `beta`'s wait is still in it, which a withdrawal does not cancel, and the wait ends only once the test
 * saw the warning and wrote the file `alpha`'s relay ends its waits on, which the log of that warning waits for too.
 */
static void a_wait_for_an_idle_provider_names_it(void) {
    weivel_c_running_program *exporting;
    starting_importer starting = {NULL};
    releasing_plugin releasing;
    test_thread importer_thread;
    test_thread releasing_thread;
    char ends[PATH * 2];
    forget_the_steps();
    waits_with("The run waits for alpha to be idle", 0);
    exporting = starts_exporting("waits-exporter", ONE_RELAY, "relay-provide\nrelay-waits-end-on wait-ends\n",
                                 "\"capabilities\":[\"stub-host.relay\"],", NULL);
    log_to_give = capture;
    snprintf(ends, sizeof ends, "%s/wait-ends", exporter);
    remove(ends);
    CHECK(start_test_thread(&importer_thread, starts_a_waiting_importer, &starting));
    CHECK(awaits_recorded(exporter, "log alpha info \"waiting 11\"\n"));
    releasing.running = exporting;
    releasing.status = WEIVEL_C_STATUS_NONE;
    CHECK(start_test_thread(&releasing_thread, releases_alpha, &releasing));
    CHECK(awaits_logged("The run waits for alpha to be idle"));
    CHECK(!record_holds(importer, "waited 11"));
    write_file(ends, "", 0);
    join_test_thread(&releasing_thread);
    CHECK(releasing.status == WEIVEL_C_STATUS_OK);
    join_test_thread(&importer_thread);
    CHECK(lines_waited_with == 1 && lines_that_held_the_run == 0);
    stops(starting.running);
    stops(exporting);
    waits_with_no_line();
}

static char relaying[PATH];

/** Starts a program whose `gamma` provides at an endpoint of its own a relay that waits through the one it imports. */
static weivel_c_running_program *starts_a_relaying_program(void) {
    char imported[TEXT_CAPACITY / 4];
    char exported[TEXT_CAPACITY / 4];
    char crossing[TEXT_CAPACITY];
    char host[PATH * 2];
    crossing_member(imported, sizeof imported, "imports", "", endpoint, SECRET);
    make_endpoint(endpoint, sizeof endpoint);
    crossing_member(exported, sizeof exported, "exports", "\"capabilities\":[\"stub-host.relay\"],", endpoint, SECRET);
    snprintf(crossing, sizeof crossing, "%s,%s", imported, exported);
    make_run(relaying, "relaying", "gamma",
             "{\"provides\":[\"stub-host.relay\"],\"consumes\":[\"stub-host.relay\"]}", "relay-provide-passing-on\n");
    copy_the_stub_host(relaying, host, sizeof host);
    write_stub_host_file(relaying, host, NULL, "gamma", crossing);
    return starts_on(relaying, host);
}

/**
 * A provider that made its own call to another program answers what that call was told: `beta` waits in `gamma`, which
 * waits in `alpha`, whose program ends, so `gamma` is told that nobody knows its call's outcome, and `beta` hears the
 * same and no refusal.
 */
static void a_provider_passes_on_an_unknown_outcome(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *between;
    starting_importer starting = {NULL};
    test_thread importer_thread;
    exporting = starts_an_exporter("passed-exporter");
    between = starts_a_relaying_program();
    CHECK(start_test_thread(&importer_thread, starts_a_waiting_importer, &starting));
    CHECK(awaits_recorded(exporter, "log alpha info \"waiting 11\"\n"));
    stops(exporting);
    join_test_thread(&importer_thread);
    CHECK(record_holds(importer, "log beta info \"waited 11 outcome-unknown\"\n"));
    stops(starting.running);
    stops(between);
}

/** An import whose secret the export does not hold is refused, says so, and stands no mirror. */
static void an_import_with_another_secret_is_refused_and_says_so(void) {
    weivel_c_running_program *exporting;
    weivel_c_running_program *importing;
    forget_the_steps();
    forget_the_log();
    exporting = starts_an_exporter("secret-exporter");
    importing = starts_an_importer("secret-importer", "step greet beta\n",
                                   "a-secret-the-export-does-not-hold-at-all");
    CHECK(record_holds(importer, "log beta info \"relay absent\"\n"));
    CHECK(was_logged("The import from"));
    CHECK(was_logged("was refused"));
    stops(importing);
    CHECK(steps_are(importer, "CKDIEZ"));
    stops(exporting);
}

int main(int argument_count, char **arguments) {
    if (argument_count != 6) {
        fprintf(stderr, "usage: crossing_test <core-library> <stub-host-library> <host-plugin-library> "
                        "<run-directory> <kit-stub-host-directory>\n");
        return 2;
    }
    core_path = arguments[1];
    stub_host_path = arguments[2];
    plugin_path = arguments[3];
    runs_path = arguments[4];
    kit_stub_host_directory = arguments[5];
    logged_lock = program_signal_make();
    CHECK(logged_lock != NULL);
    hold_binary(stub_host_path);
    snprintf(two_relays, sizeof two_relays, "%s/library-publishes-two-relays.json", kit_stub_host_directory);
    weivel_c_testing_crossing_step = record_step_and_its_wait;
    weivel_c_testing_before_a_mirror = holds_the_mirror;
    the_plan_finds_an_imported_capability_active();
    a_run_names_each_wait_of_its_crossing();
    a_run_names_the_connecting_of_its_imports();
    a_run_ends_only_once_its_provider_is_idle();
    a_run_ends_its_crossing_only_once_every_call_it_serves_returned();
    a_provider_released_mid_run_is_withdrawn_first();
    an_empty_list_starts_activation_at_once();
    a_provider_of_two_capabilities_is_one_mirror_plugin();
    a_refused_mirror_is_reported_refused();
    an_import_with_another_secret_is_refused_and_says_so();
    a_provider_whose_plugin_leaves_is_withdrawn();
    a_refused_mirrors_plugin_is_released_at_once();
    a_provider_provided_again_stands_a_new_mirror();
    a_log_of_the_wait_for_cancels_holds_up_no_word_of_them();
    a_wait_for_an_idle_provider_names_it();
    a_provider_passes_on_an_unknown_outcome();
    program_signal_free(logged_lock);
    return check_summary("crossing");
}
