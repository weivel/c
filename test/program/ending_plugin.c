/**
 * @file
 * The plugin ending_test.c runs, which leaves as the variable ENDING_PLUGIN_LEAVES says: `held`, its deactivate never
 * returning; `slowly`, after two seconds; `unloading`, its library's own end never returning, which comes once `stop`
 * answered; `running`, a thread of it going on; `late`, a little past the test's
 * bound, after it had a thread take the lock of standard error for good, so nobody can write there, its library's own
 * end then never returning; `exiting`, the program's exit
 * never returning, which comes after `stop` too; anything else, at once.
 * With `activating` its activate never returns, and with `acting` its action `wave`, each once it said on standard
 * output that it runs.
 *
 * @implNote MSVC calls the standard `getenv` unsafe unless told not to before any header is read; glibc declares
 * `dladdr` and RTLD_NODELETE only with _GNU_SOURCE.
 */

#define _CRT_SECURE_NO_WARNINGS
#if !defined(_WIN32) && !defined(__APPLE__)
#define _GNU_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <corecrt_startup.h>
#define ENDING_PLUGIN_EXPORT __declspec(dllexport)
#else
#include <dlfcn.h>
#include <pthread.h>
#include <time.h>
#define ENDING_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

#include <weivel/c/context/operations.h>
#include <weivel/c/host/entry.h>

static int leaves(const char *how) {
    const char *asked = getenv("ENDING_PLUGIN_LEAVES");
    return asked != NULL && strcmp(asked, how) == 0;
}

/** Past the 1500 milliseconds the test bounds the run's end by, and well before the second of last words is over. */
#define LATE_MILLIS 1600

static void pause_millis(unsigned millis) {
#if defined(_WIN32)
    Sleep(millis);
#else
    struct timespec wait;
    wait.tv_sec = (time_t)(millis / 1000);
    wait.tv_nsec = (long)(millis % 1000) * 1000000L;
    nanosleep(&wait, NULL);
#endif
}

static void hang(void) {
    for (;;) {
        pause_millis(1000);
    }
}

static void hang_saying(const char *what) {
    printf("%s runs\n", what);
    fflush(stdout);
    hang();
}

static void hang_with(FILE *stream) {
#if defined(_WIN32)
    _lock_file(stream);
#else
    flockfile(stream);
#endif
    hang();
}

#if defined(_WIN32)
static void __cdecl hang_at_exit(void) {
    hang();
}

static DWORD WINAPI hang_on_a_thread(LPVOID data) {
    (void)data;
    if (leaves("late")) {
        hang_with(stderr);
    }
    hang();
    return 0;
}

/** Keeps the library loaded, so a thread it leaves still has its code. */
static int stays_loaded(void) {
    HMODULE kept;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                              (LPCWSTR)(void *)&hang_on_a_thread, &kept) != 0;
}

static int leave_a_thread(void) {
    HANDLE thread = CreateThread(NULL, 0, hang_on_a_thread, NULL, 0, NULL);
    if (thread != NULL) {
        CloseHandle(thread);
    }
    return thread != NULL;
}
#else
static void *hang_on_a_thread(void *data) {
    if (leaves("late")) {
        hang_with(stderr);
    }
    hang();
    return data;
}

/** Keeps the library loaded, so a thread it leaves still has its code. */
static int stays_loaded(void) {
    static int anchor;
    Dl_info self;
    return dladdr(&anchor, &self) != 0 && dlopen(self.dli_fname, RTLD_NOW | RTLD_NODELETE) != NULL;
}

static int leave_a_thread(void) {
    pthread_t thread;
    return pthread_create(&thread, NULL, hang_on_a_thread, NULL) == 0 && pthread_detach(thread) == 0;
}
#endif

/**
 * @implNote On Windows a library's own `atexit` runs as it is unloaded, under the loader's lock, where the thread that
 * would hear a terminate signal waits. The program's runs before that lock is taken.
 */
static int hangs_at_the_programs_exit(void) {
#if defined(_WIN32)
    return stays_loaded() && _crt_atexit(hang_at_exit) == 0;
#else
    return stays_loaded() && atexit(hang) == 0;
#endif
}

static uint32_t activate(void *data, weivel_c_context *context, weivel_c_completion *completion, const char **reason) {
    (void)data;
    (void)context;
    (void)completion;
    *reason = "what the test asked for could not be set up";
    if (((leaves("unloading") || leaves("late")) && atexit(hang) != 0) || (leaves("running") && !(stays_loaded() && leave_a_thread()))) {
        return WEIVEL_C_ENTRY_FAILED;
    }
    if (leaves("exiting") && !hangs_at_the_programs_exit()) {
        return WEIVEL_C_ENTRY_FAILED;
    }
    if (leaves("activating")) {
        hang_saying("activate");
    }
    return WEIVEL_C_ENTRY_DONE;
}

static weivel_c_status wave(void *data, const weivel_standard_value *arguments, weivel_c_operation_answer *answer) {
    (void)data;
    (void)arguments;
    (void)answer;
    if (leaves("acting")) {
        hang_saying("wave");
    }
    return WEIVEL_C_STATUS_OK;
}

static uint32_t deactivate(void *data, weivel_c_context *context, weivel_c_completion *completion,
                           const char **reason) {
    (void)data;
    (void)context;
    (void)completion;
    (void)reason;
    printf("the plugin's last words\n");
    if (leaves("held")) {
        hang();
    }
    if (leaves("late")) {
        if (!leave_a_thread()) {
            return WEIVEL_C_ENTRY_FAILED;
        }
        pause_millis(LATE_MILLIS);
    }
    if (leaves("slowly")) {
        pause_millis(2000);
    }
    return WEIVEL_C_ENTRY_DONE;
}

ENDING_PLUGIN_EXPORT weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry) {
    static weivel_c_operation waves = WEIVEL_INIT(weivel_c_operation);
    static const weivel_c_operation *const actions[] = {&waves};
    waves.name = "wave";
    waves.call = wave;
    entry->actions = actions;
    entry->action_count = 1;
    entry->activate = activate;
    entry->deactivate = deactivate;
    return WEIVEL_C_STATUS_OK;
}
