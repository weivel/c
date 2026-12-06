#include "program.h"

#include <stdio.h>
#include <string.h>

#define PATH_CAPACITY 4096
#define SIGNAL_POLL_MILLIS 20

static const char USAGE[] = "usage: weivel-host [--core <core library>] <host library> [arguments...]";

/** The command line read into a run's options. */
typedef struct command_line {
    weivel_c_program_options options;
    char core[PATH_CAPACITY];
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
    while (at < argument_count && strncmp(arguments[at], "--", 2) == 0) {
        if (strcmp(arguments[at], "--core") == 0 && at + 1 < argument_count) {
            core = arguments[at + 1];
            at += 2;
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

/** What forwards the terminate signals to a run, until the run has ended. */
typedef struct forwarding {
    weivel_c_stop_request *stop;
    /** Set once the run has ended, so forwarding ends. */
    weivel_c_stop_request *ended;
} forwarding;

/**
 * @implNote A handler may only set a flag, so a thread of the program's reads it and makes the request. It runs from
 * before `start` is called, so a signal that arrives before `start` answered is kept as weivel/host.h asks.
 */
static void forwards_signals(void *data) {
    forwarding *forwarded = data;
    while (!program_stop_is_requested(forwarded->ended)) {
        if (program_terminate_signalled()) {
            weivel_c_stop_request_request(forwarded->stop);
            return;
        }
        program_stop_wait(forwarded->ended, program_now_millis() + SIGNAL_POLL_MILLIS);
    }
}

/** Runs the read command line to its end, each terminate signal a stop request. Answers the run's exit code. */
static uint32_t runs_forwarding_signals(command_line *read) {
    forwarding forwarded = {NULL, NULL};
    program_thread *forwarder = NULL;
    uint32_t exit_code = WEIVEL_C_PROGRAM_FAILED_RUN_EXIT;
    if (weivel_c_stop_request_make(&forwarded.stop) == WEIVEL_C_STATUS_OK &&
        weivel_c_stop_request_make(&forwarded.ended) == WEIVEL_C_STATUS_OK) {
        forwarder = program_thread_start(forwards_signals, &forwarded);
    }
    if (forwarder == NULL) {
        fprintf(stderr, "weivel-host: the run could not be started\n");
    } else {
        read->options.stop = forwarded.stop;
        if (weivel_c_program_run(&read->options, &exit_code) != WEIVEL_C_STATUS_OK) {
            fprintf(stderr, "weivel-host: the run could not be started\n");
        }
        weivel_c_stop_request_request(forwarded.ended);
        program_thread_join(forwarder);
    }
    weivel_c_stop_request_free(forwarded.ended);
    weivel_c_stop_request_free(forwarded.stop);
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
    weivel_c_program_process_exit_code(runs_forwarding_signals(&read), &process_code);
    return process_code;
}
