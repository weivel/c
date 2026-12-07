/**
 * @file
 * The C plugin a `host` layer vector runs: one shared library, copied by the suite to each plugin's entry path, that
 * does what the vector's `given.plugins` says of that plugin. It reads that from the steps file the suite writes beside
 * the copy, `<entry>.steps`, one directive per line, so each copy is one plugin and keeps its own state:
 *
 * - `directory <path>`, the run directory a `waitFor` step looks in;
 * - `step <step>`, a step of its activation, in order;
 * - `provide <service id>`, a service its activation registers as methods before its steps, then `method <name>` for
 *   each method of it;
 * - `action <name>`, an action of its entry;
 * - `then <step>`, `echo`, `answer <JSON>` and `throw <text>`, each of the method or action declared last.
 *
 * A step is `log <message>`, `log-setting <key>`, `set <key> <JSON>`, `absent <service id>`, `call-scoped <service id>`,
 * `wait-for <file name>`, `pause <milliseconds>` or `throw <text>`, as the kit's docs/vectors/layer/host.md says each
 * acts.
 *
 * @implNote MSVC calls the standard `fopen` unsafe unless told not to before any header is read; glibc declares
 * `dladdr` only with _GNU_SOURCE.
 */

#define _CRT_SECURE_NO_WARNINGS
#if !defined(_WIN32) && !defined(__APPLE__)
#define _GNU_SOURCE
#endif

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define HOST_PLUGIN_EXPORT __declspec(dllexport)
#else
#include <dlfcn.h>
#include <time.h>
#define HOST_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

#include <weivel/c/context/operations.h>
#include <weivel/c/host/entry.h>
#include <weivel/json.h>
#include <weivel/services.h>

#include "stub_host_echo.h"

#define LINE_TEXT 1024
#define MOST_STEPS 32
#define MOST_OPERATIONS 16
#define MOST_SERVICES 4
#define WAIT_BOUND_MILLIS 30000
#define WAIT_POLL_MILLIS 10

typedef struct plugin_step {
    char kind[32];
    char text[LINE_TEXT];
} plugin_step;

/** How an operation answers once its steps ran. */
typedef enum ending { ENDS_ANSWERING_NOTHING, ENDS_ECHOING, ENDS_ANSWERING, ENDS_THROWING } ending;

typedef struct plugin_operation {
    weivel_c_operation operation;
    char name[LINE_TEXT];
    plugin_step steps[MOST_STEPS];
    uint32_t step_count;
    uint32_t ends;
    char ending_text[LINE_TEXT];
} plugin_operation;

typedef struct plugin_service {
    char id[LINE_TEXT];
    const weivel_c_operation *listed[MOST_OPERATIONS];
    weivel_c_methods methods;
} plugin_service;

static char run_directory[LINE_TEXT];

/**
 * Writes a format into a buffer, cut short when it does not fit, and answers what vsnprintf answers.
 *
 * @implNote Every text the fixture writes is cut short on purpose when it is long, which an optimised gcc warns of
 * for a bounded call it can see into, so the call goes through a list it cannot.
 */
static int write_bounded(char *to, size_t capacity, const char *format, ...) {
    va_list listed;
    int written;
    va_start(listed, format);
    written = vsnprintf(to, capacity, format, listed);
    va_end(listed);
    return written;
}
static plugin_step activation_steps[MOST_STEPS];
static uint32_t activation_step_count;
static plugin_operation operations[MOST_OPERATIONS];
static uint32_t operation_count;
static const weivel_c_operation *actions[MOST_OPERATIONS];
static uint32_t action_count;
static plugin_service services[MOST_SERVICES];
static uint32_t service_count;
static weivel_c_context *plugin_context;
static char failure[LINE_TEXT];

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

/** Writes the path of this very copy of the library into `path`. Answers 1, or 0. */
static int own_path(char *path, size_t capacity) {
#if defined(_WIN32)
    HMODULE module = NULL;
    wchar_t wide[MAX_PATH * 4];
    DWORD length;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)(const void *)run_directory, &module)) {
        return 0;
    }
    length = GetModuleFileNameW(module, wide, (DWORD)(sizeof wide / sizeof wide[0]));
    if (length == 0 || length >= sizeof wide / sizeof wide[0]) {
        return 0;
    }
    return WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, (int)capacity, NULL, NULL) > 0;
