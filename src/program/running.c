#include "crossing.h"

#include <stdlib.h>
#include <string.h>

#define END_OF(type, field) (offsetof(type, field) + sizeof(((type *)0)->field))
#define FIRST_OPTIONS_SIZE END_OF(weivel_c_program_options, entry_symbol)
#define DECLARATION_FILE_NAME "library.json"

struct weivel_c_running_program {
    program_run *run;
    program_thread *thread;
};

/** The `library.json` beside the host library, its path's directory being all up to the last separator. */
static char *declaration_beside(const char *host_library) {
    const char *slash = strrchr(host_library, '/');
    const char *backslash = strrchr(host_library, '\\');
    const char *separator = slash == NULL || (backslash != NULL && backslash > slash) ? backslash : slash;
    size_t directory = separator == NULL ? 0 : (size_t)(separator - host_library) + 1;
    char *path = malloc(directory + sizeof DECLARATION_FILE_NAME);
    if (path != NULL) {
        memcpy(path, host_library, directory);
        memcpy(path + directory, DECLARATION_FILE_NAME, sizeof DECLARATION_FILE_NAME);
    }
    return path;
}

static void free_options(run_options *options) {
    uint32_t at;
    free(options->host_library);
    free(options->host_declaration);
    free(options->core_library);
    for (at = 0; options->arguments != NULL && at < options->argument_count; at++) {
        free(options->arguments[at]);
    }
    free(options->arguments);
    free(options->entry_symbol);
    if (options->owns_stop) {
        weivel_c_stop_request_free(options->stop);
    }
}

static int copies_arguments(run_options *copy, const weivel_c_program_options *given) {
    uint32_t at;
    copy->arguments = calloc(given->argument_count + 1, sizeof *copy->arguments);
    if (copy->arguments == NULL) {
        return 0;
    }
    copy->argument_count = given->argument_count;
    for (at = 0; at < given->argument_count; at++) {
        copy->arguments[at] = program_copy_text(given->arguments[at]);
        if (copy->arguments[at] == NULL) {
            return 0;
        }
    }
    return 1;
}

static int copies_options(run_options *copy, const weivel_c_program_options *given) {
    copy->log = given->log;
    copy->error_sink = given->error_sink;
    copy->host_library = program_copy_text(given->host_library);
    copy->host_declaration = declaration_beside(given->host_library);
    copy->core_library = program_copy_text(given->core_library);
    copy->entry_symbol = program_copy_text(given->entry_symbol);
    if (copy->host_library == NULL || copy->host_declaration == NULL || copy->core_library == NULL ||
        (given->entry_symbol != NULL && copy->entry_symbol == NULL) || !copies_arguments(copy, given)) {
        return 0;
    }
    copy->stop = given->stop;
    if (copy->stop == NULL) {
        copy->owns_stop = 1;
        return weivel_c_stop_request_make(&copy->stop) == WEIVEL_C_STATUS_OK;
    }
    return 1;
}

static int are_usable(const weivel_c_program_options *options) {
    return options != NULL && options->size >= FIRST_OPTIONS_SIZE && options->host_library != NULL &&
           options->host_library[0] != '\0' && options->core_library != NULL && options->core_library[0] != '\0' &&
           (options->arguments != NULL || options->argument_count == 0);
}

static void free_run(program_run *run) {
    free_options(&run->options);
    program_signal_free(run->signal);
    free(run);
}

static program_run *make_run(const weivel_c_program_options *options) {
    program_run *run = calloc(1, sizeof *run);
    if (run == NULL) {
        return NULL;
    }
    run->signal = program_signal_make();
    if (run->signal == NULL || !copies_options(&run->options, options)) {
        free_run(run);
        return NULL;
    }
    return run;
}

static void run_on_its_thread(void *data) {
    program_run *run = data;
    uint32_t exit_code = program_run_to_the_end(run);
    program_signal_lock(run->signal);
    run->exit_code = exit_code;
    run->ended = 1;
    run->reached = 1;
    run->plugins_readable = 0;
    program_signal_wake(run->signal);
    program_signal_unlock(run->signal);
}

static void waits_until_reached(program_run *run) {
    program_signal_lock(run->signal);
    while (!run->reached) {
        program_signal_wait(run->signal);
    }
    program_signal_unlock(run->signal);
}

