/**
 * @file
 * The joins of a serving run, each against exporting programs run in process: a tick answers a join while the run's
 * plugins go on, a watch hears what it provides, and the provider is told how far each join is, in order, on the
 * thread of `tick` and never outside `started` and `stop`. A join arrives late, never, twice, changed or while the run
 * stops; its endpoint is missing, busy, another user's or refuses the secret; and what the provider may not answer
 * ends the run. What the wire decides is the standard's and tested there.
 */

#include "crossing_world.h"

#include "joining_host.h"

#include "../../src/program/crossing.h"

#include "endpoints.h"
#include "filled_listener.h"
#include "wire_bytes.h"
#include "wire_endpoint_internal.h"

#define CONNECTING WEIVEL_STANDARD_HOST_JOIN_CONNECTING
#define LISTED WEIVEL_STANDARD_HOST_JOIN_LISTED
#define NOT_OPENED WEIVEL_STANDARD_HOST_JOIN_NOT_OPENED
#define ENDED WEIVEL_STANDARD_HOST_JOIN_ENDED

/** Long enough for a program under load to do again what it should not. */
#define QUIET_MILLIS 300
/** How long nothing of a run may stand still while a connect of it waits, well below the connect's five seconds. */
#define STILL_MILLIS 1500
/** How long a stop during a connect may take. */
#define STOP_MILLIS 1000
#define MANY 50

static const char *joining_path;
static joining_shared *(*answers_the_shared)(void);
static joining_shared *shared;
static unsigned exporter_count;

/** One exporting program and where it listens. */
typedef struct exporter {
    weivel_c_running_program *running;
    char run[PATH];
    char endpoint[PATH];
} exporter;

/** Starts a program whose plugins `plugin` and, when not NULL, `second` provide the relay at an endpoint of its own. */
static void exports_the_relay_of_two(exporter *made, const char *plugin, const char *second) {
    char crossing[TEXT_CAPACITY];
    char host[PATH * 2];
    char name[32];
    snprintf(name, sizeof name, "joined-%u", ++exporter_count);
    make_endpoint(made->endpoint, sizeof made->endpoint);
    make_run(made->run, name, plugin, "{\"provides\":[\"stub-host.relay\"]}", "relay-provide\n");
    if (second != NULL) {
        add_a_plugin(made->run, second, "{\"provides\":[\"stub-host.relay\"]}", "relay-provide\n");
    }
    copy_the_stub_host(made->run, host, sizeof host);
    crossing_member(crossing, sizeof crossing, "exports", "\"capabilities\":[\"stub-host.relay\"],", made->endpoint,
                    SECRET);
    write_stub_host_file_of_two(made->run, host, NULL, plugin, second, crossing);
    made->running = starts_on(made->run, host);
}

static void exports_the_relay(exporter *made, const char *plugin) {
    exports_the_relay_of_two(made, plugin, NULL);
}

static void lays_out_the_plugin(void) {
    static const char manifest[] = "{\"contracts\":{\"weivel.c\":1,\"stub-host.relay\":1,\"beta:held\":1,"
                                   "\"weivel.events\":1},"
                                   "\"importName\":\"beta\","
                                   "\"language\":\"c\",\"entry\":\"" ENTRY_FILE
                                   "\",\"services\":{\"provides\":[\"beta:held\"],\"consumes\":[\"weivel.events\"]},"
                                   "\"events\":{\"publishes\":[\"beta.again\"],\"subscribes\":[\"beta.again\"]},"
                                   "\"capabilities\":{\"consumes\":[\"stub-host.relay\"]}}";
    snprintf(shared->plugin_directory, sizeof shared->plugin_directory, "%s/joining-%u", runs_path, ++run_count);
    make_directory(shared->plugin_directory);
    snprintf(shared->manifest, sizeof shared->manifest, "%s/manifest.json", shared->plugin_directory);
    write_file(shared->manifest, manifest, strlen(manifest));
    snprintf(shared->entry, sizeof shared->entry, "%s", joining_path);
}

/** Forgets everything of the run before, and sets what the next one begins with. */
static void begins(void) {
    memset(shared, 0, sizeof *shared);
    start_test_mutex(&shared->lock);
    answers_the_shared();
    shared->tick_every = 10;
    snprintf(shared->library, sizeof shared->library, "%s", stub_host_path);
    snprintf(shared->declaration, sizeof shared->declaration, "%s/library-publishes-the-relay.json",
             kit_stub_host_directory);
    lays_out_the_plugin();
    forget_the_log();
}

static weivel_c_running_program *starts_the_joining_program(void) {
    weivel_c_program_options options = WEIVEL_INIT(weivel_c_program_options);
    weivel_c_running_program *running = NULL;
    options.host_library = joining_path;
    options.core_library = core_path;
    options.log.write = log_to_give;
    options.log.data = (void *)joining_path;
    options.stop = stop_to_give;
    CHECK(weivel_c_program_start(&options, &running) == WEIVEL_C_STATUS_OK);
    return running;
}

static void queues_with(uint64_t id, const char *endpoint, const char *secret, int without) {
    joining_queued *queued;
    lock_test_mutex(&shared->lock);
    queued = &shared->queued[shared->queued_count++];
    memset(queued, 0, sizeof *queued);
    queued->id = id;
    queued->without = without;
    snprintf(queued->endpoint, sizeof queued->endpoint, "%s", endpoint);
    snprintf(queued->secret, sizeof queued->secret, "%s", secret);
    queued->secret_length = strlen(secret);
    unlock_test_mutex(&shared->lock);
}

/** Has the next tick answer a join. */
static void joins(uint64_t id, const char *endpoint) {
    queues_with(id, endpoint, SECRET, 0);
}

/** Copies what `joined` told of `id` at `state` into `told`. Answers how often it was told. */
static unsigned was_told(uint64_t id, uint32_t state, joining_told *told) {
    unsigned count = 0;
    size_t at;
    lock_test_mutex(&shared->lock);
    for (at = 0; at < shared->told_count; at++) {
        if (shared->told[at].id == id && shared->told[at].state == state) {
            *told = shared->told[at];
            count++;
        }
    }
    unlock_test_mutex(&shared->lock);
    return count;
}

/** Waits until `id` was told at `state`, once, and answers it. */
static joining_told hears_within(uint64_t id, uint32_t state, unsigned millis) {
    joining_told told;
    unsigned waited;
    unsigned count = 0;
    memset(&told, 0, sizeof told);
    for (waited = 0; waited < millis && count == 0; waited += POLL_MILLIS) {
        count = was_told(id, state, &told);
        if (count == 0) {
            sleep_millis(POLL_MILLIS);
        }
    }
    if (count != 1) {
        fprintf(stderr, "  the join %u was told %u times at the state %u\n", (unsigned)id, count, (unsigned)state);
    }
    CHECK(count == 1);
    return told;
}

static joining_told hears(uint64_t id, uint32_t state) {
    return hears_within(id, state, BOUND_MILLIS);
}

static size_t told_so_far(void) {
    size_t count;
    lock_test_mutex(&shared->lock);
    count = shared->told_count;
    unlock_test_mutex(&shared->lock);
    return count;
}

