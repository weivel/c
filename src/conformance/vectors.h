#ifndef WEIVEL_C_CONFORMANCE_VECTORS_H
#define WEIVEL_C_CONFORMANCE_VECTORS_H

/**
 * @file
 * Reading the kit's layer vectors from where the caller says the kit is, with the standard's JSON reader.
 */

#include <stddef.h>
#include <stdint.h>

#include <weivel/json.h>

#define CONFORMANCE_PROBLEM 512

/**
 * One layer vector: its document as the reader holds it, and the parts the driver reads.
 *
 * @implNote No `size`: it is the driver's own and never crosses a boundary.
 */
typedef struct conformance_vector {
    weivel_json_value *document;
    const char *id;
    const char *op;
    const weivel_json_value *given;
    const weivel_json_value *then;
} conformance_vector;

/** Reads the file at `path` whole. NULL, `problem` written, when it cannot be read. The caller frees it. */
char *conformance_read_file(const char *path, size_t *length, char *problem);

/**
 * Reads the vector whose file is `<directory>/<relative>.json`, and refuses it unless it names itself `relative`.
 * Answers 1, or 0 with `problem` written.
 */
int conformance_read_vector(const char *directory, const char *relative, conformance_vector *vector, char *problem);

void conformance_vector_end(conformance_vector *vector);

/**
 * What a directory walk is told of one entry of a directory: its name, and whether it is a directory itself. It
 * answers 1 to go on and 0 to stop the walk.
 */
/** Makes the directory `path` unless it exists. Answers 1 when it exists afterwards, else 0. */
int conformance_make_directory(const char *path);

/**
 * Makes where a vector's endpoints live, unique to `tag`: on POSIX a fresh directory of the user's alone under `/tmp`,
 * short enough for a socket's path, and on Windows the prefix of a local pipe name. Answers 1 with `base` written.
 */
int conformance_make_endpoint_base(const char *tag, char *base, size_t capacity);

/** Writes the endpoint named `name` under a base conformance_make_endpoint_base made. */
void conformance_endpoint_in(const char *base, const char *name, char *endpoint, size_t capacity);

/** Removes what conformance_make_endpoint_base made, once nothing listens under it. */
void conformance_remove_endpoint_base(const char *base);

typedef int (*conformance_entry_visitor)(void *data, const char *name, int is_directory);

/**
 * Tells `visit` of every entry of `directory` but `.` and `..`, in no particular order. Answers 1 when the directory
 * was read whole, 0 with `problem` written when it could not be or `visit` stopped.
 */
int conformance_walk_directory(const char *directory, conformance_entry_visitor visit, void *data, char *problem);

#endif
