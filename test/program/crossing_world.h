#ifndef WEIVEL_C_TEST_PROGRAM_CROSSING_WORLD_H
#define WEIVEL_C_TEST_PROGRAM_CROSSING_WORLD_H

/**
 * @file
 * What the tests of the program's crossing share: the paths they are handed, a run directory with copies of the suite's
 * C plugin, a stub-host file naming an export or an import, a program started and stopped in process on the
 * stub host or a copy of it, its log captured, and the decisions of each run's crossing recorded in order.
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
#define STEPS_CAPACITY 64
#define MOST_RUNS 32

static const char *core_path;
static const char *stub_host_path;
static const char *plugin_path;
static const char *runs_path;
static const char *kit_stub_host_directory;
static unsigned run_count;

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

/**
 * Keeps a binary loaded for the life of the test, so a stub host's last run stays reachable after its program ended, as
 * the suite keeps the stub host and each copy of it.
 */
static inline void hold_binary(const char *path) {
#if defined(_WIN32)
    CHECK(LoadLibraryA(path) != NULL);
#else
    CHECK(dlopen(path, RTLD_NOW) != NULL);
#endif
}

/**
 * Copies the stub host and the `library.json` beside it into the directory `run`, answering the copy's path, so a
 * second program runs on a stub host of its own, as the stub host keeps one run open at a time.
 */
static inline void copy_the_stub_host(const char *run, char *copy, size_t capacity) {
    const char *slash = strrchr(stub_host_path, '/');
    const char *backslash = strrchr(stub_host_path, '\\');
    const char *separator = slash == NULL || (backslash != NULL && backslash > slash) ? backslash : slash;
    int beside = separator == NULL ? 0 : (int)(separator - stub_host_path);
    char from[PATH * 2];
    char to[PATH * 2];
    snprintf(copy, capacity, "%s/%s", run, separator == NULL ? stub_host_path : separator + 1);
    copy_file(stub_host_path, copy);
    snprintf(from, sizeof from, "%.*s/library.json", beside, stub_host_path);
    snprintf(to, sizeof to, "%s/library.json", run);
    copy_file(from, to);
    hold_binary(copy);
}

/** The decisions one run's crossing made, in order, keyed by the run's directory, its log's data. */
typedef struct run_steps {
    const char *run;
    char steps[STEPS_CAPACITY];
} run_steps;

static run_steps steps_of_runs[MOST_RUNS];

static inline void record_step(void *log_data, char step) {
    size_t at;
    size_t length;
    program_signal_lock(logged_lock);
    for (at = 0; at < MOST_RUNS && steps_of_runs[at].run != NULL && steps_of_runs[at].run != log_data; at++) {
    }
    if (at < MOST_RUNS) {
        steps_of_runs[at].run = log_data;
        length = strlen(steps_of_runs[at].steps);
        if (length + 1 < STEPS_CAPACITY) {
            steps_of_runs[at].steps[length] = step;
            steps_of_runs[at].steps[length + 1] = '\0';
        }
    }
    program_signal_unlock(logged_lock);
}

/** Whether the run's crossing made exactly `expected`, in order, so far. */
static inline int steps_are(const char *run, const char *expected) {
    int same = 0;
    size_t at;
    program_signal_lock(logged_lock);
    for (at = 0; at < MOST_RUNS && steps_of_runs[at].run != NULL; at++) {
        if (steps_of_runs[at].run == run) {
            same = strcmp(steps_of_runs[at].steps, expected) == 0;
            if (!same) {
                fprintf(stderr, "  %s made the steps %s, not %s\n", run, steps_of_runs[at].steps, expected);
            }
        }
    }
    program_signal_unlock(logged_lock);
    return same;
}

/** The stop request the next started program is given, a test's own; NULL for one of the program's. */
static weivel_c_stop_request *stop_to_give;

/** What the run given `stop_to_give` waited on as it logged that an import could not connect; guarded by the log's lock. */
static char waited_on_at_a_failed_connect[PATH];

/** Under the log's lock. */
static inline void note_the_wait_of_a_failed_connect(const char *text) {
    if (stop_to_give == NULL || strstr(text, "could not connect") == NULL) {
        return;
    }
    program_signal_lock(stop_to_give->signal);
    snprintf(waited_on_at_a_failed_connect, sizeof waited_on_at_a_failed_connect, "%s",
             stop_to_give->holding == NULL ? "nothing" : stop_to_give->holding);
    program_signal_unlock(stop_to_give->signal);
}

static inline weivel_c_status capture(void *data, const weivel_c_log_record *record) {
    size_t used;
    (void)data;
    program_signal_lock(logged_lock);
    note_the_wait_of_a_failed_connect(record->text);
    used = strlen(logged);
    snprintf(logged + used, sizeof logged - used, "%s\n", record->text);
    program_signal_unlock(logged_lock);
    return WEIVEL_C_STATUS_OK;
}

/** What the next run started logs through. */
static weivel_c_status (*log_to_give)(void *data, const weivel_c_log_record *record) = capture;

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