static unsigned ticks_so_far(void) {
    unsigned ticks;
    lock_test_mutex(&shared->lock);
    ticks = shared->ticks;
    unlock_test_mutex(&shared->lock);
    return ticks;
}

static int has_watched(const char *expected) {
    int same;
    lock_test_mutex(&shared->lock);
    same = strcmp(shared->watched, expected) == 0;
    unlock_test_mutex(&shared->lock);
    return same;
}

static int watches_within(const char *expected) {
    unsigned waited;
    for (waited = 0; waited < BOUND_MILLIS && !has_watched(expected); waited += POLL_MILLIS) {
        sleep_millis(POLL_MILLIS);
    }
    return has_watched(expected);
}

/** Waits for the run's end and checks that every call of it came in its place, `stop` once and last. */
static void ends_in_order(weivel_c_running_program *running) {
    uint32_t exit_code = 1;
    size_t told;
    CHECK(weivel_c_running_program_wait(running, &exit_code) == WEIVEL_C_STATUS_OK);
    CHECK(exit_code == 0);
    told = told_so_far();
    CHECK(weivel_c_running_program_free(running) == WEIVEL_C_STATUS_OK);
    CHECK(told_so_far() == told);
    CHECK(shared->stopped);
    CHECK(shared->misplaced_calls == 0);
}

static void stops_in_order(weivel_c_running_program *running) {
    CHECK(weivel_c_running_program_stop(running) == WEIVEL_C_STATUS_OK);
    ends_in_order(running);
}

static int greets_through_the_mirror(const char *expected) {
    const stub_host_relay *relay = shared->relay();
    stub_host_relay_greeting greeting = WEIVEL_INIT(stub_host_relay_greeting);
    int same;
    if (relay == NULL || relay->greet(relay->context, "beta", &greeting, NULL) != WEIVEL_STATUS_OK) {
        return 0;
    }
    same = strcmp(greeting.text, expected) == 0;
    relay->release_greeting(relay->context, &greeting);
    return same;
}

static void a_tick_answers_a_join_while_the_run_serves(void) {
    exporter from;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&from, "alpha");
    running = starts_the_joining_program();
    joins(1, from.endpoint);
    told = hears(1, CONNECTING);
    CHECK(told.why == 0 && told.was_listed == 0 && told.capabilities[0] == '\0');
    told = hears(1, LISTED);
    CHECK(told.why == 0 && told.was_listed == 0);
    check_text(told.capabilities, "stub-host.relay", "what the join mirrored");
    CHECK(watches_within("+"));
    CHECK(greets_through_the_mirror("hello beta from alpha"));
    stops(from.running);
    told = hears(1, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_CLOSED && told.was_listed == 1);
    CHECK(watches_within("+-"));
    CHECK(shared->relay() == NULL);
    CHECK(told_so_far() == 3);
    stops_in_order(running);
}

/** A provider that answers no next time is ticked once more after each round of states told, and never without one. */
static void a_tick_follows_what_was_told_and_nothing_else(void) {
    exporter from;
    weivel_c_running_program *running;
    joining_told told;
    unsigned ticks;
    begins();
    exports_the_relay(&from, "alpha");
    shared->tick_every = 0;
    joins(1, from.endpoint);
    running = starts_the_joining_program();
    told = hears(1, CONNECTING);
    CHECK(told.ticks_before == 1);
    told = hears(1, LISTED);
    CHECK(told.ticks_before == 2);
    sleep_millis(QUIET_MILLIS);
    CHECK(ticks_so_far() == 3);
    stops(from.running);
    told = hears(1, ENDED);
    CHECK(told.ticks_before == 3);
    sleep_millis(QUIET_MILLIS);
    ticks = ticks_so_far();
    CHECK(ticks == 4);
    stops_in_order(running);
}

/** An import of the plan is connected before `started` and never told, and a join beside it is. */
static void a_join_stands_beside_an_import_of_the_plan(void) {
    exporter planned;
    exporter late;
    weivel_c_running_program *running;
    begins();
    exports_the_relay(&planned, "alpha");
    exports_the_relay(&late, "gamma");
    snprintf(shared->planned_import, sizeof shared->planned_import, "%s", planned.endpoint);
    running = starts_the_joining_program();
    joins(1, late.endpoint);
    hears(1, LISTED);
    CHECK(watches_within("+"));
    stops(planned.running);
    CHECK(watches_within("+-"));
    CHECK(told_so_far() == 2);
    CHECK(greets_through_the_mirror("hello beta from gamma"));
    stops_in_order(running);
    stops(late.running);
}

static void a_stop_ends_a_listed_join_and_tells_nothing(void) {
    exporter from;
    weivel_c_running_program *running;
    begins();
    exports_the_relay(&from, "alpha");
    running = starts_the_joining_program();
    joins(1, from.endpoint);
    hears(1, LISTED);
    stops_in_order(running);
    CHECK(told_so_far() == 2);
    stops(from.running);
}

/** Reads one long run of counts until told to end, and notes the longest time one count took. */
typedef struct streaming {
    test_thread thread;
    test_mutex lock;
    int ends;
    uint64_t read;
    int64_t longest;
    weivel_status status;
} streaming;

static int streams_on(streaming *stream) {
    int on;
    lock_test_mutex(&stream->lock);
    on = !stream->ends;
    unlock_test_mutex(&stream->lock);
    return on;
}

static void streams(void *argument) {
    streaming *stream = argument;
    const stub_host_relay *relay = shared->relay();
    stub_host_relay_run *run = NULL;
    uint32_t ended = 0;
    stream->status = relay == NULL ? WEIVEL_STATUS_REFUSED : relay->count(relay->context, 0, 1u << 30, &run, NULL);
    while (stream->status == WEIVEL_STATUS_OK && streams_on(stream)) {
        int64_t before = program_awake_millis();
        uint64_t value = 0;
        stream->status = relay->next(relay->context, run, &value, &ended);
        stream->read++;
        if (program_awake_millis() - before > stream->longest) {
            stream->longest = program_awake_millis() - before;
        }
        sleep_millis(1);
    }
    if (run != NULL) {
        relay->release_run(relay->context, run);
    }
}

static void ends_streaming(streaming *stream) {
    lock_test_mutex(&stream->lock);
    stream->ends = 1;
    unlock_test_mutex(&stream->lock);
    join_test_thread(&stream->thread);
}

static void a_busy_endpoint_holds_up_neither_a_stream_nor_a_tick(void) {
    static streaming stream;
    exporter from;
    filled_listener busy;
    char endpoint[PATH];
    weivel_c_running_program *running;
    joining_told taken;
    joining_told told;
    begins();
    exports_the_relay(&from, "alpha");
    make_endpoint(endpoint, sizeof endpoint);
    fill_listener_at(endpoint, &busy);
    running = starts_the_joining_program();
    joins(1, from.endpoint);
    hears(1, LISTED);
    start_test_mutex(&stream.lock);
    CHECK(start_test_thread(&stream.thread, streams, &stream));
    lock_test_mutex(&shared->lock);
    shared->longest_tick_gap = 0;
    unlock_test_mutex(&shared->lock);
    joins(2, endpoint);
    taken = hears(2, CONNECTING);
    told = hears(2, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_TOO_LATE && told.was_listed == 0 && told.detail[0] != '\0');
    CHECK(told.at - taken.at > STILL_MILLIS);
    CHECK(told.ticks_before > taken.ticks_before + 10);
    ends_streaming(&stream);
    CHECK(stream.status == WEIVEL_STATUS_OK && stream.read > 10 && stream.longest < STILL_MILLIS);
    CHECK(shared->longest_tick_gap < STILL_MILLIS);
    empty_listener(&busy);
    stops_in_order(running);
    stops(from.running);
}

