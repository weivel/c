#ifndef WEIVEL_C_CONTEXT_OPERATIONS_H
#define WEIVEL_C_CONTEXT_OPERATIONS_H

/**
 * @file
 * Named operations in C: what a plugin offers to be called by name, as an action of its entry
 * (weivel/c/host/entry.h) or as a method of a service it registers as a weivel_c_methods
 * (weivel_c_context_register_methods). Each takes a value tree of the standard's (weivel/value.h) and answers one, or
 * fails with a reason: C's realisation of the methods and actions the standard's weivel/host.h runs, which the host
 * program (weivel/c/program.h) calls.
 *
 * An operation runs on its caller's thread for as long as it takes; it may block, as a method of the plugin's own
 * waiting on its I/O does. Everything it is handed lives for the length of the call.
 */

#include <stdint.h>

#include <weivel/c/core.h>
#include <weivel/value.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct weivel_c_operation_answer weivel_c_operation_answer;

/**
 * How one call of an operation ended, filled by the operation into its caller's struct, which WEIVEL_INIT leaves with
 * a `result` of kind NONE and nothing else set.
 */
struct weivel_c_operation_answer {
    uint32_t size;
    /**
     * What the operation answered, the operation's own memory: kind NONE when it answered nothing. Read only after an
     * answer of WEIVEL_C_STATUS_OK, and only until `release` was called.
     */
    weivel_standard_value result;
    /**
     * Why the operation failed, one English line of the operation's own memory, or NULL for no reason. Read only after
     * any other answer, and only until `release` was called.
     */
    const char *reason;
    /**
     * Called once by the caller when it has read the answer, with `release_data`, so the operation frees what `result`
     * and `reason` point at; NULL when they point at nothing that needs freeing.
     */
    void (*release)(void *data, weivel_c_operation_answer *answer);
    void *release_data;
};

/**
 * One call of an operation.
 *
 * @param data the operation's own `data`.
 * @param arguments what it is called with; kind NONE when there are none. Never NULL.
 * @param answer the caller's empty answer, as described above. Never NULL.
 * @return WEIVEL_C_STATUS_OK with `answer->result`; any other status is a failure, `answer->reason` saying why.
 */
typedef weivel_c_status (*weivel_c_operation_function)(void *data, const weivel_standard_value *arguments,
                                                        weivel_c_operation_answer *answer);

/** One operation a plugin offers by name. */
typedef struct weivel_c_operation {
    uint32_t size;
    /** Its name, NUL-terminated UTF-8, which no other operation of the same list repeats. Required. */
    const char *name;
    /** Required. */
    weivel_c_operation_function call;
    /** The operation's own; handed to `call` and never read by the layer. */
    void *data;
} weivel_c_operation;

/**
 * A service object that offers methods: the object a plugin registers with weivel_c_context_register_methods, and
 * so the very pointer a consumer of the service is answered.
 *
 * @implNote The list holds pointers, so each operation grows by its own `size` and the list needs no stride.
 */
typedef struct weivel_c_methods {
    uint32_t size;
    const weivel_c_operation *const *operations;
    uint32_t count;
} weivel_c_methods;

/**
 * Finds the operation named `name` among `count` operations, skipping a NULL one and one smaller than its first shape.
 *
 * @param found receives it, or NULL. Required.
 * @return WEIVEL_C_STATUS_OK; WEIVEL_C_STATUS_NONE when none of them is named so; WEIVEL_C_STATUS_MISUSE for a NULL
 * `name` or `found`, or NULL operations with a count.
 */
WEIVEL_C_API weivel_c_status weivel_c_operations_find(const weivel_c_operation *const *operations, uint32_t count,
                                                       const char *name, const weivel_c_operation **found);

#ifdef __cplusplus
}
#endif

#endif
