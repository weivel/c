/**
 * @file
 * One call the export serves: its inputs decoded, the provider's operation made with an empty answer for each answer
 * and the refusal, the answers encoded, then each released through the provider's own release at once, so no release
 * and no storage of the provider's crosses. A handle answered is kept under an id until it is released by the other
 * side, or by the connection's drop.
 */

#include "exports.h"

#include <stdlib.h>
#include <string.h>

/** The most handles one call may read, its inputs and the structs they point at together. */
#define MOST_HANDLES_READ 16

typedef struct served_call {
    served_connection *served;
    const export_entry *entry;
    size_t operation;
    uint64_t call;
    const uint8_t *part;
    size_t part_length;
    /** The part's own copy, for a call a worker makes after the reader read on. */
    uint8_t *owned;
    served_worker *worker;
    served_handle *read[MOST_HANDLES_READ];
    size_t read_count;
} served_call;

/** Under the connection's lock: the handle of `id` and `type` an entry's calls answered, or NULL. */
static served_handle *handle_with(served_connection *served, const export_entry *entry, const char *type, uint64_t id) {
    served_handle *handle;
    for (handle = served->handles; handle != NULL; handle = handle->next) {
        if (handle->id == id && handle->entry == entry && strcmp(handle->type, type) == 0) {
            return handle;
        }
    }
    return NULL;
}

/** Under the connection's lock: takes the handle out of the connection's list. */
static void unlink_handle(served_connection *served, served_handle *handle) {
    served_handle **link = &served->handles;
    while (*link != NULL && *link != handle) {
        link = &(*link)->next;
    }
    if (*link != NULL) {
        *link = handle->next;
    }
}

/** Hands a handle back to the provider through its type's release, and frees the record of it. */
static void release_handle(served_handle *handle) {
    const crossing_contract *contract = handle->entry->contract;
    size_t release = crossing_release_of_handle(contract->description, handle->type);
    if (release < contract->description->operation_count) {
        crossing_function function =
            crossing_function_of(handle->entry->implementation, &contract->description->operations[release]);
        if (function != NULL) {
            crossing_release(function, crossing_context_of(handle->entry->implementation, contract), handle->pointer);
        }
    }
    free(handle);
}

static weivel_status find_for_a_call(void *context, const char *type, uint64_t id, void **pointer) {
    served_call *call = context;
    served_handle *handle;
    weivel_status status = WEIVEL_STATUS_REFUSED;
    if (call->read_count == MOST_HANDLES_READ) {
        return status;
    }
    program_signal_lock(call->served->signal);
    handle = handle_with(call->served, call->entry, type, id);
    if (handle != NULL && !handle->released) {
        handle->uses++;
        call->read[call->read_count++] = handle;
        *pointer = handle->pointer;
        status = WEIVEL_STATUS_OK;
    }
    program_signal_unlock(call->served->signal);
    return status;
}

