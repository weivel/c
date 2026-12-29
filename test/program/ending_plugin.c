/**
 * @file
 * The plugin ending_test.c runs, which leaves as the variable ENDING_PLUGIN_LEAVES says: `held`, its deactivate never
 * returning; `slowly`, after two seconds; `unloading`, its library's own end never returning, which comes once `stop`
 * answered; `running`, a thread of it going on; `late`, a little past the test's bound, after it had a thread take the
 * lock of standard error until the second of last words is long over, so nobody can write there, its library's own end
 * then never returning; `exiting`, the program's exit never returning, which comes after `stop` too; `keeping`, with an
 * answer of the plan's library, this one too, never released, so the host's destroy never finishes, and its library's
 * own end never returning; anything else, at once.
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
#include <weivel/c/host/library.h>

static int leaves(const char *how) {
    const char *asked = getenv("ENDING_PLUGIN_LEAVES");
    return asked != NULL && strcmp(asked, how) == 0;
}

/** Past the 1500 milliseconds the test bounds the run's end by, and well before the second of last words is over. */
#define LATE_MILLIS 1600
/** Past that bound and that second together. */
#define HELD_MILLIS 5000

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

static int hangs_as_it_ends(void) {
    return leaves("unloading") || leaves("late") || leaves("keeping");
}

/** @implNote Not for good, since ThreadSanitizer takes the lock itself as a process ends. */
static void hold_standard_error(void) {
#if defined(_WIN32)
    _lock_file(stderr);
    pause_millis(HELD_MILLIS);
    _unlock_file(stderr);
#else
    flockfile(stderr);
    pause_millis(HELD_MILLIS);
    funlockfile(stderr);
#endif
}

#if defined(_WIN32)
static void __cdecl hang_at_exit(void) {
    hang();
}

static int hangs_as_it_is_unloaded(void) {
    return atexit(hang_at_exit) == 0;
}

static DWORD WINAPI go_on(LPVOID data) {
    (void)data;
    if (leaves("late")) {
        hold_standard_error();
    } else {
        hang();
    }
    return 0;
}

/** Keeps the library loaded, so a thread it leaves still has its code. */
static int stays_loaded(void) {
    HMODULE kept;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                              (LPCWSTR)(void *)&go_on, &kept) != 0;
}

static int leave_a_thread(void) {
    HANDLE thread = CreateThread(NULL, 0, go_on, NULL, 0, NULL);
    if (thread != NULL) {
        CloseHandle(thread);
    }
    return thread != NULL;
}

static int holds(const char *library) {
    return LoadLibraryA(library) != NULL;
}
#else
/**
 * @implNote ThreadSanitizer keeps what a library gives `atexit` for the program's own exit, when the library's code is
 * gone, so the library ends in a function of its own.
 */
__attribute__((destructor)) static void end_the_library(void) {
    if (hangs_as_it_ends()) {
        hang();
    }
}

static int hangs_as_it_is_unloaded(void) {
    return 1;
}

static void *go_on(void *data) {
    if (leaves("late")) {
        hold_standard_error();
    } else {
        hang();
    }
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
    return pthread_create(&thread, NULL, go_on, NULL) == 0 && pthread_detach(thread) == 0;
}

static int holds(const char *library) {
    return dlopen(library, RTLD_NOW) != NULL;
}
#endif

/**
 * @implNote The stub host frees a run's answers only at the next `start`, so one unloaded after its last run would
 * leave them to the leak check: it stays loaded, as in the tests that run the program in their own process.
 */
static int holds_the_stub_host(void) {
    const char *stub_host = getenv("ENDING_STUB_HOST");
    return stub_host != NULL && holds(stub_host);
}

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

ENDING_PLUGIN_EXPORT int32_t ending_answer(const uint8_t *input, size_t input_length, uint8_t **output,
                                           size_t *output_length) {
    (void)input;
    (void)input_length;
    *output = calloc(1, 1);
    *output_length = *output == NULL ? 0 : 1;
    return 0;
}

ENDING_PLUGIN_EXPORT void ending_release(uint8_t *buffer) {
    free(buffer);
}

/** Calls the plan's library and never releases its answer. */
static int keeps_an_answer(weivel_c_context *context) {
    static weivel_c_library_answer kept = WEIVEL_INIT(weivel_c_library_answer);
    void *found = NULL;
    const weivel_c_library_service *service;
    if (weivel_c_context_get_service(context, "ending-answers", &found, NULL) != WEIVEL_C_STATUS_OK) {
        return 0;
    }
    service = found;
    return service->call(service, 0, NULL, 0, &kept) == WEIVEL_C_STATUS_OK;
}

static uint32_t activate(void *data, weivel_c_context *context, weivel_c_completion *completion, const char **reason) {
    (void)data;
    (void)completion;
    *reason = "what the test asked for could not be set up";
    if (!holds_the_stub_host() || (hangs_as_it_ends() && !hangs_as_it_is_unloaded())) {
        return WEIVEL_C_ENTRY_FAILED;
    }
    if (leaves("running") && !(stays_loaded() && leave_a_thread())) {
        return WEIVEL_C_ENTRY_FAILED;
    }
    if (leaves("keeping") && !keeps_an_answer(context)) {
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