#else
    Dl_info found;
    if (dladdr((const void *)run_directory, &found) == 0 || found.dli_fname == NULL) {
        return 0;
    }
    return write_bounded(path, capacity, "%s", found.dli_fname) < (int)capacity;
#endif
}

static plugin_operation *declare_operation(const char *name) {
    plugin_operation *made;
    if (operation_count == MOST_OPERATIONS) {
        return NULL;
    }
    made = &operations[operation_count++];
    memset(made, 0, sizeof *made);
    made->operation.size = (uint32_t)sizeof made->operation;
    write_bounded(made->name, sizeof made->name, "%s", name);
    made->operation.name = made->name;
    made->operation.data = made;
    return made;
}

static void add_step(plugin_step *steps, uint32_t *count, const char *line) {
    const char *space = strchr(line, ' ');
    size_t kind = space == NULL ? strlen(line) : (size_t)(space - line);
    if (*count == MOST_STEPS || kind >= sizeof steps[0].kind) {
        return;
    }
    memcpy(steps[*count].kind, line, kind);
    steps[*count].kind[kind] = '\0';
    write_bounded(steps[*count].text, sizeof steps[*count].text, "%s", space == NULL ? "" : space + 1);
    (*count)++;
}

static weivel_c_status call_operation(void *data, const weivel_standard_value *arguments,
                                      weivel_c_operation_answer *answer);

/** Reads one directive into the plugin's behaviour; `current` is the operation declared last. */
static void read_directive(char *line, plugin_operation **current) {
    if (strncmp(line, "directory ", 10) == 0) {
        write_bounded(run_directory, sizeof run_directory, "%s", line + 10);
    } else if (strncmp(line, "step ", 5) == 0) {
        add_step(activation_steps, &activation_step_count, line + 5);
    } else if (strncmp(line, "provide ", 8) == 0 && service_count < MOST_SERVICES) {
        write_bounded(services[service_count].id, LINE_TEXT, "%s", line + 8);
        services[service_count].methods.size = (uint32_t)sizeof services[service_count].methods;
        services[service_count].methods.operations = services[service_count].listed;
        service_count++;
    } else if (strncmp(line, "method ", 7) == 0 && service_count > 0) {
        plugin_service *service = &services[service_count - 1];
        *current = declare_operation(line + 7);
        if (*current != NULL && service->methods.count < MOST_OPERATIONS) {
            (*current)->operation.call = call_operation;
            service->listed[service->methods.count++] = &(*current)->operation;
        }
    } else if (strncmp(line, "action ", 7) == 0) {
        *current = declare_operation(line + 7);
        if (*current != NULL) {
            (*current)->operation.call = call_operation;
            actions[action_count++] = &(*current)->operation;
        }
    } else if (*current != NULL && strncmp(line, "then ", 5) == 0) {
        add_step((*current)->steps, &(*current)->step_count, line + 5);
    } else if (*current != NULL && strcmp(line, "echo") == 0) {
        (*current)->ends = ENDS_ECHOING;
    } else if (*current != NULL && strncmp(line, "answer ", 7) == 0) {
        (*current)->ends = ENDS_ANSWERING;
        write_bounded((*current)->ending_text, sizeof (*current)->ending_text, "%s", line + 7);
    } else if (*current != NULL && strncmp(line, "throw ", 6) == 0) {
        (*current)->ends = ENDS_THROWING;
        write_bounded((*current)->ending_text, sizeof (*current)->ending_text, "%s", line + 6);
    }
}

static int read_behaviour(void) {
    char path[LINE_TEXT];
    char line[LINE_TEXT * 2];
    plugin_operation *current = NULL;
    FILE *file;
    if (!own_path(path, sizeof path - 8)) {
        return 0;
    }
    strcat(path, ".steps");
    file = fopen(path, "r");
    if (file == NULL) {
        return 0;
    }
    while (fgets(line, sizeof line, file) != NULL) {
        line[strcspn(line, "\r\n")] = '\0';
        read_directive(line, &current);
    }
    fclose(file);
    return 1;
}

