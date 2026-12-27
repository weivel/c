#include "program.h"

#include <stdio.h>
#include <string.h>

#define PATH_CAPACITY 4096
/** The longest bound of an end that every platform's wait takes. */
#define LONGEST_BOUND_MILLIS 2147483647

static const char USAGE[] = "usage: weivel-host [--core <core library>] [--end-within <milliseconds>] <host library> "
                            "[arguments...]";

/** The command line read into a run's options. */
typedef struct command_line {
    weivel_c_program_options options;
    char core[PATH_CAPACITY];
    /** How long the process may go on once the run was asked to end or began to. */
    uint32_t end_within_millis;
} command_line;

static weivel_c_status write_to_standard_error(void *data, const weivel_c_log_record *record) {
    (void)data;
    if (record->plugin_name != NULL) {
        fprintf(stderr, "weivel-host: %s: %s\n", record->plugin_name, record->text);
    } else {
        fprintf(stderr, "weivel-host: %s\n", record->text);
    }
    return WEIVEL_C_STATUS_OK;
}

/** Reads a whole number of milliseconds from 1 to LONGEST_BOUND_MILLIS. Answers 1, or 0 for any other text. */
static int reads_a_bound(const char *text, uint32_t *millis) {
    uint32_t read = 0;
    const char *at;
    for (at = text; *at >= '0' && *at <= '9' && read <= LONGEST_BOUND_MILLIS / 10; at++) {
        read = read * 10 + (uint32_t)(*at - '0');
    }
    *millis = read;
    return *at == '\0' && read >= 1 && read <= LONGEST_BOUND_MILLIS;
}

/**
 * Reads the command line, the program's own name first, into `read`. Answers NULL, or why it cannot be read.
 *
 * @implNote `--standard` is refused rather than read: the standard is linked into the program, so a path could only
 * name a second copy the program would never call.
 */
static const char *reads(int argument_count, char **arguments, command_line *read) {
    int at = 1;
    const char *core = NULL;
    read->options = (weivel_c_program_options)WEIVEL_INIT(weivel_c_program_options);
    read->end_within_millis = WEIVEL_C_PROGRAM_END_WITHIN_MILLIS;
    while (at < argument_count && strncmp(arguments[at], "--", 2) == 0) {
        if (strcmp(arguments[at], "--core") == 0 && at + 1 < argument_count) {
            core = arguments[at + 1];
            at += 2;
        } else if (strcmp(arguments[at], "--end-within") == 0 && at + 1 < argument_count) {
            if (!reads_a_bound(arguments[at + 1], &read->end_within_millis)) {
                return "weivel-host: --end-within takes a whole number of milliseconds from 1 to 2147483647";
            }
            at += 2;
        } else if (strncmp(arguments[at], "--end-within=", strlen("--end-within=")) == 0) {
            return "weivel-host: --end-within takes its milliseconds as an argument of its own";
        } else if (strcmp(arguments[at], "--standard") == 0) {
            return "weivel-host: --standard is not taken: this program's standard is the one it was linked with";
        } else {
            return USAGE;
        }
    }
    if (at >= argument_count) {
        return USAGE;
    }
    if (core == NULL && !program_library_beside_the_program("weivel_core", read->core, sizeof read->core)) {
        return "weivel-host: the path of the core beside the program is too long";
    }
    read->options.core_library = core != NULL ? core : read->core;
    read->options.host_library = arguments[at];
    read->options.arguments = (const char *const *)(arguments + at + 1);
    read->options.argument_count = (uint32_t)(argument_count - at - 1);
    read->options.log.write = write_to_standard_error;
    return NULL;
}

/**
 * Runs the read command line to its end, each terminate signal a stop request and the end bounded. Answers the run's
 * exit code.
 *
 * @implNote The stop request is never freed: the thread that bounds the end reads it until the process is gone.
 */
static uint32_t runs_bounded(command_line *read) {
    uint32_t exit_code = WEIVEL_C_PROGRAM_FAILED_RUN_EXIT;
    if (weivel_c_stop_request_make(&read->options.stop) != WEIVEL_C_STATUS_OK ||
        !program_bound_the_end(read->options.stop, read->end_within_millis) ||
        weivel_c_program_run(&read->options, &exit_code) != WEIVEL_C_STATUS_OK) {
        fprintf(stderr, "weivel-host: the run could not be started\n");
    }
    return exit_code;
}

weivel_c_status weivel_c_program_process_exit_code(uint32_t exit_code, int *process_code) {
    if (process_code == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *process_code = (int)(exit_code % 256);
    return WEIVEL_C_STATUS_OK;
}

int weivel_c_program_main(int argument_count, char **arguments) {
    command_line read;
    const char *why = reads(argument_count, arguments, &read);
    if (why != NULL) {
        fprintf(stderr, "%s\n", why);
        return WEIVEL_C_PROGRAM_FAILED_RUN_EXIT;
    }
    if (!program_hook_terminate_signals()) {
        fprintf(stderr, "weivel-host: the terminate signals could not be hooked, so only the run itself ends it\n");
    }
    int process_code = WEIVEL_C_PROGRAM_FAILED_RUN_EXIT;
    weivel_c_program_process_exit_code(runs_bounded(&read), &process_code);
    return process_code;
}
