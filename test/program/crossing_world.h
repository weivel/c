#ifndef WEIVEL_C_TEST_PROGRAM_CROSSING_WORLD_H
#define WEIVEL_C_TEST_PROGRAM_CROSSING_WORLD_H

/**
 * @file
 * What the tests of the program's export and import share: the paths they are handed, a run directory with one plugin
 * of the suite's C plugin, a stub-host file naming an export or an import, a program started and stopped in process,
 * its log captured, and the session both sides of a connection hold.
 *
 * @implNote MSVC calls the standard `fopen` unsafe unless told not to before any header is read, and strict C11
 * declares `mkdtemp` and `nanosleep` only with _POSIX_C_SOURCE, and Apple's headers hide `mkdtemp` under it without _DARWIN_C_SOURCE, so a test includes this before any other header.
 */

#define _CRT_SECURE_NO_WARNINGS
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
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

#include "../../src/program/program.h"
#include "check.h"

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

static inline void sleep_millis(unsigned millis) {
#if defined(_WIN32)
    Sleep(millis);
#else
    struct timespec wait;
    wait.tv_sec = (time_t)(millis / 1000);
    wait.tv_nsec = (long)(millis % 1000) * 1000000L;
    nanosleep(&wait, NULL);
#endif
}

static inline void make_directory(const char *path) {
#if defined(_WIN32)
    CreateDirectoryA(path, NULL);
#else
    mkdir(path, 0777);
#endif
}

static inline void write_file(const char *path, const char *text, size_t length) {
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    if (file != NULL) {
        CHECK(fwrite(text, 1, length, file) == length);
        fclose(file);
    }
}

static inline char *read_file(const char *path) {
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

static inline void copy_file(const char *from, const char *to) {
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
static inline void *stub_host_symbol(const char *name) {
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

static inline const weivel_standard_description *relay_description(void) {
    const weivel_standard_description *(*answer)(void) = NULL;
    void *symbol = stub_host_symbol("stub_host_relay_description");
    memcpy(&answer, &symbol, sizeof answer);
    return answer == NULL ? NULL : answer();
}

static inline weivel_c_status capture(void *data, const weivel_c_log_record *record) {
    size_t used;
    (void)data;
    program_signal_lock(logged_lock);
    used = strlen(logged);
    snprintf(logged + used, sizeof logged - used, "%s\n", record->text);
    program_signal_unlock(logged_lock);
    return WEIVEL_C_STATUS_OK;
}

/** Forgets every line logged so far, so a test reads only what its own runs logged. */
static inline void forget_the_log(void) {
    program_signal_lock(logged_lock);
    logged[0] = '\0';
    program_signal_unlock(logged_lock);
}

static inline int was_logged(const char *text) {
    int found;
    program_signal_lock(logged_lock);
    found = strstr(logged, text) != NULL;
    program_signal_unlock(logged_lock);
    return found;
}

/** An endpoint of this platform, fresh for each call: a local pipe name, or a socket in a directory of the user's. */
static inline void make_endpoint(char *endpoint, size_t capacity) {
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
static inline void append_quoted(char *json, size_t capacity, const char *text) {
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
static inline void make_run(char *run, const char *name, const char *plugin, const char *capabilities,
                            const char *steps) {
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
static inline void write_stub_host_file(const char *run, const char *plugin, const char *more_libraries,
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
static inline void crossing_member(char *crossing, size_t capacity, const char *key, const char *capabilities,
                                   const char *endpoint) {
    snprintf(crossing, capacity, "\"%s\":[{%s\"endpoint\":", key, capabilities);
    append_quoted(crossing, capacity, endpoint);
    snprintf(crossing + strlen(crossing), capacity - strlen(crossing), ",\"secret\":\"" SECRET "\"}]");
}

static inline int record_holds(const char *run, const char *line) {
    char path[PATH * 2];
    char *record;
    int holds;
    snprintf(path, sizeof path, "%s/record.txt", run);
    record = read_file(path);
    holds = record != NULL && strstr(record, line) != NULL;
    free(record);
    return holds;
}

static inline weivel_c_running_program *starts(const char *run) {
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

static inline void stops(weivel_c_running_program *running) {
    uint32_t exit_code = 1;
    CHECK(weivel_c_running_program_stop(running) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_running_program_wait(running, &exit_code) == WEIVEL_C_STATUS_OK);
    CHECK(exit_code == 0);
    CHECK(weivel_c_running_program_free(running) == WEIVEL_C_STATUS_OK);
}

static inline weivel_standard_wire_session session_of(void) {
    weivel_standard_wire_session session = WEIVEL_INIT(weivel_standard_wire_session);
    session.secret = (const uint8_t *)SECRET;
    session.secret_length = sizeof SECRET - 1;
    return session;
}

static inline void put_u32(uint8_t *at, uint32_t value) {
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
    at[2] = (uint8_t)(value >> 16);
    at[3] = (uint8_t)(value >> 24);
}

static inline size_t put_text(uint8_t *at, const char *text) {
    size_t length = strlen(text);
    put_u32(at, (uint32_t)length);
    memcpy(at + 4, text, length);
    return 4 + length;
}

#endif
