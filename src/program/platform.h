#ifndef WEIVEL_C_PROGRAM_PLATFORM_H
#define WEIVEL_C_PROGRAM_PLATFORM_H

/**
 * @file
 * What the `program` module needs of its platform, one source per platform: a lock with a condition to wait on, a
 * thread, the clock, the process's end, the program's own directory and the terminate signals. None of it is exported.
 */

#include <stddef.h>
#include <stdint.h>

/** A lock and one condition waited on under it. */
typedef struct program_signal program_signal;

/** Makes a signal. Answers NULL when the platform could not. */
program_signal *program_signal_make(void);

/** Frees a signal nothing waits on. */
void program_signal_free(program_signal *signal);

void program_signal_lock(program_signal *signal);

void program_signal_unlock(program_signal *signal);

/**
 * Under the lock: lets go of it, waits until woken, and takes it again. It may also return for no reason, so its caller
 * reads again what it waits for.
 */
void program_signal_wait(program_signal *signal);

/** Waits as program_signal_wait does, for at most `millis` milliseconds, which no change of the system's time moves. */
void program_signal_wait_for(program_signal *signal, int64_t millis);

/** Under the lock: wakes every waiter. */
void program_signal_wake(program_signal *signal);

/** A thread the program starts and joins. */
typedef struct program_thread program_thread;

/** Starts `body(data)` on a thread of its own. Answers NULL when the platform could not. */
program_thread *program_thread_start(void (*body)(void *data), void *data);

/** Waits for the thread's body to return, and frees the thread. */
void program_thread_join(program_thread *thread);

/** Runs `body` with `data` on a thread nobody joins, which gives back all of its own as it ends; 0 when none starts. */
int program_thread_run_detached(void (*body)(void *data), void *data);

/** The clock: milliseconds since the Unix epoch. */
int64_t program_now_millis(void);

/** Milliseconds the machine was awake since some moment: no change of the clock moves them, and sleep adds none. */
int64_t program_awake_millis(void);

/** Ends this process with `exit_code` where it stands: no handler runs, no stream is written out. */
void program_end_process(int exit_code);

/** Sleeps for about `millis` milliseconds. */
void program_sleep_millis(uint32_t millis);

/**
 * Writes into `path` the path of the shared library named `name` as CMake names one, beside the running program:
 * `<directory>/name.dll` on Windows, `<directory>/libname.dylib` on macOS and `<directory>/libname.so` elsewhere. With
 * no directory found it writes the file name alone, which the platform's loader searches for. Answers 1, or 0 when
 * `capacity` is too small.
 */
int program_library_beside_the_program(const char *name, char *path, size_t capacity);

/**
 * Hooks the platform's terminate signals, SIGINT and SIGTERM on POSIX systems and Ctrl+C and Ctrl+Break on Windows,
 * each handler only counting what program_terminate_signals answers. Answers 1, or 0 when one could not be
 * hooked.
 */
int program_hook_terminate_signals(void);

/** How many terminate signals arrived. */
uint32_t program_terminate_signals(void);

#endif
