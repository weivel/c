/**
 * @file
 * A mirror's stand-in definition: a struct of the contract's layout whose context is the mirror and whose every
 * operation is a trampoline that makes the call in the program exporting the implementation. A call blocks its caller
 * until the answer comes, as every operation that crosses may block. A handle the other side answered stands here as
 * its id, never dereferenced; a release of an answer or a refusal frees what its decode allocated, and a release of a
 * handle crosses as a one-way frame.
 */

#include "imports.h"

#include <stdlib.h>
#include <string.h>

/** The detail a call answers when its connection ended before its answer came. */
#define BROKEN_DETAIL "the program providing this capability ended or could not be reached before it answered"
#define BROKEN_FIX "start the program providing it again, then call again"
/** The detail a call answers when the answer that came cannot be read. */
#define UNREADABLE_DETAIL "the program providing this capability answered what this program cannot read"
#define UNREADABLE_FIX "run programs built against the same contract and the same wire"

static weivel_status identify_held(void *context, const char *type, void *handle, uint64_t *id) {
    (void)context;
    (void)type;
    *id = (uint64_t)(uintptr_t)handle;
    return WEIVEL_STATUS_OK;
}

static weivel_status find_held(void *context, const char *type, uint64_t id, void **handle) {
    (void)context;
    (void)type;
    *handle = (void *)(uintptr_t)id;
    return WEIVEL_STATUS_OK;
}

static weivel_standard_wire_handles held_handles(void) {
    weivel_standard_wire_handles handles = WEIVEL_INIT(weivel_standard_wire_handles);
    handles.identify = identify_held;
    handles.find = find_held;
    return handles;
}

/** The entry's index as its four little-endian bytes, which every frame a mirror writes begins its payload with. */
static void entry_bytes(const mirrored *stand_in, uint8_t bytes[4]) {
    bytes[0] = (uint8_t)stand_in->entry;
    bytes[1] = (uint8_t)(stand_in->entry >> 8);
    bytes[2] = (uint8_t)(stand_in->entry >> 16);
    bytes[3] = (uint8_t)(stand_in->entry >> 24);
}

/**
 * Writes a frame on the import's connection while it has not ended, holding a reference of its own for the write.
 * Answers 1 once written.
 */
static int writes_across(imported *import, const crossing_bytes *frame) {
    weivel_standard_wire_outcome outcome;
    program_signal_lock(import->signal);
    if (import->ended) {
        program_signal_unlock(import->signal);
        return 0;
    }
    weivel_standard_wire_connection_retain(import->connection);
    program_signal_unlock(import->signal);
    outcome = weivel_standard_wire_write_frame(import->connection, frame->bytes, frame->length);
    weivel_standard_wire_connection_close(import->connection);
    return outcome == WEIVEL_STANDARD_WIRE_DONE;
}

/** Makes one frame of the mirror's entry and the encoded part, and writes it. Answers 1 once written. */
static int sends(mirrored *stand_in, uint32_t kind, uint64_t call, size_t operation,
                 const weivel_standard_wire_buffer *part) {
    weivel_standard_wire_header header = WEIVEL_INIT(weivel_standard_wire_header);
    crossing_bytes frame = {NULL, 0, 0, 0};
    uint8_t entry[4];
    int sent;
    header.kind = kind;
    header.call = call;
    header.operation = (uint32_t)operation;
    header.status = WEIVEL_STATUS_OK;
    entry_bytes(stand_in, entry);
    sent = crossing_frame_make(&frame, &header, entry, sizeof entry, part) &&
           writes_across(stand_in->mirror->import, &frame);
    crossing_bytes_free(&frame);
    return sent;
}

static import_pending *waits_on(imported *import) {
    import_pending *pending = calloc(1, sizeof *pending);
    if (pending == NULL) {
        return NULL;
    }
    program_signal_lock(import->signal);
    pending->call = ++import->last_call;
    if (import->ended) {
        pending->done = 1;
        pending->broken = 1;
    } else {
        pending->next = import->pending;
        import->pending = pending;
    }
    program_signal_unlock(import->signal);
    return pending;
}

