#include "crossing.h"

#include <stdlib.h>
#include <string.h>

#include <weivel/c/host/library.h>

const weivel_standard_described_type *crossing_type_named(const weivel_standard_description *description,
                                                          const char *name) {
    size_t at;
    for (at = 0; name != NULL && at < description->type_count; at++) {
        if (strcmp(description->types[at].name, name) == 0) {
            return &description->types[at];
        }
    }
    return NULL;
}

const weivel_standard_described_member *crossing_member_of_kind(const weivel_standard_described_type *type,
                                                                uint32_t kind) {
    size_t at;
    for (at = 0; type != NULL && at < type->member_count; at++) {
        if (type->members[at].kind == kind) {
            return &type->members[at];
        }
    }
    return NULL;
}

size_t crossing_operation_named(const weivel_standard_description *description, const char *name) {
    size_t at;
    for (at = 0; name != NULL && at < description->operation_count; at++) {
        if (strcmp(description->operations[at].name, name) == 0) {
            return at;
        }
    }
    return description->operation_count;
}

int crossing_is_blocking(const weivel_standard_description *description,
                         const weivel_standard_described_operation *operation) {
    size_t at;
    for (at = 0; description->blocking != NULL && at < description->blocking_count; at++) {
        if (strcmp(description->blocking[at], operation->name) == 0) {
            return 1;
        }
    }
    return 0;
}

int crossing_is_release(const weivel_standard_described_operation *operation) {
    return operation->returns == WEIVEL_STANDARD_DESCRIBED_NOTHING;
}

size_t crossing_release_of_handle(const weivel_standard_description *description, const char *type) {
    size_t at;
    for (at = 0; at < description->operation_count; at++) {
        const weivel_standard_described_operation *operation = &description->operations[at];
        if (crossing_is_release(operation) && operation->parameter_count == 2 &&
            operation->parameters[1].kind == WEIVEL_STANDARD_DESCRIBED_HANDLE &&
            strcmp(operation->parameters[1].type, type) == 0) {
            return at;
        }
    }
    return description->operation_count;
}

/** Whether `type` begins with the `size` the size convention puts first. */
static int leads_with_its_size(const weivel_standard_described_type *type) {
    return type != NULL && type->member_count > 0 && type->members[0].offset == 0 &&
           type->members[0].kind == WEIVEL_STANDARD_DESCRIBED_U32 && strcmp(type->members[0].name, "size") == 0;
}

/** Whether `definition` holds `length` bytes at `offset` within the `size` it begins with. */
static int holds_within_its_size(const void *definition, const crossing_contract *contract, size_t offset,
                                 size_t length) {
    uint32_t size = (uint32_t)contract->definition->size;
    if (leads_with_its_size(contract->definition)) {
        memcpy(&size, definition, sizeof size);
    }
    return offset + length <= size;
}

crossing_function crossing_function_of(const void *definition, const crossing_contract *contract,
                                       const weivel_standard_described_operation *operation) {
    crossing_function function = NULL;
    if (holds_within_its_size(definition, contract, operation->offset, sizeof function)) {
        memcpy(&function, (const char *)definition + operation->offset, sizeof function);
    }
    return function;
}

void *crossing_context_of(const void *definition, const crossing_contract *contract) {
    const weivel_standard_described_member *member =
        crossing_member_of_kind(contract->definition, WEIVEL_STANDARD_DESCRIBED_CONTEXT);
    void *context = NULL;
    if (member != NULL && holds_within_its_size(definition, contract, member->offset, sizeof context)) {
        memcpy(&context, (const char *)definition + member->offset, sizeof context);
    }
    return context;
}

