#include "program.h"

#include <stdio.h>
#include <stdlib.h>

#define SIGNAL_POLL_MILLIS 20
/** What saying why the process ends, and writing out its streams, may take before it ends without. */
#define LAST_WORDS_MILLIS 1000

/** The end of a process bounded by `bound_millis` from the time its run was asked to end or began to. */
typedef struct bounded_end {
    weivel_c_stop_request *stop;
    uint32_t bound_millis;
    /** Guards `is_told`. */
    program_signal *telling;
    int is_due;
    int is_told;
} bounded_end;

static int is_ending(weivel_c_stop_request *stop) {
    int ending;
    program_signal_lock(stop->signal);
    ending = stop->requested || stop->stage != RUN_AT_ITS_PLAN;
    program_signal_unlock(stop->signal);
    return ending;
}

static void await_the_end_of_the_plan(weivel_c_stop_request *stop) {
    while (!is_ending(stop)) {
        if (program_terminate_signalled()) {
            weivel_c_stop_request_request(stop);
        }
        program_stop_wait(stop, program_now_millis() + SIGNAL_POLL_MILLIS);
    }
}

/** What has not ended, in memory of its own; NULL when memory ran out. */
static char *what_holds(weivel_c_stop_request *stop) {
    char *said;
    program_signal_lock(stop->signal);
    if (stop->stage == RUN_STOPPED) {
        said = program_copy_text("the run ended, but something a plugin or a library left holds the process");
    } else if (stop->leaving != NULL) {
        said = program_format("%s has not left", stop->leaving);
    } else {
        said = program_copy_text(stop->stage == RUN_LEAVING ? "its plugins left, but the run did not end"
                                                            : "the run is still at its plan");
    }
    program_signal_unlock(stop->signal);
    return said;
}

/**
 * Says what has not ended and writes out every stream, once that is due.
 *
 * @implNote On a thread of its own, since a pipe nobody reads or a stream a plugin holds would never let it go on.
 */
static void tell(void *data) {
    bounded_end *end = data;
    char *held;
    program_signal_lock(end->telling);
    while (!end->is_due) {
        program_signal_wait(end->telling, -1);
    }
    program_signal_unlock(end->telling);
    held = what_holds(end->stop);
    fprintf(stderr, "weivel-host: the run did not end within %u milliseconds, so its process is ended: %s\n",
            (unsigned)end->bound_millis, held == NULL ? "out of memory" : held);
    free(held);
    fflush(NULL);
    program_signal_lock(end->telling);
    end->is_told = 1;
    program_signal_wake(end->telling);
    program_signal_unlock(end->telling);
}

static void have_it_told(bounded_end *end) {
    int64_t until = program_awake_millis() + LAST_WORDS_MILLIS;
    program_signal_lock(end->telling);
    end->is_due = 1;
    program_signal_wake(end->telling);
    while (!end->is_told && program_awake_millis() < until) {
        program_signal_wait(end->telling, program_now_millis() + SIGNAL_POLL_MILLIS);
    }
    program_signal_unlock(end->telling);
}

static int code_to_end_with(weivel_c_stop_request *stop) {
    int code = WEIVEL_C_PROGRAM_FAILED_RUN_EXIT;
    program_signal_lock(stop->signal);
    if (stop->stage == RUN_STOPPED) {
        weivel_c_program_process_exit_code(stop->exit_code, &code);
    }
    program_signal_unlock(stop->signal);
    return code;
}

static void bound(void *data) {
    bounded_end *end = data;
    int64_t until;
    int64_t left;
    int exit_code;
    await_the_end_of_the_plan(end->stop);
    until = program_awake_millis() + end->bound_millis;
    while ((left = until - program_awake_millis()) > 0) {
        program_sleep_millis((uint32_t)left);
    }
    exit_code = code_to_end_with(end->stop);
    have_it_told(end);
    program_end_process(exit_code);
}

/**
 * @implNote The thread that tells starts before the run, as on Windows one that starts while a library's own end hangs
 * waits for that end. Where only one of the two threads starts, the other sleeps until the process ends, `end` with it.
 */
int program_bound_the_end(weivel_c_stop_request *stop, uint32_t millis) {
    bounded_end *end = calloc(1, sizeof *end);
    if (end == NULL) {
        return 0;
    }
    end->stop = stop;
    end->bound_millis = millis;
    end->telling = program_signal_make();
    if (end->telling == NULL || program_thread_start(tell, end) == NULL) {
        program_signal_free(end->telling);
        free(end);
        return 0;
    }
    return program_thread_start(bound, end) != NULL;
}
