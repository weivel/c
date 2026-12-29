/**
 * @file
 * The program module's own surface, beside the kit's `host` vectors the layer suite witnesses: the command line, the
 * exit code modulo 256, the options a run refuses, and a stop requested before `start`, while a tick waits and while
 * an action runs, each driven through the embeddable functions against the kit's stub host and the suite's C plugin.
 *
 * @implNote MSVC calls the standard `fopen` unsafe unless told not to before any header is read, and strict C11 declares
 * `nanosleep` only with _POSIX_C_SOURCE.
 */

#define _CRT_SECURE_NO_WARNINGS
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#include <sys/stat.h>
#include <time.h>
#endif

#include <weivel/c/program.h>

#include "check.h"
#include "../../src/program/program.h"

#if defined(_WIN32)
#define ENTRY_FILE "entry.dll"
#else
#define ENTRY_FILE "entry.so"
#endif

#define PATH 1024

static const char *core_path;
static const char *stub_host_path;
static const char *plugin_path;
static const char *runs_path;
static unsigned run_count;

static void sleep_millis(unsigned millis) {
#if defined(_WIN32)
    Sleep(millis);
#else
    struct timespec wait;
    wait.tv_sec = (time_t)(millis / 1000);
    wait.tv_nsec = (long)(millis % 1000) * 1000000L;
    nanosleep(&wait, NULL);
#endif
}

/**
 * Keeps the stub host loaded for the life of the test.
 *
 * @implNote The stub host frees a run's answers only at the next `start`, so one the program's destroy unloads after
 * every run would leave each run's answers unreachable, which a leak check reports.
 */
static void hold_the_stub_host(void) {
#if defined(_WIN32)
    CHECK(LoadLibraryA(stub_host_path) != NULL);
#else
    CHECK(dlopen(stub_host_path, RTLD_NOW) != NULL);
#endif
}

static void make_directory(const char *path) {
#if defined(_WIN32)
    CreateDirectoryA(path, NULL);
#else
    mkdir(path, 0777);
#endif
}

static void write_file(const char *path, const char *text, size_t length) {
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    if (file != NULL) {
        CHECK(fwrite(text, 1, length, file) == length);
        fclose(file);
    }
}

static char *read_file(const char *path) {
    FILE *file = fopen(path, "rb");
    char *read = calloc(1, 65536);
    if (file != NULL && read != NULL) {
        size_t length = fread(read, 1, 65535, file);
        read[length] = '\0';
    }
    if (file != NULL) {
        fclose(file);
    }
    return read;
}

static void copy_file(const char *from, const char *to) {
    FILE *source = fopen(from, "rb");
    char *bytes = malloc(1 << 24);
    size_t length = 0;
    CHECK(source != NULL && bytes != NULL);
    if (source != NULL && bytes != NULL) {
        length = fread(bytes, 1, 1 << 24, source);
        write_file(to, bytes, length);
    }
    if (source != NULL) {
        fclose(source);
    }
    free(bytes);
}

static const char MANIFEST[] = "{\"contracts\":{\"weivel.c\":1,\"weivel.log\":1},"
                               "\"importName\":\"alpha\",\"language\":\"c\",\"entry\":\"" ENTRY_FILE
                                "\",\"services\":{\"consumes\":[\"weivel.log\"]}}";
static const char MANIFEST_PROVIDING[] = "{\"contracts\":{\"weivel.c\":1,\"weivel.log\":1,\"alpha:accounts\":1},"
                                         "\"importName\":\"alpha\",\"language\":\"c\",\"entry\":\"" ENTRY_FILE
                                         "\",\"services\":{\"consumes\":[\"weivel.log\"],\"provides\":"
                                         "[\"alpha:accounts\"]}}";
static const char MANIFEST_DECLARING_EVENTS[] = "{\"contracts\":{\"weivel.c\":1,\"weivel.log\":1,"
                                                "\"weivel.events\":1},\"importName\":\"alpha\",\"language\":\"c\",\"entry\":\""
                                                ENTRY_FILE "\",\"services\":{\"consumes\":[\"weivel.log\","
                                                "\"weivel.events\"]},\"events\":{\"publishes\":[\"alpha.said\"]}}";

/** Which manifest make_run writes for alpha. */
enum { ALPHA_PLAIN = 0, ALPHA_PROVIDING = 1, ALPHA_DECLARING_EVENTS = 2 };

