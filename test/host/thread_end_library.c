/**
 * @file
 * A plugin in a shared library that has the system run a function of the library's as each thread that activated it
 * ends, as a library written in a language with a runtime of its own does. The function is never taken back.
 */

#include <pthread.h>
#include <stdint.h>

#include <weivel/c/host/entry.h>

#define THREAD_END_LIBRARY_EXPORT __attribute__((visibility("default")))

static pthread_key_t key;
static uint32_t ends;

static void end_of_a_thread(void *value) {
    (void)value;
    ends++;
}

static uint32_t activate(void *data, weivel_c_context *context, weivel_c_completion *completion, const char **reason) {
    (void)context;
    (void)completion;
    *reason = "the system took no function to run as the thread ends";
    return pthread_setspecific(key, data) == 0 ? WEIVEL_C_ENTRY_DONE : WEIVEL_C_ENTRY_FAILED;
}

THREAD_END_LIBRARY_EXPORT weivel_c_status thread_end_entry(weivel_c_entry *entry) {
    entry->activate = activate;
    entry->data = &ends;
    return pthread_key_create(&key, end_of_a_thread) == 0 ? WEIVEL_C_STATUS_OK : WEIVEL_C_STATUS_FAILED;
}