weivel_c_status weivel_c_program_start(const weivel_c_program_options *options, weivel_c_running_program **running) {
    weivel_c_running_program *made;
    if (running == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *running = NULL;
    if (!are_usable(options)) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    made = calloc(1, sizeof *made);
    if (made == NULL) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    made->run = make_run(options);
    if (made->run == NULL) {
        free(made);
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    made->thread = program_thread_start(run_on_its_thread, made->run);
    if (made->thread == NULL) {
        free_run(made->run);
        free(made);
        return WEIVEL_C_STATUS_FAILED;
    }
    waits_until_reached(made->run);
    *running = made;
    return WEIVEL_C_STATUS_OK;
}

weivel_c_status weivel_c_running_program_stop(weivel_c_running_program *running) {
    if (running == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    return weivel_c_stop_request_request(running->run->options.stop);
}

weivel_c_status weivel_c_running_program_wait(weivel_c_running_program *running, uint32_t *exit_code) {
    program_run *run;
    if (running == NULL || exit_code == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    run = running->run;
    program_signal_lock(run->signal);
    while (!run->ended) {
        program_signal_wait(run->signal);
    }
    *exit_code = run->exit_code;
    program_signal_unlock(run->signal);
    return WEIVEL_C_STATUS_OK;
}

/** Counts a reader into the run's plugins while they may be read. Answers 1 when it did. */
static int enters(program_run *run) {
    int readable;
    program_signal_lock(run->signal);
    readable = (int)run->plugins_readable;
    if (readable) {
        run->readers++;
    }
    program_signal_unlock(run->signal);
    return readable;
}

static void leaves(program_run *run) {
    program_signal_lock(run->signal);
    run->readers--;
    program_signal_wake(run->signal);
    program_signal_unlock(run->signal);
}

weivel_c_status weivel_c_running_program_service(weivel_c_running_program *running, const char *plugin,
                                                 const char *id, void **service) {
    weivel_c_status status = WEIVEL_C_STATUS_NONE;
    weivel_handle handle;
    if (service == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *service = NULL;
    if (running == NULL || plugin == NULL || id == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    if (!enters(running->run)) {
        return WEIVEL_C_STATUS_NONE;
    }
    handle = program_plugin_named(running->run, plugin);
    if (handle != 0) {
        status = weivel_c_host_plugin_service(running->run->host, handle, id, service);
    }
    leaves(running->run);
    return status == WEIVEL_C_STATUS_OK ? WEIVEL_C_STATUS_OK : WEIVEL_C_STATUS_NONE;
}

#if defined(WEIVEL_C_TESTING)
weivel_c_status weivel_c_testing_release_plugin(weivel_c_running_program *running, const char *import_name) {
    weivel_c_status status = WEIVEL_C_STATUS_NONE;
    weivel_handle handle;
    if (!enters(running->run)) {
        return status;
    }
    handle = program_plugin_named(running->run, import_name);
    if (handle != 0) {
        program_withdraw_providers(running->run, handle);
        status = weivel_c_host_release(running->run->host, handle, NULL);
    }
    leaves(running->run);
    return status;
}

weivel_c_status weivel_c_testing_release_plugin_alone(weivel_c_running_program *running, const char *import_name) {
    weivel_c_status status = WEIVEL_C_STATUS_NONE;
    weivel_handle handle;
    if (!enters(running->run)) {
        return status;
    }
    handle = program_plugin_named(running->run, import_name);
    if (handle != 0) {
        status = weivel_c_host_release(running->run->host, handle, NULL);
    }
    leaves(running->run);
    return status;
}

weivel_c_status weivel_c_testing_provide_again(weivel_c_running_program *running, const char *import_name) {
    weivel_handle handle;
    if (!enters(running->run)) {
        return WEIVEL_C_STATUS_NONE;
    }
    handle = program_plugin_named(running->run, import_name);
    if (handle != 0) {
        program_testing_provide_again(running->run, handle);
    }
    leaves(running->run);
    return handle != 0 ? WEIVEL_C_STATUS_OK : WEIVEL_C_STATUS_NONE;
}

size_t weivel_c_testing_crossing_keeps(weivel_c_running_program *running) {
    const crossing_mirror *mirror;
    const crossing_early_record *early;
    size_t kept = 0;
    if (!enters(running->run)) {
        return kept;
    }
    program_signal_lock(running->run->crossing->signal);
    for (mirror = running->run->crossing->mirrors; mirror != NULL; mirror = mirror->next) {
        kept++;
    }
    for (early = running->run->crossing->early; early != NULL; early = early->next) {
        kept++;
    }
    kept += running->run->crossing->reported_count;
    program_signal_unlock(running->run->crossing->signal);
    leaves(running->run);
    return kept;
}
#endif

weivel_c_status weivel_c_running_program_free(weivel_c_running_program *running) {
    uint32_t exit_code;
    if (running == NULL) {
        return WEIVEL_C_STATUS_OK;
    }
    weivel_c_running_program_wait(running, &exit_code);
    program_thread_join(running->thread);
    free_run(running->run);
    free(running);
    return WEIVEL_C_STATUS_OK;
}

weivel_c_status weivel_c_program_run(const weivel_c_program_options *options, uint32_t *exit_code) {
    weivel_c_running_program *running = NULL;
    weivel_c_status status;
    if (exit_code == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *exit_code = WEIVEL_C_PROGRAM_FAILED_RUN_EXIT;
    status = weivel_c_program_start(options, &running);
    if (status != WEIVEL_C_STATUS_OK) {
        return status;
    }
    weivel_c_running_program_wait(running, exit_code);
    return weivel_c_running_program_free(running);
}
