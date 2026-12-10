/**
 * @file
 * The `host` op: runs the program module's host program in process against the kit's `stub-host`, with a C plugin
 * per plugin of the vector, as the kit's docs/vectors/layer/host.md states, and witnesses the provider's record and
 * the program's exit code.
 *
 * @implNote MSVC calls the standard `fopen` unsafe unless told not to before any header is read.
 */

#define _CRT_SECURE_NO_WARNINGS

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <weivel/c/program.h>
#include <weivel/events.h>
#include <weivel/services.h>

#include "../core/binary.h"
#include "../program/platform.h"
#include "../program/program.h"
#include "ops.h"

#define HOST_PATH 1024
#define HOST_BOUND_MILLIS 30000
#define HOST_POLL_MILLIS 10
#define STOP_SENT "stop-sent"

#if defined(_WIN32)
#define ENTRY_FILE "entry.dll"
#else
#define ENTRY_FILE "entry.so"
#endif

/** What a run's stop request waits on: the vector's `stopAfter` line appearing in the record. */
typedef struct stop_sender {
    char record[HOST_PATH];
    char stop_sent[HOST_PATH];
    const char *line;
    weivel_c_stop_request *stop;
    /** Requested once the run has ended, so the sender gives up. */
    weivel_c_stop_request *ended;
    /** 1 when the line never appeared within the bound, so the sender stopped the run itself and the vector fails. */
    int timed_out;
} stop_sender;

static const weivel_json_value *member(const weivel_json_value *object, const char *key) {
    return weivel_json_kind_of(object) == WEIVEL_JSON_OBJECT ? weivel_json_object_get(object, key) : NULL;
}

static const char *text_member(const weivel_json_value *object, const char *key) {
    const weivel_json_value *found = member(object, key);
    return weivel_json_kind_of(found) == WEIVEL_JSON_STRING ? weivel_json_as_string(found) : NULL;
}

static int is_true(const weivel_json_value *object, const char *key) {
    int value = 0;
    const weivel_json_value *found = member(object, key);
    return found != NULL && weivel_json_kind_of(found) == WEIVEL_JSON_BOOL && weivel_json_as_bool(found, &value) &&
           value;
}

static int writes_file(const char *path, const char *text, size_t length) {
    FILE *file = fopen(path, "wb");
    int written;
    if (file == NULL) {
        return 0;
    }
    written = fwrite(text, 1, length, file) == length;
    return fclose(file) == 0 && written;
}

static int copies_file(const char *from, const char *to) {
    char problem[CONFORMANCE_PROBLEM];
    size_t length = 0;
    char *read = conformance_read_file(from, &length, problem);
    int copied = read != NULL && writes_file(to, read, length);
    free(read);
    return copied;
}

/** Makes `path` and every directory above it that is missing. */
static int makes_directories(const char *path) {
    char made[HOST_PATH];
    size_t at;
    snprintf(made, sizeof made, "%s", path);
    for (at = 1; made[at] != '\0'; at++) {
        if (made[at] == '/' && made[at - 1] != ':') {
            made[at] = '\0';
            conformance_make_directory(made);
            made[at] = '/';
        }
    }
    return conformance_make_directory(made);
}

/** The `given.plugins` entry of the plugin named `name`, or NULL. */
static const weivel_json_value *behaviour_of(const weivel_json_value *given, const char *name) {
    const weivel_json_value *plugins = member(given, "plugins");
    size_t at;
    for (at = 0; at < weivel_json_array_length(plugins); at++) {
        const char *named = text_member(weivel_json_array_at(plugins, at), "name");
        if (named != NULL && strcmp(named, name) == 0) {
            return weivel_json_array_at(plugins, at);
        }
    }
    return NULL;
}

static void append_step(conformance_text *steps, const char *prefix, const weivel_json_value *step);