/** Adds the plugin beta to a run made by make_run: its manifest consumes `weivel.config` and its steps are `steps`. */
static void make_beta(const char *run, const char *steps) {
    static const char manifest[] = "{\"contracts\":{\"weivel.c\":1,\"weivel.config\":1},"
                                   "\"importName\":\"beta\",\"language\":\"c\",\"entry\":\"" ENTRY_FILE
                                   "\",\"services\":{\"consumes\":[\"weivel.config\"]}}";
    char path[PATH * 2];
    char directives[PATH * 2];
    snprintf(path, sizeof path, "%s/beta", run);
    make_directory(path);
    snprintf(path, sizeof path, "%s/beta/" ENTRY_FILE, run);
    copy_file(plugin_path, path);
    snprintf(path, sizeof path, "%s/beta/" ENTRY_FILE ".steps", run);
    snprintf(directives, sizeof directives, "directory %s\n%s", run, steps);
    write_file(path, directives, strlen(directives));
    snprintf(path, sizeof path, "%s/beta/manifest.json", run);
    write_file(path, manifest, sizeof manifest - 1);
}

/**
 * Makes a fresh run directory named after `name` with the stub host's `stub-host.json`, and unless `alpha_steps` is
 * NULL the plugin alpha: a copy of the C plugin, its steps after the run's `directory`, and its manifest, providing
 * `alpha:accounts` when `kind` is ALPHA_PROVIDING and declaring events when it is ALPHA_DECLARING_EVENTS.
 *
 * @implNote The directory is named by the run's place in this execution, so a later execution reuses it: the `go` an
 * earlier one wrote is removed, or a step waiting for `go` would not wait at all.
 */
static void make_run(char *run, const char *name, const char *stub_host_json, const char *alpha_steps, int kind) {
    char path[PATH * 2];
    char steps[PATH * 2];
    const char *manifest = kind == ALPHA_PROVIDING          ? MANIFEST_PROVIDING
                           : kind == ALPHA_DECLARING_EVENTS ? MANIFEST_DECLARING_EVENTS
                                                            : MANIFEST;
    snprintf(run, PATH, "%s/%s-%u", runs_path, name, ++run_count);
    make_directory(run);
    snprintf(path, sizeof path, "%s/go", run);
    remove(path);
    snprintf(path, sizeof path, "%s/stub-host.json", run);
    write_file(path, stub_host_json, strlen(stub_host_json));
    if (alpha_steps == NULL) {
        return;
    }
    snprintf(path, sizeof path, "%s/alpha", run);
    make_directory(path);
    snprintf(path, sizeof path, "%s/alpha/" ENTRY_FILE, run);
    copy_file(plugin_path, path);
    snprintf(path, sizeof path, "%s/alpha/" ENTRY_FILE ".steps", run);
    snprintf(steps, sizeof steps, "directory %s\n%s", run, alpha_steps);
    write_file(path, steps, strlen(steps));
    snprintf(path, sizeof path, "%s/alpha/manifest.json", run);
    write_file(path, manifest, strlen(manifest));
}

static void check_record(const char *run, const char *expected) {
    char path[PATH * 2];
    char *record;
    snprintf(path, sizeof path, "%s/record.txt", run);
    record = read_file(path);
    check_text(record, expected, run);
    free(record);
}

static weivel_c_program_options options_of(const char *const *arguments, uint32_t count) {
    weivel_c_program_options options = WEIVEL_INIT(weivel_c_program_options);
    options.host_library = stub_host_path;
    options.core_library = core_path;
    options.arguments = arguments;
    options.argument_count = count;
    return options;
}

static void the_exit_code_is_the_run_code_modulo_256(void) {
    static const uint32_t RUN_CODES[] = {0, 255, 256, 263, 0xFFFFFFFFu};
    static const int PROCESS_CODES[] = {0, 255, 0, 7, 255};
    uint32_t at;
    for (at = 0; at < sizeof RUN_CODES / sizeof RUN_CODES[0]; at++) {
        int process_code = -1;
        CHECK(weivel_c_program_process_exit_code(RUN_CODES[at], &process_code) == WEIVEL_C_STATUS_OK);
        CHECK(process_code == PROCESS_CODES[at]);
    }
    CHECK(weivel_c_program_process_exit_code(0, NULL) == WEIVEL_C_STATUS_MISUSE);
}