void *crossing_empty_struct(const weivel_standard_described_type *type) {
    size_t size = type == NULL || type->size < sizeof(uint64_t) ? sizeof(uint64_t) : type->size;
    void *made = calloc(1, size);
    if (made != NULL && leads_with_its_size(type)) {
        uint32_t own_size = (uint32_t)type->size;
        memcpy(made, &own_size, sizeof own_size);
    }
    return made;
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

/** Writes a static text into a member of a refusal, when the refusal's `size` holds it. */
static void put_text(void *refusal, const weivel_standard_described_member *member, const char *text) {
    uint32_t size;
    memcpy(&size, refusal, sizeof size);
    if (member != NULL && member->offset + sizeof text <= size) {
        memcpy((char *)refusal + member->offset, &text, sizeof text);
    }
}

void crossing_fill_refusal(const weivel_standard_described_type *type, void *refusal, const char *detail,
                           const char *fix) {
    put_text(refusal, text_named(type, "detail"), detail);
    put_text(refusal, text_named(type, "fix"), fix);
}

/** Whether a parameter is a `double` input, which C's crossing never passes, since it passes every input in a word. */
static int is_a_double_input(const weivel_standard_described_parameter *parameter) {
    return parameter->role == WEIVEL_STANDARD_DESCRIBED_INPUT && parameter->kind == WEIVEL_STANDARD_DESCRIBED_F64;
}

/**
 * Answers 1 when C's crossing cannot carry the description, `*why` saying why: a definition holding no context, more
 * operations or parameters than a mirror reaches, or a `double` input.
 */
static int is_beyond_this_binding(const crossing_contract *contract, char **why) {
    const weivel_standard_description *description = contract->description;
    size_t at;
    size_t parameter;
    if (crossing_member_of_kind(contract->definition, WEIVEL_STANDARD_DESCRIBED_CONTEXT) == NULL) {
        *why = program_detail("its definition %s holds no context", description->definition);
        return 1;
    }
    if (description->operation_count > CROSSING_MOST_OPERATIONS) {
        *why = program_detail("its definition %s has %lu operations, beyond the %d C carries across",
                              description->definition, (unsigned long)description->operation_count,
                              CROSSING_MOST_OPERATIONS);
        return 1;
    }
    for (at = 0; at < description->operation_count; at++) {
        const weivel_standard_described_operation *operation = &description->operations[at];
        if (operation->parameter_count > CROSSING_MOST_INPUTS + 1) {
            *why = program_detail("its operation %s takes %lu parameters, beyond the %d C carries across",
                                  operation->name, (unsigned long)operation->parameter_count, CROSSING_MOST_INPUTS + 1);
            return 1;
        }
        for (parameter = 0; parameter < operation->parameter_count; parameter++) {
            if (is_a_double_input(&operation->parameters[parameter])) {
                *why = program_detail("its operation %s takes the double %s, and C passes every input that crosses "
                                      "in a 64-bit word",
                                      operation->name, operation->parameters[parameter].name);
                return 1;
            }
        }
    }
    return 0;
}

/** The first loaded library's description of the capability's contract, or NULL with `*why` set. */
static const weivel_standard_description *published_description(program_run *run, const char *capability, char **why) {
    const struct weivel_standard_description *description = NULL;
    uint32_t at;
    for (at = 0; at < run->library_count; at++) {
        weivel_c_status status = weivel_c_library_contract(run->libraries[at].library, capability, &description);
        if (status == WEIVEL_C_STATUS_OK) {
            return description;
        }
        if (status == WEIVEL_C_STATUS_MISSING_SYMBOL) {
            *why = program_detail("the library publishing its contract does not export the contract's description");
            return NULL;
        }
    }
    *why = program_detail("no loaded library publishes a contract for it");
    return NULL;
}

static int is_checked(const crossing_contract *contract, char **why) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    if (weivel_standard_description_check(contract->description, &refusal) != WEIVEL_STATUS_OK) {
        *why = program_detail("the standard refuses its contract's description at \"%s\": %s",
                              refusal.path == NULL ? "" : refusal.path,
                              refusal.detail == NULL ? "it is malformed" : refusal.detail);
        weivel_standard_refusal_release(&refusal);
        return 0;
    }
    return 1;
}

static int is_made_to_cross(crossing_contract *contract, char **why) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status = weivel_standard_wire_contract_make(contract->description, &contract->wire, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        *why = program_detail("the wire refuses its contract at \"%s\": %s", refusal.path == NULL ? "" : refusal.path,
                              refusal.detail == NULL ? "it cannot cross" : refusal.detail);
        weivel_standard_refusal_release(&refusal);
        contract->wire = NULL;
        return 0;
    }
    if (weivel_standard_wire_fingerprint(contract->description, contract->fingerprint, NULL) != WEIVEL_STATUS_OK) {
        *why = program_detail("its contract's fingerprint could not be made");
        return 0;
    }
    return 1;
}

