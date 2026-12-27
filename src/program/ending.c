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
    /** Whether a terminate signal that arrived after the run ends the process, and not the bound. */
    int is_asked_after_the_run;
    /** Guards `is_due` and `is_told`. */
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
        if (program_terminate_signals() > 0) {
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
    } else if (stop->holding != NULL) {
        said = program_copy_text(stop->holding);
    } else {
        said = program_copy_text(stop->stage == RUN_LEAVING ? "its plugins left, but the run did not end"
                                                            : "the run is still at its plan");
    }
    program_signal_unlock(stop->signal);
    return said;
}

static void say_why(const bounded_end *end) {
    char *held = what_holds(end->stop);
    const char *said = held == NULL ? "out of memory" : held;
    if (end->is_asked_after_the_run) {
        fprintf(stderr, "weivel-host: asked to end after its run, so its process is ended: %s\n", said);
    } else {
        fprintf(stderr, "weivel-host: the run did not end within %u milliseconds, so its process is ended: %s\n",
                (unsigned)end->bound_millis, said);
    }
    free(held);
}

/**
 * Says what has not ended and writes out every stream, once that is due.
 *
 * @implNote On a thread of its own, since a pipe nobody reads or a stream a plugin holds would never let it go on.
 */
static void tell(void *data) {
    bounded_end *end = data;
    program_signal_lock(end->telling);
    while (!end->is_due) {
        program_signal_wait(end->telling, -1);
    }
    program_signal_unlock(end->telling);
    say_why(end);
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

static int is_asked_after_the_run(weivel_c_stop_request *stop) {
    int is_asked;
    program_signal_lock(stop->signal);
    is_asked = stop->stage == RUN_STOPPED && program_terminate_signals() != stop->signals_until_stopped;
    program_signal_unlock(stop->signal);
    return is_asked;
}

static void await_the_bound(bounded_end *end) {
    int64_t until = program_awake_millis() + end->bound_millis;
    while (!end->is_asked_after_the_run && program_awake_millis() < until) {
        program_sleep_millis(SIGNAL_POLL_MILLIS);
        end->is_asked_after_the_run = is_asked_after_the_run(end->stop);
    }
}

static void bound(void *data) {
    bounded_end *end = data;
    await_the_end_of_the_plan(end->stop);
    await_the_bound(end);
    have_it_told(end);
    program_end_process(code_to_end_with(end->stop));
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
