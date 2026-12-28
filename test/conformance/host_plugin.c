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
 * - `then <step>`, `echo`, `answer <JSON>` and `throw <text>`, each of the method or action declared last;
 * - `hear <step>`, a step the listener of the `subscribe` step read last runs each time it hears an event;
 * - `relay-provide`, which provides its implementation of `stub-host.relay` (host_plugin_relay.h) before its steps,
 *   or `relay-provide-cut-short` one whose `size` ends before `wait`, or `relay-provide-passing-on` one
 *   whose `wait` answers what the relay of another plugin answers it; `relay-provide-also <capability>` provides the
 *   same implementation under another capability whose contract is the relay's too; `relay-waits-end-on <file name>`
 *   ends each of its waits, as never cancelled, once the file appears in the run directory, a program test's own, and
 *   `relay-waits-linger-until <file name>` keeps each from returning until then, however it ended;
 * - `implement <capability> <operation>`, an operation its implementation of the capability offers, which only
 *   `stub-host.tally` (host_plugin_tally.h) has.
 *
 * A step is `log <message>`, `log-setting <key>`, `set <key> <JSON>`, `absent <service id>`, `call-scoped <service id>`,
 * `wait-for <file name>`, `pause <milliseconds>`, `throw <text>`, `subscribe <topic>`, `subscribe-quiet <topic>`,
 * `publish <times> <topic>`
 * followed by ` <payload JSON>` when it carries one, `release <topic>`, or one of the relay's steps, `greet <name>`,
 * `count <from> <to> <read>`, `wait <ticket>`, `wait-and-cancel <ticket>` and `await-withdrawn`, or
 * `provide <capability>`, as the kit's docs/vectors/layer/host.md says each acts.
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
#include <weivel/events.h>
#include <weivel/json.h>
#include <weivel/services.h>

#include "host_plugin_relay.h"
#include "host_plugin_tally.h"
#include "stub_host_echo.h"

#define LINE_TEXT 1024
#define MOST_STEPS 32
#define MOST_OPERATIONS 16
#define MOST_SERVICES 4
#define MOST_LISTENINGS 8
#define MOST_HEARD_STEPS 4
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

/** One `subscribe` step: its topic, the steps its listener runs, and its subscription while held. */
typedef struct listening {
    char topic[LINE_TEXT];
    /** 1 when what it hears is not written, only its heard steps run. */
    int quiet;
    plugin_step steps[MOST_HEARD_STEPS];
    uint32_t step_count;
    weivel_standard_event_subscription *subscription;
} listening;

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
static listening listenings[MOST_LISTENINGS];
static uint32_t listening_count;
static char failure[LINE_TEXT];
static int provides_the_relay;
static char relay_also[256];
/** 1 once an `implement` directive named a capability or an operation the plugin has no implementation of. */
static int implements_the_unknown;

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

/** A `subscribe` step keeps its listening's number as its text, so the step finds its topic and its heard steps. */
static void keep_listening(plugin_step *step) {
    if (listening_count == MOST_LISTENINGS) {
        return;
    }
    write_bounded(listenings[listening_count].topic, LINE_TEXT, "%s", step->text);
    listenings[listening_count].quiet = strcmp(step->kind, "subscribe-quiet") == 0;
    write_bounded(step->text, sizeof step->text, "%u", (unsigned)listening_count);
    listening_count++;
}

static void add_step_within(plugin_step *steps, uint32_t *count, uint32_t capacity, const char *line) {
    const char *space = strchr(line, ' ');
    size_t kind = space == NULL ? strlen(line) : (size_t)(space - line);
    if (*count == capacity || kind >= sizeof steps[0].kind) {
        return;
    }
    memcpy(steps[*count].kind, line, kind);
    steps[*count].kind[kind] = '\0';
    write_bounded(steps[*count].text, sizeof steps[*count].text, "%s", space == NULL ? "" : space + 1);
    if (strcmp(steps[*count].kind, "subscribe") == 0 || strcmp(steps[*count].kind, "subscribe-quiet") == 0) {
        keep_listening(&steps[*count]);
    }
    (*count)++;
}