static void a_stop_during_a_connect_ends_at_once(void) {
    filled_listener busy;
    char endpoint[PATH];
    weivel_c_running_program *running;
    int64_t asked;
    begins();
    make_endpoint(endpoint, sizeof endpoint);
    fill_listener_at(endpoint, &busy);
    running = starts_the_joining_program();
    joins(1, endpoint);
    joins(2, endpoint);
    hears(1, CONNECTING);
    hears(2, CONNECTING);
    asked = program_awake_millis();
    stops_in_order(running);
    CHECK(program_awake_millis() - asked < STOP_MILLIS);
    CHECK(told_so_far() == 2);
    CHECK(!was_logged("could not connect"));
    empty_listener(&busy);
}

static void requests_the_stop_given(void) {
    CHECK(weivel_c_stop_request_request(stop_to_give) == WEIVEL_C_STATUS_OK);
}

/** Requests the stop given once the run connects, and notes in `*asked` when that was. */
static void requests_the_stop_later(void *asked) {
    sleep_millis(QUIET_MILLIS);
    CHECK(!shared->started);
    *(int64_t *)asked = program_awake_millis();
    requests_the_stop_given();
}

static void requests_the_stop_now(void *asked) {
    *(int64_t *)asked = program_awake_millis();
    requests_the_stop_given();
}

/** The line holds for every end of a run, asked for or not. */
static void is_told_as_given_up(const char *endpoint) {
    char line[PATH * 2];
    snprintf(line, sizeof line, "The import from %s was given up, since the run ends\n", endpoint);
    CHECK(was_logged(line));
}

static unsigned given_up_lines;
static unsigned given_up_lines_at_info;

static weivel_c_status captures_what_is_given_up(void *data, const weivel_c_log_record *record) {
    if (strstr(record->text, "was given up") != NULL) {
        given_up_lines++;
        given_up_lines_at_info += record->level == WEIVEL_LOG_INFO;
    }
    return capture(data, record);
}

/**
 * The plan is carried out up to `started` all the same, its busy import given up, when `requests` asks for the stop: the
 * plan's only one, or the second, after one from `reachable`. A stop requested again once the run ended reaches nothing
 * of it, which the address sanitizer watches.
 */
static void a_stop_gives_up_the_plans_imports(void (*requests)(void *asked), const char *reachable) {
    filled_listener busy;
    char endpoint[PATH];
    test_thread stopping;
    weivel_c_running_program *running;
    int64_t asked = 0;
    begins();
    make_endpoint(endpoint, sizeof endpoint);
    fill_listener_at(endpoint, &busy);
    snprintf(shared->planned_import, sizeof shared->planned_import, "%s", reachable == NULL ? endpoint : reachable);
    snprintf(shared->second_planned_import, sizeof shared->second_planned_import, "%s",
             reachable == NULL ? "" : endpoint);
    given_up_lines = 0;
    given_up_lines_at_info = 0;
    log_to_give = captures_what_is_given_up;
    CHECK(weivel_c_stop_request_make(&stop_to_give) == WEIVEL_C_STATUS_OK);
    CHECK(start_test_thread(&stopping, requests, &asked));
    running = starts_the_joining_program();
    ends_in_order(running);
    join_test_thread(&stopping);
    CHECK(program_awake_millis() - asked < STOP_MILLIS);
    CHECK(shared->started && shared->ticks == 0);
    CHECK(!was_logged("could not connect"));
    is_told_as_given_up(endpoint);
    CHECK(given_up_lines == 1 && given_up_lines_at_info == 1);
    requests_the_stop_given();
    weivel_c_stop_request_free(stop_to_give);
    stop_to_give = NULL;
    log_to_give = capture;
    empty_listener(&busy);
}

static void a_stop_gives_up_the_import_after_a_reachable_one(void) {
    exporter from;
    begins();
    exports_the_relay(&from, "alpha");
    a_stop_gives_up_the_plans_imports(requests_the_stop_later, from.endpoint);
    stops(from.running);
}

/** Nobody asked this run to stop: it ends by the taken id, and gives up the join still connecting. */
static void a_run_that_ends_by_itself_gives_up_a_join(void) {
    filled_listener busy;
    char endpoint[PATH];
    weivel_c_running_program *running;
    begins();
    make_endpoint(endpoint, sizeof endpoint);
    fill_listener_at(endpoint, &busy);
    running = starts_the_joining_program();
    joins(1, endpoint);
    hears(1, CONNECTING);
    joins(1, "somewhere-else");
    ends_in_order(running);
    is_told_as_given_up(endpoint);
    empty_listener(&busy);
}

/** A stop that comes during the tick that answers a join takes effect as it returns, so the join is never taken. */
static void a_join_answered_as_the_run_stops_is_not_taken(void) {
    char endpoint[PATH];
    weivel_c_running_program *running;
    begins();
    make_endpoint(endpoint, sizeof endpoint);
    CHECK(weivel_c_stop_request_make(&stop_to_give) == WEIVEL_C_STATUS_OK);
    shared->as_joins_are_answered = requests_the_stop_given;
    joins(1, endpoint);
    running = starts_the_joining_program();
    ends_in_order(running);
    CHECK(told_so_far() == 0 && shared->ticks == 1);
    weivel_c_stop_request_free(stop_to_give);
    stop_to_give = NULL;
}

static void a_join_without_a_thread_is_not_opened(void) {
    char endpoint[PATH];
    weivel_c_running_program *running;
    joining_told told;
    begins();
    make_endpoint(endpoint, sizeof endpoint);
    weivel_c_testing_connecting_threads_to_refuse = 1;
    joins(1, endpoint);
    running = starts_the_joining_program();
    told = hears(1, NOT_OPENED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NO_RESOURCES && told.was_listed == 0 && told.detail[0] != '\0');
    CHECK(told_so_far() == 1);
    joins(2, endpoint);
    hears(2, ENDED);
    CHECK(told_so_far() == 3);
    stops_in_order(running);
}

static void holds_the_answer(void) {
    sleep_millis(QUIET_MILLIS);
}

/** What the engine says of a connection before its connect answered is kept: its list, its end, and both. */
static void a_record_that_comes_before_its_connect_answered_is_kept(void) {
    exporter from;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&from, "alpha");
    weivel_c_testing_after_a_connect = holds_the_answer;
    running = starts_the_joining_program();
    joins(1, from.endpoint);
    told = hears(1, LISTED);
    check_text(told.capabilities, "stub-host.relay", "what the held join mirrored");
    queues_with(2, from.endpoint, "another-secret-that-is-thirty-two-bytes-long", 0);
    told = hears(2, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NOT_TRUSTED);
    CHECK(greets_through_the_mirror("hello beta from alpha"));
    stops_in_order(running);
    weivel_c_testing_after_a_connect = NULL;
    stops(from.running);
}