static void the_command_line_refuses_what_it_cannot_read(void) {
    char program[] = "weivel-host";
    char core[] = "--core";
    char standard[] = "--standard";
    char unknown[] = "--fast";
    char path[] = "somewhere";
    char *nothing[] = {program};
    char *core_alone[] = {program, core};
    char *a_standard[] = {program, standard, path, path};
    char *an_unknown_option[] = {program, unknown, path};
    CHECK(weivel_c_program_main(1, nothing) == WEIVEL_C_PROGRAM_FAILED_RUN_EXIT);
    CHECK(weivel_c_program_main(2, core_alone) == WEIVEL_C_PROGRAM_FAILED_RUN_EXIT);
    CHECK(weivel_c_program_main(4, a_standard) == WEIVEL_C_PROGRAM_FAILED_RUN_EXIT);
    CHECK(weivel_c_program_main(3, an_unknown_option) == WEIVEL_C_PROGRAM_FAILED_RUN_EXIT);
}

static void the_command_line_refuses_a_bound_that_is_no_whole_number_of_milliseconds(void) {
    static const char *const refused[] = {"", "0", "-1", "1.5", "10s", "2147483648", "42949672970"};
    char program[] = "weivel-host";
    char bound_option[] = "--end-within";
    size_t at;
    for (at = 0; at < sizeof refused / sizeof refused[0]; at++) {
        char *line[4];
        line[0] = program;
        line[1] = bound_option;
        line[2] = (char *)refused[at];
        line[3] = (char *)stub_host_path;
        CHECK(weivel_c_program_main(4, line) == WEIVEL_C_PROGRAM_FAILED_RUN_EXIT);
    }
}

static void the_command_line_runs_a_host_library_and_exits_with_its_code(void) {
    char run[PATH];
    char program[] = "weivel-host";
    char core_option[] = "--core";
    char bound_option[] = "--end-within";
    char bound[] = "600000";
    char *line[7];
    make_run(run, "command-line", "{\"mode\":\"serve\",\"plugins\":[],\"refuse\":{\"tick\":1},\"exit\":9}", NULL, 0);
    line[0] = program;
    line[1] = core_option;
    line[2] = (char *)core_path;
    line[3] = bound_option;
    line[4] = bound;
    line[5] = (char *)stub_host_path;
    line[6] = run;
    CHECK(weivel_c_program_main(7, line) == 9);
    check_record(run, "start\nstarted 0\ntick 1 first\nstop\n");
}

static void a_start_refuses_options_it_cannot_run(void) {
    weivel_c_program_options options = options_of(NULL, 0);
    weivel_c_running_program *running = (weivel_c_running_program *)&options;
    uint32_t exit_code = 0;
    CHECK(weivel_c_program_start(&options, NULL) == WEIVEL_C_STATUS_MISUSE);
    CHECK(weivel_c_program_start(NULL, &running) == WEIVEL_C_STATUS_MISUSE && running == NULL);
    options.size = 4;
    CHECK(weivel_c_program_start(&options, &running) == WEIVEL_C_STATUS_MISUSE);
    options = options_of(NULL, 2);
    CHECK(weivel_c_program_run(&options, &exit_code) == WEIVEL_C_STATUS_MISUSE);
    options = options_of(NULL, 0);
    options.core_library = NULL;
    CHECK(weivel_c_program_run(&options, &exit_code) == WEIVEL_C_STATUS_MISUSE);
}

static void a_host_library_that_will_not_load_ends_the_run_with_1(void) {
    weivel_c_program_options options = options_of(NULL, 0);
    uint32_t exit_code = 0;
    options.host_library = runs_path;
    CHECK(weivel_c_program_run(&options, &exit_code) == WEIVEL_C_STATUS_OK);
    CHECK(exit_code == WEIVEL_C_PROGRAM_FAILED_RUN_EXIT);
}

static void a_malformed_plan_ends_the_run_before_anything_loads(void) {
    char run[PATH];
    const char *arguments[1];
    weivel_c_program_options options;
    uint32_t exit_code = 0;
    make_run(run, "malformed",
             "{\"mode\":\"action\",\"plugins\":[{\"name\":\"alpha\",\"directory\":\"alpha\",\"manifest\":"
             "\"alpha/manifest.json\",\"entry\":\"alpha/" ENTRY_FILE "\",\"scope\":true}],\"action\":{\"plugin\":"
             "\"alpha\",\"method\":\"login\"},\"exit\":5}",
             "step log up\n", 0);
    arguments[0] = run;
    options = options_of(arguments, 1);
    CHECK(weivel_c_program_run(&options, &exit_code) == WEIVEL_C_STATUS_OK);
    CHECK(exit_code == 5);
    check_record(run, "start\nstop\n");
}

