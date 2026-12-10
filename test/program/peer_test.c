/**
 * @file
 * The program's export against a peer made here with the standard's transport, writing frames as an importing program
 * would and as a hostile one might: a handle released while the call answering it releases its answer, by a one-way
 * release and by the connection ending, released once; a provider whose definition ends before an operation never
 * called past its end; a provider released mid-run, or deactivated with calls in flight, called no more; blocking calls
 * past their bound refused; a peer without the secret refused and logged; and frames the export cannot take ending the
 * connection.
 */

#include "crossing_world.h"

#include "../../src/program/exports.h"

#define ANSWER_MILLIS 5000
#define CALLS_PAST_THE_BOUND 4

static weivel_standard_wire_contract *relay_wire;

static size_t operation_named(const char *name) {
    const weivel_standard_description *description = relay_description();
    size_t at;
    for (at = 0; at < description->operation_count; at++) {
        if (strcmp(description->operations[at].name, name) == 0) {
            return at;
        }
    }
    return description->operation_count;
}

static weivel_status identify_as_its_address(void *context, const char *type, void *handle, uint64_t *id) {
    (void)context;
    (void)type;
    *id = (uint64_t)(uintptr_t)handle;
    return WEIVEL_STATUS_OK;
}

static weivel_status find_by_its_address(void *context, const char *type, uint64_t id, void **handle) {
    (void)context;
    (void)type;
    *handle = (void *)(uintptr_t)id;
    return WEIVEL_STATUS_OK;
}

static weivel_standard_wire_handles ids_as_addresses(void) {
    weivel_standard_wire_handles handles = WEIVEL_INIT(weivel_standard_wire_handles);
    handles.identify = identify_as_its_address;
    handles.find = find_by_its_address;
    return handles;
}

/** Writes one frame: its header, the entry index unless `without_entry`, then `part`. */
static int sends_a_frame(weivel_standard_wire_connection *connection, uint32_t kind, uint64_t call, uint32_t operation,
                         int without_entry, uint32_t entry, const uint8_t *part, size_t part_length) {
    uint8_t frame[4096];
    size_t length = WEIVEL_STANDARD_WIRE_HEADER_SIZE;
    memset(frame, 0, sizeof frame);
    put_u32(frame + 4, kind);
    put_u32(frame + 8, (uint32_t)call);
    put_u32(frame + 12, (uint32_t)(call >> 32));
    put_u32(frame + 16, operation);
    if (!without_entry) {
        put_u32(frame + length, entry);
        length += 4;
    }
    if (part_length > 0) {
        memcpy(frame + length, part, part_length);
        length += part_length;
    }
    put_u32(frame, (uint32_t)(length - 4));
    return weivel_standard_wire_write_frame(connection, frame, length) == WEIVEL_STANDARD_WIRE_DONE;
}

/** Encodes the inputs `arguments` of the operation `name` and writes them to entry 0 as a frame of `kind`. */
static int sends_inputs(weivel_standard_wire_connection *connection, uint32_t kind, uint64_t call, const char *name,
                        void **arguments) {
    weivel_standard_wire_handles handles = ids_as_addresses();
    weivel_standard_wire_buffer part = WEIVEL_INIT(weivel_standard_wire_buffer);
    size_t operation = operation_named(name);
    int sent = weivel_standard_wire_encode(relay_wire, operation, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &handles,
                                           NULL, &part, NULL) == WEIVEL_STATUS_OK &&
               sends_a_frame(connection, kind, call, (uint32_t)operation, 0, 0, part.bytes, part.length);
    weivel_standard_wire_buffer_release(&part);
    return sent;
}

/** Ends a connection's traffic once `millis` have passed, unless told it is done first. */
typedef struct watchdog {
    weivel_standard_wire_connection *connection;
    program_signal *signal;
    int done;
    int64_t deadline;
} watchdog;

static void watches(void *data) {
    watchdog *dog = data;
    program_signal_lock(dog->signal);
    while (!dog->done && program_now_millis() < dog->deadline) {
        program_signal_wait(dog->signal, dog->deadline);
    }
    if (!dog->done) {
        weivel_standard_wire_interrupt(dog->connection);
    }
    program_signal_unlock(dog->signal);
}