/** Records that come while several connects have not answered each reach their own import, whichever answers first. */
static void records_before_several_connects_answered_reach_their_own(void) {
    exporter from;
    char nowhere[PATH];
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&from, "alpha");
    make_endpoint(nowhere, sizeof nowhere);
    weivel_c_testing_after_a_connect = holds_the_answer;
    queues_with(1, from.endpoint, "another-secret-that-is-thirty-two-bytes-long", 0);
    joins(2, nowhere);
    joins(3, from.endpoint);
    queues_with(4, from.endpoint, "another-secret-that-is-thirty-two-bytes-long", 0);
    running = starts_the_joining_program();
    told = hears(1, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NOT_TRUSTED);
    told = hears(2, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NO_ENDPOINT);
    told = hears(3, LISTED);
    check_text(told.capabilities, "stub-host.relay", "what the join between the refused ones mirrored");
    told = hears(4, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NOT_TRUSTED);
    CHECK(was_told(3, ENDED, &told) == 0);
    stops_in_order(running);
    weivel_c_testing_after_a_connect = NULL;
    stops(from.running);
}

/** Each delivery leaves an event waiting for the next, so the run never waits, and yet its joins are told. */
static void events_without_end_hold_up_no_state(void) {
    exporter from;
    weivel_c_running_program *running;
    begins();
    exports_the_relay(&from, "alpha");
    shared->publishes_without_end = 1;
    shared->tick_every = 0;
    joins(1, from.endpoint);
    running = starts_the_joining_program();
    hears(1, LISTED);
    stops(from.running);
    hears(1, ENDED);
    CHECK(ticks_so_far() <= 4);
    stops_in_order(running);
}

static unsigned lines_waited_with;
static unsigned lines_that_held_the_run;

/** A log that, for each line of an import, waits until the run ticked again. */
static weivel_c_status waits_for_a_tick(void *data, const weivel_c_log_record *record) {
    unsigned before = ticks_so_far();
    unsigned waited;
    if (strstr(record->text, "The import from") != NULL) {
        for (waited = 0; waited < STILL_MILLIS && ticks_so_far() < before + 2; waited += POLL_MILLIS) {
            sleep_millis(POLL_MILLIS);
        }
        program_signal_lock(logged_lock);
        lines_waited_with++;
        lines_that_held_the_run += waited >= STILL_MILLIS;
        program_signal_unlock(logged_lock);
    }
    return capture(data, record);
}

/** The log is the caller's code, so no line of an import is written while the run could wait for it. */
static void a_log_that_waits_for_the_run_holds_it_up_nowhere(void) {
    exporter from;
    char nowhere[PATH];
    weivel_c_running_program *running;
    begins();
    exports_the_relay(&from, "alpha");
    make_endpoint(nowhere, sizeof nowhere);
    log_to_give = waits_for_a_tick;
    running = starts_the_joining_program();
    log_to_give = capture;
    joins(1, nowhere);
    hears(1, ENDED);
    queues_with(2, from.endpoint, "another-secret-that-is-thirty-two-bytes-long", 0);
    hears(2, ENDED);
    weivel_c_testing_after_a_connect = holds_the_answer;
    queues_with(3, from.endpoint, "another-secret-that-is-thirty-two-bytes-long", 0);
    hears(3, ENDED);
    CHECK(lines_waited_with == 3 && lines_that_held_the_run == 0);
    stops_in_order(running);
    weivel_c_testing_after_a_connect = NULL;
    stops(from.running);
}

/** A join that lacks a contract for want of memory is not opened, and the next join hands that contract in again. */
static void a_contract_there_was_no_memory_for_is_handed_in_again(void) {
    exporter from;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&from, "alpha");
    weivel_c_testing_contracts_to_lose = 1;
    joins(1, from.endpoint);
    running = starts_the_joining_program();
    told = hears(1, NOT_OPENED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NO_RESOURCES);
    joins(2, from.endpoint);
    told = hears(2, LISTED);
    check_text(told.capabilities, "stub-host.relay", "what the join after the lost contract mirrored");
    stops_in_order(running);
    stops(from.running);
}

/** A contract the engine refuses for good is handed in once, and a join of another capability works beside it. */
static void a_contract_refused_for_good_holds_up_no_join(void) {
    exporter from;
    char nowhere[PATH];
    weivel_c_running_program *running;
    joining_told told;
    begins();
    snprintf(shared->declaration, sizeof shared->declaration, "%s/library-publishes-two-relays.json",
             kit_stub_host_directory);
    make_endpoint(nowhere, sizeof nowhere);
    weivel_c_testing_contract_to_refuse = "stub-host.relay-also";
    exports_the_relay(&from, "alpha");
    running = starts_the_joining_program();
    joins(1, nowhere);
    hears(1, ENDED);
    CHECK(was_logged("stub-host.relay-also cannot cross: the wire refuses its contract"));
    forget_the_log();
    joins(2, from.endpoint);
    told = hears(2, LISTED);
    check_text(told.capabilities, "stub-host.relay", "what a join beside a refused contract mirrored");
    CHECK(!was_logged("cannot cross"));
    stops_in_order(running);
    stops(from.running);
    weivel_c_testing_contract_to_refuse = NULL;
}

/** A few late records may wake a run that settles; one that spins waits thousands of times in the same quiet. */
#define MOST_IDLE_WAITS 5u

static unsigned waits_made;

static void counts_a_wait(void) {
    program_signal_lock(logged_lock);
    waits_made++;
    program_signal_unlock(logged_lock);
}

static unsigned waits_so_far(void) {
    unsigned made;
    program_signal_lock(logged_lock);
    made = waits_made;
    program_signal_unlock(logged_lock);
    return made;
}

/** Each wake is used up by the wait it ends, so a run nothing happens to stands still. */
static void a_woken_run_that_is_idle_again_waits_once(void) {
    exporter from;
    weivel_c_running_program *running;
    unsigned before;
    begins();
    weivel_c_testing_before_a_wait = counts_a_wait;
    exports_the_relay(&from, "alpha");
    shared->tick_every = 0;
    joins(1, from.endpoint);
    running = starts_the_joining_program();
    hears(1, LISTED);
    before = waits_so_far();
    CHECK(before > 0);
    sleep_millis(QUIET_MILLIS);
    CHECK(waits_so_far() - before <= MOST_IDLE_WAITS);
    stops_in_order(running);
    stops(from.running);
    weivel_c_testing_before_a_wait = NULL;
}

/** Set by one thread of a test and awaited by another, under the log's lock. */
static int is_set(const int *flag) {
    int set;
    program_signal_lock(logged_lock);
    set = *flag;
    program_signal_unlock(logged_lock);
    return set;
}

static void sets(int *flag, int value) {
    program_signal_lock(logged_lock);
    *flag = value;
    program_signal_unlock(logged_lock);
}