static void a_stop_requested_before_start_takes_effect_once_started_was_told(void) {
    char run[PATH];
    const char *arguments[1];
    weivel_c_program_options options;
    weivel_c_stop_request *stop = NULL;
    uint32_t exit_code = 1;
    make_run(run, "stop-before-start",
             "{\"mode\":\"serve\",\"plugins\":[{\"name\":\"alpha\",\"directory\":\"alpha\",\"manifest\":"
             "\"alpha/manifest.json\",\"entry\":\"alpha/" ENTRY_FILE "\",\"scope\":true}]}",
             "step log up\n", 0);
    uint32_t requested = 0;
    CHECK(weivel_c_stop_request_make(&stop) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_stop_request_is_requested(stop, &requested) == WEIVEL_C_STATUS_OK && requested == 0);
    CHECK(weivel_c_stop_request_request(stop) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_stop_request_is_requested(stop, &requested) == WEIVEL_C_STATUS_OK && requested == 1);
    arguments[0] = run;
    options = options_of(arguments, 1);
    options.stop = stop;
    CHECK(weivel_c_program_run(&options, &exit_code) == WEIVEL_C_STATUS_OK);
    CHECK(exit_code == 0);
    check_record(run, "start\nopen alpha scoped\nlog alpha info \"up\"\nstarted 1\noutcome alpha activated no-detail\n"
                      "stop\n");
    weivel_c_stop_request_free(stop);
}

/** A scope offered to alpha alone reaches no other plugin: beta, whose scope opens empty, finds no config. */
static void a_plugin_offered_nothing_reaches_nothing_another_plugin_was_offered(void) {
    char run[PATH];
    const char *arguments[1];
    weivel_c_program_options options;
    uint32_t exit_code = 1;
    make_run(run, "offered-to-one",
             "{\"mode\":\"serve\",\"plugins\":[{\"name\":\"alpha\",\"directory\":\"alpha\",\"manifest\":"
             "\"alpha/manifest.json\",\"entry\":\"alpha/" ENTRY_FILE "\",\"scope\":true},{\"name\":\"beta\","
             "\"directory\":\"beta\",\"manifest\":\"beta/manifest.json\",\"entry\":\"beta/" ENTRY_FILE "\"}],"
             "\"refuse\":{\"tick\":1}}",
             "step log up\n", 0);
    make_beta(run, "step absent weivel.config\n");
    arguments[0] = run;
    options = options_of(arguments, 1);
    CHECK(weivel_c_program_run(&options, &exit_code) == WEIVEL_C_STATUS_OK);
    check_record(run, "start\nopen alpha scoped\nopen beta empty\nlog alpha info \"up\"\nstarted 2\n"
                      "outcome alpha activated no-detail\noutcome beta activated no-detail\ntick 1 first\nstop\n");
}

/**
 * A further service under `weivel.host` or `weivel.scope` refuses its plugin, though no standard definition the scope
 * answers holds either id, so nothing but the program's own refusal stands between the plugin and the offer.
 */
static void a_further_service_under_a_withheld_standard_id_refuses_its_plugin(void) {
    static const char *const WITHHELD[] = {"weivel.host", "weivel.scope"};
    size_t at;
    for (at = 0; at < sizeof WITHHELD / sizeof WITHHELD[0]; at++) {
        char run[PATH];
        char stub_host_json[PATH * 2];
        const char *arguments[1];
        weivel_c_program_options options;
        uint32_t exit_code = 1;
        snprintf(stub_host_json, sizeof stub_host_json,
                 "{\"mode\":\"serve\",\"plugins\":[{\"name\":\"alpha\",\"directory\":\"alpha\",\"manifest\":"
                 "\"alpha/manifest.json\",\"entry\":\"alpha/" ENTRY_FILE "\",\"scope\":true,\"services\":[{\"id\":"
                 "\"%s\",\"kind\":\"echo\"}]}],\"refuse\":{\"tick\":1}}",
                 WITHHELD[at]);
        make_run(run, "withheld-standard-id", stub_host_json, "step throw alpha was activated\n", 0);
        arguments[0] = run;
        options = options_of(arguments, 1);
        CHECK(weivel_c_program_run(&options, &exit_code) == WEIVEL_C_STATUS_OK);
        check_record(run, "start\nopen alpha scoped\nstarted 1\noutcome alpha refused detail\ntick 1 first\nstop\n");
    }
}

