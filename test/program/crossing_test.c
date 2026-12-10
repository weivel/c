/**
 * @file
 * The program's import beside the kit's `host/wire/` vectors, for what no second program of the kit can show, each
 * against a stand-in for the exporting program made here with the standard's transport: a list of another wire version,
 * a list that never comes, a list followed at once by the connection's end, and a secret the export does not hold; and
 * an export refusing a capability whose contract the wire cannot carry.
 */

#include "crossing_world.h"

/** A program standing in for an exporter: it lists the relay under `version`, and ends the connection at any call. */
typedef struct stand_in_exporter {
    weivel_standard_wire_listener *listener;
    uint32_t version;
    program_thread *thread;
} stand_in_exporter;

/** The list frame of one entry, the relay `alpha` provides, its fingerprint the relay contract's own. */
static size_t list_frame(uint8_t *frame, uint32_t version) {
    size_t length = WEIVEL_STANDARD_WIRE_HEADER_SIZE;
    memset(frame, 0, WEIVEL_STANDARD_WIRE_HEADER_SIZE);
    put_u32(frame + 4, WEIVEL_STANDARD_WIRE_LIST);
    put_u32(frame + length, version);
    put_u32(frame + length + 4, 1);
    length += 8;
    length += put_text(frame + length, "stub-host.relay");
    length += put_text(frame + length, "alpha");
    length += put_text(frame + length, "alpha");
    CHECK(weivel_standard_wire_fingerprint(relay_description(), frame + length, NULL) == WEIVEL_STATUS_OK);
    length += WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES;
    put_u32(frame, (uint32_t)(length - 4));
    return length;
}

static void serves_a_list(void *data) {
    stand_in_exporter *exporter = data;
    weivel_standard_wire_session session = session_of();
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_buffer read = WEIVEL_INIT(weivel_standard_wire_buffer);
    uint8_t frame[256];
    size_t length;
    if (weivel_standard_wire_accept(exporter->listener, &connection, NULL) != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_listener_close(exporter->listener);
        return;
    }
    if (weivel_standard_wire_handshake(connection, &session, NULL) == WEIVEL_STANDARD_WIRE_DONE) {
        length = list_frame(frame, exporter->version);
        CHECK(weivel_standard_wire_write_frame(connection, frame, length) == WEIVEL_STANDARD_WIRE_DONE);
        weivel_standard_wire_read_frame(connection, NULL, &read);
    }
    weivel_standard_wire_buffer_release(&read);
    weivel_standard_wire_connection_close(connection);
    weivel_standard_wire_listener_close(exporter->listener);
}

/**
 * An import refuses an export list of another wire version with a reason, and stands no mirror for it, so its plugin
 * finds the relay absent rather than calling a program whose bytes it would misread.
 */