static int is_set_within(const int *flag) {
    unsigned waited;
    for (waited = 0; waited < BOUND_MILLIS && !is_set(flag); waited += POLL_MILLIS) {
        sleep_millis(POLL_MILLIS);
    }
    return is_set(flag);
}

#define MISMATCH_STEP 5u
#define MISMATCH_OF_VERSION 1u

/** Answers the one connection a listener takes as a program of a later wire version does. */
static void speaks_another_version(void *listener) {
    weivel_standard_wire_connection *connection = NULL;
    uint8_t challenge[256];
    uint8_t answer[WEIVEL_STANDARD_WIRE_HEADER_SIZE + 12];
    CHECK(weivel_standard_wire_accept(listener, &connection, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(weivel_standard_wire_receive(connection, challenge, 4) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(wire_get_u32(challenge) <= sizeof challenge - 4);
    CHECK(weivel_standard_wire_receive(connection, challenge + 4, wire_get_u32(challenge)) ==
          WEIVEL_STANDARD_WIRE_DONE);
    memcpy(answer, challenge, WEIVEL_STANDARD_WIRE_HEADER_SIZE);
    wire_put_u32(answer, (uint32_t)sizeof answer - 4);
    wire_put_u32(answer + WEIVEL_STANDARD_WIRE_HEADER_SIZE, MISMATCH_STEP);
    wire_put_u32(answer + WEIVEL_STANDARD_WIRE_HEADER_SIZE + 4, MISMATCH_OF_VERSION);
    wire_put_u32(answer + WEIVEL_STANDARD_WIRE_HEADER_SIZE + 8, WEIVEL_STANDARD_WIRE_VERSION + 1);
    CHECK(weivel_standard_wire_send(connection, answer, sizeof answer) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(weivel_standard_wire_receive(connection, challenge, 1) != WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_connection_close(connection);
}

static void another_version_of_the_wire_is_told_as_that(void) {
    weivel_standard_wire_listener *listener = NULL;
    char endpoint[PATH];
    test_thread speaking;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    make_endpoint(endpoint, sizeof endpoint);
    CHECK(weivel_standard_wire_listen(endpoint, &listener, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(start_test_thread(&speaking, speaks_another_version, listener));
    running = starts_the_joining_program();
    joins(1, endpoint);
    told = hears(1, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_OTHER_VERSION && told.was_listed == 0);
    CHECK(strstr(told.detail, "wire version") != NULL);
    CHECK(was_logged("was refused: the listener speaks wire version"));
    join_test_thread(&speaking);
    weivel_standard_wire_listener_close(listener);
    stops_in_order(running);
}

static void each_reason_of_the_wire_is_told_as_its_own(void) {
    CHECK(crossing_why_of_a_connect(WEIVEL_STANDARD_WIRE_ENGINE_NO_ENDPOINT) == WEIVEL_STANDARD_HOST_JOIN_NO_ENDPOINT);
    CHECK(crossing_why_of_a_connect(WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED) == WEIVEL_STANDARD_HOST_JOIN_NO_ENDPOINT);
    CHECK(crossing_why_of_a_connect(WEIVEL_STANDARD_WIRE_ENGINE_NOT_TRUSTED) == WEIVEL_STANDARD_HOST_JOIN_OTHER_USER);
    CHECK(crossing_why_of_a_connect(WEIVEL_STANDARD_WIRE_ENGINE_REFUSED) == WEIVEL_STANDARD_HOST_JOIN_TOO_LATE);
    CHECK(crossing_why_of_a_connect(WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY) ==
          WEIVEL_STANDARD_HOST_JOIN_NO_RESOURCES);
    CHECK(crossing_why_of_an_end(WEIVEL_STANDARD_WIRE_ENGINE_WHY_HANDSHAKE) == WEIVEL_STANDARD_HOST_JOIN_NOT_TRUSTED);
    CHECK(crossing_why_of_an_end(WEIVEL_STANDARD_WIRE_ENGINE_WHY_VERSION) == WEIVEL_STANDARD_HOST_JOIN_OTHER_VERSION);
    CHECK(crossing_why_of_an_end(WEIVEL_STANDARD_WIRE_ENGINE_WHY_DEADLINE) == WEIVEL_STANDARD_HOST_JOIN_TOO_LATE);
    CHECK(crossing_why_of_an_end(WEIVEL_STANDARD_WIRE_ENGINE_WHY_CLOSED) == WEIVEL_STANDARD_HOST_JOIN_CLOSED);
    CHECK(crossing_why_of_an_end(WEIVEL_STANDARD_WIRE_ENGINE_WHY_MEMORY) == WEIVEL_STANDARD_HOST_JOIN_NO_RESOURCES);
    CHECK(crossing_why_of_an_end(WEIVEL_STANDARD_WIRE_ENGINE_WHY_PROTOCOL) == WEIVEL_STANDARD_HOST_JOIN_BROKEN);
    CHECK(crossing_why_of_an_end(WEIVEL_STANDARD_WIRE_ENGINE_WHY_BOUND) == WEIVEL_STANDARD_HOST_JOIN_BROKEN);
}

static unsigned secrets_let_go;
static unsigned secrets_not_wiped;

static void reads_a_secret_let_go(const uint8_t *secret, size_t length) {
    size_t at;
    int is_wiped = 1;
    for (at = 0; at < length; at++) {
        is_wiped &= secret[at] == 0;
    }
    program_signal_lock(logged_lock);
    secrets_let_go++;
    secrets_not_wiped += !is_wiped;
    program_signal_unlock(logged_lock);
}

/** The copy of a secret is overwritten before it is freed, whether the join connected, failed or was never opened. */
static void each_copy_of_a_secret_is_wiped(void) {
    exporter from;
    char nowhere[PATH];
    weivel_c_running_program *running;
    begins();
    exports_the_relay(&from, "alpha");
    make_endpoint(nowhere, sizeof nowhere);
    running = starts_the_joining_program();
    weivel_c_testing_before_a_secret_goes = reads_a_secret_let_go;
    joins(1, from.endpoint);
    hears(1, LISTED);
    joins(2, nowhere);
    hears(2, ENDED);
    weivel_c_testing_connecting_threads_to_refuse = 1;
    joins(3, from.endpoint);
    hears(3, NOT_OPENED);
    stops_in_order(running);
    weivel_c_testing_before_a_secret_goes = NULL;
    CHECK(secrets_let_go == 3 && secrets_not_wiped == 0);
    stops(from.running);
}

static void an_endpoint_nobody_listens_at_ends_its_join(void) {
    char endpoint[PATH];
    weivel_c_running_program *running;
    joining_told told;
    begins();
    make_endpoint(endpoint, sizeof endpoint);
    running = starts_the_joining_program();
    joins(1, endpoint);
    told = hears(1, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NO_ENDPOINT && told.was_listed == 0 && told.detail[0] != '\0');
    CHECK(told_so_far() == 2);
    joins(2, endpoint);
    told = hears(2, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NO_ENDPOINT);
    stops_in_order(running);
}

static void an_endpoint_of_another_user_ends_its_join(void) {
    untrusted_endpoint untrusted;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    CHECK(make_untrusted_endpoint(&untrusted));
    running = starts_the_joining_program();
    joins(1, untrusted.endpoint);
    told = hears(1, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_OTHER_USER && told.was_listed == 0);
    stops_in_order(running);
    remove_untrusted_endpoint(&untrusted);
}

static void another_secret_ends_its_join(void) {
    exporter from;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&from, "alpha");
    running = starts_the_joining_program();
    queues_with(1, from.endpoint, "another-secret-that-is-thirty-two-bytes-long", 0);
    told = hears(1, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NOT_TRUSTED && told.was_listed == 0);
    stops_in_order(running);
    stops(from.running);
}

/** Two joins listing a plugin of one name: the second lists with nothing, since its mirror was refused. */
static void a_name_that_stands_already_is_refused_to_the_second_join(void) {
    exporter first;
    exporter second;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&first, "alpha");
    exports_the_relay(&second, "alpha");
    running = starts_the_joining_program();
    joins(1, first.endpoint);
    hears(1, LISTED);
    joins(2, second.endpoint);
    told = hears(2, LISTED);
    CHECK(told.capabilities[0] == '\0');
    CHECK(has_watched("+"));
    stops_in_order(running);
    stops(first.running);
    stops(second.running);
}

/** A provider gone from a living connection is heard by a watch and changes no state of the join. */
static void a_change_after_the_list_is_watched_and_not_told(void) {
    exporter from;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&from, "alpha");
    running = starts_the_joining_program();
    joins(1, from.endpoint);
    hears(1, LISTED);
    CHECK(watches_within("+"));
    CHECK(weivel_c_testing_provide_again(from.running, "alpha") == WEIVEL_C_STATUS_OK);
    CHECK(watches_within("+-+"));
    CHECK(weivel_c_testing_release_plugin(from.running, "alpha") == WEIVEL_C_STATUS_OK);
    CHECK(watches_within("+-+-"));
    CHECK(told_so_far() == 2);
    stops(from.running);
    told = hears(1, ENDED);
    CHECK(told.was_listed == 1);
    stops_in_order(running);
}

/** The provider joins the next program from within the `joined` of the end, where the same plugin's name is free. */
static void a_plugin_at_a_new_endpoint_gets_its_name_back(void) {
    exporter first;
    exporter second;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&first, "alpha");
    exports_the_relay(&second, "alpha");
    snprintf(shared->rejoins_at, sizeof shared->rejoins_at, "%s", second.endpoint);
    shared->rejoins_left = 1;
    running = starts_the_joining_program();
    joins(1, first.endpoint);
    hears(1, LISTED);
    stops(first.running);
    hears(1, ENDED);
    told = hears(2, LISTED);
    check_text(told.capabilities, "stub-host.relay", "what the second join mirrored");
    CHECK(watches_within("+-+"));
    CHECK(greets_through_the_mirror("hello beta from alpha"));
    stops_in_order(running);
    stops(second.running);
}

static void holds_the_dispatch(void *millis) {
    shared->holds_the_dispatch(*(uint32_t *)millis);
}

static int is_held(void) {
    int held;
    lock_test_mutex(&shared->lock);
    held = shared->held;
    unlock_test_mutex(&shared->lock);
    return held;
}

/** Returns once a thread of its own holds the dispatch of the joining program's host, for `*millis`. */
static void begins_holding(test_thread *holding, uint32_t *millis) {
    CHECK(start_test_thread(holding, holds_the_dispatch, millis));
    while (!is_held()) {
        sleep_millis(POLL_MILLIS);
    }
}

/**
 * A mirror whose release waits behind another thread's dispatch holds its name, so the end is told only after it,
 * though the end of that release wakes nobody and no tick is due.
 */
static void an_end_is_told_only_once_the_name_is_free(void) {
    static uint32_t millis = 1000;
    exporter first;
    exporter second;
    test_thread holding;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&first, "alpha");
    exports_the_relay(&second, "alpha");
    snprintf(shared->rejoins_at, sizeof shared->rejoins_at, "%s", second.endpoint);
    shared->rejoins_left = 1;
    shared->tick_every = 0;
    joins(1, first.endpoint);
    running = starts_the_joining_program();
    hears(1, LISTED);
    begins_holding(&holding, &millis);
    stops(first.running);
    hears(1, ENDED);
    CHECK(!is_held());
    told = hears(2, LISTED);
    check_text(told.capabilities, "stub-host.relay", "what the second join mirrored");
    join_test_thread(&holding);
    stops_in_order(running);
    stops(second.running);
}

/** 1 once the joining program registered a mirror, and once it reported one refused; guarded by the log's lock. */
static int is_mirrored;
static int is_refused;
static int may_go_on;

static void follows_a_mirror(void *log_data, char step) {
    if (log_data != joining_path) {
        return;
    }
    if (step == 'M') {
        sets(&is_mirrored, 1);
    } else if (step == 'R') {
        sets(&is_refused, 1);
    }
}

static void holds_the_release_of_a_refused_one(void) {
    if (is_set(&is_refused)) {
        is_set_within(&may_go_on);
    }
}

static void follows_the_mirrors(void) {
    is_mirrored = 0;
    is_refused = 0;
    may_go_on = 0;
    weivel_c_testing_crossing_step = follows_a_mirror;
}

/** A mirror activates behind another thread's dispatch, so its list, read long before, is told only after it. */
static void a_list_is_told_only_once_its_mirrors_settled(void) {
    static uint32_t millis = 1000;
    exporter from;
    test_thread holding;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&from, "alpha");
    running = starts_the_joining_program();
    begins_holding(&holding, &millis);
    joins(1, from.endpoint);
    told = hears(1, LISTED);
    CHECK(!is_held());
    check_text(told.capabilities, "stub-host.relay", "what the mirror that settled late provides");
    join_test_thread(&holding);
    stops_in_order(running);
    stops(from.running);
}

/** A list read whose mirror never settled before the end stood for nothing, so the end says it was not listed. */
static void an_end_before_the_mirrors_settled_was_not_listed(void) {
    static uint32_t millis = 2000;
    exporter from;
    test_thread holding;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    follows_the_mirrors();
    exports_the_relay(&from, "alpha");
    running = starts_the_joining_program();
    begins_holding(&holding, &millis);
    joins(1, from.endpoint);
    CHECK(is_set_within(&is_mirrored));
    sleep_millis(QUIET_MILLIS);
    stops(from.running);
    CHECK(is_held());
    told = hears(1, ENDED);
    CHECK(!is_held());
    CHECK(told.was_listed == 0 && told.why == WEIVEL_STANDARD_HOST_JOIN_CLOSED);
    CHECK(was_told(1, LISTED, &told) == 0);
    join_test_thread(&holding);
    stops_in_order(running);
    weivel_c_testing_crossing_step = NULL;
}

/** A thread still at work on a mirror keeps it, so the end, after which the mirror is freed, waits for that thread. */
static void an_end_waits_for_whoever_uses_a_mirror(void) {
    static uint32_t millis = 500;
    exporter from;
    test_thread holding;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    follows_the_mirrors();
    exports_the_relay(&from, "alpha");
    running = starts_the_joining_program();
    begins_holding(&holding, &millis);
    weivel_c_testing_mirror_activations_to_fail = 1;
    weivel_c_testing_before_a_mirrors_release = holds_the_release_of_a_refused_one;
    joins(1, from.endpoint);
    CHECK(is_set_within(&is_refused));
    told = hears(1, LISTED);
    CHECK(told.capabilities[0] == '\0');
    stops(from.running);
    sleep_millis(QUIET_MILLIS);
    CHECK(was_told(1, ENDED, &told) == 0);
    sets(&may_go_on, 1);
    told = hears(1, ENDED);
    CHECK(told.was_listed == 1);
    join_test_thread(&holding);
    stops_in_order(running);
    weivel_c_testing_before_a_mirrors_release = NULL;
    weivel_c_testing_crossing_step = NULL;
}

static unsigned connects_made;

static void counts_a_connect(void) {
    program_signal_lock(logged_lock);
    connects_made++;
    program_signal_unlock(logged_lock);
}

static void stops_as_the_first_is_taken(uint64_t id, uint32_t state) {
    if (id == 1 && state == CONNECTING) {
        requests_the_stop_given();
    }
}

/** A stop that comes as one join of an answer is told leaves the joins after it untaken. */
static void a_stop_between_two_joins_of_an_answer_leaves_the_second(void) {
    char endpoint[PATH];
    weivel_c_running_program *running;
    begins();
    make_endpoint(endpoint, sizeof endpoint);
    CHECK(weivel_c_stop_request_make(&stop_to_give) == WEIVEL_C_STATUS_OK);
    shared->as_a_state_is_told = stops_as_the_first_is_taken;
    weivel_c_testing_after_a_connect = counts_a_connect;
    connects_made = 0;
    joins(1, endpoint);
    joins(2, endpoint);
    running = starts_the_joining_program();
    ends_in_order(running);
    CHECK(told_so_far() == 1 && connects_made == 1);
    weivel_c_testing_after_a_connect = NULL;
    weivel_c_stop_request_free(stop_to_give);
    stop_to_give = NULL;
}

/** Holds the run until both joins failed, then stops it as the first end is told. */
static void stops_as_the_first_end_is_told(uint64_t id, uint32_t state) {
    if (id == 2 && state == CONNECTING) {
        sleep_millis(QUIET_MILLIS);
    }
    if (state == ENDED) {
        requests_the_stop_given();
    }
}

static void a_stop_between_two_states_leaves_the_second_untold(void) {
    char endpoint[PATH];
    weivel_c_running_program *running;
    joining_told told;
    begins();
    make_endpoint(endpoint, sizeof endpoint);
    CHECK(weivel_c_stop_request_make(&stop_to_give) == WEIVEL_C_STATUS_OK);
    shared->as_a_state_is_told = stops_as_the_first_end_is_told;
    joins(1, endpoint);
    joins(2, endpoint);
    running = starts_the_joining_program();
    ends_in_order(running);
    CHECK(was_told(1, ENDED, &told) == 1 && was_told(2, ENDED, &told) == 0);
    CHECK(told_so_far() == 3);
    weivel_c_stop_request_free(stop_to_give);
    stop_to_give = NULL;
}

static int may_be_told_on;

static void holds_the_run_at_the_first_state(uint64_t id, uint32_t state) {
    if (id == 1 && state == CONNECTING) {
        is_set_within(&may_be_told_on);
    }
}

/** A mirror that came and went before its list could be told is not in it. */
static void a_provider_withdrawn_before_its_list_was_told_is_not_named(void) {
    exporter from;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&from, "alpha");
    may_be_told_on = 0;
    shared->as_a_state_is_told = holds_the_run_at_the_first_state;
    running = starts_the_joining_program();
    joins(1, from.endpoint);
    CHECK(watches_within("+"));
    CHECK(weivel_c_testing_release_plugin(from.running, "alpha") == WEIVEL_C_STATUS_OK);
    CHECK(watches_within("+-"));
    sets(&may_be_told_on, 1);
    told = hears(1, LISTED);
    CHECK(told.capabilities[0] == '\0');
    stops_in_order(running);
    stops(from.running);
}