static void add_step(plugin_step *steps, uint32_t *count, const char *line) {
    add_step_within(steps, count, MOST_STEPS, line);
}

static weivel_c_status call_operation(void *data, const weivel_standard_value *arguments,
                                      weivel_c_operation_answer *answer);

static int file_exists(const char *name);

/** Reads one directive into the plugin's behaviour; `current` is the operation declared last. */
static void read_directive(char *line, plugin_operation **current) {
    if (strncmp(line, "directory ", 10) == 0) {
        write_bounded(run_directory, sizeof run_directory, "%s", line + 10);
    } else if (strcmp(line, "relay-provide") == 0) {
        provides_the_relay = 1;
    } else if (strcmp(line, "relay-provide-cut-short") == 0) {
        provides_the_relay = 2;
    } else if (strcmp(line, "relay-provide-passing-on") == 0) {
        provides_the_relay = 3;
    } else if (strncmp(line, "relay-waits-end-on ", 19) == 0) {
        relay_end_waits_when(file_exists, line + 19);
    } else if (strncmp(line, "relay-waits-linger-until ", 25) == 0) {
        relay_keep_waits_until(file_exists, line + 25);
    } else if (strncmp(line, "relay-provide-also ", 19) == 0) {
        write_bounded(relay_also, sizeof relay_also, "%s", line + 19);
    } else if (strncmp(line, "implement " TALLY_CAPABILITY " ", sizeof "implement " TALLY_CAPABILITY) == 0) {
        implements_the_unknown |= !tally_offer(line + sizeof "implement " TALLY_CAPABILITY);
    } else if (strncmp(line, "implement ", 10) == 0) {
        implements_the_unknown = 1;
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
    } else if (strncmp(line, "hear ", 5) == 0 && listening_count > 0) {
        listening *last = &listenings[listening_count - 1];
        add_step_within(last->steps, &last->step_count, MOST_HEARD_STEPS, line + 5);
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

static int run_steps(const plugin_step *steps, uint32_t count);
static int build(const weivel_json_value *json, weivel_standard_value *value);
static void free_built(const weivel_standard_value *value);

static const weivel_standard_events *events_offered(void) {
    return service_of(weivel_standard_service_events());
}

/** The plugin's own name, its manifest's import name, which every `heard` and `refused` line names. */
static const char *plugin_name(void) {
    const weivel_manifest *manifest = NULL;
    if (weivel_c_context_manifest(plugin_context, &manifest) != WEIVEL_C_STATUS_OK || manifest == NULL) {
        return "(unknown)";
    }
    return manifest->import_name;
}

static int log_refused(const char *operation, const char *topic) {
    char line[LINE_TEXT * 2];
    write_bounded(line, sizeof line, "refused %s %s %s", operation, plugin_name(), topic);
    return log_line(line);
}

/** The name a provide's refusal is written under: the kit's `contract-mismatch`, or the C status's number. */
static void name_the_refusal(weivel_c_status status, char *name, size_t capacity) {
    if (status == WEIVEL_C_STATUS_CONTRACT_MISMATCH) {
        write_bounded(name, capacity, "%s", "contract-mismatch");
    } else {
        write_bounded(name, capacity, "status-%u", (unsigned)status);
    }
}

/** Provides the plugin's implementation of `capability`, writing `provided <id>` or `refused <code> <subject>`. */
static int provide_step(const char *capability) {
    weivel_c_refusal refusal = WEIVEL_INIT(weivel_c_refusal);
    char line[LINE_TEXT * 2];
    char code[32];
    weivel_c_status status;
    if (strcmp(capability, TALLY_CAPABILITY) != 0 || implements_the_unknown) {
        return fail("the plugin implements no %s", capability);
    }
    status = weivel_c_context_provide_capability(plugin_context, capability, tally_implementation(), NULL, &refusal);
    if (status == WEIVEL_C_STATUS_OK) {
        write_bounded(line, sizeof line, "provided %s", capability);
    } else {
        name_the_refusal(status, code, sizeof code);
        write_bounded(line, sizeof line, "refused %s %s", code, refusal.subject == NULL ? "" : refusal.subject);
    }
    weivel_c_refusal_release(&refusal);
    return log_line(line);
}

/** The letter JSON.stringify escapes a byte with after a backslash, for the five it writes short, or 0. */
static char short_escape(unsigned char byte) {
    switch (byte) {
    case '\b':
        return 'b';
    case '\f':
        return 'f';
    case '\n':
        return 'n';
    case '\r':
        return 'r';
    case '\t':
        return 't';
    default:
        return 0;
    }
}

/** Appends `length` bytes of `from` to the text, cut short when it does not fit. */
static void append_text(char *text, size_t capacity, const char *from, size_t length) {
    size_t used = strlen(text);
    if (used + length >= capacity) {
        length = capacity - used - 1;
    }
    memcpy(text + used, from, length);
    text[used + length] = '\0';
}

static void append_zeros(char *text, size_t capacity, int count) {
    int at;
    for (at = 0; at < count; at++) {
        append_text(text, capacity, "0", 1);
    }
}

/**
 * Writes a finite number as ECMAScript's Number.prototype.toString does: the shortest digits that read back, plain
 * between 1e-7 and 1e21, and in exponent form `d.ddde+n` outside it.
 */
static void write_ecmascript_number(char *text, size_t capacity, double number) {
    char scientific[40];
    char digits[24];
    size_t digit_count = 0;
    int exponent = 0;
    int precision;
    int point;
    const char *at;
    if (number == 0) {
        write_bounded(text, capacity, "0");
        return;
    }
    for (precision = 1; precision <= 17; precision++) {
        write_bounded(scientific, sizeof scientific, "%.*e", precision - 1, number);
        if (strtod(scientific, NULL) == number) {
            break;
        }
    }
    for (at = scientific; *at != '\0' && *at != 'e'; at++) {
        if (*at >= '0' && *at <= '9' && digit_count + 1 < sizeof digits) {
            digits[digit_count++] = *at;
        }
    }
    exponent = *at == 'e' ? atoi(at + 1) : 0;
    while (digit_count > 1 && digits[digit_count - 1] == '0') {
        digit_count--;
    }
    digits[digit_count] = '\0';
    point = exponent + 1;
    text[0] = '\0';
    if (number < 0) {
        append_text(text, capacity, "-", 1);
    }
    if ((int)digit_count <= point && point <= 21) {
        append_text(text, capacity, digits, digit_count);
        append_zeros(text, capacity, point - (int)digit_count);
    } else if (point > 0 && point <= 21) {
        append_text(text, capacity, digits, (size_t)point);
        append_text(text, capacity, ".", 1);
        append_text(text, capacity, digits + point, digit_count - (size_t)point);
    } else if (point > -6 && point <= 0) {
        append_text(text, capacity, "0.", 2);
        append_zeros(text, capacity, -point);
        append_text(text, capacity, digits, digit_count);
    } else {
        char written_exponent[16];
        append_text(text, capacity, digits, 1);
        if (digit_count > 1) {
            append_text(text, capacity, ".", 1);
            append_text(text, capacity, digits + 1, digit_count - 1);
        }
        write_bounded(written_exponent, sizeof written_exponent, "e%c%d", point - 1 >= 0 ? '+' : '-', abs(point - 1));
        append_text(text, capacity, written_exponent, strlen(written_exponent));
    }
}

/** Appends `text` to `json` as a JSON string, escaping what JSON requires. */
static void append_json_text(char *json, size_t capacity, const char *text, size_t length) {
    size_t at;
    size_t used = strlen(json);
    write_bounded(json + used, capacity - used, "\"");
    for (at = 0; at < length; at++) {
        unsigned char byte = (unsigned char)text[at];
        used = strlen(json);
        if (byte == '"' || byte == '\\') {
            write_bounded(json + used, capacity - used, "\\%c", byte);
        } else if (short_escape(byte) != 0) {
            write_bounded(json + used, capacity - used, "\\%c", short_escape(byte));
        } else if (byte < 0x20) {
            write_bounded(json + used, capacity - used, "\\u%04x", byte);
        } else {
            write_bounded(json + used, capacity - used, "%c", byte);
        }
    }
    used = strlen(json);
    write_bounded(json + used, capacity - used, "\"");
}

/** Appends a value as compact JSON, a number in the shortest form that reads back, as the stub host's record does. */
static void append_json_value(char *json, size_t capacity, const weivel_standard_value *value) {
    char number[64];
    size_t used = strlen(json);
    size_t at;
    switch (value->kind) {
    case WEIVEL_STANDARD_VALUE_NULL:
        write_bounded(json + used, capacity - used, "null");
        return;
    case WEIVEL_STANDARD_VALUE_BOOLEAN:
        write_bounded(json + used, capacity - used, "%s", value->boolean ? "true" : "false");
        return;
    case WEIVEL_STANDARD_VALUE_NUMBER:
        write_ecmascript_number(number, sizeof number, value->number);
        write_bounded(json + used, capacity - used, "%s", number);
        return;
    case WEIVEL_STANDARD_VALUE_TEXT:
        append_json_text(json, capacity, value->text, value->length);
        return;
    case WEIVEL_STANDARD_VALUE_LIST:
        write_bounded(json + used, capacity - used, "[");
        for (at = 0; at < value->count; at++) {
            used = strlen(json);
            write_bounded(json + used, capacity - used, "%s", at == 0 ? "" : ",");
            append_json_value(json, capacity, &value->items[at]);
        }
        used = strlen(json);
        write_bounded(json + used, capacity - used, "]");
        return;
    case WEIVEL_STANDARD_VALUE_RECORD:
        write_bounded(json + used, capacity - used, "{");
        for (at = 0; at < value->count; at++) {
            used = strlen(json);
            write_bounded(json + used, capacity - used, "%s", at == 0 ? "" : ",");
            append_json_text(json, capacity, value->entries[at].key, value->entries[at].key_length);
            used = strlen(json);
            write_bounded(json + used, capacity - used, ":");
            append_json_value(json, capacity, &value->entries[at].value);
        }
        used = strlen(json);
        write_bounded(json + used, capacity - used, "}");
        return;
    default:
        write_bounded(json + used, capacity - used, "none");
    }
}

/** Writes what the listener heard, then runs the steps it was given to run on hearing. */
static weivel_status hear_event(void *context, const weivel_standard_event *event) {
    const listening *heard = context;
    char payload[LINE_TEXT];
    char line[LINE_TEXT * 2];
    payload[0] = '\0';
    append_json_value(payload, sizeof payload, &event->payload);
    write_bounded(line, sizeof line, "heard %s %s from %s %s dropped %llu", plugin_name(), event->topic,
                  event->publisher, payload, (unsigned long long)event->dropped);
    if ((!heard->quiet && !log_line(line)) || !run_steps(heard->steps, heard->step_count)) {
        return WEIVEL_STATUS_REFUSED;
    }
    return WEIVEL_STATUS_OK;
}

static int subscribe_step(const char *number) {
    const weivel_standard_events *events = events_offered();
    listening *subscribing = &listenings[atoi(number)];
    weivel_standard_event_listener listener = WEIVEL_INIT(weivel_standard_event_listener);
    if (events == NULL) {
        return fail("no %s was offered to subscribe through", weivel_standard_service_events());
    }
    listener.context = subscribing;
    listener.hear = hear_event;
    if (events->subscribe(events->context, subscribing->topic, &listener, &subscribing->subscription, NULL) !=
        WEIVEL_STATUS_OK) {
        subscribing->subscription = NULL;
        return log_refused("subscribe", subscribing->topic);
    }
    return 1;
}

/** Publishes `<times> <topic> [<payload JSON>]`, the payload of kind NONE when it carries none. */
static int publish_step(const char *text) {
    const weivel_standard_events *events = events_offered();
    weivel_json_error error = WEIVEL_INIT(weivel_json_error);
    weivel_standard_value payload;
    weivel_json_value *json = NULL;
    char topic[LINE_TEXT];
    const char *after_times = strchr(text, ' ');
    const char *after_topic;
    int times = atoi(text);
    int published = 1;
    int at;
    if (events == NULL || after_times == NULL) {
        return fail("no %s was offered to publish through", weivel_standard_service_events());
    }
    after_topic = strchr(after_times + 1, ' ');
    write_bounded(topic, sizeof topic, "%.*s",
                  (int)(after_topic == NULL ? strlen(after_times + 1) : (size_t)(after_topic - after_times - 1)),
                  after_times + 1);
    memset(&payload, 0, sizeof payload);
    if (after_topic != NULL) {
        json = weivel_json_parse(after_topic + 1, strlen(after_topic + 1), &error);
        if (json == NULL || !build(json, &payload)) {
            weivel_json_free(json);
            return fail("the payload of %s could not be built", topic);
        }
    }
    for (at = 0; at < times; at++) {
        if (events->publish(events->context, topic, &payload, NULL) != WEIVEL_STATUS_OK) {
            published = log_refused("publish", topic);
            break;
        }
    }
    free_built(&payload);
    weivel_json_free(json);
    return published;
}

static int release_step(const char *topic) {
    const weivel_standard_events *events = events_offered();
    uint32_t at;
    if (events == NULL) {
        return fail("no %s was offered to release through", weivel_standard_service_events());
    }
    for (at = 0; at < listening_count; at++) {
        if (listenings[at].subscription != NULL && strcmp(listenings[at].topic, topic) == 0) {
            events->release_subscription(events->context, listenings[at].subscription);
            listenings[at].subscription = NULL;
            return 1;
        }
    }
    return log_refused("release", topic);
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
    if (strcmp(step->kind, "subscribe") == 0 || strcmp(step->kind, "subscribe-quiet") == 0) {
        return subscribe_step(step->text);
    }
    if (strcmp(step->kind, "publish") == 0) {
        return publish_step(step->text);
    }
    if (strcmp(step->kind, "release") == 0) {
        return release_step(step->text);
    }
    if (strcmp(step->kind, "provide") == 0) {
        return provide_step(step->text);
    }
    switch (relay_step(step->kind, step->text)) {
    case 1:
        return 1;
    case 0:
        return fail("the relay step %s failed", step->kind);
    default:
        return fail("the step %s is not known", step->kind);
    }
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
    relay_bind(context, plugin_name(), log_line);
    if ((provides_the_relay == 1 && !relay_provide()) || (provides_the_relay == 2 && !relay_provide_cut_short()) ||
        (provides_the_relay == 3 && !relay_provide_passing_on()) ||
        (relay_also[0] != 0 && !relay_provide_as(relay_also))) {
        fail("%s could not be provided", "stub-host.relay");
        *reason = failure;
        return WEIVEL_C_ENTRY_FAILED;
    }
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

/** Wakes every relay wait in flight, which then answers that the provider stopped. */
static uint32_t deactivate(void *data, weivel_c_context *context, weivel_c_completion *completion,
                           const char **reason) {
    (void)data;
    (void)context;
    (void)completion;
    (void)reason;
    relay_stop();
    return WEIVEL_C_ENTRY_DONE;
}

HOST_PLUGIN_EXPORT weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry);
HOST_PLUGIN_EXPORT unsigned host_plugin_relay_calls_after_stop(void);

/** How many calls reached this copy's relay after the plugin was deactivated, which a test reads from the copy. */
HOST_PLUGIN_EXPORT unsigned host_plugin_relay_calls_after_stop(void) {
    return relay_calls_after_stop();
}

HOST_PLUGIN_EXPORT weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry) {
    if (!read_behaviour()) {
        return WEIVEL_C_STATUS_FAILED;
    }
    entry->activate = activate;
    entry->deactivate = deactivate;
    if (entry->size >= sizeof *entry) {
        entry->actions = actions;
        entry->action_count = action_count;
    }
    return WEIVEL_C_STATUS_OK;
}