int crossing_contract_find(program_run *run, const char *capability, crossing_contract *contract, char **why) {
    memset(contract, 0, sizeof *contract);
    *why = NULL;
    contract->description = published_description(run, capability, why);
    if (contract->description == NULL || !is_checked(contract, why)) {
        return 0;
    }
    contract->definition = crossing_type_named(contract->description, contract->description->definition);
    contract->capability = program_copy_text(capability);
    if (contract->capability == NULL) {
        *why = program_detail("out of memory");
        return 0;
    }
    if (is_beyond_this_binding(contract, why) || !is_made_to_cross(contract, why)) {
        crossing_contract_free(contract);
        return 0;
    }
    return 1;
}

void crossing_contract_free(crossing_contract *contract) {
    weivel_standard_wire_contract_release(contract->wire);
    free(contract->capability);
    memset(contract, 0, sizeof *contract);
}

void crossing_bytes_append(crossing_bytes *bytes, const void *from, size_t length) {
    if (bytes->failed || length == 0) {
        return;
    }
    if (bytes->capacity - bytes->length < length) {
        size_t capacity = bytes->capacity == 0 ? 64 : bytes->capacity;
        uint8_t *grown;
        while (capacity - bytes->length < length) {
            capacity *= 2;
        }
        grown = realloc(bytes->bytes, capacity);
        if (grown == NULL) {
            bytes->failed = 1;
            return;
        }
        bytes->bytes = grown;
        bytes->capacity = capacity;
    }
    memcpy(bytes->bytes + bytes->length, from, length);
    bytes->length += length;
}

void crossing_bytes_append_u32(crossing_bytes *bytes, uint32_t value) {
    uint8_t little[4];
    little[0] = (uint8_t)value;
    little[1] = (uint8_t)(value >> 8);
    little[2] = (uint8_t)(value >> 16);
    little[3] = (uint8_t)(value >> 24);
    crossing_bytes_append(bytes, little, sizeof little);
}

static void append_u64(crossing_bytes *bytes, uint64_t value) {
    crossing_bytes_append_u32(bytes, (uint32_t)value);
    crossing_bytes_append_u32(bytes, (uint32_t)(value >> 32));
}

void crossing_bytes_append_text(crossing_bytes *bytes, const char *text) {
    size_t length = strlen(text);
    crossing_bytes_append_u32(bytes, (uint32_t)length);
    crossing_bytes_append(bytes, text, length);
}

void crossing_bytes_free(crossing_bytes *bytes) {
    free(bytes->bytes);
    memset(bytes, 0, sizeof *bytes);
}

int crossing_frame_make(crossing_bytes *frame, const weivel_standard_wire_header *header, const void *prefix,
                        size_t prefix_length, const weivel_standard_wire_buffer *part) {
    size_t part_length = part == NULL ? 0 : part->length;
    size_t length = WEIVEL_STANDARD_WIRE_HEADER_SIZE + prefix_length + part_length;
    if (length > WEIVEL_STANDARD_WIRE_FRAME_LIMIT) {
        return 0;
    }
    frame->length = 0;
    crossing_bytes_append_u32(frame, (uint32_t)(length - 4));
    crossing_bytes_append_u32(frame, header->kind);
    append_u64(frame, header->call);
    crossing_bytes_append_u32(frame, header->operation);
    crossing_bytes_append_u32(frame, header->status);
    crossing_bytes_append(frame, prefix, prefix_length);
    if (part_length > 0) {
        crossing_bytes_append(frame, part->bytes, part_length);
    }
    return !frame->failed;
}

int crossing_read_u32(crossing_reader *reader, uint32_t *value) {
    if (reader->left < 4) {
        return 0;
    }
    *value = (uint32_t)reader->at[0] | (uint32_t)reader->at[1] << 8 | (uint32_t)reader->at[2] << 16 |
             (uint32_t)reader->at[3] << 24;
    reader->at += 4;
    reader->left -= 4;
    return 1;
}

int crossing_read_bytes(crossing_reader *reader, uint8_t *to, size_t length) {
    if (reader->left < length) {
        return 0;
    }
    memcpy(to, reader->at, length);
    reader->at += length;
    reader->left -= length;
    return 1;
}

char *crossing_read_text(crossing_reader *reader) {
    uint32_t length = 0;
    char *text;
    if (!crossing_read_u32(reader, &length) || reader->left < length || memchr(reader->at, '\0', length) != NULL) {
        return NULL;
    }
    text = malloc((size_t)length + 1);
    if (text != NULL) {
        memcpy(text, reader->at, length);
        text[length] = '\0';
    }
    reader->at += length;
    reader->left -= length;
    return text;
}