/** Two plugins of one program that provide the same capability stand as two mirrors, and the list names it once. */
static void a_capability_of_two_mirrors_is_named_once(void) {
    exporter from;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay_of_two(&from, "alpha", "gamma");
    running = starts_the_joining_program();
    joins(1, from.endpoint);
    told = hears(1, LISTED);
    check_text(told.capabilities, "stub-host.relay", "what two mirrors provide");
    CHECK(watches_within("++"));
    CHECK(weivel_c_testing_crossing_keeps(running) == 2);
    stops(from.running);
    hears(1, ENDED);
    joins(2, from.endpoint);
    hears(2, ENDED);
    CHECK(weivel_c_testing_crossing_keeps(running) == 0);
    stops_in_order(running);
}

/** Each of many joins, to living programs, to one that ends meanwhile and to nobody, is taken once and ends once. */
static void many_joins_come_while_others_end(void) {
    exporter from[3];
    char nowhere[PATH];
    weivel_c_running_program *running;
    joining_told told;
    uint64_t id;
    begins();
    exports_the_relay(&from[0], "alpha");
    exports_the_relay(&from[1], "gamma");
    exports_the_relay(&from[2], "delta");
    make_endpoint(nowhere, sizeof nowhere);
    running = starts_the_joining_program();
    for (id = 1; id <= MANY; id++) {
        joins(id, id % 4 == 3 ? nowhere : from[id % 4].endpoint);
        if (id == MANY / 2) {
            hears(4, LISTED);
            stops(from[0].running);
        }
        sleep_millis(2);
    }
    for (id = 1; id <= MANY; id++) {
        hears(id, CONNECTING);
        if (id % 4 == 0 || id % 4 == 3) {
            hears(id, ENDED);
        }
    }
    stops(from[1].running);
    stops(from[2].running);
    for (id = 1; id <= MANY; id++) {
        told = hears(id, ENDED);
        CHECK(was_told(id, LISTED, &told) <= 1);
        CHECK(was_told(id, NOT_OPENED, &told) == 0);
    }
    CHECK(shared->relay() == NULL);
    stops_in_order(running);
}

