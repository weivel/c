/**
 * @file
 * The program's export and import beside the kit's `host/wire/` vectors, for what no second program of the kit can
 * show: an import refusing an export list of another wire version, and an export refusing a capability whose contract
 * the wire cannot carry, each against a stand-in for the other program made here with the standard's transport.
 *
 * @implNote MSVC calls the standard `fopen` unsafe unless told not to before any header is read, and strict C11 declares
 * `mkdtemp` and `nanosleep` only with _POSIX_C_SOURCE.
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
#include <unistd.h>
#endif

#include <weivel/c/program.h>
#include <weivel/wire.h>
#include <weivel/wire_endpoint.h>

#include "check.h"
#include "../../src/program/program.h"

#if defined(_WIN32)
#define ENTRY_FILE "entry.dll"
#else
#define ENTRY_FILE "entry.so"
#endif

#define PATH 1024
#define TEXT_CAPACITY 16384
#define BOUND_MILLIS 30000
#define POLL_MILLIS 10
#define SECRET "the-crossing-test-secret-of-thirty-two-bytes"

static const char *core_path;
static const char *stub_host_path;
static const char *plugin_path;
static const char *runs_path;
static const char *kit_stub_host_directory;
static unsigned run_count;
static void *stub_host;

static program_signal *logged_lock;
static char logged[TEXT_CAPACITY];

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
    char *read = calloc(1, TEXT_CAPACITY);
    if (file != NULL && read != NULL) {
        size_t length = fread(read, 1, TEXT_CAPACITY - 1, file);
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

/** Keeps the stub host loaded for the life of the test, as program_test does, and answers its symbol `name`. */
static void *stub_host_symbol(const char *name) {
#if defined(_WIN32)
    if (stub_host == NULL) {
        stub_host = LoadLibraryA(stub_host_path);
    }
    return stub_host == NULL ? NULL : (void *)GetProcAddress((HMODULE)stub_host, name);
#else
    if (stub_host == NULL) {
        stub_host = dlopen(stub_host_path, RTLD_NOW);
    }
    return stub_host == NULL ? NULL : dlsym(stub_host, name);
#endif
}

static const weivel_standard_description *relay_description(void) {
    const weivel_standard_description *(*answer)(void) = NULL;
    void *symbol = stub_host_symbol("stub_host_relay_description");
    memcpy(&answer, &symbol, sizeof answer);
    return answer == NULL ? NULL : answer();
}

static weivel_c_status capture(void *data, const weivel_c_log_record *record) {
    size_t used;
    (void)data;
    program_signal_lock(logged_lock);
    used = strlen(logged);
    snprintf(logged + used, sizeof logged - used, "%s\n", record->text);
    program_signal_unlock(logged_lock);
    return WEIVEL_C_STATUS_OK;
}

static int was_logged(const char *text) {
    int found;
    program_signal_lock(logged_lock);
    found = strstr(logged, text) != NULL;
    program_signal_unlock(logged_lock);
    return found;
}

/** An endpoint of this platform, fresh for each call: a local pipe name, or a socket in a directory of the user's. */
static void make_endpoint(char *endpoint, size_t capacity) {
#if defined(_WIN32)
    snprintf(endpoint, capacity, "\\\\.\\pipe\\weivel-crossing-test-%lu-%u", (unsigned long)GetCurrentProcessId(),
             ++run_count);
#else
    char directory[] = "/tmp/weivel-crossing-XXXXXX";
    CHECK(mkdtemp(directory) != NULL);
    snprintf(endpoint, capacity, "%s/e", directory);
#endif
}

/** Appends `text` as a JSON string, escaping what a path on Windows holds. */
static void append_quoted(char *json, size_t capacity, const char *text) {
    size_t used = strlen(json);
    snprintf(json + used, capacity - used, "\"");
    for (; *text != '\0'; text++) {
        used = strlen(json);
        snprintf(json + used, capacity - used, *text == '\\' || *text == '"' ? "\\%c" : "%c", *text);
    }
    used = strlen(json);
    snprintf(json + used, capacity - used, "\"");
}