/** Appends a `subscribe` step, then each of its `onHear` steps as a `hear` directive the listener runs. */
static void append_subscribe(conformance_text *steps, const char *prefix, const weivel_json_value *step) {
    const weivel_json_value *on_hear = member(step, "onHear");
    size_t at;
    conformance_text_append(steps, prefix);
    conformance_text_append(steps, is_true(step, "quiet") ? "subscribe-quiet " : "subscribe ");
    conformance_text_append(steps, text_member(step, "subscribe"));
    conformance_text_append(steps, "\n");
    for (at = 0; at < weivel_json_array_length(on_hear); at++) {
        append_step(steps, "hear ", weivel_json_array_at(on_hear, at));
    }
}

/** Appends a `publish` step as `publish <times> <topic>`, then ` <payload JSON>` when it carries a payload. */
static void append_publish(conformance_text *steps, const char *prefix, const weivel_json_value *publish) {
    const weivel_json_value *times = member(publish, "times");
    const char *topic = text_member(publish, "topic");
    conformance_text_append(steps, prefix);
    conformance_text_append(steps, "publish ");
    if (times == NULL) {
        conformance_text_append(steps, "1");
    } else {
        conformance_text_append_json(steps, times);
    }
    conformance_text_append(steps, " ");
    conformance_text_append(steps, topic == NULL ? "" : topic);
    if (member(publish, "payload") != NULL) {
        conformance_text_append(steps, " ");
        conformance_text_append_json(steps, member(publish, "payload"));
    }
    conformance_text_append(steps, "\n");
}

/** Appends one step as a steps-file directive after `prefix`. */
static void append_step(conformance_text *steps, const char *prefix, const weivel_json_value *step) {
    static const char *const SIMPLE[][2] = {{"log", "log"},       {"logSetting", "log-setting"},
                                           {"absent", "absent"}, {"callScoped", "call-scoped"},
                                           {"waitFor", "wait-for"}, {"throw", "throw"},
                                           {"release", "release"}};
    size_t at;
    if (text_member(step, "subscribe") != NULL) {
        append_subscribe(steps, prefix, step);
        return;
    }
    if (member(step, "publish") != NULL) {
        append_publish(steps, prefix, member(step, "publish"));
        return;
    }
    for (at = 0; at < sizeof SIMPLE / sizeof SIMPLE[0]; at++) {
        const char *text = text_member(step, SIMPLE[at][0]);
        if (text != NULL) {
            conformance_text_append(steps, prefix);
            conformance_text_append(steps, SIMPLE[at][1]);
            conformance_text_append(steps, " ");
            conformance_text_append(steps, text);
            conformance_text_append(steps, "\n");
            return;
        }
    }
    conformance_text_append(steps, prefix);
    if (member(step, "pause") != NULL) {
        conformance_text_append(steps, "pause ");
        conformance_text_append_json(steps, member(step, "pause"));
    } else {
        conformance_text_append(steps, "set ");
        conformance_text_append(steps, text_member(step, "set") == NULL ? "" : text_member(step, "set"));
        conformance_text_append(steps, " ");
        conformance_text_append_json(steps, member(step, "to"));
    }
    conformance_text_append(steps, "\n");
}

/** Appends a method or an action: its steps, then how it answers. */
static void append_operation(conformance_text *steps, const char *kind, const char *name,
                             const weivel_json_value *spec) {
    const weivel_json_value *then = member(spec, "steps");
    size_t at;
    conformance_text_append(steps, kind);
    conformance_text_append(steps, name);
    conformance_text_append(steps, "\n");
    for (at = 0; at < weivel_json_array_length(then); at++) {
        append_step(steps, "then ", weivel_json_array_at(then, at));
    }
    if (is_true(spec, "echo")) {
        conformance_text_append(steps, "echo\n");
    } else if (member(spec, "answer") != NULL) {
        conformance_text_append(steps, "answer ");
        conformance_text_append_json(steps, member(spec, "answer"));
        conformance_text_append(steps, "\n");
    } else if (text_member(spec, "throw") != NULL) {
        conformance_text_append(steps, "throw ");
        conformance_text_append(steps, text_member(spec, "throw"));
        conformance_text_append(steps, "\n");
    }
}