/** The run ends once a tick answered what a provider may not, having connected none of its joins. */
static void a_malformed_join_ends_the_run(void (*queues)(void), const char *said) {
    weivel_c_running_program *running;
    begins();
    queues();
    running = starts_the_joining_program();
    ends_in_order(running);
    CHECK(told_so_far() == 0);
    CHECK(shared->ticks == 1);
    if (!was_logged(said)) {
        fprintf(stderr, "  not logged: %s, but: %s\n", said, logged);
    }
    CHECK(was_logged(said));
}

static void queues_no_id(void) {
    joins(1, "somewhere");
    joins(0, "somewhere");
}

static void queues_an_id_twice(void) {
    joins(1, "somewhere");
    joins(1, "somewhere-else");
}

static void queues_no_endpoint(void) {
    queues_with(1, "", SECRET, 1);
}

static void queues_no_secret(void) {
    queues_with(1, "somewhere", SECRET, 2);
}

static void queues_a_short_secret(void) {
    queues_with(1, "somewhere", "thirty-one-bytes-are-one-short.", 0);
}

static char long_secret[WEIVEL_STANDARD_WIRE_SECRET_LIMIT + 2];

static const char *secret_of(size_t length) {
    memset(long_secret, 's', length);
    long_secret[length] = '\0';
    return long_secret;
}