/** Lays out one plugin in the run directory, a copy of the C plugin, its steps and manifest. */
static inline void add_a_plugin(const char *run, const char *plugin, const char *capabilities, const char *steps) {
    char path[PATH * 2];
    char text[PATH * 2];
    snprintf(path, sizeof path, "%s/%s", run, plugin);
    make_directory(path);
    snprintf(path, sizeof path, "%s/%s/" ENTRY_FILE, run, plugin);
    copy_file(plugin_path, path);
    snprintf(path, sizeof path, "%s/%s/" ENTRY_FILE ".steps", run, plugin);
    snprintf(text, sizeof text, "directory %s\n%s", run, steps);
    write_file(path, text, strlen(text));
    snprintf(path, sizeof path, "%s/%s/manifest.json", run, plugin);
    snprintf(text, sizeof text,
             "{\"contracts\":{\"weivel.c\":1,\"weivel.log\":1,\"stub-host.relay\":1%s},"
             "\"importName\":\"%s\",\"language\":\"c\",\"entry\":\"" ENTRY_FILE
             "\",\"services\":{\"consumes\":[\"weivel.log\"]},\"capabilities\":%s}",
             strstr(capabilities, "stub-host.relay-also") == NULL ? "" : ",\"stub-host.relay-also\":1", plugin,
             capabilities);
    write_file(path, text, strlen(text));
}

/** Makes a run directory of `name` with one plugin, as add_a_plugin lays it out. */
static inline void make_run(char *run, const char *name, const char *plugin, const char *capabilities,
                            const char *steps) {
    snprintf(run, PATH, "%s/%s-%u", runs_path, name, ++run_count);
    make_directory(run);
    add_a_plugin(run, plugin, capabilities, steps);
}

/** Appends one plugin of the plan, laid out by add_a_plugin, and `after`. */
static inline void append_planned_plugin(char *json, size_t capacity, const char *plugin, const char *after) {
    size_t used = strlen(json);
    snprintf(json + used, capacity - used,
             "{\"name\":\"%s\",\"directory\":\"%s\",\"manifest\":\"%s/manifest.json\","
             "\"entry\":\"%s/" ENTRY_FILE "\",\"scope\":true}%s",
             plugin, plugin, plugin, plugin, after);
}

/**
 * Writes the run's `stub-host.json`: serve mode, `host` publishing the contracts `declaration` names (the kit's relay
 * declaration for NULL), the plugin `plugin` and, when not NULL, `second` after it, `crossing`.
 */
static inline void write_stub_host_file_of_two(const char *run, const char *host, const char *declared,
                                               const char *plugin, const char *second, const char *crossing) {
    char path[PATH * 2];
    char json[TEXT_CAPACITY];
    char declaration[PATH * 2];
    if (declared == NULL) {
        snprintf(declaration, sizeof declaration, "%s/library-publishes-the-relay.json", kit_stub_host_directory);
    } else {
        snprintf(declaration, sizeof declaration, "%s", declared);
    }
    snprintf(json, sizeof json, "{\"mode\":\"serve\",\"libraries\":[{\"binary\":");
    append_quoted(json, sizeof json, host);
    snprintf(json + strlen(json), sizeof json - strlen(json), ",\"declaration\":");
    append_quoted(json, sizeof json, declaration);
    snprintf(json + strlen(json), sizeof json - strlen(json), "}],\"plugins\":[");
    append_planned_plugin(json, sizeof json, plugin, second == NULL ? "" : ",");
    if (second != NULL) {
        append_planned_plugin(json, sizeof json, second, "");
    }
    snprintf(json + strlen(json), sizeof json - strlen(json), "],%s}", crossing);
    snprintf(path, sizeof path, "%s/stub-host.json", run);
    write_file(path, json, strlen(json));
}

static inline void write_stub_host_file(const char *run, const char *host, const char *declared, const char *plugin,
                                        const char *crossing) {
    write_stub_host_file_of_two(run, host, declared, plugin, NULL, crossing);
}

/** The `exports` or `imports` member of one crossing at `endpoint`, with `secret`. */
static inline void crossing_member(char *crossing, size_t capacity, const char *key, const char *capabilities,
                                   const char *endpoint, const char *secret) {
    snprintf(crossing, capacity, "\"%s\":[{%s\"endpoint\":", key, capabilities);
    append_quoted(crossing, capacity, endpoint);
    snprintf(crossing + strlen(crossing), capacity - strlen(crossing), ",\"secret\":\"%s\"}]", secret);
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

/** Starts a program on `host` in the run's directory, its log's data the directory, and waits for its first tick. */
static inline weivel_c_running_program *starts_on(const char *run, const char *host) {
    const char *arguments[1];
    weivel_c_program_options options = WEIVEL_INIT(weivel_c_program_options);
    weivel_c_running_program *running = NULL;
    unsigned waited;
    arguments[0] = run;
    options.host_library = host;
    options.core_library = core_path;
    options.arguments = arguments;
    options.argument_count = 1;
    options.log.write = log_to_give;
    options.log.data = (void *)run;
    options.stop = stop_to_give;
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

#endif
