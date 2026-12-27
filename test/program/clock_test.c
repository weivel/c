/**
 * @file
 * The waits of the program where the system's time is set meanwhile: the clock they read is this file's stand-in, which
 * runs as far ahead of the system's as a test says. None of them may wait for a time the system's clock never reaches.
 *
 * @implNote A program's own `clock_gettime` goes before the C library's for all that is linked into it. The real one is
 * asked by a way of its own on each platform, which neither glibc nor Apple's headers declare under strict POSIX.
 */

#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _GNU_SOURCE
#endif

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#if !defined(__APPLE__)
#include <sys/syscall.h>
#endif

#include "check.h"
#include "../../src/program/program.h"

#define HOUR_SECONDS 3600
#define HOUR_MILLIS ((int64_t)HOUR_SECONDS * 1000)
/** What a wait that hangs may take before the platform ends this test for it. */
#define MOST_SECONDS 60

static atomic_int seconds_ahead;

static void read_the_platforms(clockid_t clock, struct timespec *read) {
#if defined(__APPLE__)
    uint64_t nanoseconds = clock_gettime_nsec_np(clock);
    read->tv_sec = (time_t)(nanoseconds / 1000000000u);
    read->tv_nsec = (long)(nanoseconds % 1000000000u);
#else
    syscall(SYS_clock_gettime, clock, read);
#endif
}

int clock_gettime(clockid_t clock, struct timespec *read) {
    read_the_platforms(clock, read);
    if (clock == CLOCK_REALTIME) {
        read->tv_sec += atomic_load(&seconds_ahead);
    }
    return 0;
}

/** The time a wait ends at is read on a clock an hour ahead, as when the system's is set back right after. */
static void a_wait_for_a_while_outlasts_no_change_of_the_time(void) {
    program_signal *signal = program_signal_make();
    int64_t since = program_awake_millis();
    CHECK(signal != NULL);
    atomic_store(&seconds_ahead, HOUR_SECONDS);
    program_signal_lock(signal);
    while (program_awake_millis() - since < 50) {
        program_signal_wait_for(signal, 20);
    }
    program_signal_unlock(signal);
    atomic_store(&seconds_ahead, 0);
    program_signal_free(signal);
}

static void *set_the_time_an_hour_ahead(void *data) {
    program_sleep_millis(200);
    atomic_store(&seconds_ahead, HOUR_SECONDS);
    return data;
}

/** A tick is due at a time of the system's clock, so it comes once that was set past it, or the machine slept. */
static void a_tick_is_due_once_the_time_was_set_past_it(void) {
    weivel_c_stop_request *stop = NULL;
    pthread_t setter;
    CHECK(weivel_c_stop_request_make(&stop) == WEIVEL_C_STATUS_OK);
    CHECK(pthread_create(&setter, NULL, set_the_time_an_hour_ahead, NULL) == 0);
    CHECK(program_stop_wait_or_wake(stop, program_now_millis() + HOUR_MILLIS / 2) == WAIT_TIMED_OUT);
    pthread_join(setter, NULL);
    atomic_store(&seconds_ahead, 0);
    CHECK(weivel_c_stop_request_free(stop) == WEIVEL_C_STATUS_OK);
}

int main(void) {
    alarm(MOST_SECONDS);
    a_wait_for_a_while_outlasts_no_change_of_the_time();
    a_tick_is_due_once_the_time_was_set_past_it();
    return check_summary("clock");
}