static int fail(const char *format, const char *text) {
    write_bounded(failure, sizeof failure, format, text);
    return 0;
}

static const void *service_of(const char *id) {
    void *service = NULL;
    if (weivel_c_context_get_service(plugin_context, id, &service, NULL) != WEIVEL_C_STATUS_OK) {
        return NULL;
    }
    return service;
}

static int log_line(const char *message) {
    const weivel_standard_log *log = service_of(weivel_standard_service_log());
    if (log == NULL) {
        return fail("no log was offered to write %s to", message);
    }
    return log->write(log->context, WEIVEL_STANDARD_LOG_INFO, message, NULL, NULL) == WEIVEL_STATUS_OK ||
           fail("the log refused %s", message);
}

/** Writes a number in the shortest form that reads back as the same double. */
static void write_number(char *text, size_t capacity, double number) {
    int precision;
    for (precision = 1; precision <= 17; precision++) {
        write_bounded(text, capacity, "%.*g", precision, number);
        if (strtod(text, NULL) == number) {
            return;
        }
    }
}

static int log_setting(const char *key) {
    const weivel_standard_config *config = service_of(weivel_standard_service_config());
    weivel_standard_setting_answer answer = WEIVEL_INIT(weivel_standard_setting_answer);
    char value[LINE_TEXT];
    char line[LINE_TEXT * 2];
    weivel_status read = config == NULL ? WEIVEL_STATUS_REFUSED : config->get(config->context, key, &answer, NULL);
    if (read != WEIVEL_STATUS_OK && read != WEIVEL_STATUS_NONE) {
        return fail("the setting %s could not be read", key);
    }
    switch (answer.value.kind) {
    case WEIVEL_STANDARD_SETTING_TEXT:
        write_bounded(value, sizeof value, "%s", answer.value.text);
        break;
    case WEIVEL_STANDARD_SETTING_NUMBER:
        write_number(value, sizeof value, answer.value.number);
        break;
    case WEIVEL_STANDARD_SETTING_BOOLEAN:
        write_bounded(value, sizeof value, "%s", answer.value.boolean ? "true" : "false");
        break;
    default:
        write_bounded(value, sizeof value, "none");
    }
    config->release_answer(config->context, &answer);
    write_bounded(line, sizeof line, "%s=%s", key, value);
    return log_line(line);
}

static int set_setting(const char *key_and_value) {
    const weivel_standard_config *config = service_of(weivel_standard_service_config());
    weivel_standard_setting_value value;
    weivel_json_error error = WEIVEL_INIT(weivel_json_error);
    const char *space = strchr(key_and_value, ' ');
    char key[LINE_TEXT];
    weivel_json_value *read;
    int stored;
    if (config == NULL || space == NULL) {
        return fail("the setting %s could not be stored", key_and_value);
    }
    write_bounded(key, sizeof key, "%.*s", (int)(space - key_and_value), key_and_value);
    read = weivel_json_parse(space + 1, strlen(space + 1), &error);
    memset(&value, 0, sizeof value);
    if (weivel_json_kind_of(read) == WEIVEL_JSON_STRING) {
        value.kind = WEIVEL_STANDARD_SETTING_TEXT;
        value.text = weivel_json_as_string(read);
        value.text_length = weivel_json_string_length(read);
    } else if (weivel_json_kind_of(read) == WEIVEL_JSON_BOOL) {
        int boolean = 0;
        weivel_json_as_bool(read, &boolean);
        value.kind = WEIVEL_STANDARD_SETTING_BOOLEAN;
        value.boolean = (uint32_t)boolean;
    } else {
        value.kind = WEIVEL_STANDARD_SETTING_NUMBER;
        weivel_json_as_double(read, &value.number);
    }
    stored = read != NULL && config->set(config->context, key, &value, NULL) == WEIVEL_STATUS_OK;
    weivel_json_free(read);
    return stored || fail("the setting %s could not be stored", key);
}