/** Runs alpha alone under the plan `stub_host_json` and checks the record. */
static void run_alpha_planned(const char *name, const char *stub_host_json, const char *expected) {
    char run[PATH];
    const char *arguments[1];
    weivel_c_program_options options;
    uint32_t exit_code = 1;
    make_run(run, name, stub_host_json, "step throw alpha was activated\n", 0);
    arguments[0] = run;
    options = options_of(arguments, 1);
    CHECK(weivel_c_program_run(&options, &exit_code) == WEIVEL_C_STATUS_OK);
    check_record(run, expected);
}

/** Runs alpha alone in serve mode, its plan entry carrying `alpha_extra`, and checks the record. */
static void run_alpha_alone(const char *name, const char *alpha_extra, const char *expected) {
    char stub_host_json[PATH * 2];
    snprintf(stub_host_json, sizeof stub_host_json,
             "{\"mode\":\"serve\",\"plugins\":[{\"name\":\"alpha\",\"directory\":\"alpha\",\"manifest\":"
             "\"alpha/manifest.json\",\"entry\":\"alpha/" ENTRY_FILE "\"%s}],\"refuse\":{\"tick\":1}}",
             alpha_extra);
    run_alpha_planned(name, stub_host_json, expected);
}

/** Runs alpha alone in serve mode under its plan entry `alpha_entry`, all but its name and directory. */
static void run_alpha_entered(const char *name, const char *alpha_entry, const char *expected) {
    char stub_host_json[PATH * 2];
    snprintf(stub_host_json, sizeof stub_host_json,
             "{\"mode\":\"serve\",\"plugins\":[{\"name\":\"alpha\",\"directory\":\"alpha\",%s}],"
             "\"refuse\":{\"tick\":1}}",
             alpha_entry);
    run_alpha_planned(name, stub_host_json, expected);
}

/**
 * A plugin refused before its scope, by its manifest, its entry or the standard, is refused whether or not the detail
 * saying why could be made, and an action that cannot run reaches `finished` as a failure.
 */
static void a_refused_plugin_is_refused_when_its_detail_cannot_be_made(void) {
    static const char *const REFUSED_ENTRIES[] = {
        "\"manifest\":\"alpha/missing.json\",\"entry\":\"alpha/" ENTRY_FILE "\"",
        "\"manifest\":\"alpha/manifest.json\",\"entry\":\"alpha/missing\"",
        "\"manifest\":\"stub-host.json\",\"entry\":\"alpha/" ENTRY_FILE "\""};
    size_t at;
    weivel_c_testing_details_refused = 1;
    for (at = 0; at < sizeof REFUSED_ENTRIES / sizeof REFUSED_ENTRIES[0]; at++) {
        run_alpha_entered("no-detail-registering", REFUSED_ENTRIES[at],
                          "start\nstarted 1\noutcome alpha refused detail\ntick 1 first\nstop\n");
    }
    run_alpha_planned("no-detail-acting",
                      "{\"mode\":\"action\",\"plugins\":[{\"name\":\"alpha\",\"directory\":\"alpha\",\"manifest\":"
                      "\"alpha/manifest.json\",\"entry\":\"alpha/" ENTRY_FILE "\",\"scopeRefused\":\"not let in\"}],"
                      "\"action\":{\"plugin\":\"alpha\",\"name\":\"login\"}}",
                      "start\nopen alpha refused\nstarted 1\noutcome alpha refused detail\nfinished failure\nstop\n");
    weivel_c_testing_details_refused = 0;
}