/** Waits for the answer, or the connection's end, and takes the pending call off the import's list. */
static void waits_for_the_answer(imported *import, import_pending *pending, int sent) {
    import_pending **link;
    program_signal_lock(import->signal);
    while (sent && !pending->done) {
        program_signal_wait(import->signal, -1);
    }
    for (link = &import->pending; *link != NULL; link = &(*link)->next) {
        if (*link == pending) {
            *link = pending->next;
            break;
        }
    }
    if (!pending->done) {
        pending->broken = 1;
    }
    program_signal_unlock(import->signal);
}

static void free_pending(import_pending *pending) {
    crossing_bytes_free(&pending->answer);
    free(pending);
}

/** Keeps a block a decode allocated that no release of the contract frees, until the mirror is freed. */
static void keeps(mirror *mirror, void *block) {
    kept_block *kept;
    if (block == NULL) {
        return;
    }
    kept = malloc(sizeof *kept);
    if (kept == NULL) {
        weivel_standard_wire_storage_release(block);
        return;
    }
    kept->block = block;
    program_signal_lock(mirror->import->signal);
    kept->next = mirror->kept;
    mirror->kept = kept;
    program_signal_unlock(mirror->import->signal);
}

static const weivel_standard_described_parameter *refusal_of(const weivel_standard_described_operation *operation) {
    const weivel_standard_described_parameter *last = &operation->parameters[operation->parameter_count - 1];
    return operation->parameter_count > 1 && last->role == WEIVEL_STANDARD_DESCRIBED_REFUSAL ? last : NULL;
}

/** The TEXT member named `name` of `type`, or NULL. */
static const weivel_standard_described_member *text_named(const weivel_standard_described_type *type,
                                                          const char *name) {
    size_t at;
    for (at = 0; type != NULL && at < type->member_count; at++) {
        if (type->members[at].kind == WEIVEL_STANDARD_DESCRIBED_TEXT && strcmp(type->members[at].name, name) == 0) {
            return &type->members[at];
        }
    }
    return NULL;
}

/** Writes a static text into a member of the consumer's refusal, when its `size` holds it. */
static void put_text(void *refusal, const weivel_standard_described_member *member, const char *text) {
    uint32_t size;
    memcpy(&size, refusal, sizeof size);
    if (member != NULL && member->offset + sizeof text <= size) {
        memcpy((char *)refusal + member->offset, &text, sizeof text);
    }
}

/**
 * Answers a call the other side could not answer, the binding's own error and no status of the core's: REFUSED, with
 * the consumer's refusal, when the operation takes one and was handed one, saying why in texts that need no release.
 */
static weivel_status fails(const mirrored *stand_in, const weivel_standard_described_operation *operation,
                           const uint64_t *words, const char *detail, const char *fix) {
    const weivel_standard_described_parameter *refusal = refusal_of(operation);
    void *consumers;
    if (refusal == NULL) {
        return WEIVEL_STATUS_REFUSED;
    }
    consumers = (void *)(uintptr_t)words[operation->parameter_count - 2];
    if (consumers != NULL) {
        const weivel_standard_described_type *type = crossing_type_named(stand_in->contract.description, refusal->type);
        put_text(consumers, text_named(type, "detail"), detail);
        put_text(consumers, text_named(type, "fix"), fix);
    }
    return WEIVEL_STATUS_REFUSED;
}

/** Reads an answer's part into the consumer's answers or refusal, keeping what no release frees. */
static int reads_answer(mirrored *stand_in, size_t operation, weivel_standard_wire_part part,
                        const import_pending *pending, void *const *arguments) {
    weivel_standard_wire_handles handles = held_handles();
    void *storages[CROSSING_MOST_INPUTS];
    size_t at;
    memset(storages, 0, sizeof storages);
    if (weivel_standard_wire_decode(stand_in->contract.wire, operation, part, pending->answer.bytes,
                                    pending->answer.length, arguments, &handles, NULL, storages,
                                    NULL) != WEIVEL_STATUS_OK) {
        return 0;
    }
    for (at = 0; at < CROSSING_MOST_INPUTS; at++) {
        keeps(stand_in->mirror, storages[at]);
    }
    return 1;
}