static char *steps_of(const char *run, const weivel_json_value *behaviour) {
    conformance_text steps;
    const weivel_json_value *activate = member(behaviour, "activate");
    const weivel_json_value *provides = member(behaviour, "provides");
    const weivel_json_value *actions = member(behaviour, "actions");
    size_t at;
    size_t method;
    conformance_text_start(&steps);
    conformance_text_append(&steps, "directory ");
    conformance_text_append(&steps, run);
    conformance_text_append(&steps, "\n");
    for (at = 0; at < weivel_json_array_length(activate); at++) {
        append_step(&steps, "step ", weivel_json_array_at(activate, at));
    }
    for (at = 0; at < weivel_json_object_size(provides); at++) {
        const weivel_json_value *methods = weivel_json_object_value_at(provides, at);
        conformance_text_append(&steps, "provide ");
        conformance_text_append(&steps, weivel_json_object_key_at(provides, at));
        conformance_text_append(&steps, "\n");
        for (method = 0; method < weivel_json_object_size(methods); method++) {
            append_operation(&steps, "method ", weivel_json_object_key_at(methods, method),
                             weivel_json_object_value_at(methods, method));
        }
    }
    for (at = 0; at < weivel_json_object_size(actions); at++) {
        append_operation(&steps, "action ", weivel_json_object_key_at(actions, at),
                         weivel_json_object_value_at(actions, at));
    }
    return conformance_text_take(&steps);
}

/** The consumed ids: `given_ids`, or the four with `weivel.events` beside them when the plugin declares events. */
static void append_id_list(conformance_text *manifest, const weivel_json_value *given_ids, int default_ids,
                           int declares_events) {
    const char *defaults[5];
    size_t default_count = declares_events ? 5 : 4;
    size_t at;
    defaults[0] = weivel_standard_service_config();
    defaults[1] = weivel_standard_service_secrets();
    defaults[2] = weivel_standard_service_paths();
    defaults[3] = weivel_standard_service_log();
    defaults[4] = weivel_standard_service_events();
    conformance_text_append(manifest, "[");
    if (default_ids) {
        for (at = 0; at < default_count; at++) {
            conformance_text_append(manifest, at == 0 ? "" : ",");
            conformance_text_append_quoted(manifest, defaults[at]);
        }
    } else {
        for (at = 0; at < weivel_json_array_length(given_ids); at++) {
            conformance_text_append(manifest, at == 0 ? "" : ",");
            conformance_text_append_json(manifest, weivel_json_array_at(given_ids, at));
        }
    }
    conformance_text_append(manifest, "]");
}

static char *manifest_of(const char *name, const weivel_json_value *behaviour) {
    conformance_text manifest;
    const weivel_json_value *consumes = member(behaviour, "consumes");
    const weivel_json_value *provides = member(behaviour, "provides");
    const weivel_json_value *events = member(behaviour, "events");
    size_t at;
    conformance_text_start(&manifest);
    conformance_text_append(&manifest, "{\"api\":1,\"importName\":");
    conformance_text_append_quoted(&manifest, name);
    conformance_text_append(&manifest, ",\"language\":\"c\",\"entry\":\"" ENTRY_FILE "\",\"services\":{\"consumes\":");
    append_id_list(&manifest, consumes, consumes == NULL, events != NULL);
    if (weivel_json_object_size(provides) > 0) {
        conformance_text_append(&manifest, ",\"provides\":[");
        for (at = 0; at < weivel_json_object_size(provides); at++) {
            conformance_text_append(&manifest, at == 0 ? "" : ",");
            conformance_text_append_quoted(&manifest, weivel_json_object_key_at(provides, at));
        }
        conformance_text_append(&manifest, "]");
    }
    conformance_text_append(&manifest, "}");
    if (events != NULL) {
        conformance_text_append(&manifest, ",\"events\":");
        conformance_text_append_json(&manifest, events);
    }
    conformance_text_append(&manifest, "}");
    return conformance_text_take(&manifest);
}

static int writes_text_file(const char *path, char *text) {
    int written = text != NULL && writes_file(path, text, strlen(text));
    free(text);
    return written;
}