static void queues_a_long_secret(void) {
    queues_with(1, "somewhere", secret_of(WEIVEL_STANDARD_WIRE_SECRET_LIMIT + 1), 0);
}

static void queues_no_array(void) {
    shared->answers_no_array = 1;
}

static void queues_without_joined(void) {
    shared->serves_no_joined = 1;
    joins(1, "somewhere");
}

static void what_a_provider_may_not_answer_ends_the_run(void) {
    a_malformed_join_ends_the_run(queues_no_id, "The run ends: tick answered the join 0, which is no id");
    a_malformed_join_ends_the_run(queues_an_id_twice, "The run ends: tick answered the join 1, whose id is taken");
    a_malformed_join_ends_the_run(queues_no_endpoint, "The run ends: tick answered the join 1 without an endpoint");
    a_malformed_join_ends_the_run(queues_no_secret, "The run ends: tick answered the join 1 without a secret of");
    a_malformed_join_ends_the_run(queues_a_short_secret, "The run ends: tick answered the join 1 without a secret of");
    a_malformed_join_ends_the_run(queues_a_long_secret, "The run ends: tick answered the join 1 without a secret of");
    a_malformed_join_ends_the_run(queues_no_array, "The run ends: tick answered 1 joins and no list of them");
    a_malformed_join_ends_the_run(queues_without_joined, "The run ends: tick answered joins, but the provider has no");
}

static void a_secret_of_the_longest_length_is_taken(void) {
    char endpoint[PATH];
    weivel_c_running_program *running;
    joining_told told;
    begins();
    make_endpoint(endpoint, sizeof endpoint);
    queues_with(1, endpoint, secret_of(WEIVEL_STANDARD_WIRE_SECRET_LIMIT), 0);
    running = starts_the_joining_program();
    told = hears(1, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NO_ENDPOINT);
    stops_in_order(running);
}

static void an_id_of_a_join_that_has_not_ended_ends_the_run(void) {
    exporter from;
    weivel_c_running_program *running;
    begins();
    exports_the_relay(&from, "alpha");
    running = starts_the_joining_program();
    joins(1, from.endpoint);
    hears(1, LISTED);
    joins(1, from.endpoint);
    ends_in_order(running);
    CHECK(was_logged("The run ends: tick answered the join 1, whose id is taken"));
    stops(from.running);
}

static void a_provider_that_refuses_a_state_ends_the_run(void) {
    char endpoint[PATH];
    weivel_c_running_program *running;
    uint32_t state;
    make_endpoint(endpoint, sizeof endpoint);
    for (state = CONNECTING; state <= ENDED; state += ENDED - CONNECTING) {
        begins();
        shared->refuses_at = state;
        joins(1, endpoint);
        running = starts_the_joining_program();
        ends_in_order(running);
        CHECK(told_so_far() == (state == CONNECTING ? 1u : 2u));
        CHECK(was_logged("The run ends: joined refused: the test's provider will not run on"));
    }
}

static void *symbol_of(const char *path, const char *name) {
#if defined(_WIN32)
    return (void *)(uintptr_t)GetProcAddress(LoadLibraryA(path), name);
#else
    return dlsym(dlopen(path, RTLD_NOW), name);
#endif
}

int main(int argument_count, char **arguments) {
    if (argument_count != 7) {
        fprintf(stderr, "usage: joining_test <core-library> <stub-host-library> <host-plugin-library> "
                        "<run-directory> <stub-host-declarations> <joining-host-library>\n");
        return 2;
    }
    core_path = arguments[1];
    stub_host_path = arguments[2];
    plugin_path = arguments[3];
    runs_path = arguments[4];
    kit_stub_host_directory = arguments[5];
    joining_path = arguments[6];
    logged_lock = program_signal_make();
    CHECK(logged_lock != NULL && endpoints_begin());
    hold_binary(stub_host_path);
    *(void **)&answers_the_shared = symbol_of(joining_path, "joining_host_shared");
    if (answers_the_shared == NULL) {
        fprintf(stderr, "%s has no joining_host_shared\n", joining_path);
        return 2;
    }
    shared = answers_the_shared();
    a_tick_answers_a_join_while_the_run_serves();
    a_tick_follows_what_was_told_and_nothing_else();
    a_join_stands_beside_an_import_of_the_plan();
    a_stop_ends_a_listed_join_and_tells_nothing();
    a_busy_endpoint_holds_up_neither_a_stream_nor_a_tick();
    a_stop_during_a_connect_ends_at_once();
    a_stop_gives_up_the_plans_imports(requests_the_stop_later, NULL);
    a_stop_gives_up_the_plans_imports(requests_the_stop_now, NULL);
    a_stop_gives_up_the_import_after_a_reachable_one();
    a_run_that_ends_by_itself_gives_up_a_join();
    a_join_answered_as_the_run_stops_is_not_taken();
    a_join_without_a_thread_is_not_opened();
    a_record_that_comes_before_its_connect_answered_is_kept();
    records_before_several_connects_answered_reach_their_own();
    events_without_end_hold_up_no_state();
    a_log_that_waits_for_the_run_holds_it_up_nowhere();
    a_contract_there_was_no_memory_for_is_handed_in_again();
    a_contract_refused_for_good_holds_up_no_join();
    a_woken_run_that_is_idle_again_waits_once();
    another_version_of_the_wire_is_told_as_that();
    each_reason_of_the_wire_is_told_as_its_own();
    each_copy_of_a_secret_is_wiped();
    an_endpoint_nobody_listens_at_ends_its_join();
    an_endpoint_of_another_user_ends_its_join();
    another_secret_ends_its_join();
    a_name_that_stands_already_is_refused_to_the_second_join();
    a_change_after_the_list_is_watched_and_not_told();
    a_plugin_at_a_new_endpoint_gets_its_name_back();
    an_end_is_told_only_once_the_name_is_free();
    a_list_is_told_only_once_its_mirrors_settled();
    an_end_before_the_mirrors_settled_was_not_listed();
    an_end_waits_for_whoever_uses_a_mirror();
    a_stop_between_two_joins_of_an_answer_leaves_the_second();
    a_stop_between_two_states_leaves_the_second_untold();
    a_provider_withdrawn_before_its_list_was_told_is_not_named();
    a_capability_of_two_mirrors_is_named_once();
    many_joins_come_while_others_end();
    what_a_provider_may_not_answer_ends_the_run();
    a_secret_of_the_longest_length_is_taken();
    an_id_of_a_join_that_has_not_ended_ends_the_run();
    a_provider_that_refuses_a_state_ends_the_run();
    endpoints_end();
    program_signal_free(logged_lock);
    return check_summary("joining");
}
