/**
 * @file
 * The `host` op: runs the program module's host program in process against the kit's `stub-host`, with a C plugin
 * per plugin of the vector, as the kit's docs/vectors/layer/host.md states, and witnesses the provider's record and
 * the program's exit code. A vector with an `exporter` runs a second program first, in the same process against its
 * own copy of `stub-host`, since the stub host keeps one run open at a time.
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
#define RELAY_CAPABILITY "stub-host.relay"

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
    /**
     * A program in the same process that has stopped by itself or will, whose end the sender waits for before it sends
     * its own stop request, or NULL.
     *
     * @implNote Two programs ending in one process each close their plugins' libraries, and the platform's loader
     * guards that with a lock of its own no thread sanitizer sees, so the one ending last must have seen the other's
     * end through a lock it does see.
     */
    weivel_c_running_program *ended_first;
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

/** Appends a relay `count` step as `count <from> <to> <read>`, `read` -1 for a run read to its end. */
static void append_count(conformance_text *steps, const char *prefix, const weivel_json_value *count) {
    conformance_text_append(steps, prefix);
    conformance_text_append(steps, "count ");
    conformance_text_append_json(steps, member(count, "from"));
    conformance_text_append(steps, " ");
    conformance_text_append_json(steps, member(count, "to"));
    conformance_text_append(steps, " ");
    if (member(count, "read") == NULL) {
        conformance_text_append(steps, "-1");
    } else {
        conformance_text_append_json(steps, member(count, "read"));
    }
    conformance_text_append(steps, "\n");
}

/** Appends a relay step, its ticket or flag written as given. Answers 1 when `step` is one. */
static int appends_relay_step(conformance_text *steps, const char *prefix, const weivel_json_value *step) {
    static const char *const TICKETED[][2] = {
        {"wait", "wait"}, {"waitForTheEnd", "wait-for-the-end"}, {"waitAndCancel", "wait-and-cancel"}};
    size_t at;
    if (member(step, "count") != NULL) {
        append_count(steps, prefix, member(step, "count"));
        return 1;
    }
    if (is_true(step, "awaitWithdrawn")) {
        conformance_text_append(steps, prefix);
        conformance_text_append(steps, "await-withdrawn\n");
        return 1;
    }
    for (at = 0; at < sizeof TICKETED / sizeof TICKETED[0]; at++) {
        if (member(step, TICKETED[at][0]) != NULL) {
            conformance_text_append(steps, prefix);
            conformance_text_append(steps, TICKETED[at][1]);
            conformance_text_append(steps, " ");
            conformance_text_append_json(steps, member(step, TICKETED[at][0]));
            conformance_text_append(steps, "\n");
            return 1;
        }
    }
    return 0;
}