/** Writes one plugin's directory: its entry, a copy of the C plugin, its steps beside it, and its manifest. */
static int writes_plugin(conformance_world *world, const char *run, const weivel_json_value *planned,
                         const weivel_json_value *given) {
    const char *name = text_member(planned, "name");
    const char *directory = text_member(planned, "directory");
    const char *manifest = text_member(planned, "manifest");
    const weivel_json_value *behaviour = name == NULL ? NULL : behaviour_of(given, name);
    char path[HOST_PATH];
    if (name == NULL || directory == NULL || manifest == NULL) {
        return conformance_world_fail(world, "a plugin of stubHost lacks its name, directory or manifest", name);
    }
    snprintf(path, sizeof path, "%s/%s", run, directory);
    if (!makes_directories(path)) {
        return conformance_world_fail(world, "a plugin's directory could not be made", path);
    }
    snprintf(path, sizeof path, "%s/%s/" ENTRY_FILE, run, directory);
    if (!copies_file(world->host_plugin_path, path)) {
        return conformance_world_fail(world, "the C plugin could not be copied", path);
    }
    snprintf(path, sizeof path, "%s/%s/" ENTRY_FILE ".steps", run, directory);
    if (!writes_text_file(path, steps_of(run, behaviour))) {
        return conformance_world_fail(world, "a plugin's steps could not be written", path);
    }
    if (is_true(behaviour, "unreadableManifest")) {
        return 1;
    }
    snprintf(path, sizeof path, "%s/%s", run, manifest);
    return writes_text_file(path, manifest_of(name, behaviour)) ||
           conformance_world_fail(world, "a plugin's manifest could not be written", path);
}

static void append_plugin(conformance_text *file, const weivel_json_value *planned) {
    char entry[HOST_PATH];
    size_t at;
    conformance_text_append(file, "{");
    for (at = 0; at < weivel_json_object_size(planned); at++) {
        conformance_text_append_quoted(file, weivel_json_object_key_at(planned, at));
        conformance_text_append(file, ":");
        conformance_text_append_json(file, weivel_json_object_value_at(planned, at));
        conformance_text_append(file, ",");
    }
    snprintf(entry, sizeof entry, "%s/" ENTRY_FILE, text_member(planned, "directory"));
    conformance_text_append(file, "\"entry\":");
    conformance_text_append_quoted(file, entry);
    conformance_text_append(file, "}");
}

static void append_library(conformance_world *world, conformance_text *file, const weivel_json_value *library) {
    const char *declared = text_member(library, "stubHostDeclaration");
    char declaration[HOST_PATH];
    if (declared == NULL) {
        conformance_text_append_json(file, library);
        return;
    }
    snprintf(declaration, sizeof declaration, "%s/%s", world->stub_host_directory, declared);
    conformance_text_append(file, "{\"binary\":");
    conformance_text_append_quoted(file, world->stub_host_path);
    conformance_text_append(file, ",\"declaration\":");
    conformance_text_append_quoted(file, declaration);
    conformance_text_append(file, "}");
}

static void append_list(conformance_world *world, conformance_text *file, const char *key,
                        const weivel_json_value *list) {
    size_t at;
    conformance_text_append(file, "[");
    for (at = 0; at < weivel_json_array_length(list); at++) {
        conformance_text_append(file, at == 0 ? "" : ",");
        if (strcmp(key, "plugins") == 0) {
            append_plugin(file, weivel_json_array_at(list, at));
        } else {
            append_library(world, file, weivel_json_array_at(list, at));
        }
    }
    conformance_text_append(file, "]");
}

/** The `stub-host.json` of the vector: its `stubHost`, each plugin's entry set and each stub-host library placed. */
static char *stub_host_file(conformance_world *world, const weivel_json_value *stub_host) {
    conformance_text file;
    size_t at;
    conformance_text_start(&file);
    conformance_text_append(&file, "{");
    for (at = 0; at < weivel_json_object_size(stub_host); at++) {
        const char *key = weivel_json_object_key_at(stub_host, at);
        conformance_text_append(&file, at == 0 ? "" : ",");
        conformance_text_append_quoted(&file, key);
        conformance_text_append(&file, ":");
        if (strcmp(key, "plugins") == 0 || strcmp(key, "libraries") == 0) {
            append_list(world, &file, key, weivel_json_object_value_at(stub_host, at));
        } else {
            conformance_text_append_json(&file, weivel_json_object_value_at(stub_host, at));
        }
    }
    conformance_text_append(&file, "}");
    return conformance_text_take(&file);
}

