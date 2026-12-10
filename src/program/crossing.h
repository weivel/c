#ifndef WEIVEL_C_PROGRAM_CROSSING_H
#define WEIVEL_C_PROGRAM_CROSSING_H

/**
 * @file
 * What the sources carrying calls between host programs share: a contract read from a loaded library, the native call
 * of a described operation, the frames of the export list, and the export and the import a run makes from its plan
 * (`weivel/host.h`, `weivel/wire.h` and `weivel/wire_endpoint.h` of the standard). None of it is exported.
 *
 * The frames beside the codec's, the list, a call's entry index and the answer, are the wire's, defined in the
 * standard's docs/wire.md ("The frames between two host programs").
 */

#include <stddef.h>
#include <stdint.h>

#include <weivel/description.h>
#include <weivel/wire.h>
#include <weivel/wire_endpoint.h>

#include "program.h"

/** The most parameters a crossing operation takes after its context, each passed in one 64-bit word. */
#define CROSSING_MOST_INPUTS 6

_Static_assert(sizeof(void *) == sizeof(uint64_t),
               "a crossing call passes every pointer in one 64-bit word, so it builds only where a pointer is one");

/** The most operations a crossing contract carries, since a mirror reaches each through a trampoline of its own. */
#define CROSSING_MOST_OPERATIONS 16

/** A capability's contract as a loaded library publishes it, checked, made ready to cross and fingerprinted. */
typedef struct crossing_contract {
    char *capability;
    const weivel_standard_description *description;
    /** The struct the definition is, among the description's types. */
    const weivel_standard_described_type *definition;
    weivel_standard_wire_contract *wire;
    uint8_t fingerprint[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
} crossing_contract;

/**
 * Reads the contract the first loaded library publishing one under `capability` publishes, and makes it ready to
 * cross. Answers 1, or 0 with `*why` saying why it cannot cross, or NULL when that could not be made.
 */
int crossing_contract_find(program_run *run, const char *capability, crossing_contract *contract, char **why);

/** Frees what a contract crossing_contract_find made, and leaves it empty. */
void crossing_contract_free(crossing_contract *contract);

/** The struct of the description named `name`, or NULL. */
const weivel_standard_described_type *crossing_type_named(const weivel_standard_description *description,
                                                          const char *name);

/** The first member of `type` of the kind `kind`, or NULL. */
const weivel_standard_described_member *crossing_member_of_kind(const weivel_standard_described_type *type,
                                                                uint32_t kind);

/** The index of the operation named `name`, or the description's operation count when none is. */
size_t crossing_operation_named(const weivel_standard_description *description, const char *name);

/** 1 when the description lists the operation among those that may block, else 0. */
int crossing_is_blocking(const weivel_standard_description *description,
                         const weivel_standard_described_operation *operation);

/** The index of the release taking back a handle of `type`, or the description's operation count when none does. */
size_t crossing_release_of_handle(const weivel_standard_description *description, const char *type);

/** 1 when `operation` is a release: it answers nothing. */
int crossing_is_release(const weivel_standard_described_operation *operation);

/** A function of a definition, as one is carried until it is called through the type its parameters give it. */
typedef void (*crossing_function)(void);

/**
 * The function a provider's definition holds for `operation`: NULL when it holds none, or when the operation lies past
 * the `size` the definition begins with, which a provider built against an earlier shape of the contract sets.
 */
crossing_function crossing_function_of(const void *definition, const crossing_contract *contract,
                                       const weivel_standard_described_operation *operation);

/** The context a provider's definition holds, which every operation is handed first; NULL past its `size`. */
void *crossing_context_of(const void *definition, const crossing_contract *contract);

/**
 * An empty struct of `type`, as an answer or a refusal is handed in: zeroed, its leading `size` set to the struct's
 * own, and never smaller than a word. NULL once memory ran out.
 */
void *crossing_empty_struct(const weivel_standard_described_type *type);

/**
 * Writes texts that need no release into the `detail` and `fix` of a refusal of the struct `type`, each only where the
 * refusal's own `size` holds it.
 */
void crossing_fill_refusal(const weivel_standard_described_type *type, void *refusal, const char *detail,
                           const char *fix);

/**
 * Calls the operation `function` with its context and `count` words after it, each an input, a pointer to an answer or
 * a pointer to the refusal, and answers the weivel_status it returned.
 */
weivel_status crossing_call(crossing_function function, void *context, const uint64_t *words, size_t count);

/** Calls the release `function` with its context and the one thing it frees. */
void crossing_release(crossing_function function, void *context, void *pointer);

/** Bytes the frames beside the codec's are made in, the program's own memory. */
typedef struct crossing_bytes {
    uint8_t *bytes;
    size_t length;
    size_t capacity;
    /** 1 once memory ran out, after which appending is a no-op. */
    int failed;
} crossing_bytes;

void crossing_bytes_append(crossing_bytes *bytes, const void *from, size_t length);
void crossing_bytes_append_u32(crossing_bytes *bytes, uint32_t value);
void crossing_bytes_append_text(crossing_bytes *bytes, const char *text);
void crossing_bytes_free(crossing_bytes *bytes);

/**
 * Appends a whole frame: its header, then `prefix` of `prefix_length` bytes, then `part`, and writes its length.
 * Answers 1, or 0 once memory ran out or the frame would pass the frame limit.
 */
int crossing_frame_make(crossing_bytes *frame, const weivel_standard_wire_header *header, const void *prefix,
                        size_t prefix_length, const weivel_standard_wire_buffer *part);

/** What is left of a payload being read. */
typedef struct crossing_reader {
    const uint8_t *at;
    size_t left;
} crossing_reader;

/** Reads a `u32`. Answers 1, or 0 when fewer than four bytes are left. */
int crossing_read_u32(crossing_reader *reader, uint32_t *value);

/** Reads a text into memory of its own. Answers it, or NULL when the bytes are no text or memory ran out. */
char *crossing_read_text(crossing_reader *reader);

/** Reads `length` bytes. Answers 1, or 0 when fewer are left. */
int crossing_read_bytes(crossing_reader *reader, uint8_t *to, size_t length);

/**
 * Listens at each export's endpoint and makes ready the contracts each may serve, before the plan's plugins are
 * activated. An export that cannot listen, and a capability whose contract cannot cross, is logged and left out.
 */
void program_listen(program_run *run);

/** Serves each export's capabilities from now on, as the run's activated plugins provide them. */
void program_open_exports(program_run *run);

/**
 * Stops serving: no connection is accepted or read any more, and every handle a connection held is released, or once
 * a call in flight that reads it returns.
 */
void program_stop_serving(program_run *run);

/** Waits out every call still in flight, once the plugins were released, and frees the exports. */
void program_end_exports(program_run *run);

/**
 * Connects to each import's endpoint, reads what that program exports, and registers and activates a mirror plugin
 * providing each capability whose contract a loaded library publishes alike, before the plan's plugins are activated.
 * An import refused or broken is logged and left out.
 */
void program_import(program_run *run);

/** Ends every import: its connection, then each mirror it registered, released unless its end released it already. */
void program_end_imports(program_run *run);

/** Frees what the imports kept, once the host is gone and no plugin can call a mirror any more. */
void program_free_imports(program_run *run);

#endif