/** Appends one step as a steps-file directive after `prefix`. */
static void append_step(conformance_text *steps, const char *prefix, const weivel_json_value *step) {
    static const char *const SIMPLE[][2] = {{"log", "log"},       {"logSetting", "log-setting"},
                                           {"absent", "absent"}, {"callScoped", "call-scoped"},
                                           {"waitFor", "wait-for"}, {"throw", "throw"},
                                           {"release", "release"}, {"greet", "greet"},
                                           {"provide", "provide"}};
    size_t at;
    if (text_member(step, "subscribe") != NULL) {
        append_subscribe(steps, prefix, step);
        return;
    }
    if (member(step, "publish") != NULL) {
        append_publish(steps, prefix, member(step, "publish"));
        return;
    }
    if (appends_relay_step(steps, prefix, step)) {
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

/** Whether the plugin's `relay` is `role`: `provides` or `consumes` the kit's `stub-host.relay`. */
static int relays_as(const weivel_json_value *behaviour, const char *role) {
    const char *relay = text_member(behaviour, "relay");
    return relay != NULL && strcmp(relay, role) == 0;
}

/** Appends an `implement <capability> <operation>` directive for each operation each implementation offers. */
static void append_implementations(conformance_text *steps, const weivel_json_value *implements) {
    size_t at;
    size_t operation;
    for (at = 0; at < weivel_json_object_size(implements); at++) {
        const weivel_json_value *operations = weivel_json_object_value_at(implements, at);
        for (operation = 0; operation < weivel_json_object_size(operations); operation++) {
            conformance_text_append(steps, "implement ");
            conformance_text_append(steps, weivel_json_object_key_at(implements, at));
            conformance_text_append(steps, " ");
            conformance_text_append(steps, weivel_json_object_key_at(operations, operation));
            conformance_text_append(steps, "\n");
        }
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
    if (relays_as(behaviour, "provides")) {
        conformance_text_append(&steps, "relay-provide\n");
    }
    append_implementations(&steps, member(behaviour, "implements"));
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

/** Appends the capabilities the plugin provides, the relay and each it implements, or the relay it consumes. */
static void append_capabilities(conformance_text *manifest, const weivel_json_value *behaviour) {
    const weivel_json_value *implements = member(behaviour, "implements");
    size_t at;
    if (relays_as(behaviour, "consumes")) {
        conformance_text_append(manifest, ",\"capabilities\":{\"consumes\":[\"" RELAY_CAPABILITY "\"]}");
        return;
    }
    if (!relays_as(behaviour, "provides") && weivel_json_object_size(implements) == 0) {
        return;
    }
    conformance_text_append(manifest, ",\"capabilities\":{\"provides\":[");
    if (relays_as(behaviour, "provides")) {
        conformance_text_append(manifest, "\"" RELAY_CAPABILITY "\"");
    }
    for (at = 0; at < weivel_json_object_size(implements); at++) {
        conformance_text_append(manifest, at == 0 && !relays_as(behaviour, "provides") ? "" : ",");
        conformance_text_append_quoted(manifest, weivel_json_object_key_at(implements, at));
    }
    conformance_text_append(manifest, "]}");
}

static void append_contract(conformance_text *contracts, const char *id, const weivel_json_value *revision) {
    conformance_text_append(contracts, ",");
    conformance_text_append_quoted(contracts, id);
    conformance_text_append(contracts, ":");
    if (revision == NULL) {
        conformance_text_append(contracts, "1");
    } else {
        conformance_text_append_json(contracts, revision);
    }
}

/** Appends each id `declared` provides or consumes at revision 1, but those `stated` holds. */
static void append_listed(conformance_text *contracts, const weivel_json_value *declared,
                          const weivel_json_value *stated) {
    static const char *const SIDES[] = {"provides", "consumes"};
    size_t side;
    size_t at;
    for (side = 0; side < sizeof SIDES / sizeof SIDES[0]; side++) {
        const weivel_json_value *list = weivel_json_object_get(declared, SIDES[side]);
        for (at = 0; at < weivel_json_array_length(list); at++) {
            const weivel_json_value *entry = weivel_json_array_at(list, at);
            const char *id = weivel_json_as_string(entry);
            id = id == NULL ? weivel_json_as_string(weivel_json_object_get(entry, "id")) : id;
            if (id != NULL && weivel_json_object_get(stated, id) == NULL) {
                append_contract(contracts, id, NULL);
            }
        }
    }
}

/**
 * The manifest `rest` with its `contracts` before everything else: C's own and every id it lists at revision 1, but for
 * what `stated`, the vector's, says otherwise or adds, `{language}` standing for C's own. Takes `rest`.
 */
static char *with_contracts(char *rest, const weivel_json_value *stated) {
    weivel_json_error error = WEIVEL_INIT(weivel_json_error);
    weivel_json_value *manifest = rest == NULL ? NULL : weivel_json_parse(rest, strlen(rest), &error);
    conformance_text whole;
    size_t at;
    if (manifest == NULL) {
        free(rest);
        return NULL;
    }
    conformance_text_start(&whole);
    conformance_text_append(&whole, "{\"contracts\":{\"" WEIVEL_C_CONTRACT "\":");
    if (weivel_json_object_get(stated, "{language}") == NULL) {
        conformance_text_append(&whole, "1");
    } else {
        conformance_text_append_json(&whole, weivel_json_object_get(stated, "{language}"));
    }
    for (at = 0; at < weivel_json_object_size(stated); at++) {
        if (strcmp(weivel_json_object_key_at(stated, at), "{language}") != 0) {
            append_contract(&whole, weivel_json_object_key_at(stated, at), weivel_json_object_value_at(stated, at));
        }
    }
    append_listed(&whole, weivel_json_object_get(manifest, "services"), stated);
    append_listed(&whole, weivel_json_object_get(manifest, "capabilities"), stated);
    conformance_text_append(&whole, "},");
    conformance_text_append(&whole, rest + 1);
    weivel_json_free(manifest);
    free(rest);
    return conformance_text_take(&whole);
}

static char *manifest_of(const char *name, const weivel_json_value *behaviour) {
    conformance_text manifest;
    const weivel_json_value *consumes = member(behaviour, "consumes");
    const weivel_json_value *provides = member(behaviour, "provides");
    const weivel_json_value *events = member(behaviour, "events");
    size_t at;
    conformance_text_start(&manifest);
    conformance_text_append(&manifest, "{\"importName\":");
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
    append_capabilities(&manifest, behaviour);
    if (events != NULL) {
        conformance_text_append(&manifest, ",\"events\":");
        conformance_text_append_json(&manifest, events);
    }
    conformance_text_append(&manifest, "}");
    return with_contracts(conformance_text_take(&manifest), member(behaviour, "contracts"));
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

/** Appends a list of exports or imports, each endpoint's name replaced by the endpoint of that name under `base`. */
static void append_crossings(conformance_text *file, const weivel_json_value *list, const char *base) {
    size_t at;
    size_t key;
    conformance_text_append(file, "[");
    for (at = 0; at < weivel_json_array_length(list); at++) {
        const weivel_json_value *crossing = weivel_json_array_at(list, at);
        conformance_text_append(file, at == 0 ? "{" : ",{");
        for (key = 0; key < weivel_json_object_size(crossing); key++) {
            const char *name = weivel_json_object_key_at(crossing, key);
            conformance_text_append(file, key == 0 ? "" : ",");
            conformance_text_append_quoted(file, name);
            conformance_text_append(file, ":");
            if (strcmp(name, "endpoint") == 0 && base != NULL) {
                char endpoint[HOST_PATH];
                const char *named = weivel_json_as_string(weivel_json_object_value_at(crossing, key));
                conformance_endpoint_in(base, named == NULL ? "" : named, endpoint, sizeof endpoint);
                conformance_text_append_quoted(file, endpoint);
            } else {
                conformance_text_append_json(file, weivel_json_object_value_at(crossing, key));
            }
        }
        conformance_text_append(file, "}");
    }
    conformance_text_append(file, "]");
}

/**
 * The `stub-host.json` of the vector: its `stubHost`, each plugin's entry set, each stub-host library placed, and
 * each endpoint made one of this platform under `endpoint_base`.
 */
static char *stub_host_file(conformance_world *world, const weivel_json_value *stub_host, const char *endpoint_base) {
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
        } else if (strcmp(key, "exports") == 0 || strcmp(key, "imports") == 0) {
            append_crossings(&file, weivel_json_object_value_at(stub_host, at), endpoint_base);
        } else {
            conformance_text_append_json(&file, weivel_json_object_value_at(stub_host, at));
        }
    }
    conformance_text_append(&file, "}");
    return conformance_text_take(&file);
}

static int writes_the_run(conformance_world *world, const char *run, const weivel_json_value *given,
                          const char *endpoint_base) {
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
    return writes_text_file(path, stub_host_file(world, stub_host, endpoint_base)) ||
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
            uint32_t ignored;
            if (sender->ended_first != NULL) {
                weivel_c_running_program_wait(sender->ended_first, &ignored);
            }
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

/**
 * Runs the program, sending its stop request once the record holds `stopAfter` and `ended_first`, when given, has
 * ended. Answers 1 with the exit code.
 */
static int runs_the_program(conformance_world *world, const char *run, const weivel_json_value *given,
                            weivel_c_running_program *ended_first, uint32_t *exit_code) {
    const char *arguments[16];
    weivel_c_program_options options = WEIVEL_INIT(weivel_c_program_options);
    stop_sender sender;
    program_thread *sending = NULL;
    weivel_c_status status;
    memset(&sender, 0, sizeof sender);
    sender.line = text_member(given, "stopAfter");
    sender.ended_first = ended_first;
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

/** Appends `"record":...,"exit":...` of one run, its exit as `then` asks for it. */
static void append_run(const char *run, const weivel_json_value *then, uint32_t exit_code, conformance_text *observed) {
    char path[HOST_PATH];
    char problem[CONFORMANCE_PROBLEM];
    size_t length = 0;
    char *record;
    snprintf(path, sizeof path, "%s/record.txt", run);
    record = conformance_read_file(path, &length, problem);
    conformance_text_append(observed, "\"record\":");
    append_record(observed, record);
    free(record);
    if (member(then, "exitsNonZero") != NULL) {
        conformance_text_append(observed, exit_code != 0 ? ",\"exitsNonZero\":true" : ",\"exit\":0");
    } else {
        conformance_text_append(observed, ",\"exit\":");
        conformance_text_append_integer(observed, exit_code);
    }
}

static void witness(const char *run, const conformance_vector *vector, uint32_t exit_code,
                    conformance_text *observed) {
    conformance_text_append(observed, "{");
    append_run(run, vector->then, exit_code, observed);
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

/** The most copies of the stub host one process holds, one per vector running two programs. */
#define HELD_COPIES 64

/**
 * Keeps a copy of the stub host loaded for the life of the process, as holds_the_stub_host keeps the stub host, so its
 * last run's answers stay reachable.
 */
static int holds_the_copy(const char *path) {
    static void *held[HELD_COPIES];
    static size_t held_count;
    if (held_count == HELD_COPIES || weivel_c_binary_open(path, &held[held_count]) != WEIVEL_C_STATUS_OK) {
        return 0;
    }
    held_count++;
    return 1;
}

/** Copies the stub host and its `library.json` into `directory`, answering the copy's path in `copy`. */
static int copies_the_stub_host(const conformance_world *world, const char *directory, char *copy,
                                size_t capacity) {
    const char *path = world->stub_host_path;
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *separator = slash == NULL || (backslash != NULL && backslash > slash) ? backslash : slash;
    int beside = separator == NULL ? 0 : (int)(separator - path);
    char declaration_from[HOST_PATH * 2];
    char declaration_to[HOST_PATH + 32];
    if (!makes_directories(directory)) {
        return 0;
    }
    snprintf(copy, capacity, "%s/%s", directory, separator == NULL ? path : separator + 1);
    snprintf(declaration_from, sizeof declaration_from, "%.*s/library.json", beside, path);
    snprintf(declaration_to, sizeof declaration_to, "%s/library.json", directory);
    return copies_file(path, copy) && copies_file(declaration_from, declaration_to) && holds_the_copy(copy);
}

/** The exporting program a vector with an `exporter` runs beside the one it witnesses first. */
typedef struct exporting {
    weivel_c_running_program *running;
    stop_sender sender;
    program_thread *sending;
} exporting;

/** Waits until `record` holds `line`, within the bound. Answers 1 once it does. */
static int waits_for_the_line(const char *record, const char *line) {
    char problem[CONFORMANCE_PROBLEM];
    int64_t bound = program_now_millis() + HOST_BOUND_MILLIS;
    while (program_now_millis() < bound) {
        size_t length = 0;
        char *read = conformance_read_file(record, &length, problem);
        int holds = read != NULL && record_holds(read, line);
        free(read);
        if (holds) {
            return 1;
        }
        program_sleep_millis(HOST_POLL_MILLIS);
    }
    return 0;
}

/** Stops the exporting program, at once unless its `stopAfter` sender stopped it already, and answers its exit code. */
static uint32_t stops_the_exporter(exporting *exporter) {
    uint32_t exit_code = 0;
    weivel_c_stop_request_request(exporter->sender.stop);
    weivel_c_running_program_wait(exporter->running, &exit_code);
    weivel_c_running_program_free(exporter->running);
    weivel_c_stop_request_request(exporter->sender.ended);
    if (exporter->sending != NULL) {
        program_thread_join(exporter->sending);
    }
    weivel_c_stop_request_free(exporter->sender.ended);
    weivel_c_stop_request_free(exporter->sender.stop);
    return exit_code;
}

/**
 * Starts the exporting program on its own copy of the stub host, and waits until its record holds the exporter's
 * `readyAfter` line. Answers 1 once it is ready, stopped again when it is not.
 */
static int starts_the_exporter(conformance_world *world, const char *run, const weivel_json_value *given,
                               const char *host_copy, exporting *exporter) {
    const char *arguments[16];
    weivel_c_program_options options = WEIVEL_INIT(weivel_c_program_options);
    const char *ready = text_member(given, "readyAfter");
    memset(exporter, 0, sizeof *exporter);
    exporter->sender.line = text_member(given, "stopAfter");
    snprintf(exporter->sender.record, sizeof exporter->sender.record, "%s/record.txt", run);
    snprintf(exporter->sender.stop_sent, sizeof exporter->sender.stop_sent, "%s/" STOP_SENT, run);
    if (ready == NULL || weivel_c_stop_request_make(&exporter->sender.stop) != WEIVEL_C_STATUS_OK ||
        weivel_c_stop_request_make(&exporter->sender.ended) != WEIVEL_C_STATUS_OK) {
        weivel_c_stop_request_free(exporter->sender.stop);
        return conformance_world_fail(world, "the exporter names no readyAfter line, or its stop could not be made",
                                      NULL);
    }
    options.host_library = host_copy;
    options.core_library = world->core_path;
    options.arguments = arguments;
    options.argument_count = arguments_of(run, given, arguments, sizeof arguments / sizeof arguments[0]);
    options.stop = exporter->sender.stop;
    if (weivel_c_program_start(&options, &exporter->running) != WEIVEL_C_STATUS_OK) {
        weivel_c_stop_request_free(exporter->sender.ended);
        weivel_c_stop_request_free(exporter->sender.stop);
        return conformance_world_fail(world, "the exporting program could not be started", NULL);
    }
    if (!waits_for_the_line(exporter->sender.record, ready)) {
        stops_the_exporter(exporter);
        return conformance_world_fail(world, "the exporter's readyAfter line never appeared within the bound", ready);
    }
    if (exporter->sender.line != NULL) {
        exporter->sending = program_thread_start(sends_the_stop, &exporter->sender);
    }
    return 1;
}

/** Witnesses the run and, beside it as `exporter`, the exporting run. */
static void witness_both(const char *run, const char *exporting_run, const conformance_vector *vector,
                         uint32_t exit_code, uint32_t exporter_exit, conformance_text *observed) {
    conformance_text_append(observed, "{");
    append_run(run, vector->then, exit_code, observed);
    conformance_text_append(observed, ",\"exporter\":{");
    append_run(exporting_run, member(vector->then, "exporter"), exporter_exit, observed);
    conformance_text_append(observed, "}}");
}

/**
 * Runs a vector's exporting program, then the program it witnesses, which imports from it, and stops the exporter once
 * that ended, or at its own `stopAfter`.
 */
static int drives_two_programs(conformance_world *world, const conformance_vector *vector, const char *run,
                               conformance_text *observed) {
    const weivel_json_value *exporter_given = member(vector->given, "exporter");
    const char *slash = strrchr(run, '/');
    char exporting_run[HOST_PATH / 2 + 16];
    char host_copy[HOST_PATH * 2];
    char base[HOST_PATH];
    char copy_directory[HOST_PATH];
    exporting exporter;
    uint32_t exit_code = 0;
    uint32_t exporter_exit;
    int ran;
    snprintf(exporting_run, sizeof exporting_run, "%s-exporter", run);
    snprintf(copy_directory, sizeof copy_directory, "%s/stub-host", exporting_run);
    if (!conformance_make_endpoint_base(slash == NULL ? run : slash + 1, base, sizeof base)) {
        return conformance_world_fail(world, "the vector's endpoints could not be made", run);
    }
    if (!writes_the_run(world, exporting_run, exporter_given, base) ||
        !writes_the_run(world, run, vector->given, base) ||
        !copies_the_stub_host(world, copy_directory, host_copy, sizeof host_copy) ||
        !starts_the_exporter(world, exporting_run, exporter_given, host_copy, &exporter)) {
        conformance_remove_endpoint_base(base);
        return conformance_world_fail(world, "the exporting program could not be laid out or started", exporting_run);
    }
    ran = runs_the_program(world, run, vector->given, exporter.sender.line != NULL ? exporter.running : NULL,
                           &exit_code);
    exporter_exit = stops_the_exporter(&exporter);
    conformance_remove_endpoint_base(base);
    if (!ran) {
        return 0;
    }
    if (exporter.sender.timed_out) {
        return conformance_world_fail(world, "the exporter's stopAfter line never appeared within the bound",
                                      exporter.sender.line);
    }
    witness_both(run, exporting_run, vector, exit_code, exporter_exit, observed);
    return 1;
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
    if (member(vector->given, "exporter") != NULL) {
        return drives_two_programs(world, vector, run, observed);
    }
    if (!writes_the_run(world, run, vector->given, NULL) || !runs_the_program(world, run, vector->given, NULL, &exit_code)) {
        return 0;
    }
    witness(run, vector, exit_code, observed);
    return 1;
}
