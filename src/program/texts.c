#define _CRT_SECURE_NO_WARNINGS

#include "program.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOG_LINE 1024
/** How often a wait for a time of the system's clock reads that clock again. */
#define CLOCK_READING_MILLIS 1000

#if defined(WEIVEL_C_TESTING)
uint32_t weivel_c_testing_details_refused;
#endif

char *program_copy_text(const char *text) {
    size_t length;
    char *copy;
    if (text == NULL) {
        return NULL;
    }
    length = strlen(text);
    copy = malloc(length + 1);
    if (copy != NULL) {
        memcpy(copy, text, length + 1);
    }
    return copy;
}

char *program_format_list(const char *format, va_list listed) {
    va_list measuring;
    int length;
    char *made;
    va_copy(measuring, listed);
    length = vsnprintf(NULL, 0, format, measuring);
    va_end(measuring);
    if (length < 0) {
        return NULL;
    }
    made = malloc((size_t)length + 1);
    if (made != NULL) {
        vsnprintf(made, (size_t)length + 1, format, listed);
    }
    return made;
}

char *program_detail(const char *format, ...) {
    va_list listed;
    char *made;
#if defined(WEIVEL_C_TESTING)
    if (weivel_c_testing_details_refused) {
        return NULL;
    }
#endif
    va_start(listed, format);
    made = program_format_list(format, listed);
    va_end(listed);
    return made;
}

char *program_format(const char *format, ...) {
    va_list listed;
    char *made;
    va_start(listed, format);
    made = program_format_list(format, listed);
    va_end(listed);
    return made;
}

void program_log(const weivel_c_log *log, uint32_t level, const char *format, ...) {
    weivel_c_log_record record = WEIVEL_INIT(weivel_c_log_record);
    char line[LOG_LINE];
    va_list listed;
    if (log->write == NULL) {
        return;
    }
    va_start(listed, format);
    vsnprintf(line, sizeof line, format, listed);
    va_end(listed);
    record.level = level;
    record.text = line;
    log->write(log->data, &record);
}

char *program_read_file(const char *path, size_t *length) {
    FILE *file = fopen(path, "rb");
    char *read = NULL;
    long size = 0;
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) == 0 && (size = ftell(file)) >= 0 && fseek(file, 0, SEEK_SET) == 0) {
        read = malloc((size_t)size + 1);
        if (read != NULL && fread(read, 1, (size_t)size, file) != (size_t)size) {
            free(read);
            read = NULL;
        }
    }
    fclose(file);
    if (read != NULL) {
        read[size] = '\0';
        *length = (size_t)size;
    }
    return read;
}

const char *program_refusal_text(const weivel_standard_service_refusal *refusal) {
    return refusal->detail != NULL && refusal->detail[0] != '\0' ? refusal->detail : "no detail was given";
}

weivel_c_status weivel_c_stop_request_make(weivel_c_stop_request **stop) {
    weivel_c_stop_request *made;
    if (stop == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *stop = NULL;
    made = calloc(1, sizeof *made);
    if (made == NULL) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    made->signal = program_signal_make();
    if (made->signal == NULL) {
        free(made);
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    *stop = made;
    return WEIVEL_C_STATUS_OK;
}

/** Under the lock and once `requested` is set: each closes a race that no steady test can show. */
static void gives_up_when_requested(weivel_c_stop_request *stop) {
    if (stop->requested && stop->gives_up != NULL) {
        stop->gives_up(stop->gives_up_context);
    }
}

weivel_c_status weivel_c_stop_request_request(weivel_c_stop_request *stop) {
    if (stop == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    program_signal_lock(stop->signal);
    stop->requested = 1;
    gives_up_when_requested(stop);
    program_signal_wake(stop->signal);
    program_signal_unlock(stop->signal);
    return WEIVEL_C_STATUS_OK;
}

void program_stop_have_give_up(weivel_c_stop_request *stop, void (*gives_up)(void *context), void *context) {
    program_signal_lock(stop->signal);
    stop->gives_up = gives_up;
    stop->gives_up_context = context;
    gives_up_when_requested(stop);
    program_signal_unlock(stop->signal);
}

int program_stop_is_requested(weivel_c_stop_request *stop) {
    int requested;
    program_signal_lock(stop->signal);
    requested = (int)stop->requested;
    program_signal_unlock(stop->signal);
    return requested;
}

weivel_c_status weivel_c_stop_request_is_requested(weivel_c_stop_request *stop, uint32_t *requested) {
    if (stop == NULL || requested == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *requested = (uint32_t)program_stop_is_requested(stop);
    return WEIVEL_C_STATUS_OK;
}

weivel_c_status weivel_c_stop_request_free(weivel_c_stop_request *stop) {
    if (stop != NULL) {
        program_signal_free(stop->signal);
        free(stop->holding);
        free(stop);
    }
    return WEIVEL_C_STATUS_OK;
}

void program_stop_tell_leaving(weivel_c_stop_request *stop) {
    program_signal_lock(stop->signal);
    stop->stage = RUN_LEAVING;
    program_signal_wake(stop->signal);
    program_signal_unlock(stop->signal);
}

void program_stop_note_holding(weivel_c_stop_request *stop, char *line) {
    program_signal_lock(stop->signal);
    free(stop->holding);
    stop->holding = line;
    program_signal_unlock(stop->signal);
}

void program_stop_note_waiting(weivel_c_stop_request *stop, const char *line) {
    program_stop_note_holding(stop, program_copy_text(line));
}

void program_stop_note_stopped(weivel_c_stop_request *stop, uint32_t exit_code) {
    program_signal_lock(stop->signal);
    stop->stage = RUN_STOPPED;
    stop->exit_code = exit_code;
    stop->signals_until_stopped = program_terminate_signals();
    program_signal_wake(stop->signal);
    program_signal_unlock(stop->signal);
}

/**
 * Under the lock: waits until the request changes, or for a while at most, up to the time `until`, negative for none.
 *
 * @implNote `until` is a time of the system's clock, which may be set and which goes on while the machine sleeps, and
 * the wait follows neither, so the clock is read again every second.
 */
static void awaits_a_change(weivel_c_stop_request *stop, int64_t until) {
    int64_t left = until - program_now_millis();
    if (until < 0) {
        program_signal_wait(stop->signal);
    } else {
        program_signal_wait_for(stop->signal, left < CLOCK_READING_MILLIS ? left : CLOCK_READING_MILLIS);
    }
}

program_wait_end program_stop_wait_or_wake(weivel_c_stop_request *stop, int64_t until) {
    program_wait_end end;
    program_signal_lock(stop->signal);
    while (!stop->requested && !stop->woken && (until < 0 || program_now_millis() < until)) {
        awaits_a_change(stop, until);
    }
    if (stop->requested) {
        end = WAIT_STOPPED;
    } else if (until >= 0 && program_now_millis() >= until) {
        end = WAIT_TIMED_OUT;
    } else {
        end = WAIT_WOKEN;
        stop->woken = 0;
    }
    program_signal_unlock(stop->signal);
    return end;
}

void program_stop_wake(void *stop) {
    weivel_c_stop_request *woken = stop;
    program_signal_lock(woken->signal);
    woken->woken = 1;
    program_signal_wake(woken->signal);
    program_signal_unlock(woken->signal);
}
