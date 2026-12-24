#include "contexts.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <weivel/description.h>

/** Under the lock of the contexts: the contract published for `capability`, or NULL. */
static const weivel_c_contract *published_for(const weivel_c_contexts *contexts, const char *capability) {
    const weivel_c_contract *contract;
    for (contract = contexts->contracts; contract != NULL; contract = contract->next) {
        if (strcmp(contract->capability, capability) == 0) {
            return contract;
        }
    }
    return NULL;
}

weivel_c_status weivel_c_contexts_publish_contract(weivel_c_contexts *contexts, const void *publisher,
                                                   const char *capability,
                                                   const struct weivel_standard_description *description) {
    size_t length = strlen(capability);
    weivel_c_contract *made = malloc(sizeof *made + length);
    weivel_c_status status = WEIVEL_C_STATUS_OK;
    if (made == NULL) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    made->publisher = publisher;
    made->description = description;
    memcpy(made->capability, capability, length + 1);
    weivel_c_mutex_lock(&contexts->lock);
    if (published_for(contexts, capability) != NULL) {
        status = WEIVEL_C_STATUS_MISUSE;
    } else {
        made->next = contexts->contracts;
        contexts->contracts = made;
    }
    weivel_c_mutex_unlock(&contexts->lock);
    if (status != WEIVEL_C_STATUS_OK) {
        free(made);
    }
    return status;
}

void weivel_c_contexts_withdraw_contracts(weivel_c_contexts *contexts, const void *publisher) {
    weivel_c_contract **link;
    weivel_c_contract *withdrawn = NULL;
    weivel_c_mutex_lock(&contexts->lock);
    link = &contexts->contracts;
    while (*link != NULL) {
        weivel_c_contract *contract = *link;
        if (contract->publisher == publisher) {
            *link = contract->next;
            contract->next = withdrawn;
            withdrawn = contract;
        } else {
            link = &contract->next;
        }
    }
    weivel_c_mutex_unlock(&contexts->lock);
    while (withdrawn != NULL) {
        weivel_c_contract *next = withdrawn->next;
        free(withdrawn);
        withdrawn = next;
    }
}

void weivel_c_contexts_free_contracts(weivel_c_contexts *contexts) {
    while (contexts->contracts != NULL) {
        weivel_c_contract *next = contexts->contracts->next;
        free(contexts->contracts);
        contexts->contracts = next;
    }
}

/** Where the first shape of the struct a contract describes ends; an operation past it was added by a later revision. */
static size_t first_shape_of(const struct weivel_standard_description *description) {
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        if (strcmp(description->types[at].name, description->definition) == 0) {
            return description->types[at].first_shape;
        }
    }
    return 0;
}

/** 1 for an operation an implementation must offer: every one of the first shape answering a status, never a release. */
static int is_to_be_offered(const weivel_standard_described_operation *operation, size_t first_shape) {
    return operation->returns == WEIVEL_STANDARD_DESCRIBED_STATUS && operation->offset < first_shape;
}

/** 1 when the function pointer at the operation's offset lies within the implementation's `size` and is set. */
static int offers(const void *implementation, const weivel_standard_described_operation *operation) {
    uint32_t size;
    void (*function)(void);
    memcpy(&size, implementation, sizeof size);
    if (operation->offset > size || size - operation->offset < sizeof function) {
        return 0;
    }
    memcpy(&function, (const char *)implementation + operation->offset, sizeof function);
    return function != NULL;
}

/** The first operation of `description`, in its order, that `implementation` must offer and does not; else NULL. */
static const char *first_missing(const struct weivel_standard_description *description, const void *implementation) {
    size_t first_shape = first_shape_of(description);
    size_t at;
    for (at = 0; at < description->operation_count; at++) {
        const weivel_standard_described_operation *operation = &description->operations[at];
        if (is_to_be_offered(operation, first_shape) && !offers(implementation, operation)) {
            return operation->name;
        }
    }
    return NULL;
}

static char *copy_text(const char *text) {
    size_t length = strlen(text) + 1;
    char *copy = malloc(length);
    if (copy != NULL) {
        memcpy(copy, text, length);
    }
    return copy;
}

weivel_c_status weivel_c_contexts_check_contract(weivel_c_contexts *contexts, const char *capability,
                                                 const void *implementation, char **missing) {
    const weivel_c_contract *contract;
    const char *found = NULL;
    weivel_c_status status = WEIVEL_C_STATUS_OK;
    *missing = NULL;
    weivel_c_mutex_lock(&contexts->lock);
    contract = published_for(contexts, capability);
    if (contract != NULL) {
        found = first_missing(contract->description, implementation);
    }
    if (found != NULL) {
        *missing = copy_text(found);
        status = *missing == NULL ? WEIVEL_C_STATUS_OUT_OF_MEMORY : WEIVEL_C_STATUS_CONTRACT_MISMATCH;
    }
    weivel_c_mutex_unlock(&contexts->lock);
    return status;
}
