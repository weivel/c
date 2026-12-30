#ifndef WEIVEL_C_PROGRAM_H
#define WEIVEL_C_PROGRAM_H

/**
 * @file
 * The `program` module of the weivel C language implementation: the host program, as the core's
 * `docs/contract/program.md` asks of a language's `program` module. It runs any C library serving the standard's
 * `weivel.host` (weivel/host.h of the standard), from its command line, `weivel-host`, and as a function, and gives
 * each plugin what the standard's `weivel.scope` answers for it. It carries out weivel/host.h and nothing more: every
 * decision of a run is the provider's answer, and the program reads the clock and passes it in.
 *
 * It is a library of its own, `weivel_c_program`, standing on the host and on the optional `standard` module, through
 * which it reads every file: a library's declaration and each plugin's manifest. A plugin it runs is a C plugin whose
 * entry is the shared library its plan names, read with weivel_c_entry_load. An ACTION run calls a method of a
 * service its plugin registered with weivel_c_context_register_methods, or an action of its entry
 * (weivel/c/host/entry.h), each a weivel_c_operation (weivel/c/context/operations.h).
 *
 * Threading: any thread may call any function here; a run goes on on a thread of its own.
 */

#include <stdint.h>

#include <weivel/c/context.h>
#include <weivel/c/core.h>

#if defined(_WIN32)
#if defined(WEIVEL_C_PROGRAM_BUILDING_SHARED)
#define WEIVEL_C_PROGRAM_API __declspec(dllexport)
#elif defined(WEIVEL_C_PROGRAM_USING_SHARED)
#define WEIVEL_C_PROGRAM_API __declspec(dllimport)
#else
#define WEIVEL_C_PROGRAM_API
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define WEIVEL_C_PROGRAM_API __attribute__((visibility("default")))
#else
#define WEIVEL_C_PROGRAM_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** The code a run ends with when `start` did not answer OK, `stop` did not, or the run could not begin at all. */
#define WEIVEL_C_PROGRAM_FAILED_RUN_EXIT 1

/**
 * How long the process of the `weivel-host` command line may go on once its run was asked to end or began to, unless
 * `--end-within` says otherwise.
 *
 * @implNote Longer than the 10 seconds a host library may give its plugins itself, so that one that does ends first.
 */
#define WEIVEL_C_PROGRAM_END_WITHIN_MILLIS 15000

/**
 * A run's stop request: once requested it stays requested. Opaque; made by weivel_c_stop_request_make and freed by
 * weivel_c_stop_request_free once no run uses it.
 */
typedef struct weivel_c_stop_request weivel_c_stop_request;

/** Makes a stop request not yet requested. Answers WEIVEL_C_STATUS_OK, MISUSE or OUT_OF_MEMORY. */
WEIVEL_C_PROGRAM_API weivel_c_status weivel_c_stop_request_make(weivel_c_stop_request **stop);

/**
 * Requests the stop; a second request changes nothing. It takes a lock, so it is never called from a POSIX signal
 * handler. Answers WEIVEL_C_STATUS_OK, or MISUSE for NULL.
 */
WEIVEL_C_PROGRAM_API weivel_c_status weivel_c_stop_request_request(weivel_c_stop_request *stop);

/**
 * Answers whether the stop is requested.
 *
 * @param requested receives 1 once the stop is requested, else 0. Required.
 * @return WEIVEL_C_STATUS_OK, or WEIVEL_C_STATUS_MISUSE for a NULL argument.
 */
WEIVEL_C_PROGRAM_API weivel_c_status weivel_c_stop_request_is_requested(weivel_c_stop_request *stop,
                                                                        uint32_t *requested);

/** Frees a stop request no run uses any more. Answers WEIVEL_C_STATUS_OK, also for NULL. */
WEIVEL_C_PROGRAM_API weivel_c_status weivel_c_stop_request_free(weivel_c_stop_request *stop);

/** What one run of the host program is started with. Zero, or a field beyond `size`, means the default. */
typedef struct weivel_c_program_options {
    uint32_t size;
    /**
     * The shared library serving `weivel.host`, UTF-8; its declaration is the `library.json` beside it, which the
     * standard reads. Required, read only during weivel_c_program_start.
     */
    const char *host_library;
    /** Handed to `start` in order, each NUL-terminated UTF-8; NULL only with a count of 0. Copied. */
    const char *const *arguments;
    uint32_t argument_count;
    /** The core's shared library, as weivel_c_core_load takes it. Required; copied. */
    const char *core_library;
    /** The run's stop request, the caller's, outliving the run; NULL for one of the run's own. */
    weivel_c_stop_request *stop;
    /**
     * Where the program writes what went wrong, and where the host writes the core's and the plugins' log; a NULL
     * `write` drops every line.
     */
    weivel_c_log log;
    /** Where the host tells the failures of plugins' callbacks; a NULL `report` writes them to standard error. */
    weivel_c_error_sink error_sink;
    /**
     * The symbol each plugin's library exports its entry provider under (weivel_c_entry_load); NULL for
     * `weivel_c_plugin_entry`. Copied.
     */
    const char *entry_symbol;
} weivel_c_program_options;