static int writes_the_run(conformance_world *world, const char *run, const weivel_json_value *given) {
    const weivel_json_value *stub_host = member(given, "stubHost");
    const weivel_json_value *plugins = member(stub_host, "plugins");
    char path[HOST_PATH];
    size_t at;
    if (!makes_directories(run)) {
        return conformance_world_fail(world, "the run directory could not be made", run);
    }
    for (at = 0; at < weivel_json_array_length(plugins); at++) {
        if (!writes_plugin(world, run, weivel_json_array_at(plugins, at), given)) {
            return 0;
        }
    }
    snprintf(path, sizeof path, "%s/stub-host.json", run);
    return writes_text_file(path, stub_host_file(world, stub_host)) ||
           conformance_world_fail(world, "stub-host.json could not be written", path);
}

/** Whether the record holds `line` as a whole line, its newline written. */
static int record_holds(const char *record, const char *line) {
    size_t length = strlen(line);
    const char *at = record;
    while ((at = strstr(at, line)) != NULL) {
        if ((at == record || at[-1] == '\n') && at[length] == '\n') {
            return 1;
        }
        at += length;
    }
    return 0;
}

static void sends_the_stop(void *data) {
    stop_sender *sender = data;
    char problem[CONFORMANCE_PROBLEM];
    int64_t bound = program_now_millis() + HOST_BOUND_MILLIS;
    while (!program_stop_is_requested(sender->ended) && program_now_millis() < bound) {
        size_t length = 0;
        char *record = conformance_read_file(sender->record, &length, problem);
        int holds = record != NULL && record_holds(record, sender->line);
        free(record);
        if (holds) {
            weivel_c_stop_request_request(sender->stop);
            writes_file(sender->stop_sent, "", 0);
            return;
        }
        program_sleep_millis(HOST_POLL_MILLIS);
    }
    if (!program_stop_is_requested(sender->ended)) {
        sender->timed_out = 1;
        weivel_c_stop_request_request(sender->stop);
    }
}

/** The run's arguments: its directory, then the vector's `arguments`. Answers how many, or 0. */
static uint32_t arguments_of(const char *run, const weivel_json_value *given, const char **arguments,
                             uint32_t capacity) {
    const weivel_json_value *more = member(given, "arguments");
    uint32_t count = 1;
    size_t at;
    arguments[0] = run;
    for (at = 0; at < weivel_json_array_length(more) && count < capacity; at++) {
        arguments[count++] = weivel_json_as_string(weivel_json_array_at(more, at));
    }
    return count;
}

/** Runs the program, sending its stop request once the record holds `stopAfter`. Answers 1 with the exit code. */
static int runs_the_program(conformance_world *world, const char *run, const weivel_json_value *given,
                            uint32_t *exit_code) {
    const char *arguments[16];
    weivel_c_program_options options = WEIVEL_INIT(weivel_c_program_options);
    stop_sender sender;
    program_thread *sending = NULL;
    weivel_c_status status;
    memset(&sender, 0, sizeof sender);
    sender.line = text_member(given, "stopAfter");
    snprintf(sender.record, sizeof sender.record, "%s/record.txt", run);
    snprintf(sender.stop_sent, sizeof sender.stop_sent, "%s/" STOP_SENT, run);
    if (weivel_c_stop_request_make(&sender.stop) != WEIVEL_C_STATUS_OK ||
        weivel_c_stop_request_make(&sender.ended) != WEIVEL_C_STATUS_OK) {
        weivel_c_stop_request_free(sender.stop);
        return conformance_world_fail(world, "the run's stop request could not be made", NULL);
    }
    options.host_library = world->stub_host_path;
    options.core_library = world->core_path;
    options.arguments = arguments;
    options.argument_count = arguments_of(run, given, arguments, sizeof arguments / sizeof arguments[0]);
    options.stop = sender.stop;
    if (sender.line != NULL) {
        sending = program_thread_start(sends_the_stop, &sender);
    }
    status = weivel_c_program_run(&options, exit_code);
    weivel_c_stop_request_request(sender.ended);
    if (sending != NULL) {
        program_thread_join(sending);
    }
    weivel_c_stop_request_free(sender.ended);
    weivel_c_stop_request_free(sender.stop);
    if (sender.timed_out) {
        return conformance_world_fail(world, "the stopAfter line never appeared within the bound", sender.line);
    }
    return status == WEIVEL_C_STATUS_OK || conformance_world_fail(world, "the program could not be run", NULL);
}