static weivel_status answers_from(mirrored *stand_in, size_t index, const import_pending *pending, uint64_t *words,
                                  void *const *arguments) {
    const weivel_standard_described_operation *operation = &stand_in->contract.description->operations[index];
    weivel_status status =
        pending->status > WEIVEL_STATUS_OUT_OF_MEMORY ? WEIVEL_STATUS_REFUSED : (weivel_status)pending->status;
    if (status == WEIVEL_STATUS_OK &&
        !reads_answer(stand_in, index, WEIVEL_STANDARD_WIRE_ANSWERS, pending, arguments)) {
        return fails(stand_in, operation, words, UNREADABLE_DETAIL, UNREADABLE_FIX);
    }
    if (status == WEIVEL_STATUS_REFUSED && refusal_of(operation) != NULL && pending->answer.length > 0) {
        reads_answer(stand_in, index, WEIVEL_STANDARD_WIRE_REFUSAL, pending, arguments);
    }
    return status;
}

/** Makes one operation in the other program and answers what it answered there. */
static weivel_status calls_across(mirrored *stand_in, size_t index, uint64_t *words) {
    const weivel_standard_described_operation *operation = &stand_in->contract.description->operations[index];
    imported *import = stand_in->mirror->import;
    weivel_standard_wire_handles handles = held_handles();
    weivel_standard_wire_buffer part = WEIVEL_INIT(weivel_standard_wire_buffer);
    void *arguments[CROSSING_MOST_INPUTS];
    import_pending *pending;
    weivel_status status;
    size_t at;
    int sent;
    for (at = 0; at < CROSSING_MOST_INPUTS; at++) {
        arguments[at] = &words[at];
    }
    if (weivel_standard_wire_encode(stand_in->contract.wire, index, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &handles,
                                    NULL, &part, NULL) != WEIVEL_STATUS_OK) {
        weivel_standard_wire_buffer_release(&part);
        return WEIVEL_STATUS_MALFORMED;
    }
    pending = waits_on(import);
    if (pending == NULL) {
        weivel_standard_wire_buffer_release(&part);
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    sent = !pending->broken && sends(stand_in, WEIVEL_STANDARD_WIRE_CALL, pending->call, index, &part);
    weivel_standard_wire_buffer_release(&part);
    waits_for_the_answer(import, pending, sent);
    status = pending->broken ? fails(stand_in, operation, words, BROKEN_DETAIL, BROKEN_FIX)
                             : answers_from(stand_in, index, pending, words, arguments);
    free_pending(pending);
    return status;
}

/** A release of a handle crosses as a one-way frame, once the connection stands, and answers nothing. */
static void releases_across(mirrored *stand_in, size_t index, uint64_t *words) {
    weivel_standard_wire_handles handles = held_handles();
    weivel_standard_wire_buffer part = WEIVEL_INIT(weivel_standard_wire_buffer);
    void *arguments[1];
    arguments[0] = &words[0];
    if (words[0] != 0 && weivel_standard_wire_encode(stand_in->contract.wire, index, WEIVEL_STANDARD_WIRE_INPUTS,
                                                     arguments, &handles, NULL, &part, NULL) == WEIVEL_STATUS_OK) {
        sends(stand_in, WEIVEL_STANDARD_WIRE_ONE_WAY, 0, index, &part);
    }
    weivel_standard_wire_buffer_release(&part);
}

/** Frees the block a decode allocated for an answer or a refusal, held in its STORAGE member, and empties it. */
static void releases_here(const mirrored *stand_in, const weivel_standard_described_parameter *parameter,
                          void *answer) {
    const weivel_standard_described_member *storage;
    void *block = NULL;
    uint32_t size;
    if (answer == NULL) {
        return;
    }
    if (parameter->kind == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        weivel_standard_value_tree *tree = answer;
        weivel_standard_wire_storage_release(tree->storage);
        tree->storage = NULL;
        memset(&tree->root, 0, sizeof tree->root);
        return;
    }
    storage = crossing_member_of_kind(crossing_type_named(stand_in->contract.description, parameter->type),
                                      WEIVEL_STANDARD_DESCRIBED_STORAGE);
    memcpy(&size, answer, sizeof size);
    if (storage == NULL || storage->offset + sizeof block > size) {
        return;
    }
    memcpy(&block, (char *)answer + storage->offset, sizeof block);
    weivel_standard_wire_storage_release(block);
    memset((char *)answer + storage->offset, 0, sizeof block);
}

/** Answers one call of the mirror's operation at `index`, with the words its caller passed after the context. */
static weivel_status mirror_answers(void *context, size_t index, uint64_t *words) {
    mirrored *stand_in = context;
    const weivel_standard_described_operation *operation = &stand_in->contract.description->operations[index];
    if (!crossing_is_release(operation)) {
        return calls_across(stand_in, index, words);
    }
    if (operation->parameters[1].kind == WEIVEL_STANDARD_DESCRIBED_HANDLE) {
        releases_across(stand_in, index, words);
    } else {
        releases_here(stand_in, &operation->parameters[1], (void *)(uintptr_t)words[0]);
    }
    return WEIVEL_STATUS_OK;
}

/**
 * Defines the trampolines of the operation at `index`, one per count of parameters after the context, under the names
 * given, since a mirror's operations are told apart by the function called and the context they share says nothing
 * of which operation it is.
 */
#define TRAMPOLINES_OF(index, none, one, two, three, four, five, six)                                                  \
    static weivel_status none(void *context) {                                                                         \
        uint64_t words[CROSSING_MOST_INPUTS] = {0};                                                                    \
        return mirror_answers(context, index, words);                                                                  \
    }                                                                                                                  \
    static weivel_status one(void *context, uint64_t first) {                                                          \
        uint64_t words[CROSSING_MOST_INPUTS] = {0};                                                                    \
        words[0] = first;                                                                                              \
        return mirror_answers(context, index, words);                                                                  \
    }                                                                                                                  \
    static weivel_status two(void *context, uint64_t first, uint64_t second) {                                         \
        uint64_t words[CROSSING_MOST_INPUTS] = {0};                                                                    \
        words[0] = first;                                                                                              \
        words[1] = second;                                                                                             \
        return mirror_answers(context, index, words);                                                                  \
    }                                                                                                                  \
    static weivel_status three(void *context, uint64_t first, uint64_t second, uint64_t third) {                       \
        uint64_t words[CROSSING_MOST_INPUTS] = {0};                                                                    \
        words[0] = first;                                                                                              \
        words[1] = second;                                                                                             \
        words[2] = third;                                                                                              \
        return mirror_answers(context, index, words);                                                                  \
    }                                                                                                                  \
    static weivel_status four(void *context, uint64_t first, uint64_t second, uint64_t third, uint64_t fourth) {       \
        uint64_t words[CROSSING_MOST_INPUTS] = {0};                                                                    \
        words[0] = first;                                                                                              \
        words[1] = second;                                                                                             \
        words[2] = third;                                                                                              \
        words[3] = fourth;                                                                                             \
        return mirror_answers(context, index, words);                                                                  \
    }                                                                                                                  \
    static weivel_status five(void *context, uint64_t first, uint64_t second, uint64_t third, uint64_t fourth,         \
                              uint64_t fifth) {                                                                        \
        uint64_t words[CROSSING_MOST_INPUTS] = {0};                                                                    \
        words[0] = first;                                                                                              \
        words[1] = second;                                                                                             \
        words[2] = third;                                                                                              \
        words[3] = fourth;                                                                                             \
        words[4] = fifth;                                                                                              \
        return mirror_answers(context, index, words);                                                                  \
    }                                                                                                                  \
    static weivel_status six(void *context, uint64_t first, uint64_t second, uint64_t third, uint64_t fourth,          \
                             uint64_t fifth, uint64_t sixth) {                                                         \
        uint64_t words[CROSSING_MOST_INPUTS] = {0};                                                                    \
        words[0] = first;                                                                                              \
        words[1] = second;                                                                                             \
        words[2] = third;                                                                                              \
        words[3] = fourth;                                                                                             \
        words[4] = fifth;                                                                                              \
        words[5] = sixth;                                                                                              \
        return mirror_answers(context, index, words);                                                                  \
    }

TRAMPOLINES_OF(0, takes_none_0, takes_one_0, takes_two_0, takes_three_0, takes_four_0, takes_five_0, takes_six_0)
TRAMPOLINES_OF(1, takes_none_1, takes_one_1, takes_two_1, takes_three_1, takes_four_1, takes_five_1, takes_six_1)
TRAMPOLINES_OF(2, takes_none_2, takes_one_2, takes_two_2, takes_three_2, takes_four_2, takes_five_2, takes_six_2)
TRAMPOLINES_OF(3, takes_none_3, takes_one_3, takes_two_3, takes_three_3, takes_four_3, takes_five_3, takes_six_3)
TRAMPOLINES_OF(4, takes_none_4, takes_one_4, takes_two_4, takes_three_4, takes_four_4, takes_five_4, takes_six_4)
TRAMPOLINES_OF(5, takes_none_5, takes_one_5, takes_two_5, takes_three_5, takes_four_5, takes_five_5, takes_six_5)
TRAMPOLINES_OF(6, takes_none_6, takes_one_6, takes_two_6, takes_three_6, takes_four_6, takes_five_6, takes_six_6)
TRAMPOLINES_OF(7, takes_none_7, takes_one_7, takes_two_7, takes_three_7, takes_four_7, takes_five_7, takes_six_7)
TRAMPOLINES_OF(8, takes_none_8, takes_one_8, takes_two_8, takes_three_8, takes_four_8, takes_five_8, takes_six_8)
TRAMPOLINES_OF(9, takes_none_9, takes_one_9, takes_two_9, takes_three_9, takes_four_9, takes_five_9, takes_six_9)
TRAMPOLINES_OF(10, takes_none_10, takes_one_10, takes_two_10, takes_three_10, takes_four_10, takes_five_10,
               takes_six_10)
TRAMPOLINES_OF(11, takes_none_11, takes_one_11, takes_two_11, takes_three_11, takes_four_11, takes_five_11,
               takes_six_11)
TRAMPOLINES_OF(12, takes_none_12, takes_one_12, takes_two_12, takes_three_12, takes_four_12, takes_five_12,
               takes_six_12)
TRAMPOLINES_OF(13, takes_none_13, takes_one_13, takes_two_13, takes_three_13, takes_four_13, takes_five_13,
               takes_six_13)
TRAMPOLINES_OF(14, takes_none_14, takes_one_14, takes_two_14, takes_three_14, takes_four_14, takes_five_14,
               takes_six_14)
TRAMPOLINES_OF(15, takes_none_15, takes_one_15, takes_two_15, takes_three_15, takes_four_15, takes_five_15,
               takes_six_15)

/** Each operation's trampoline, by the count of its parameters after the context, then by its index. */
static const crossing_function TRAMPOLINES[CROSSING_MOST_INPUTS + 1][CROSSING_MOST_OPERATIONS] = {
    {(crossing_function)takes_none_0, (crossing_function)takes_none_1, (crossing_function)takes_none_2,
     (crossing_function)takes_none_3, (crossing_function)takes_none_4, (crossing_function)takes_none_5,
     (crossing_function)takes_none_6, (crossing_function)takes_none_7, (crossing_function)takes_none_8,
     (crossing_function)takes_none_9, (crossing_function)takes_none_10, (crossing_function)takes_none_11,
     (crossing_function)takes_none_12, (crossing_function)takes_none_13, (crossing_function)takes_none_14,
     (crossing_function)takes_none_15},
    {(crossing_function)takes_one_0, (crossing_function)takes_one_1, (crossing_function)takes_one_2,
     (crossing_function)takes_one_3, (crossing_function)takes_one_4, (crossing_function)takes_one_5,
     (crossing_function)takes_one_6, (crossing_function)takes_one_7, (crossing_function)takes_one_8,
     (crossing_function)takes_one_9, (crossing_function)takes_one_10, (crossing_function)takes_one_11,
     (crossing_function)takes_one_12, (crossing_function)takes_one_13, (crossing_function)takes_one_14,
     (crossing_function)takes_one_15},
    {(crossing_function)takes_two_0, (crossing_function)takes_two_1, (crossing_function)takes_two_2,
     (crossing_function)takes_two_3, (crossing_function)takes_two_4, (crossing_function)takes_two_5,
     (crossing_function)takes_two_6, (crossing_function)takes_two_7, (crossing_function)takes_two_8,
     (crossing_function)takes_two_9, (crossing_function)takes_two_10, (crossing_function)takes_two_11,
     (crossing_function)takes_two_12, (crossing_function)takes_two_13, (crossing_function)takes_two_14,
     (crossing_function)takes_two_15},
    {(crossing_function)takes_three_0, (crossing_function)takes_three_1, (crossing_function)takes_three_2,
     (crossing_function)takes_three_3, (crossing_function)takes_three_4, (crossing_function)takes_three_5,
     (crossing_function)takes_three_6, (crossing_function)takes_three_7, (crossing_function)takes_three_8,
     (crossing_function)takes_three_9, (crossing_function)takes_three_10, (crossing_function)takes_three_11,
     (crossing_function)takes_three_12, (crossing_function)takes_three_13, (crossing_function)takes_three_14,
     (crossing_function)takes_three_15},
    {(crossing_function)takes_four_0, (crossing_function)takes_four_1, (crossing_function)takes_four_2,
     (crossing_function)takes_four_3, (crossing_function)takes_four_4, (crossing_function)takes_four_5,
     (crossing_function)takes_four_6, (crossing_function)takes_four_7, (crossing_function)takes_four_8,
     (crossing_function)takes_four_9, (crossing_function)takes_four_10, (crossing_function)takes_four_11,
     (crossing_function)takes_four_12, (crossing_function)takes_four_13, (crossing_function)takes_four_14,
     (crossing_function)takes_four_15},
    {(crossing_function)takes_five_0, (crossing_function)takes_five_1, (crossing_function)takes_five_2,
     (crossing_function)takes_five_3, (crossing_function)takes_five_4, (crossing_function)takes_five_5,
     (crossing_function)takes_five_6, (crossing_function)takes_five_7, (crossing_function)takes_five_8,
     (crossing_function)takes_five_9, (crossing_function)takes_five_10, (crossing_function)takes_five_11,
     (crossing_function)takes_five_12, (crossing_function)takes_five_13, (crossing_function)takes_five_14,
     (crossing_function)takes_five_15},
    {(crossing_function)takes_six_0, (crossing_function)takes_six_1, (crossing_function)takes_six_2,
     (crossing_function)takes_six_3, (crossing_function)takes_six_4, (crossing_function)takes_six_5,
     (crossing_function)takes_six_6, (crossing_function)takes_six_7, (crossing_function)takes_six_8,
     (crossing_function)takes_six_9, (crossing_function)takes_six_10, (crossing_function)takes_six_11,
     (crossing_function)takes_six_12, (crossing_function)takes_six_13, (crossing_function)takes_six_14,
     (crossing_function)takes_six_15}};

int mirror_make_definition(mirrored *made) {
    const weivel_standard_description *description = made->contract.description;
    const weivel_standard_described_type *definition = made->contract.definition;
    const weivel_standard_described_member *context =
        crossing_member_of_kind(definition, WEIVEL_STANDARD_DESCRIBED_CONTEXT);
    size_t at;
    made->definition = calloc(1, definition->size < sizeof(uint32_t) ? sizeof(uint32_t) : definition->size);
    if (made->definition == NULL) {
        return 0;
    }
    if (definition->member_count > 0 && definition->members[0].offset == 0 &&
        definition->members[0].kind == WEIVEL_STANDARD_DESCRIBED_U32) {
        uint32_t size = (uint32_t)definition->size;
        memcpy(made->definition, &size, sizeof size);
    }
    memcpy((char *)made->definition + context->offset, &made, sizeof made);
    for (at = 0; at < description->operation_count; at++) {
        const weivel_standard_described_operation *operation = &description->operations[at];
        crossing_function trampoline = TRAMPOLINES[operation->parameter_count - 1][at];
        memcpy((char *)made->definition + operation->offset, &trampoline, sizeof trampoline);
    }
    return 1;
}

void mirror_free(mirror *mirror) {
    size_t at;
    while (mirror->kept != NULL) {
        kept_block *kept = mirror->kept;
        mirror->kept = kept->next;
        weivel_standard_wire_storage_release(kept->block);
        free(kept);
    }
    for (at = 0; at < mirror->capability_count; at++) {
        crossing_contract_free(&mirror->capabilities[at]->contract);
        free(mirror->capabilities[at]->definition);
        free(mirror->capabilities[at]);
    }
    free(mirror->capabilities);
    free(mirror->import_name);
    free(mirror->identity);
    free(mirror);
}