/** Logs what the scope service `id` answers as its plugin's name, or that the plugin was offered none under it. */
static int call_scoped(const char *id) {
    const stub_host_echo *echo = service_of(id);
    const char *name = NULL;
    char line[LINE_TEXT * 2];
    if (echo == NULL) {
        write_bounded(line, sizeof line, "%s absent", id);
        return log_line(line);
    }
    if (!WEIVEL_STANDARD_OFFERS(stub_host_echo, echo, plugin_name) ||
        echo->plugin_name(echo->context, &name) != WEIVEL_STATUS_OK || name == NULL) {
        return fail("%s answered no name", id);
    }
    write_bounded(line, sizeof line, "%s answered %s", id, name);
    return log_line(line);
}

static int file_exists(const char *name) {
    char path[LINE_TEXT * 2];
    FILE *file;
    write_bounded(path, sizeof path, "%s/%s", run_directory, name);
    file = fopen(path, "rb");
    if (file != NULL) {
        fclose(file);
    }
    return file != NULL;
}

static int wait_for(const char *name) {
    unsigned waited;
    for (waited = 0; waited < WAIT_BOUND_MILLIS; waited += WAIT_POLL_MILLIS) {
        if (file_exists(name)) {
            return 1;
        }
        sleep_millis(WAIT_POLL_MILLIS);
    }
    return fail("%s never appeared", name);
}

static int run_step(const plugin_step *step) {
    if (strcmp(step->kind, "log") == 0) {
        return log_line(step->text);
    }
    if (strcmp(step->kind, "log-setting") == 0) {
        return log_setting(step->text);
    }
    if (strcmp(step->kind, "set") == 0) {
        return set_setting(step->text);
    }
    if (strcmp(step->kind, "absent") == 0) {
        return service_of(step->text) == NULL || fail("%s answered something", step->text);
    }
    if (strcmp(step->kind, "call-scoped") == 0) {
        return call_scoped(step->text);
    }
    if (strcmp(step->kind, "wait-for") == 0) {
        return wait_for(step->text);
    }
    if (strcmp(step->kind, "pause") == 0) {
        sleep_millis((unsigned)atoi(step->text));
        return 1;
    }
    if (strcmp(step->kind, "throw") == 0) {
        return fail("%s", step->text);
    }
    return fail("the step %s is not known", step->kind);
}

static int run_steps(const plugin_step *steps, uint32_t count) {
    uint32_t at;
    for (at = 0; at < count; at++) {
        if (!run_step(&steps[at])) {
            return 0;
        }
    }
    return 1;
}

/** A value tree built from parsed JSON, and the JSON its texts point into. */
typedef struct built_value {
    weivel_json_value *json;
    weivel_standard_value root;
} built_value;

static int build(const weivel_json_value *json, weivel_standard_value *value);

static int build_items(const weivel_json_value *json, weivel_standard_value *value) {
    size_t at;
    weivel_standard_value *items = calloc(weivel_json_array_length(json) + 1, sizeof *items);
    value->kind = WEIVEL_STANDARD_VALUE_LIST;
    value->items = items;
    value->count = weivel_json_array_length(json);
    for (at = 0; items != NULL && at < value->count; at++) {
        if (!build(weivel_json_array_at(json, at), &items[at])) {
            return 0;
        }
    }
    return items != NULL;
}

static int build_entries(const weivel_json_value *json, weivel_standard_value *value) {
    size_t at;
    weivel_standard_entry *entries = calloc(weivel_json_object_size(json) + 1, sizeof *entries);
    value->kind = WEIVEL_STANDARD_VALUE_RECORD;
    value->entries = entries;
    value->count = weivel_json_object_size(json);
    for (at = 0; entries != NULL && at < value->count; at++) {
        entries[at].key = weivel_json_object_key_at(json, at);
        entries[at].key_length = strlen(entries[at].key);
        if (!build(weivel_json_object_value_at(json, at), &entries[at].value)) {
            return 0;
        }
    }
    return entries != NULL;
}