/** Lays out a run directory with one plugin, a copy of the C plugin, of `name`, its steps and manifest. */
static void make_run(char *run, const char *name, const char *plugin, const char *capabilities, const char *steps) {
    char path[PATH * 2];
    char text[PATH * 2];
    snprintf(run, PATH, "%s/%s-%u", runs_path, name, ++run_count);
    make_directory(run);
    snprintf(path, sizeof path, "%s/%s", run, plugin);
    make_directory(path);
    snprintf(path, sizeof path, "%s/%s/" ENTRY_FILE, run, plugin);
    copy_file(plugin_path, path);
    snprintf(path, sizeof path, "%s/%s/" ENTRY_FILE ".steps", run, plugin);
    snprintf(text, sizeof text, "directory %s\n%s", run, steps);
    write_file(path, text, strlen(text));
    snprintf(path, sizeof path, "%s/%s/manifest.json", run, plugin);
    snprintf(text, sizeof text,
             "{\"api\":1,\"importName\":\"%s\",\"language\":\"c\",\"entry\":\"" ENTRY_FILE
             "\",\"services\":{\"consumes\":[\"weivel.log\"]},\"capabilities\":%s}",
             plugin, capabilities);
    write_file(path, text, strlen(text));
}

/** Writes the run's `stub-host.json`: serve mode, the relay's contract and `more` libraries, one plugin, `crossing`. */
static void write_stub_host_file(const char *run, const char *plugin, const char *more_libraries,
                                 const char *crossing) {
    char path[PATH * 2];
    char json[TEXT_CAPACITY];
    char declaration[PATH * 2];
    snprintf(declaration, sizeof declaration, "%s/library-publishes-the-relay.json", kit_stub_host_directory);
    snprintf(json, sizeof json, "{\"mode\":\"serve\",\"libraries\":[{\"binary\":");
    append_quoted(json, sizeof json, stub_host_path);
    snprintf(json + strlen(json), sizeof json - strlen(json), ",\"declaration\":");
    append_quoted(json, sizeof json, declaration);
    snprintf(json + strlen(json), sizeof json - strlen(json),
             "}%s],\"plugins\":[{\"name\":\"%s\",\"directory\":\"%s\",\"manifest\":\"%s/manifest.json\","
             "\"entry\":\"%s/" ENTRY_FILE "\",\"scope\":true}],%s}",
             more_libraries, plugin, plugin, plugin, plugin, crossing);
    snprintf(path, sizeof path, "%s/stub-host.json", run);
    write_file(path, json, strlen(json));
}

/** The `exports` or `imports` member of one crossing at `endpoint`, with the test's secret. */
static void crossing_member(char *crossing, size_t capacity, const char *key, const char *capabilities,
                            const char *endpoint) {
    snprintf(crossing, capacity, "\"%s\":[{%s\"endpoint\":", key, capabilities);
    append_quoted(crossing, capacity, endpoint);
    snprintf(crossing + strlen(crossing), capacity - strlen(crossing), ",\"secret\":\"" SECRET "\"}]");
}

static int record_holds(const char *run, const char *line) {
    char path[PATH * 2];
    char *record;
    int holds;
    snprintf(path, sizeof path, "%s/record.txt", run);
    record = read_file(path);
    holds = record != NULL && strstr(record, line) != NULL;
    free(record);
    return holds;
}

static weivel_c_running_program *starts(const char *run) {
    const char *arguments[1];
    weivel_c_program_options options = WEIVEL_INIT(weivel_c_program_options);
    weivel_c_running_program *running = NULL;
    unsigned waited;
    arguments[0] = run;
    options.host_library = stub_host_path;
    options.core_library = core_path;
    options.arguments = arguments;
    options.argument_count = 1;
    options.log.write = capture;
    CHECK(weivel_c_program_start(&options, &running) == WEIVEL_C_STATUS_OK);
    for (waited = 0; waited < BOUND_MILLIS && !record_holds(run, "tick 1 first\n"); waited += POLL_MILLIS) {
        sleep_millis(POLL_MILLIS);
    }
    CHECK(record_holds(run, "tick 1 first\n"));
    return running;
}

static void stops(weivel_c_running_program *running) {
    uint32_t exit_code = 1;
    CHECK(weivel_c_running_program_stop(running) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_running_program_wait(running, &exit_code) == WEIVEL_C_STATUS_OK);
    CHECK(exit_code == 0);
    CHECK(weivel_c_running_program_free(running) == WEIVEL_C_STATUS_OK);
}

static weivel_standard_wire_session session_of(void) {
    weivel_standard_wire_session session = WEIVEL_INIT(weivel_standard_wire_session);
    session.secret = (const uint8_t *)SECRET;
    session.secret_length = sizeof SECRET - 1;
    return session;
}

static void put_u32(uint8_t *at, uint32_t value) {
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
    at[2] = (uint8_t)(value >> 16);
    at[3] = (uint8_t)(value >> 24);
}

static size_t put_text(uint8_t *at, const char *text) {
    size_t length = strlen(text);
    put_u32(at, (uint32_t)length);
    memcpy(at + 4, text, length);
    return 4 + length;
}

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
    program_signal_free(logged_lock);
    return check_summary("crossing");
}