/** A scope the program refuses is refused whether or not the detail saying why could be made. */
static void a_refused_scope_is_refused_when_its_detail_cannot_be_made(void) {
    static const char *const REFUSED_SCOPES[] = {
        ",\"scopeRefused\":\"alpha's scope is refused\"",
        ",\"scope\":true,\"services\":[{\"id\":\"weivel.host\",\"kind\":\"echo\"}]",
        ",\"scope\":true,\"services\":[{\"id\":\"stub.echo\",\"kind\":\"undescribed\"}]",
        ",\"scope\":true,\"services\":[{\"id\":\"stub.echo\",\"kind\":\"echo\"}],\"nullServiceList\":true",
        ",\"scope\":true,\"services\":[{\"kind\":\"nullId\"}]"};
    static const char *const RECORDS[] = {
        "start\nopen alpha refused\nstarted 1\noutcome alpha refused detail\ntick 1 first\nstop\n",
        "start\nopen alpha scoped\nstarted 1\noutcome alpha refused detail\ntick 1 first\nstop\n"};
    size_t at;
    weivel_c_testing_details_refused = 1;
    for (at = 0; at < sizeof REFUSED_SCOPES / sizeof REFUSED_SCOPES[0]; at++) {
        run_alpha_alone("no-detail-made", REFUSED_SCOPES[at], RECORDS[at == 0 ? 0 : 1]);
    }
    weivel_c_testing_details_refused = 0;
}

/**
 * Every offer of a scope is withdrawn before the scope is handed back, whether the scope is refused part way through
 * its offers or released at the end of the run: the four standard definitions and the echo are offered, so five
 * withdrawals come before the one release.
 */
static void a_scope_is_handed_back_only_after_its_offers_are_withdrawn(void) {
    weivel_c_testing_scope_steps[0] = '\0';
    run_alpha_alone("refused-part-way",
                    ",\"scope\":true,\"services\":[{\"id\":\"stub.echo\",\"kind\":\"echo\"},{\"id\":\"stub.null\","
                    "\"kind\":\"nullDefinition\"}]",
                    "start\nopen alpha scoped\nstarted 1\noutcome alpha refused detail\ntick 1 first\nstop\n");
    check_text(weivel_c_testing_scope_steps, "wwwwwr", "the steps of a scope refused part way");
    weivel_c_testing_scope_steps[0] = '\0';
    run_alpha_alone("released-at-the-end", ",\"scope\":true,\"services\":[{\"id\":\"stub.echo\",\"kind\":\"echo\"}]",
                    "start\nopen alpha scoped\nstarted 1\noutcome alpha failed detail\ntick 1 first\nstop\n");
    check_text(weivel_c_testing_scope_steps, "wwwwwr", "the steps of a scope released at the end");
}

/** Runs alpha, declaring events, alone in serve mode with `alpha_steps`, and answers the scope steps it recorded. */
static void run_alpha_declaring_events(const char *name, const char *alpha_steps, const char *expected_record,
                                       const char *expected_steps) {
    char run[PATH];
    const char *arguments[1];
    weivel_c_program_options options;
    uint32_t exit_code = 1;
    weivel_c_testing_scope_steps[0] = '\0';
    make_run(run, name,
             "{\"mode\":\"serve\",\"plugins\":[{\"name\":\"alpha\",\"directory\":\"alpha\",\"manifest\":"
             "\"alpha/manifest.json\",\"entry\":\"alpha/" ENTRY_FILE "\"}],\"refuse\":{\"tick\":1}}",
             alpha_steps, ALPHA_DECLARING_EVENTS);
    arguments[0] = run;
    options = options_of(arguments, 1);
    CHECK(weivel_c_program_run(&options, &exit_code) == WEIVEL_C_STATUS_OK);
    check_record(run, expected_record);
    check_text(weivel_c_testing_scope_steps, expected_steps, name);
}

/**
 * A plugin's events are withdrawn as soon as its activation fails, before its scope is handed back at the end, and an
 * activated plugin's only once its scope was handed back.
 */
static void a_plugins_events_are_withdrawn_when_its_activation_fails_and_at_the_end(void) {
    run_alpha_declaring_events("events-of-a-failed-activation", "step throw alpha gives up\n",
                               "start\nopen alpha empty\nstarted 1\noutcome alpha failed detail\ntick 1 first\nstop\n",
                               "er");
    run_alpha_declaring_events("events-of-an-activated-plugin", "",
                               "start\nopen alpha empty\nstarted 1\noutcome alpha activated no-detail\ntick 1 first\n"
                               "stop\n",
                               "re");
}