/** A run weivel_c_program_start started. Opaque; freed by weivel_c_running_program_free once it has ended. */
typedef struct weivel_c_running_program weivel_c_running_program;

/**
 * Starts a run of the host program on a thread of its own: loads the core and makes a host whose description check
 * is the standard's, loads the host library from its declaration, withholding `weivel.host` and `weivel.scope`, binds
 * `weivel.host` and calls `start`, then carries out the plan as weivel/host.h describes. It answers once `started` has
 * been told every plugin's outcome, or once the run ended without getting that far. Once `start` answered OK, the run
 * calls `stop` last whatever happens; it destroys the host, and with it unloads every library, after `stop`.
 *
 * @param running receives the run. Required; NULL on every answer but OK.
 * @return WEIVEL_C_STATUS_OK; WEIVEL_C_STATUS_MISUSE (a NULL argument, options smaller than their first shape, no host
 * library or core library, or NULL arguments with a count); WEIVEL_C_STATUS_OUT_OF_MEMORY, or WEIVEL_C_STATUS_FAILED
 * when the platform would not start a thread, nothing started.
 */
WEIVEL_C_PROGRAM_API weivel_c_status weivel_c_program_start(const weivel_c_program_options *options,
                                                           weivel_c_running_program **running);

/** Requests the run's stop, the very request its options gave. Answers WEIVEL_C_STATUS_OK, or MISUSE for NULL. */
WEIVEL_C_PROGRAM_API weivel_c_status weivel_c_running_program_stop(weivel_c_running_program *running);

/**
 * Waits for the run to end and answers its exit code: what `stop` answered, or WEIVEL_C_PROGRAM_FAILED_RUN_EXIT.
 *
 * @param exit_code receives it. Required.
 * @return WEIVEL_C_STATUS_OK; WEIVEL_C_STATUS_MISUSE for a NULL argument.
 */
WEIVEL_C_PROGRAM_API weivel_c_status weivel_c_running_program_wait(weivel_c_running_program *running,
                                                                  uint32_t *exit_code);

/**
 * Answers the object the plugin whose manifest's `importName` is `plugin` itself registered under `id`, and still
 * has: a registration of another plugin's or of the host's is never answered, and nothing is once the run has begun
 * to end.
 *
 * @param service receives it; NULL on every answer but OK. Required.
 * @return WEIVEL_C_STATUS_OK; WEIVEL_C_STATUS_NONE; WEIVEL_C_STATUS_MISUSE.
 */
WEIVEL_C_PROGRAM_API weivel_c_status weivel_c_running_program_service(weivel_c_running_program *running,
                                                                     const char *plugin, const char *id,
                                                                     void **service);

/**
 * Frees a run, waiting for it to end first when it has not. Answers WEIVEL_C_STATUS_OK, also for NULL.
 */
WEIVEL_C_PROGRAM_API weivel_c_status weivel_c_running_program_free(weivel_c_running_program *running);

/**
 * Runs the program as weivel_c_program_start does, to its end.
 *
 * @param exit_code receives the code the run ends with. Required.
 * @return as weivel_c_program_start answers.
 */
WEIVEL_C_PROGRAM_API weivel_c_status weivel_c_program_run(const weivel_c_program_options *options,
                                                         uint32_t *exit_code);

/**
 * The `weivel-host` command line: `weivel-host [--core <path>] [--end-within <milliseconds>] <host library>
 * [arguments...]`, `arguments` with the program's own name first, as `main` is handed them. The core's shared library
 * is the one beside the program unless `--core` names another; each terminate signal of the platform is a stop
 * request; the log is written to standard error. The process ends within `--end-within` milliseconds of a stop
 * request, or of the run's own end when none came, WEIVEL_C_PROGRAM_END_WITHIN_MILLIS by default: what still holds it
 * up then is named on standard error and the process ended, with the run's code once `stop` answered it and
 * WEIVEL_C_PROGRAM_FAILED_RUN_EXIT before (docs/program.md). That goes on after this returned, so only a `main` that
 * then returns calls it. `--standard` is refused: the C program's standard is the one it was linked with (see
 * docs/program.md).
 *
 * @return the code the process exits with: the run's, modulo 256 (weivel_c_program_process_exit_code), or
 * WEIVEL_C_PROGRAM_FAILED_RUN_EXIT for a command line it cannot read. It answers an `int` rather than a status, the
 * one call of the layer that does, since it is what `main` returns.
 */
WEIVEL_C_PROGRAM_API int weivel_c_program_main(int argument_count, char **arguments);

/**
 * The code a process exits with for a run's exit code: the code modulo 256, the byte an exit status holds on every
 * platform.
 *
 * @param process_code receives it. Required.
 * @return WEIVEL_C_STATUS_OK, or WEIVEL_C_STATUS_MISUSE for a NULL argument.
 */
WEIVEL_C_PROGRAM_API weivel_c_status weivel_c_program_process_exit_code(uint32_t exit_code, int *process_code);

#ifdef __cplusplus
}
#endif

#endif