static int build(const weivel_json_value *json, weivel_standard_value *value) {
    int boolean = 0;
    memset(value, 0, sizeof *value);
    switch (weivel_json_kind_of(json)) {
    case WEIVEL_JSON_NULL:
        value->kind = WEIVEL_STANDARD_VALUE_NULL;
        return 1;
    case WEIVEL_JSON_BOOL:
        weivel_json_as_bool(json, &boolean);
        value->kind = WEIVEL_STANDARD_VALUE_BOOLEAN;
        value->boolean = (uint32_t)boolean;
        return 1;
    case WEIVEL_JSON_NUMBER:
        value->kind = WEIVEL_STANDARD_VALUE_NUMBER;
        return weivel_json_as_double(json, &value->number);
    case WEIVEL_JSON_STRING:
        value->kind = WEIVEL_STANDARD_VALUE_TEXT;
        value->text = weivel_json_as_string(json);
        value->length = weivel_json_string_length(json);
        return 1;
    case WEIVEL_JSON_ARRAY:
        return build_items(json, value);
    default:
        return build_entries(json, value);
    }
}

static void free_built(const weivel_standard_value *value) {
    size_t at;
    if (value->kind == WEIVEL_STANDARD_VALUE_LIST && value->items != NULL) {
        for (at = 0; at < value->count; at++) {
            free_built(&value->items[at]);
        }
        free((void *)value->items);
    } else if (value->kind == WEIVEL_STANDARD_VALUE_RECORD && value->entries != NULL) {
        for (at = 0; at < value->count; at++) {
            free_built(&value->entries[at].value);
        }
        free((void *)value->entries);
    }
}

static void release_built(void *data, weivel_c_operation_answer *answer) {
    built_value *built = data;
    (void)answer;
    free_built(&built->root);
    weivel_json_free(built->json);
    free(built);
}

static weivel_c_status answer_json(const char *text, weivel_c_operation_answer *answer) {
    weivel_json_error error = WEIVEL_INIT(weivel_json_error);
    built_value *built = calloc(1, sizeof *built);
    if (built == NULL) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    built->json = weivel_json_parse(text, strlen(text), &error);
    answer->release = release_built;
    answer->release_data = built;
    if (built->json == NULL || !build(built->json, &built->root)) {
        answer->reason = "the answer could not be built";
        return WEIVEL_C_STATUS_FAILED;
    }
    answer->result = built->root;
    return WEIVEL_C_STATUS_OK;
}

static weivel_c_status call_operation(void *data, const weivel_standard_value *arguments,
                                      weivel_c_operation_answer *answer) {
    plugin_operation *called = data;
    if (!run_steps(called->steps, called->step_count)) {
        answer->reason = failure;
        return WEIVEL_C_STATUS_FAILED;
    }
    switch (called->ends) {
    case ENDS_ECHOING:
        answer->result = *arguments;
        return WEIVEL_C_STATUS_OK;
    case ENDS_ANSWERING:
        return answer_json(called->ending_text, answer);
    case ENDS_THROWING:
        answer->reason = called->ending_text;
        return WEIVEL_C_STATUS_FAILED;
    default:
        return WEIVEL_C_STATUS_OK;
    }
}

static uint32_t activate(void *data, weivel_c_context *context, weivel_c_completion *completion,
                         const char **reason) {
    uint32_t at;
    (void)data;
    (void)completion;
    plugin_context = context;
    for (at = 0; at < service_count; at++) {
        if (weivel_c_context_register_methods(context, services[at].id, &services[at].methods, NULL, NULL, NULL) !=
            WEIVEL_C_STATUS_OK) {
            fail("%s could not be registered", services[at].id);
            *reason = failure;
            return WEIVEL_C_ENTRY_FAILED;
        }
    }
    if (!run_steps(activation_steps, activation_step_count)) {
        *reason = failure;
        return WEIVEL_C_ENTRY_FAILED;
    }
    return WEIVEL_C_ENTRY_DONE;
}

HOST_PLUGIN_EXPORT weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry);

HOST_PLUGIN_EXPORT weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry) {
    if (!read_behaviour()) {
        return WEIVEL_C_STATUS_FAILED;
    }
    entry->activate = activate;
    if (entry->size >= sizeof *entry) {
        entry->actions = actions;
        entry->action_count = action_count;
    }
    return WEIVEL_C_STATUS_OK;
}