static void a_stop_request_ends_a_run_whose_next_tick_is_far_away(void) {
    char run[PATH];
    const char *arguments[1];
    weivel_c_program_options options;
    weivel_c_running_program *running = NULL;
    uint32_t exit_code = 1;
    make_run(run, "stop-while-a-tick-waits", "{\"mode\":\"serve\",\"plugins\":[],\"ticks\":[600000]}", NULL,
             0);
    arguments[0] = run;
    options = options_of(arguments, 1);
    CHECK(weivel_c_program_start(&options, &running) == WEIVEL_C_STATUS_OK);
    sleep_millis(50);
    CHECK(weivel_c_running_program_stop(running) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_running_program_wait(running, &exit_code) == WEIVEL_C_STATUS_OK);
    CHECK(exit_code == 0);
    CHECK(weivel_c_running_program_free(running) == WEIVEL_C_STATUS_OK);
    check_record(run, "start\nstarted 0\ntick 1 first\nstop\n");
}

static void a_stop_request_during_an_action_waits_for_finished(void) {
    char run[PATH];
    char path[PATH * 2];
    const char *arguments[1];
    weivel_c_program_options options;
    weivel_c_running_program *running = NULL;
    void *service = NULL;
    uint32_t exit_code = 1;
    make_run(run, "stop-during-an-action",
             "{\"mode\":\"action\",\"plugins\":[{\"name\":\"alpha\",\"directory\":\"alpha\",\"manifest\":"
             "\"alpha/manifest.json\",\"entry\":\"alpha/" ENTRY_FILE "\",\"scope\":true}],\"action\":{\"plugin\":"
             "\"alpha\",\"service\":\"alpha:accounts\",\"method\":\"login\"}}",
             "provide alpha:accounts\nmethod login\nthen wait-for go\nanswer \"done\"\n", 1);
    arguments[0] = run;
    options = options_of(arguments, 1);
    CHECK(weivel_c_program_start(&options, &running) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_running_program_service(running, "alpha", "alpha:accounts", &service) == WEIVEL_C_STATUS_OK &&
          service != NULL);
    CHECK(weivel_c_running_program_service(running, "beta", "alpha:accounts", &service) == WEIVEL_C_STATUS_NONE &&
          service == NULL);
    CHECK(weivel_c_running_program_stop(running) == WEIVEL_C_STATUS_OK);
    snprintf(path, sizeof path, "%s/go", run);
    write_file(path, "", 0);
    CHECK(weivel_c_running_program_wait(running, &exit_code) == WEIVEL_C_STATUS_OK);
    CHECK(exit_code == 0);
    CHECK(weivel_c_running_program_service(running, "alpha", "alpha:accounts", &service) == WEIVEL_C_STATUS_NONE);
    CHECK(weivel_c_running_program_free(running) == WEIVEL_C_STATUS_OK);
    check_record(run, "start\nopen alpha scoped\nstarted 1\noutcome alpha activated no-detail\n"
                      "finished result \"done\"\nstop\n");
}

int main(int argument_count, char **arguments) {
    if (argument_count != 5) {
        fprintf(stderr, "usage: program_test <core-library> <stub-host-library> <host-plugin-library> <run-directory>\n");
        return 2;
    }
    core_path = arguments[1];
    stub_host_path = arguments[2];
    plugin_path = arguments[3];
    runs_path = arguments[4];
    hold_the_stub_host();
    the_exit_code_is_the_run_code_modulo_256();
    the_command_line_refuses_what_it_cannot_read();
    the_command_line_refuses_a_bound_that_is_no_whole_number_of_milliseconds();
    the_command_line_runs_a_host_library_and_exits_with_its_code();
    a_start_refuses_options_it_cannot_run();
    a_host_library_that_will_not_load_ends_the_run_with_1();
    a_malformed_plan_ends_the_run_before_anything_loads();
    a_stop_requested_before_start_takes_effect_once_started_was_told();
    a_plugin_offered_nothing_reaches_nothing_another_plugin_was_offered();
    a_further_service_under_a_withheld_standard_id_refuses_its_plugin();
    a_refused_scope_is_refused_when_its_detail_cannot_be_made();
    a_refused_plugin_is_refused_when_its_detail_cannot_be_made();
    a_scope_is_handed_back_only_after_its_offers_are_withdrawn();
    a_plugins_events_are_withdrawn_when_its_activation_fails_and_at_the_end();
    a_stop_request_ends_a_run_whose_next_tick_is_far_away();
    a_stop_request_during_an_action_waits_for_finished();
    return check_summary("program");
}
