#define _POSIX_C_SOURCE 200809L
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include "platform.h"

#define PATH_CAPACITY 4096

struct program_signal {
    pthread_mutex_t lock;
    pthread_cond_t condition;
};

struct program_thread {
    pthread_t handle;
    void (*body)(void *data);
    void *data;
};

static atomic_uint terminate_signals;

/** @implNote CLOCK_MONOTONIC stands still in sleep on Linux but goes on in it on macOS. */
#if defined(__APPLE__)
#define AWAKE_CLOCK CLOCK_UPTIME_RAW

static int make_condition(pthread_cond_t *made) {
    return pthread_cond_init(made, NULL) == 0;
}

/** @implNote A condition of macOS takes no clock of its own, but waits for a time to pass where one is given it so. */
static void wait_on(pthread_cond_t *condition, pthread_mutex_t *lock, int64_t millis) {
    struct timespec longest;
    longest.tv_sec = (time_t)(millis / 1000);
    longest.tv_nsec = (long)(millis % 1000) * 1000000L;
    pthread_cond_timedwait_relative_np(condition, lock, &longest);
}
#else
#define AWAKE_CLOCK CLOCK_MONOTONIC

/** @implNote A condition waits by the system's time unless it is given another clock as it is made. */
static int make_condition(pthread_cond_t *made) {
    pthread_condattr_t attributes;
    int is_made;
    if (pthread_condattr_init(&attributes) != 0) {
        return 0;
    }
    is_made = pthread_condattr_setclock(&attributes, AWAKE_CLOCK) == 0 && pthread_cond_init(made, &attributes) == 0;
    pthread_condattr_destroy(&attributes);
    return is_made;
}

static void wait_on(pthread_cond_t *condition, pthread_mutex_t *lock, int64_t millis) {
    struct timespec deadline;
    int64_t until = program_awake_millis() + millis;
    deadline.tv_sec = (time_t)(until / 1000);
    deadline.tv_nsec = (long)(until % 1000) * 1000000L;
    pthread_cond_timedwait(condition, lock, &deadline);
}
#endif

program_signal *program_signal_make(void) {
    program_signal *made = calloc(1, sizeof *made);
    if (made == NULL) {
        return NULL;
    }
    if (pthread_mutex_init(&made->lock, NULL) != 0) {
        free(made);
        return NULL;
    }
    if (!make_condition(&made->condition)) {
        pthread_mutex_destroy(&made->lock);
        free(made);
        return NULL;
    }
    return made;
}

void program_signal_free(program_signal *signal) {
    if (signal != NULL) {
        pthread_cond_destroy(&signal->condition);
        pthread_mutex_destroy(&signal->lock);
        free(signal);
    }
}

void program_signal_lock(program_signal *signal) {
    pthread_mutex_lock(&signal->lock);
}

void program_signal_unlock(program_signal *signal) {
    pthread_mutex_unlock(&signal->lock);
}

void program_signal_wait(program_signal *signal) {
    pthread_cond_wait(&signal->condition, &signal->lock);
}

void program_signal_wait_for(program_signal *signal, int64_t millis) {
    wait_on(&signal->condition, &signal->lock, millis > 0 ? millis : 0);
}

void program_signal_wake(program_signal *signal) {
    pthread_cond_broadcast(&signal->condition);
}

static void *run_thread(void *data) {
    program_thread *thread = data;
    thread->body(thread->data);
    return NULL;
}

static program_thread *make_thread(void (*body)(void *data), void *data) {
    program_thread *made = calloc(1, sizeof *made);
    if (made != NULL) {
        made->body = body;
        made->data = data;
    }
    return made;
}

program_thread *program_thread_start(void (*body)(void *data), void *data) {
    program_thread *made = make_thread(body, data);
    if (made != NULL && pthread_create(&made->handle, NULL, run_thread, made) != 0) {
        free(made);
        return NULL;
    }
    return made;
}

void program_thread_join(program_thread *thread) {
    pthread_join(thread->handle, NULL);
    free(thread);
}

static void *run_detached(void *data) {
    program_thread thread = *(program_thread *)data;
    free(data);
    thread.body(thread.data);
    return NULL;
}

int program_thread_run_detached(void (*body)(void *data), void *data) {
    program_thread *made = make_thread(body, data);
    pthread_t handle;
    if (made == NULL || pthread_create(&handle, NULL, run_detached, made) != 0) {
        free(made);
        return 0;
    }
    pthread_detach(handle);
    return 1;
}

int64_t program_now_millis(void) {
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000L;
}

int64_t program_awake_millis(void) {
    struct timespec now;
    clock_gettime(AWAKE_CLOCK, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000L;
}

void program_end_process(int exit_code) {
    _exit(exit_code);
}

void program_sleep_millis(uint32_t millis) {
    struct timespec wait;
    wait.tv_sec = (time_t)(millis / 1000);
    wait.tv_nsec = (long)(millis % 1000) * 1000000L;
    while (nanosleep(&wait, &wait) != 0 && errno == EINTR) {
    }
}

/** Writes the running program's path into `path`. Answers 1, or 0 when it cannot be found. */
static int program_path(char *path, size_t capacity) {
#if defined(__APPLE__)
    uint32_t size = (uint32_t)capacity;
    return _NSGetExecutablePath(path, &size) == 0;
#else
    ssize_t length = readlink("/proc/self/exe", path, capacity - 1);
    if (length <= 0) {
        return 0;
    }
    path[length] = '\0';
    return 1;
#endif
}

int program_library_beside_the_program(const char *name, char *path, size_t capacity) {
#if defined(__APPLE__)
    static const char suffix[] = ".dylib";
#else
    static const char suffix[] = ".so";
#endif
    char program[PATH_CAPACITY];
    char *separator = NULL;
    int written;
    if (program_path(program, sizeof program)) {
        separator = strrchr(program, '/');
    }
    if (separator != NULL) {
        separator[1] = '\0';
    }
    written = snprintf(path, capacity, "%slib%s%s", separator == NULL ? "" : program, name, suffix);
    return written > 0 && (size_t)written < capacity;
}

static void hear_terminate(int number) {
    (void)number;
    atomic_fetch_add(&terminate_signals, 1);
}

/**
 * @implNote `sigaction` rather than `signal`: under strict POSIX glibc's `signal` resets the handler once it ran, so
 * a second Ctrl+C would end the program with the run unfinished.
 */
int program_hook_terminate_signals(void) {
    struct sigaction action;
    int hooked;
    memset(&action, 0, sizeof action);
    action.sa_handler = hear_terminate;
    sigemptyset(&action.sa_mask);
    hooked = sigaction(SIGINT, &action, NULL) == 0;
    return sigaction(SIGTERM, &action, NULL) == 0 && hooked;
}

uint32_t program_terminate_signals(void) {
    return atomic_load(&terminate_signals);
}