/** An answer as the peer read it: its header and its payload's own copy. */
typedef struct read_answer {
    weivel_standard_wire_header header;
    uint8_t payload[4096];
    size_t length;
} read_answer;

/** Reads one frame within `millis`. Answers 1 with it, 0 when the connection ended or nothing came in time. */
static int reads_an_answer(weivel_standard_wire_connection *connection, unsigned millis, read_answer *answer) {
    weivel_standard_wire_buffer frame = WEIVEL_INIT(weivel_standard_wire_buffer);
    const uint8_t *payload = NULL;
    watchdog dog;
    program_thread *watching;
    int read;
    memset(&dog, 0, sizeof dog);
    dog.connection = connection;
    dog.signal = program_signal_make();
    dog.deadline = program_now_millis() + (int64_t)millis;
    watching = program_thread_start(watches, &dog);
    read = weivel_standard_wire_read_frame(connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_DONE;
    program_signal_lock(dog.signal);
    dog.done = 1;
    program_signal_wake(dog.signal);
    program_signal_unlock(dog.signal);
    program_thread_join(watching);
    program_signal_free(dog.signal);
    memset(answer, 0, sizeof *answer);
    answer->header = (weivel_standard_wire_header)WEIVEL_INIT(weivel_standard_wire_header);
    read = read && weivel_standard_wire_frame_parse(frame.bytes, frame.length, &answer->header, &payload,
                                                    &answer->length) == WEIVEL_STATUS_OK;
    if (read && answer->length <= sizeof answer->payload && answer->length > 0) {
        memcpy(answer->payload, payload, answer->length);
    }
    weivel_standard_wire_buffer_release(&frame);
    return read;
}

/** Connects with `secret`, or the test's own for NULL, and reads the list. Answers the connection, or NULL. */
static weivel_standard_wire_connection *connects_as_a_peer(const char *endpoint, const char *secret) {
    weivel_standard_wire_session session = session_of();
    weivel_standard_wire_connection *connection = NULL;
    read_answer list;
    if (secret != NULL) {
        session.secret = (const uint8_t *)secret;
        session.secret_length = strlen(secret);
    }
    if (weivel_standard_wire_connect(endpoint, &session, &connection, NULL) != WEIVEL_STANDARD_WIRE_DONE) {
        return NULL;
    }
    CHECK(reads_an_answer(connection, ANSWER_MILLIS, &list) && list.header.kind == WEIVEL_STANDARD_WIRE_LIST);
    return connection;
}

/** Greets `name` as the call `call`, keeping the answer read. Answers its status, or 1000 when none came. */
static uint32_t greets_reading(weivel_standard_wire_connection *connection, uint64_t call, const char *name,
                               read_answer *answer) {
    void *unused = NULL;
    void *arguments[CROSSING_MOST_INPUTS] = {&name, &unused, &unused, &unused, &unused, &unused};
    if (!sends_inputs(connection, WEIVEL_STANDARD_WIRE_CALL, call, "greet", arguments) ||
        !reads_an_answer(connection, ANSWER_MILLIS, answer)) {
        return 1000;
    }
    return answer->header.call == call ? answer->header.status : 1001;
}

static uint32_t greets(weivel_standard_wire_connection *connection, uint64_t call, const char *name) {
    read_answer answer = {0};
    return greets_reading(connection, call, name, &answer);
}

static int sends_a_count(weivel_standard_wire_connection *connection, uint64_t call, uint64_t from, uint64_t to) {
    void *unused = NULL;
    void *arguments[CROSSING_MOST_INPUTS] = {&from, &to, &unused, &unused, &unused, &unused};
    return sends_inputs(connection, WEIVEL_STANDARD_WIRE_CALL, call, "count", arguments);
}

static int sends_a_ticket(weivel_standard_wire_connection *connection, uint64_t call, const char *operation,
                          uint64_t ticket) {
    void *unused = NULL;
    void *arguments[CROSSING_MOST_INPUTS] = {&ticket, &unused, &unused, &unused, &unused, &unused};
    return sends_inputs(connection, WEIVEL_STANDARD_WIRE_CALL, call, operation, arguments);
}

static int releases_a_run(weivel_standard_wire_connection *connection, uint64_t id) {
    void *run = (void *)(uintptr_t)id;
    void *arguments[1] = {&run};
    return sends_inputs(connection, WEIVEL_STANDARD_WIRE_ONE_WAY, 0, "release_run", arguments);
}

/** The detail of the refusal an answer carries, as the peer decodes it, or "" when it carries none. */
static void detail_of(const read_answer *answer, const char *operation, char *detail, size_t capacity) {
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_standard_service_refusal *refused = &refusal;
    weivel_standard_wire_handles handles = ids_as_addresses();
    void *unused = NULL;
    void *arguments[CROSSING_MOST_INPUTS] = {&unused, &unused, &unused, &unused, &unused, &unused};
    void *storages[CROSSING_MOST_INPUTS] = {NULL};
    size_t index = operation_named(operation);
    const weivel_standard_described_operation *described = &relay_description()->operations[index];
    size_t at;
    detail[0] = '\0';
    arguments[described->parameter_count - 2] = &refused;
    if (weivel_standard_wire_decode(relay_wire, index, WEIVEL_STANDARD_WIRE_REFUSAL, answer->payload, answer->length,
                                    arguments, &handles, NULL, storages, NULL) == WEIVEL_STATUS_OK &&
        refusal.detail != NULL) {
        snprintf(detail, capacity, "%s", refusal.detail);
    }
    weivel_standard_wire_storage_release(refusal.storage);
    for (at = 0; at < CROSSING_MOST_INPUTS; at++) {
        weivel_standard_wire_storage_release(storages[at]);
    }
}

static int count_in_record(const char *run, const char *line) {
    char path[PATH * 2];
    char *record;
    const char *at;
    int count = 0;
    snprintf(path, sizeof path, "%s/record.txt", run);
    record = read_file(path);
    for (at = record; at != NULL && (at = strstr(at, line)) != NULL; at += strlen(line)) {
        count++;
    }
    free(record);
    return count;
}

/** Waits up to the bound for `line` to stand in the run's record. Answers 1 once it does. */
static int waits_for_the_record(const char *run, const char *line) {
    unsigned waited;
    for (waited = 0; waited < BOUND_MILLIS && count_in_record(run, line) == 0; waited += POLL_MILLIS) {
        sleep_millis(POLL_MILLIS);
    }
    return count_in_record(run, line) > 0;
}

/** Starts a program exporting the relay its plugin `alpha` provides as `provide` says, at a fresh endpoint. */
static weivel_c_running_program *starts_an_exporter(char *run, char *endpoint, const char *name, const char *provide) {
    char crossing[PATH * 2];
    make_endpoint(endpoint, PATH);
    make_run(run, name, "alpha", "{\"provides\":[\"stub-host.relay\"]}", provide);
    crossing_member(crossing, sizeof crossing, "exports", "\"capabilities\":[\"stub-host.relay\"],", endpoint);
    write_stub_host_file(run, "alpha", "", crossing);
    return starts(run);
}

/** The moments of a call's answer the export's test seams report, so a peer acts between two of them. */
typedef struct moments {
    program_signal *signal;
    /** 1 while a test watches; the seams are set once, before any program starts, and report only then. */
    int watching;
    int encoded;
    int released;
} moments;

static moments seen;

/** Waits up to the bound for a moment to be reported. Answers 1 once it was. */
static int waits_for(int *moment) {
    int64_t deadline = program_now_millis() + ANSWER_MILLIS;
    int came;
    program_signal_lock(seen.signal);
    while (!*moment && program_now_millis() < deadline) {
        program_signal_wait(seen.signal, deadline);
    }
    came = *moment;
    program_signal_unlock(seen.signal);
    return came;
}

static void reports(int *moment) {
    program_signal_lock(seen.signal);
    if (seen.watching) {
        *moment = 1;
        program_signal_wake(seen.signal);
    }
    program_signal_unlock(seen.signal);
}

/** Between a call's encode and the release of its answer: reports it, then holds until the reader released. */
static void holds_until_the_reader_released(void) {
    int watching;
    program_signal_lock(seen.signal);
    watching = seen.watching;
    program_signal_unlock(seen.signal);
    if (watching) {
        reports(&seen.encoded);
        waits_for(&seen.released);
    }
}

static void reports_the_reader_released(void) {
    reports(&seen.released);
}

static void watches_the_moments(void) {
    program_signal_lock(seen.signal);
    seen.watching = 1;
    seen.encoded = 0;
    seen.released = 0;
    program_signal_unlock(seen.signal);
}

static void stops_watching_the_moments(void) {
    program_signal_lock(seen.signal);
    seen.watching = 0;
    program_signal_unlock(seen.signal);
}

/**
 * A handle the peer releases by its id, predictable as the next one, while the blocking call answering it is between
 * its encode and the release of its answer, is released by the provider once, when that call is done with it.
 */
static void a_handle_released_while_answered_is_released_once(void) {
    char run[PATH];
    char endpoint[PATH];
    weivel_c_running_program *running = starts_an_exporter(run, endpoint, "released-while-answered", "relay-provide\n");
    weivel_standard_wire_connection *connection = connects_as_a_peer(endpoint, NULL);
    read_answer answer = {0};
    watches_the_moments();
    CHECK(connection != NULL && sends_a_count(connection, 1, 5, 9));
    CHECK(waits_for(&seen.encoded));
    CHECK(releases_a_run(connection, 1));
    CHECK(reads_an_answer(connection, ANSWER_MILLIS, &answer) && answer.header.status == WEIVEL_STATUS_OK);
    stops_watching_the_moments();
    CHECK(count_in_record(run, "released run 5 9") == 1);
    CHECK(count_in_record(run, "released a run it does not hold") == 0);
    weivel_standard_wire_connection_close(connection);
    stops(running);
}

/** The same with the connection ending at that moment: the drop and the call release the handle once between them. */
static void a_handle_answered_as_its_connection_drops_is_released_once(void) {
    char run[PATH];
    char endpoint[PATH];
    weivel_c_running_program *running = starts_an_exporter(run, endpoint, "answered-as-it-drops", "relay-provide\n");
    weivel_standard_wire_connection *connection = connects_as_a_peer(endpoint, NULL);
    watches_the_moments();
    CHECK(connection != NULL && sends_a_count(connection, 1, 6, 9));
    CHECK(waits_for(&seen.encoded));
    weivel_standard_wire_connection_close(connection);
    CHECK(waits_for_the_record(run, "released run 6 9"));
    stops_watching_the_moments();
    stops(running);
    CHECK(count_in_record(run, "released run 6 9") == 1);
    CHECK(count_in_record(run, "released a run it does not hold") == 0);
}

/**
 * A provider whose definition's `size` ends before `wait` is never called past it: a call of `wait` is refused by the
 * export itself, saying so, and a greeting is answered without the release it lacks.
 */
static void a_provider_cut_short_is_called_within_its_size(void) {
    char run[PATH];
    char endpoint[PATH];
    char detail[PATH];
    weivel_c_running_program *running = starts_an_exporter(run, endpoint, "cut-short", "relay-provide-cut-short\n");
    weivel_standard_wire_connection *connection = connects_as_a_peer(endpoint, NULL);
    read_answer answer = {0};
    CHECK(connection != NULL && greets(connection, 1, "beta") == WEIVEL_STATUS_OK);
    CHECK(sends_a_ticket(connection, 2, "wait", 3) && reads_an_answer(connection, ANSWER_MILLIS, &answer));
    CHECK(answer.header.status == WEIVEL_STATUS_REFUSED);
    detail_of(&answer, "wait", detail, sizeof detail);
    check_text(detail, "the provider's definition does not offer this operation within its size", "the refusal");
    weivel_standard_wire_connection_close(connection);
    stops(running);
    CHECK(count_in_record(run, "called past the size") == 0);
}

/** A provider whose plugin is released mid-run is served no more: the export refuses the call, saying why. */
static void a_provider_released_mid_run_is_called_no_more(void) {
    char run[PATH];
    char endpoint[PATH];
    char detail[PATH];
    weivel_c_running_program *running = starts_an_exporter(run, endpoint, "released-mid-run", "relay-provide\n");
    weivel_standard_wire_connection *connection = connects_as_a_peer(endpoint, NULL);
    read_answer answer = {0};
    CHECK(connection != NULL && greets(connection, 1, "beta") == WEIVEL_STATUS_OK);
    CHECK(weivel_c_testing_release_plugin(running, "alpha") == WEIVEL_C_STATUS_OK);
    CHECK(greets_reading(connection, 2, "beta", &answer) == WEIVEL_STATUS_REFUSED);
    detail_of(&answer, "greet", detail, sizeof detail);
    check_text(detail, "the plugin providing this capability no longer provides it", "the refusal");
    weivel_standard_wire_connection_close(connection);
    stops(running);
}

/** How many calls the C plugin's relay took after its plugin was deactivated, read from that very copy. */
static unsigned relay_calls_after_stop(const char *run, void **plugin) {
    char path[PATH * 2];
    unsigned (*count)(void) = NULL;
    void *symbol = NULL;
    snprintf(path, sizeof path, "%s/alpha/" ENTRY_FILE, run);
#if defined(_WIN32)
    if (*plugin == NULL) {
        *plugin = LoadLibraryA(path);
    }
    symbol = *plugin == NULL ? NULL : (void *)GetProcAddress((HMODULE)*plugin, "host_plugin_relay_calls_after_stop");
#else
    if (*plugin == NULL) {
        *plugin = dlopen(path, RTLD_NOW);
    }
    symbol = *plugin == NULL ? NULL : dlsym(*plugin, "host_plugin_relay_calls_after_stop");
#endif
    memcpy(&count, &symbol, sizeof count);
    return count == NULL ? 1000u : count();
}

/**
 * Calls in flight as the run stops are answered without calling the provider again: each wait its plugin's deactivate
 * ends returns a refusal the deactivate owns, which the export drops without the provider's release.
 */
static void a_provider_deactivated_with_calls_in_flight_is_called_no_more(void) {
    char run[PATH];
    char endpoint[PATH];
    void *plugin = NULL;
    weivel_c_running_program *running = starts_an_exporter(run, endpoint, "deactivated-in-flight", "relay-provide\n");
    weivel_standard_wire_connection *connection = connects_as_a_peer(endpoint, NULL);
    uint64_t ticket;
    CHECK(relay_calls_after_stop(run, &plugin) == 0);
    for (ticket = 1; ticket <= 3; ticket++) {
        CHECK(connection != NULL && sends_a_ticket(connection, ticket, "wait", ticket));
    }
    CHECK(waits_for_the_record(run, "waiting 3"));
    CHECK(waits_for_the_record(run, "waiting 1") && waits_for_the_record(run, "waiting 2"));
    stops(running);
    CHECK(relay_calls_after_stop(run, &plugin) == 0);
    weivel_standard_wire_connection_close(connection);
}

/**
 * Blocking calls past SERVED_MOST_BLOCKING_PER_CONNECTION in flight on one connection are refused at once, saying why,
 * rather than each taking a thread.
 */
static void blocking_calls_past_their_bound_are_refused(void) {
    char run[PATH];
    char endpoint[PATH];
    char detail[PATH];
    weivel_c_running_program *running = starts_an_exporter(run, endpoint, "past-the-bound", "relay-provide\n");
    weivel_standard_wire_connection *connection = connects_as_a_peer(endpoint, NULL);
    read_answer answer = {0};
    uint64_t call;
    int refused = 0;
    for (call = 1; call <= SERVED_MOST_BLOCKING_PER_CONNECTION + CALLS_PAST_THE_BOUND; call++) {
        CHECK(connection != NULL && sends_a_ticket(connection, call, "wait", call));
    }
    while (refused < CALLS_PAST_THE_BOUND && reads_an_answer(connection, ANSWER_MILLIS, &answer)) {
        CHECK(answer.header.status == WEIVEL_STATUS_REFUSED &&
              answer.header.call > SERVED_MOST_BLOCKING_PER_CONNECTION);
        detail_of(&answer, "wait", detail, sizeof detail);
        check_text(detail, "too many blocking calls are in flight in the program providing this capability",
                   "the refusal");
        refused++;
    }
    CHECK(refused == CALLS_PAST_THE_BOUND);
    stops(running);
    weivel_standard_wire_connection_close(connection);
}

/** A peer without the export's secret is refused at the handshake, and the export says so. */
static void a_peer_without_the_secret_is_refused_and_logged(void) {
    char run[PATH];
    char endpoint[PATH];
    weivel_c_running_program *running;
    forget_the_log();
    running = starts_an_exporter(run, endpoint, "without-the-secret", "relay-provide\n");
    CHECK(connects_as_a_peer(endpoint, "a-secret-the-export-does-not-hold-at-all") == NULL);
    stops(running);
    CHECK(was_logged("refused a connection"));
}

/** Whether the export ended the connection after `frame` was written, rather than answering it. */
static int ends_the_connection_on(const char *endpoint, uint32_t kind, uint32_t operation, int without_entry,
                                  uint32_t entry) {
    weivel_standard_wire_connection *connection = connects_as_a_peer(endpoint, NULL);
    read_answer answer = {0};
    int ended;
    if (connection == NULL) {
        return 0;
    }
    sends_a_frame(connection, kind, 2, operation, without_entry, entry, NULL, 0);
    ended = !reads_an_answer(connection, ANSWER_MILLIS, &answer);
    weivel_standard_wire_connection_close(connection);
    return ended;
}

/** A frame the export cannot take ends its connection, as the standard's docs/wire.md says; an unknown id does not. */
static void frames_the_export_cannot_take_end_the_connection(void) {
    char run[PATH];
    char endpoint[PATH];
    weivel_c_running_program *running = starts_an_exporter(run, endpoint, "frames-it-cannot-take", "relay-provide\n");
    weivel_standard_wire_connection *connection;
    CHECK(ends_the_connection_on(endpoint, WEIVEL_STANDARD_WIRE_CALL, (uint32_t)operation_named("greet"), 0, 7));
    CHECK(ends_the_connection_on(endpoint, WEIVEL_STANDARD_WIRE_CALL, 99, 0, 0));
    CHECK(ends_the_connection_on(endpoint, WEIVEL_STANDARD_WIRE_ONE_WAY, (uint32_t)operation_named("greet"), 0, 0));
    CHECK(ends_the_connection_on(endpoint, WEIVEL_STANDARD_WIRE_CALL, (uint32_t)operation_named("release_run"), 0, 0));
    CHECK(ends_the_connection_on(endpoint, WEIVEL_STANDARD_WIRE_ANSWER, 0, 0, 0));
    CHECK(ends_the_connection_on(endpoint, WEIVEL_STANDARD_WIRE_CALL, (uint32_t)operation_named("greet"), 1, 0));
    connection = connects_as_a_peer(endpoint, NULL);
    CHECK(connection != NULL && releases_a_run(connection, 42) && greets(connection, 3, "beta") == WEIVEL_STATUS_OK);
    weivel_standard_wire_connection_close(connection);
    stops(running);
}

int main(int argument_count, char **arguments) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    if (argument_count != 6) {
        fprintf(stderr, "usage: peer_test <core-library> <stub-host-library> <host-plugin-library> <run-directory> "
                        "<kit-stub-host-directory>\n");
        return 2;
    }
    core_path = arguments[1];
    stub_host_path = arguments[2];
    plugin_path = arguments[3];
    runs_path = arguments[4];
    kit_stub_host_directory = arguments[5];
    logged_lock = program_signal_make();
    seen.signal = program_signal_make();
    CHECK(logged_lock != NULL && seen.signal != NULL && relay_description() != NULL);
    CHECK(weivel_standard_wire_contract_make(relay_description(), &relay_wire, &refusal) == WEIVEL_STATUS_OK);
    weivel_c_testing_between_encode_and_release = holds_until_the_reader_released;
    weivel_c_testing_after_a_reader_release = reports_the_reader_released;
    a_handle_released_while_answered_is_released_once();
    a_handle_answered_as_its_connection_drops_is_released_once();
    a_provider_cut_short_is_called_within_its_size();
    a_provider_released_mid_run_is_called_no_more();
    a_provider_deactivated_with_calls_in_flight_is_called_no_more();
    blocking_calls_past_their_bound_are_refused();
    a_peer_without_the_secret_is_refused_and_logged();
    frames_the_export_cannot_take_end_the_connection();
    weivel_standard_wire_contract_release(relay_wire);
    program_signal_free(seen.signal);
    program_signal_free(logged_lock);
    return check_summary("peer");
}