static weivel_status identify_answered(void *context, const char *type, void *pointer, uint64_t *id) {
    served_call *call = context;
    served_handle *made = calloc(1, sizeof *made);
    if (made == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    made->pointer = pointer;
    made->type = type;
    made->entry = call->entry;
    program_signal_lock(call->served->signal);
    if (call->served->dropped) {
        program_signal_unlock(call->served->signal);
        free(made);
        return WEIVEL_STATUS_REFUSED;
    }
    made->id = ++call->served->last_id;
    made->next = call->served->handles;
    call->served->handles = made;
    *id = made->id;
    program_signal_unlock(call->served->signal);
    return WEIVEL_STATUS_OK;
}

/** Ends the call's reading of every handle it read, releasing one whose release waited for it. */
static void finish_reading(served_call *call) {
    size_t at;
    for (at = 0; at < call->read_count; at++) {
        served_handle *handle = call->read[at];
        int last;
        program_signal_lock(call->served->signal);
        handle->uses--;
        last = handle->uses == 0 && handle->released;
        if (last) {
            unlink_handle(call->served, handle);
        }
        program_signal_unlock(call->served->signal);
        if (last) {
            release_handle(handle);
        }
    }
    call->read_count = 0;
}

/** Under the connection's lock: whether the handle `pointer` was kept under an id. */
static int is_kept(const served_connection *served, const void *pointer) {
    const served_handle *handle;
    for (handle = served->handles; handle != NULL; handle = handle->next) {
        if (handle->pointer == pointer) {
            return 1;
        }
    }
    return 0;
}

static weivel_standard_wire_handles handles_of(served_call *call) {
    weivel_standard_wire_handles handles = WEIVEL_INIT(weivel_standard_wire_handles);
    handles.context = call;
    handles.identify = identify_answered;
    handles.find = find_for_a_call;
    return handles;
}

/** An empty answer or refusal of a struct of `type`: zeroed, its leading `size` set to the struct's own. */
static void *empty_struct(const weivel_standard_described_type *type) {
    size_t size = type == NULL || type->size < sizeof(uint64_t) ? sizeof(uint64_t) : type->size;
    void *made = calloc(1, size);
    if (made != NULL && type != NULL && type->member_count > 0 && type->members[0].offset == 0 &&
        type->members[0].kind == WEIVEL_STANDARD_DESCRIBED_U32 && strcmp(type->members[0].name, "size") == 0) {
        uint32_t own_size = (uint32_t)type->size;
        memcpy(made, &own_size, sizeof own_size);
    }
    return made;
}

/** The empty place a parameter answers into: a struct, a value tree, or a word for a scalar, a text or a handle. */
static void *empty_answer(const weivel_standard_description *description,
                          const weivel_standard_described_parameter *parameter) {
    if (parameter->kind == WEIVEL_STANDARD_DESCRIBED_POINTER) {
        return empty_struct(crossing_type_named(description, parameter->type));
    }
    if (parameter->kind == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        weivel_standard_value_tree *tree = calloc(1, sizeof *tree);
        if (tree != NULL) {
            tree->size = (uint32_t)sizeof *tree;
        }
        return tree;
    }
    return calloc(1, sizeof(uint64_t));
}

static int is_answered(const weivel_standard_described_parameter *parameter) {
    return parameter->role == WEIVEL_STANDARD_DESCRIBED_ANSWER || parameter->role == WEIVEL_STANDARD_DESCRIBED_REFUSAL;
}

/** Gives each answer and the refusal an empty place, its word the place's address. Answers 0 once memory ran out. */
static int makes_answers(const weivel_standard_description *description,
                         const weivel_standard_described_operation *operation, uint64_t *words, void **answers) {
    size_t at;
    for (at = 1; at < operation->parameter_count; at++) {
        if (is_answered(&operation->parameters[at])) {
            answers[at - 1] = empty_answer(description, &operation->parameters[at]);
            if (answers[at - 1] == NULL) {
                return 0;
            }
            words[at - 1] = (uint64_t)(uintptr_t)answers[at - 1];
        }
    }
    return 1;
}

/** Calls the provider's release named `release`, with its context, on `pointer`. */
static void release_through(const export_entry *entry, const char *release, void *pointer) {
    const weivel_standard_description *description = entry->contract->description;
    size_t index = crossing_operation_named(description, release);
    crossing_function function;
    if (release == NULL || index == description->operation_count) {
        return;
    }
    function = crossing_function_of(entry->implementation, &description->operations[index]);
    if (function != NULL) {
        crossing_release(function, crossing_context_of(entry->implementation, entry->contract), pointer);
    }
}

/**
 * Releases what the operation answered, once encoded: on OK every answer that names a release but a handle, which its
 * id keeps until it is released, and any answered handle that could not be kept, as when the encode failed or the
 * connection dropped first; on REFUSED the refusal.
 */
static void releases_answers(served_call *call, const weivel_standard_described_operation *operation,
                             weivel_status status, void **answers) {
    size_t at;
    for (at = 1; at < operation->parameter_count; at++) {
        const weivel_standard_described_parameter *parameter = &operation->parameters[at];
        void *answer = answers[at - 1];
        if (answer == NULL) {
            continue;
        }
        if (status == WEIVEL_STATUS_OK && parameter->role == WEIVEL_STANDARD_DESCRIBED_ANSWER &&
            parameter->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE) {
            void *handle;
            int kept;
            memcpy(&handle, answer, sizeof handle);
            program_signal_lock(call->served->signal);
            kept = is_kept(call->served, handle);
            program_signal_unlock(call->served->signal);
            if (handle != NULL && !kept) {
                release_through(call->entry, parameter->release, handle);
            }
        } else if ((status == WEIVEL_STATUS_OK && parameter->role == WEIVEL_STANDARD_DESCRIBED_ANSWER) ||
                   (status == WEIVEL_STATUS_REFUSED && parameter->role == WEIVEL_STANDARD_DESCRIBED_REFUSAL)) {
            release_through(call->entry, parameter->release, answer);
        }
    }
}

static int takes_a_refusal(const weivel_standard_described_operation *operation) {
    return operation->parameter_count > 1 &&
           operation->parameters[operation->parameter_count - 1].role == WEIVEL_STANDARD_DESCRIBED_REFUSAL;
}

/** Writes the answer to the call: the status, then its answers on OK or its refusal on REFUSED. */
static void answers_the_call(served_call *call, weivel_status status, void *const *arguments, void **answers) {
    const crossing_contract *contract = call->entry->contract;
    const weivel_standard_described_operation *operation = &contract->description->operations[call->operation];
    weivel_standard_wire_handles handles = handles_of(call);
    weivel_standard_wire_buffer part = WEIVEL_INIT(weivel_standard_wire_buffer);
    weivel_standard_wire_header header = WEIVEL_INIT(weivel_standard_wire_header);
    crossing_bytes frame = {NULL, 0, 0, 0};
    header.kind = WEIVEL_STANDARD_WIRE_ANSWER;
    header.call = call->call;
    header.operation = (uint32_t)call->operation;
    header.status = (uint32_t)status;
    if (status == WEIVEL_STATUS_OK || (status == WEIVEL_STATUS_REFUSED && takes_a_refusal(operation))) {
        weivel_standard_wire_part crossing =
            status == WEIVEL_STATUS_OK ? WEIVEL_STANDARD_WIRE_ANSWERS : WEIVEL_STANDARD_WIRE_REFUSAL;
        if (weivel_standard_wire_encode(contract->wire, call->operation, crossing, arguments, &handles, NULL, &part,
                                        NULL) != WEIVEL_STATUS_OK) {
            header.status = WEIVEL_STATUS_MALFORMED;
            part.length = 0;
        }
    }
    if (answers != NULL) {
        releases_answers(call, operation, status, answers);
    }
    if (crossing_frame_make(&frame, &header, NULL, 0, &part)) {
        served_write(call->served, &frame);
    }
    crossing_bytes_free(&frame);
    weivel_standard_wire_buffer_release(&part);
}

/** Makes the call the reader or a worker was handed, and answers it. */
static void serve_call(served_call *call) {
    const crossing_contract *contract = call->entry->contract;
    const weivel_standard_described_operation *operation = &contract->description->operations[call->operation];
    size_t count = operation->parameter_count - 1;
    uint64_t words[CROSSING_MOST_INPUTS];
    void *arguments[CROSSING_MOST_INPUTS];
    void *storages[CROSSING_MOST_INPUTS];
    void *answers[CROSSING_MOST_INPUTS];
    weivel_standard_wire_handles handles = handles_of(call);
    weivel_status status;
    size_t at;
    memset(words, 0, sizeof words);
    memset(storages, 0, sizeof storages);
    memset(answers, 0, sizeof answers);
    for (at = 0; at < CROSSING_MOST_INPUTS; at++) {
        arguments[at] = &words[at];
    }
    status = weivel_standard_wire_decode(contract->wire, call->operation, WEIVEL_STANDARD_WIRE_INPUTS, call->part,
                                         call->part_length, arguments, &handles, NULL, storages, NULL);
    if (status == WEIVEL_STATUS_OK && makes_answers(contract->description, operation, words, answers)) {
        crossing_function function = crossing_function_of(call->entry->implementation, operation);
        status = function == NULL ? WEIVEL_STATUS_REFUSED
                                  : crossing_call(function, crossing_context_of(call->entry->implementation, contract),
                                                  words, count);
        finish_reading(call);
        answers_the_call(call, status, arguments, answers);
    } else {
        finish_reading(call);
        answers_the_call(call,
                         status == WEIVEL_STATUS_OK || status == WEIVEL_STATUS_OUT_OF_MEMORY
                             ? WEIVEL_STATUS_OUT_OF_MEMORY
                             : WEIVEL_STATUS_MALFORMED,
                         arguments, NULL);
    }
    for (at = 0; at < CROSSING_MOST_INPUTS; at++) {
        weivel_standard_wire_storage_release(storages[at]);
        free(answers[at]);
    }
}

static void work(void *data) {
    served_call *call = data;
    served_connection *served = call->served;
    served_worker *worker = call->worker;
    serve_call(call);
    free(call->owned);
    free(call);
    program_signal_lock(served->signal);
    worker->finished = 1;
    program_signal_unlock(served->signal);
}

/** Hands a blocking call to a worker thread of its own, its part copied, since the reader reads on into its buffer. */
static void starts_worker(served_call *made) {
    served_connection *served = made->served;
    served_call *call = calloc(1, sizeof *call);
    served_worker *worker = calloc(1, sizeof *worker);
    uint8_t *owned = malloc(made->part_length + 1);
    program_thread *thread;
    if (call == NULL || worker == NULL || owned == NULL) {
        free(call);
        free(worker);
        free(owned);
        answers_the_call(made, WEIVEL_STATUS_OUT_OF_MEMORY, NULL, NULL);
        return;
    }
    *call = *made;
    memcpy(owned, made->part, made->part_length);
    call->owned = owned;
    call->part = owned;
    call->worker = worker;
    program_signal_lock(served->signal);
    worker->next = served->workers;
    served->workers = worker;
    program_signal_unlock(served->signal);
    thread = program_thread_start(work, call);
    program_signal_lock(served->signal);
    if (thread != NULL) {
        worker->thread = thread;
    } else {
        served->workers = worker->next;
    }
    program_signal_unlock(served->signal);
    if (thread == NULL) {
        answers_the_call(made, WEIVEL_STATUS_OUT_OF_MEMORY, NULL, NULL);
        free(worker);
        free(owned);
        free(call);
    }
}

typedef struct one_way_release {
    served_connection *served;
    const export_entry *entry;
    served_handle *found;
} one_way_release;

static weivel_status find_for_a_release(void *context, const char *type, uint64_t id, void **pointer) {
    one_way_release *release = context;
    served_handle *handle;
    program_signal_lock(release->served->signal);
    handle = handle_with(release->served, release->entry, type, id);
    if (handle != NULL && !handle->released) {
        release->found = handle;
        *pointer = handle->pointer;
    }
    program_signal_unlock(release->served->signal);
    return handle == NULL || release->found != handle ? WEIVEL_STATUS_REFUSED : WEIVEL_STATUS_OK;
}

/** Releases the handle a one-way release names, at once, or once the last call reading it returns. */
static void releases_one_way(served_connection *served, const export_entry *entry, size_t operation,
                             const uint8_t *part, size_t part_length) {
    one_way_release release = {NULL, NULL, NULL};
    weivel_standard_wire_handles handles = WEIVEL_INIT(weivel_standard_wire_handles);
    void *handle = NULL;
    void *arguments[1];
    void *storages[1] = {NULL};
    int now;
    release.served = served;
    release.entry = entry;
    handles.context = &release;
    handles.find = find_for_a_release;
    arguments[0] = &handle;
    if (weivel_standard_wire_decode(entry->contract->wire, operation, WEIVEL_STANDARD_WIRE_INPUTS, part, part_length,
                                    arguments, &handles, NULL, storages, NULL) != WEIVEL_STATUS_OK ||
        release.found == NULL) {
        return;
    }
    program_signal_lock(served->signal);
    release.found->released = 1;
    now = release.found->uses == 0;
    if (now) {
        unlink_handle(served, release.found);
    }
    program_signal_unlock(served->signal);
    if (now) {
        release_handle(release.found);
    }
}

int served_dispatch(served_connection *served, const weivel_standard_wire_header *header, const uint8_t *payload,
                    size_t payload_length) {
    served_export *export = served->export;
    crossing_reader reader;
    served_call call;
    const weivel_standard_described_operation *operation;
    uint32_t entry = 0;
    reader.at = payload;
    reader.left = payload_length;
    if ((header->kind != WEIVEL_STANDARD_WIRE_CALL && header->kind != WEIVEL_STANDARD_WIRE_ONE_WAY) ||
        !crossing_read_u32(&reader, &entry) || entry >= export->entry_count ||
        header->operation >= export->entries[entry].contract->description->operation_count ||
        !weivel_standard_wire_operation_crosses(export->entries[entry].contract->wire, header->operation)) {
        return 0;
    }
    operation = &export->entries[entry].contract->description->operations[header->operation];
    if ((header->kind == WEIVEL_STANDARD_WIRE_ONE_WAY) != crossing_is_release(operation)) {
        return 0;
    }
    if (header->kind == WEIVEL_STANDARD_WIRE_ONE_WAY) {
        releases_one_way(served, &export->entries[entry], header->operation, reader.at, reader.left);
        return 1;
    }
    memset(&call, 0, sizeof call);
    call.served = served;
    call.entry = &export->entries[entry];
    call.operation = header->operation;
    call.call = header->call;
    call.part = reader.at;
    call.part_length = reader.left;
    if (crossing_is_blocking(call.entry->contract->description, operation)) {
        starts_worker(&call);
    } else {
        serve_call(&call);
    }
    return 1;
}

void served_drop(served_connection *served) {
    served_handle *released = NULL;
    program_signal_lock(served->signal);
    served->dropped = 1;
    while (served->handles != NULL) {
        served_handle *handle = served->handles;
        served->handles = handle->next;
        handle->released = 1;
        if (handle->uses == 0) {
            handle->next = released;
            released = handle;
        } else {
            handle->next = NULL;
        }
    }
    program_signal_unlock(served->signal);
    while (released != NULL) {
        served_handle *handle = released;
        released = handle->next;
        release_handle(handle);
    }
}

void served_free_handles(served_connection *served) {
    while (served->handles != NULL) {
        served_handle *handle = served->handles;
        served->handles = handle->next;
        free(handle);
    }
}