static void append_record(conformance_text *observed, const char *record) {
    const char *line = record;
    int first = 1;
    conformance_text_append(observed, "{\"equals\":[");
    while (line != NULL && *line != '\0') {
        const char *end = strchr(line, '\n');
        size_t length = end == NULL ? strlen(line) : (size_t)(end - line);
        char *copy = malloc(length + 1);
        if (copy != NULL) {
            memcpy(copy, line, length);
            copy[length] = '\0';
            conformance_text_append(observed, first ? "" : ",");
            conformance_text_append_quoted(observed, copy);
            free(copy);
        }
        first = 0;
        line = end == NULL ? NULL : end + 1;
    }
    conformance_text_append(observed, "]}");
}

static void witness(const char *run, const conformance_vector *vector, uint32_t exit_code,
                    conformance_text *observed) {
    char path[HOST_PATH];
    char problem[CONFORMANCE_PROBLEM];
    size_t length = 0;
    char *record;
    snprintf(path, sizeof path, "%s/record.txt", run);
    record = conformance_read_file(path, &length, problem);
    conformance_text_append(observed, "{\"record\":");
    append_record(observed, record);
    free(record);
    if (member(vector->then, "exitsNonZero") != NULL) {
        conformance_text_append(observed, exit_code != 0 ? ",\"exitsNonZero\":true" : ",\"exit\":0");
    } else {
        conformance_text_append(observed, ",\"exit\":");
        conformance_text_append_integer(observed, exit_code);
    }
    conformance_text_append(observed, "}");
}

/** The vector's run directory: its id's last part under the driver's run directory, made unique by the clock. */
static void run_directory_of(const conformance_world *world, const conformance_vector *vector, char *run,
                             size_t capacity) {
    const char *slash = strrchr(vector->id, '/');
    snprintf(run, capacity, "%s/%s-%lld", world->run_directory, slash == NULL ? vector->id : slash + 1,
             (long long)program_now_millis());
}

/**
 * Keeps the stub host loaded for the life of the process, as the kit's docs/vectors/layer/host.md lets a suite run
 * every vector in one process.
 *
 * @implNote The stub host frees a run's answers only at the next `start`, so a stub host the program's destroy
 * unloaded after every run would leave each run's answers unreachable, which a leak check reports.
 */
static int holds_the_stub_host(const char *path) {
    static void *held;
    return held != NULL || weivel_c_binary_open(path, &held) == WEIVEL_C_STATUS_OK;
}

int conformance_drive_host(conformance_world *world, const conformance_vector *vector, conformance_text *observed) {
    char run[HOST_PATH / 2];
    uint32_t exit_code = 0;
    if (world->stub_host_path == NULL || world->stub_host_directory == NULL || world->host_plugin_path == NULL ||
        world->run_directory == NULL) {
        return conformance_world_fail(world, "a host vector needs the stub host, its directory, the C plugin and a "
                                             "run directory",
                                      NULL);
    }
    if (!holds_the_stub_host(world->stub_host_path)) {
        return conformance_world_fail(world, "the stub host could not be loaded", world->stub_host_path);
    }
    run_directory_of(world, vector, run, sizeof run);
    if (!writes_the_run(world, run, vector->given) || !runs_the_program(world, run, vector->given, &exit_code)) {
        return 0;
    }
    witness(run, vector, exit_code, observed);
    return 1;
}
