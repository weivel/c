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

#include "endpoints.h"
#include "filled_listener.h"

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

/** Starts a program whose plugin `plugin` provides the relay at an endpoint of its own. */
static void exports_the_relay(exporter *made, const char *plugin) {
    char crossing[TEXT_CAPACITY];
    char host[PATH * 2];
    char name[32];
    snprintf(name, sizeof name, "joined-%u", ++exporter_count);
    make_endpoint(made->endpoint, sizeof made->endpoint);
    make_run(made->run, name, plugin, "{\"provides\":[\"stub-host.relay\"]}", "relay-provide\n");
    copy_the_stub_host(made->run, host, sizeof host);
    crossing_member(crossing, sizeof crossing, "exports", "\"capabilities\":[\"stub-host.relay\"],", made->endpoint,
                    SECRET);
    write_stub_host_file(made->run, host, NULL, plugin, crossing);
    made->running = starts_on(made->run, host);
}

static void lays_out_the_plugin(void) {
    static const char manifest[] = "{\"contracts\":{\"weivel.c\":1,\"stub-host.relay\":1,\"beta:held\":1},"
                                   "\"importName\":\"beta\","
                                   "\"language\":\"c\",\"entry\":\"" ENTRY_FILE
                                   "\",\"services\":{\"provides\":[\"beta:held\"]},"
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
    options.log.write = capture;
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

/** A record there was no memory for costs the join its connection, whichever it was, and never its end. */
static void a_join_whose_record_was_lost_ends(void) {
    exporter from;
    weivel_c_running_program *running;
    joining_told told;
    begins();
    exports_the_relay(&from, "alpha");
    weivel_c_testing_after_a_connect = holds_the_answer;
    running = starts_the_joining_program();
    weivel_c_testing_early_records_to_lose = 1;
    joins(1, from.endpoint);
    told = hears(1, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NO_RESOURCES && told.was_listed == 0);
    weivel_c_testing_early_records_to_lose = 1;
    queues_with(2, from.endpoint, "another-secret-that-is-thirty-two-bytes-long", 0);
    told = hears(2, ENDED);
    CHECK(told.why == WEIVEL_STANDARD_HOST_JOIN_NO_RESOURCES);
    joins(3, from.endpoint);
    told = hears(3, LISTED);
    check_text(told.capabilities, "stub-host.relay", "what the join after the lost ones mirrored");
    stops_in_order(running);
    weivel_c_testing_after_a_connect = NULL;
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

/** A mirror whose release waits behind another thread's dispatch holds its name, so the end is told only after it. */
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
    running = starts_the_joining_program();
    joins(1, first.endpoint);
    hears(1, LISTED);
    CHECK(start_test_thread(&holding, holds_the_dispatch, &millis));
    while (!is_held()) {
        sleep_millis(POLL_MILLIS);
    }
    stops(first.running);
    hears(1, ENDED);
    CHECK(!is_held());
    told = hears(2, LISTED);
    check_text(told.capabilities, "stub-host.relay", "what the second join mirrored");
    join_test_thread(&holding);
    stops_in_order(running);
    stops(second.running);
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

static void queues_no_array(void) {
    shared->answers_no_array = 1;
}

static void queues_without_joined(void) {
    shared->serves_no_joined = 1;
    joins(1, "somewhere");
}

static void what_a_provider_may_not_answer_ends_the_run(void) {
    a_malformed_join_ends_the_run(queues_no_id, "The run ends: tick answered a join without an id");
    a_malformed_join_ends_the_run(queues_an_id_twice, "The run ends: tick answered the join 1, whose id is taken");
    a_malformed_join_ends_the_run(queues_no_endpoint, "The run ends: tick answered the join 1 without an endpoint");
    a_malformed_join_ends_the_run(queues_no_secret, "The run ends: tick answered the join 1 without a secret of 32 to");
    a_malformed_join_ends_the_run(queues_a_short_secret, "The run ends: tick answered the join 1 without a secret of");
    a_malformed_join_ends_the_run(queues_no_array, "The run ends: tick answered 1 joins and no list of them");
    a_malformed_join_ends_the_run(queues_without_joined, "The run ends: tick answered joins, but the provider has no");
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
    a_join_answered_as_the_run_stops_is_not_taken();
    a_join_without_a_thread_is_not_opened();
    a_record_that_comes_before_its_connect_answered_is_kept();
    a_join_whose_record_was_lost_ends();
    an_endpoint_nobody_listens_at_ends_its_join();
    an_endpoint_of_another_user_ends_its_join();
    another_secret_ends_its_join();
    a_name_that_stands_already_is_refused_to_the_second_join();
    a_change_after_the_list_is_watched_and_not_told();
    a_plugin_at_a_new_endpoint_gets_its_name_back();
    an_end_is_told_only_once_the_name_is_free();
    many_joins_come_while_others_end();
    what_a_provider_may_not_answer_ends_the_run();
    an_id_of_a_join_that_has_not_ended_ends_the_run();
    a_provider_that_refuses_a_state_ends_the_run();
    endpoints_end();
    program_signal_free(logged_lock);
    return check_summary("joining");
}