static void an_import_refuses_an_export_list_of_another_wire_version(void) {
    stand_in_exporter exporter;
    weivel_c_running_program *running;
    char run[PATH];
    char endpoint[PATH];
    char crossing[PATH * 2];
    char reason[PATH];
    make_endpoint(endpoint, sizeof endpoint);
    memset(&exporter, 0, sizeof exporter);
    exporter.version = WEIVEL_STANDARD_WIRE_VERSION + 1;
    CHECK(weivel_standard_wire_listen(endpoint, &exporter.listener, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_listener_retain(exporter.listener);
    exporter.thread = program_thread_start(serves_a_list, &exporter);
    make_run(run, "another-wire-version", "beta", "{\"consumes\":[\"stub-host.relay\"]}", "step greet beta\n");
    crossing_member(crossing, sizeof crossing, "imports", "", endpoint);
    write_stub_host_file(run, "beta", "", crossing);
    running = starts(run);
    stops(running);
    weivel_standard_wire_listener_interrupt(exporter.listener);
    program_thread_join(exporter.thread);
    weivel_standard_wire_listener_close(exporter.listener);
    CHECK(record_holds(run, "log beta info \"relay absent\"\n"));
    snprintf(reason, sizeof reason, "speaks wire version %u, and this one %u", (unsigned)exporter.version,
             (unsigned)WEIVEL_STANDARD_WIRE_VERSION);
    CHECK(was_logged(reason));
}

/** Reads the list the export wrote first, as a program importing from it would. */
static void reads_the_list(const char *endpoint, char *entries, size_t capacity) {
    weivel_standard_wire_session session = session_of();
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_buffer frame = WEIVEL_INIT(weivel_standard_wire_buffer);
    weivel_standard_wire_header header = WEIVEL_INIT(weivel_standard_wire_header);
    const uint8_t *payload = NULL;
    size_t payload_length = 0;
    size_t at = 8;
    uint32_t count;
    uint32_t entry;
    entries[0] = '\0';
    CHECK(weivel_standard_wire_connect(endpoint, &session, &connection, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(weivel_standard_wire_read_frame(connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(weivel_standard_wire_frame_parse(frame.bytes, frame.length, &header, &payload, &payload_length) ==
          WEIVEL_STATUS_OK);
    CHECK(header.kind == WEIVEL_STANDARD_WIRE_LIST && payload_length >= 8);
    count = payload == NULL ? 0 : (uint32_t)payload[4] | (uint32_t)payload[5] << 8;
    for (entry = 0; entry < count; entry++) {
        int text;
        for (text = 0; text < 3 && at + 4 <= payload_length; text++) {
            uint32_t length = (uint32_t)payload[at] | (uint32_t)payload[at + 1] << 8;
            snprintf(entries + strlen(entries), capacity - strlen(entries), "%.*s%s", (int)length,
                     (const char *)payload + at + 4, text == 2 ? "\n" : " ");
            at += 4 + length;
        }
        at += WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES;
    }
    weivel_standard_wire_buffer_release(&frame);
    weivel_standard_wire_connection_close(connection);
}

/**
 * An export refuses, with a reason, a capability whose contract reaches what never crosses, here the scope's
 * definitions, and still serves the capability beside it, listing it with its provider's import name and identity.
 */
static void an_export_refuses_a_capability_whose_contract_cannot_cross(void) {
    weivel_c_running_program *running;
    char run[PATH];
    char endpoint[PATH];
    char crossing[PATH * 2];
    char path[PATH * 2];
    char library[PATH * 2];
    char entries[PATH];
    static const char scopes_declaration[] =
        "{\"importName\":\"scopes-contract\",\"version\":\"1.0.0\",\"contracts\":[{\"capability\":"
        "\"stub-host.scopes\",\"description\":\"stub_host_scopes_description\"}]}";
    make_endpoint(endpoint, sizeof endpoint);
    make_run(run, "a-contract-that-cannot-cross", "alpha", "{\"provides\":[\"stub-host.relay\"]}", "relay-provide\n");
    snprintf(path, sizeof path, "%s/scopes.json", run);
    write_file(path, scopes_declaration, sizeof scopes_declaration - 1);
    snprintf(library, sizeof library, ",{\"binary\":");
    append_quoted(library, sizeof library, stub_host_path);
    snprintf(library + strlen(library), sizeof library - strlen(library), ",\"declaration\":\"scopes.json\"}");
    crossing_member(crossing, sizeof crossing, "exports",
                    "\"capabilities\":[\"stub-host.scopes\",\"stub-host.relay\"],", endpoint);
    write_stub_host_file(run, "alpha", library, crossing);
    running = starts(run);
    reads_the_list(endpoint, entries, sizeof entries);
    stops(running);
    check_text(entries, "stub-host.relay alpha alpha\n", "the export list");
    CHECK(was_logged("cannot serve stub-host.scopes: the wire refuses its contract"));
}

/** A stand-in exporter that handshakes and then lists nothing, until told to leave or 15 seconds have passed. */
typedef struct silent_exporter {
    weivel_standard_wire_listener *listener;
    program_signal *signal;
    int leave;
    program_thread *thread;
} silent_exporter;

#define SILENT_EXPORTER_MILLIS 15000

static void handshakes_and_lists_nothing(void *data) {
    silent_exporter *exporter = data;
    weivel_standard_wire_session session = session_of();
    weivel_standard_wire_connection *connection = NULL;
    int64_t deadline = program_now_millis() + SILENT_EXPORTER_MILLIS;
    if (weivel_standard_wire_accept(exporter->listener, &connection, NULL) == WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_handshake(connection, &session, NULL);
        program_signal_lock(exporter->signal);
        while (!exporter->leave && program_now_millis() < deadline) {
            program_signal_wait(exporter->signal, deadline);
        }
        program_signal_unlock(exporter->signal);
        weivel_standard_wire_connection_close(connection);
    }
    weivel_standard_wire_listener_close(exporter->listener);
}

/**
 * An import waits for a list no longer than its deadline, so an exporter that handshakes and never lists, or two
 * programs importing from each other, each listing only after its own imports, never hold a run up past it: the run
 * goes on without the import, saying why.
 */
static void an_import_waits_for_a_list_no_longer_than_its_deadline(void) {
    silent_exporter exporter;
    weivel_c_running_program *running;
    char run[PATH];
    char endpoint[PATH];
    char crossing[PATH * 2];
    int64_t began;
    int64_t took;
    forget_the_log();
    make_endpoint(endpoint, sizeof endpoint);
    memset(&exporter, 0, sizeof exporter);
    exporter.signal = program_signal_make();
    CHECK(weivel_standard_wire_listen(endpoint, &exporter.listener, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_listener_retain(exporter.listener);
    exporter.thread = program_thread_start(handshakes_and_lists_nothing, &exporter);
    make_run(run, "never-lists", "beta", "{\"consumes\":[\"stub-host.relay\"]}", "step greet beta\n");
    crossing_member(crossing, sizeof crossing, "imports", "", endpoint);
    write_stub_host_file(run, "beta", "", crossing);
    began = program_now_millis();
    running = starts(run);
    took = program_now_millis() - began;
    stops(running);
    program_signal_lock(exporter.signal);
    exporter.leave = 1;
    program_signal_wake(exporter.signal);
    program_signal_unlock(exporter.signal);
    weivel_standard_wire_listener_interrupt(exporter.listener);
    program_thread_join(exporter.thread);
    weivel_standard_wire_listener_close(exporter.listener);
    program_signal_free(exporter.signal);
    CHECK(took < WEIVEL_STANDARD_WIRE_HANDSHAKE_DEADLINE + 3000);
    CHECK(record_holds(run, "log beta info \"relay absent\"\n"));
    CHECK(was_logged("it listed nothing within 5000 milliseconds"));
}

/** Holds the import between its list and its mirrors until it has read its connection ended, within the bound. */
static void holds_until_the_end_was_read(program_signal *signal, const uint32_t *ended) {
    int64_t deadline = program_now_millis() + BOUND_MILLIS;
    program_signal_lock(signal);
    while (!*ended && program_now_millis() < deadline) {
        program_signal_wait(signal, program_now_millis() + POLL_MILLIS);
    }
    program_signal_unlock(signal);
}

/** A stand-in exporter that writes the list and closes at once. */
static void lists_then_leaves(void *data) {
    stand_in_exporter *exporter = data;
    weivel_standard_wire_session session = session_of();
    weivel_standard_wire_connection *connection = NULL;
    uint8_t frame[256];
    size_t length;
    if (weivel_standard_wire_accept(exporter->listener, &connection, NULL) == WEIVEL_STANDARD_WIRE_DONE) {
        if (weivel_standard_wire_handshake(connection, &session, NULL) == WEIVEL_STANDARD_WIRE_DONE) {
            length = list_frame(frame, exporter->version);
            weivel_standard_wire_write_frame(connection, frame, length);
        }
        weivel_standard_wire_connection_close(connection);
    }
    weivel_standard_wire_listener_close(exporter->listener);
}

/**
 * An export ending its connection right after its list leaves no mirror standing, whenever the end is read: the import
 * stands none once its connection ended, and releases each it stood before the plan's plugins are activated.
 */
static void a_list_followed_by_the_end_leaves_no_mirror(void) {
    stand_in_exporter exporter;
    weivel_c_running_program *running;
    char run[PATH];
    char endpoint[PATH];
    char crossing[PATH * 2];
    make_endpoint(endpoint, sizeof endpoint);
    memset(&exporter, 0, sizeof exporter);
    exporter.version = WEIVEL_STANDARD_WIRE_VERSION;
    CHECK(weivel_standard_wire_listen(endpoint, &exporter.listener, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_listener_retain(exporter.listener);
    exporter.thread = program_thread_start(lists_then_leaves, &exporter);
    make_run(run, "lists-then-leaves", "beta", "{\"consumes\":[\"stub-host.relay\"]}", "step greet beta\n");
    crossing_member(crossing, sizeof crossing, "imports", "", endpoint);
    write_stub_host_file(run, "beta", "", crossing);
    weivel_c_testing_before_mirrors = holds_until_the_end_was_read;
    running = starts(run);
    weivel_c_testing_before_mirrors = NULL;
    stops(running);
    program_thread_join(exporter.thread);
    weivel_standard_wire_listener_close(exporter.listener);
    CHECK(record_holds(run, "log beta info \"relay absent\"\n"));
}

/** An import whose secret the export does not hold is refused at the handshake, says so, and stands no mirror. */
static void an_import_with_another_secret_is_refused_and_says_so(void) {
    stand_in_exporter exporter;
    weivel_c_running_program *running;
    char run[PATH];
    char endpoint[PATH];
    char crossing[PATH * 2];
    forget_the_log();
    make_endpoint(endpoint, sizeof endpoint);
    memset(&exporter, 0, sizeof exporter);
    exporter.version = WEIVEL_STANDARD_WIRE_VERSION;
    CHECK(weivel_standard_wire_listen(endpoint, &exporter.listener, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_listener_retain(exporter.listener);
    exporter.thread = program_thread_start(serves_a_list, &exporter);
    make_run(run, "another-secret", "beta", "{\"consumes\":[\"stub-host.relay\"]}", "step greet beta\n");
    snprintf(crossing, sizeof crossing, "\"imports\":[{\"endpoint\":");
    append_quoted(crossing, sizeof crossing, endpoint);
    snprintf(crossing + strlen(crossing), sizeof crossing - strlen(crossing),
             ",\"secret\":\"a-secret-the-export-does-not-hold-at-all\"}]");
    write_stub_host_file(run, "beta", "", crossing);
    running = starts(run);
    stops(running);
    weivel_standard_wire_listener_interrupt(exporter.listener);
    program_thread_join(exporter.thread);
    weivel_standard_wire_listener_close(exporter.listener);
    CHECK(record_holds(run, "log beta info \"relay absent\"\n"));
    CHECK(was_logged("The import from"));
    CHECK(was_logged("was refused"));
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
    CHECK(logged_lock != NULL && relay_description() != NULL);
    an_import_refuses_an_export_list_of_another_wire_version();
    an_export_refuses_a_capability_whose_contract_cannot_cross();
    an_import_waits_for_a_list_no_longer_than_its_deadline();
    a_list_followed_by_the_end_leaves_no_mirror();
    an_import_with_another_secret_is_refused_and_says_so();
    program_signal_free(logged_lock);
    return check_summary("crossing");
}
