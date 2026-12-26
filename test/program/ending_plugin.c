/**
 * @file
 * The plugin ending_test.c runs, which leaves as the variable ENDING_PLUGIN_LEAVES says: `held`, its deactivate never
 * returning; `unloading`, its library's own end never returning, which comes once `stop` answered; `running`, a thread
 * of it going on; anything else, at once.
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
#define ENDING_PLUGIN_EXPORT __declspec(dllexport)
#else
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#define ENDING_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

#include <weivel/c/host/entry.h>

static void hang(void) {
    for (;;) {
#if defined(_WIN32)
        Sleep(1000);
#else
        sleep(1);
#endif
    }
}

#if defined(_WIN32)
static DWORD WINAPI hang_on_a_thread(LPVOID data) {
    (void)data;
    hang();
    return 0;
}

/** Leaves a thread running, the library kept loaded so the thread still has its code. */
static int leave_a_thread(void) {
    HMODULE kept;
    HANDLE thread;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            (LPCWSTR)(void *)&hang_on_a_thread, &kept)) {
        return 0;
    }
    thread = CreateThread(NULL, 0, hang_on_a_thread, NULL, 0, NULL);
    if (thread != NULL) {
        CloseHandle(thread);
    }
    return thread != NULL;
}
#else
static void *hang_on_a_thread(void *data) {
    hang();
    return data;
}

/** Leaves a thread running, the library kept loaded so the thread still has its code. */
static int leave_a_thread(void) {
    static int anchor;
    Dl_info self;
    pthread_t thread;
    return dladdr(&anchor, &self) != 0 && dlopen(self.dli_fname, RTLD_NOW | RTLD_NODELETE) != NULL &&
           pthread_create(&thread, NULL, hang_on_a_thread, NULL) == 0 && pthread_detach(thread) == 0;
}
#endif

static int leaves(const char *how) {
    const char *asked = getenv("ENDING_PLUGIN_LEAVES");
    return asked != NULL && strcmp(asked, how) == 0;
}

static uint32_t activate(void *data, weivel_c_context *context, weivel_c_completion *completion, const char **reason) {
    (void)data;
    (void)context;
    (void)completion;
    *reason = "what the test asked for could not be set up";
    if ((leaves("unloading") && atexit(hang) != 0) || (leaves("running") && !leave_a_thread())) {
        return WEIVEL_C_ENTRY_FAILED;
    }
    return WEIVEL_C_ENTRY_DONE;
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
    return WEIVEL_C_ENTRY_DONE;
}

ENDING_PLUGIN_EXPORT weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry) {
    entry->activate = activate;
    entry->deactivate = deactivate;
    return WEIVEL_C_STATUS_OK;
}
