#ifndef WEIVEL_C_CORE_BINARY_H
#define WEIVEL_C_CORE_BINARY_H

#include <stddef.h>
#include <stdint.h>

#include <weivel/c/core.h>

/** The one shape every function found in a binary is carried in until it is stored under its own type. */
typedef void (*weivel_c_binary_function)(void);

/**
 * Opens the shared library at `path`, UTF-8, with the platform's loader.
 * Answers WEIVEL_C_STATUS_OK with `*binary` set, WEIVEL_C_STATUS_NOT_A_LIBRARY or WEIVEL_C_STATUS_OUT_OF_MEMORY.
 */
weivel_c_status weivel_c_binary_open(const char *path, void **binary);

/** What weivel_c_binary_open_plugin opened, or why it did not. */
typedef struct weivel_c_plugin_binary {
    void *binary;
    /** NULL when the library exports none. */
    weivel_c_binary_function function;
    /** What the status cannot say of a refusal, in English and valid for good; NULL for nothing. */
    const char *reason;
} weivel_c_plugin_binary;

/**
 * Opens the library of a plugin and finds its `symbol`, answering OK with the library open also when it exports none.
 * A thread that ran its code may end after its close, so except on Windows one with the symbol stays in memory until
 * the process ends; a file that took the place of an earlier one at `path` is still the one opened.
 * Answers as weivel_c_binary_open does.
 */
weivel_c_status weivel_c_binary_open_plugin(const char *path, const char *symbol, weivel_c_plugin_binary *opened);

#if !defined(_WIN32)
/**
 * Writes the name the file of that device and number is opened by when it stands at `path`, which holds a `/`: after
 * the directory each bit of the device and then of the number, the highest first, as `./` for 1 and `/` for 0. The
 * loader answers a name it knows with the library mapped under it, also once another file stands there, and this one is
 * known to every host in the process alike, in whichever language it is written.
 * Answers 0 when it does not fit `capacity`, its closing NUL included.
 */
int weivel_c_binary_spell_plugin(const char *path, uint64_t device, uint64_t number, char *spelled, size_t capacity);
#endif

/** The function `binary` exports as `name`, or NULL when it exports none. */
weivel_c_binary_function weivel_c_binary_find(void *binary, const char *name);

/** Closes what either open opened. Answers 1, or 0 when the platform refused. */
int weivel_c_binary_close(void *binary);

#endif
