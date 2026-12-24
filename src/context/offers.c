#include "contexts.h"

#include <weivel/c/context/operations.h>

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define FIRST_OPERATION_SIZE (offsetof(weivel_c_operation, data) + sizeof(void *))

/** Under the lock of the contexts: the link holding the offer to `plugin` under `id`, or the list's end. */
static weivel_c_offer **link_of(weivel_c_contexts *contexts, weivel_handle plugin, const char *id) {
    weivel_c_offer **link = &contexts->offers;
    while (*link != NULL && ((*link)->plugin != plugin || strcmp((*link)->id, id) != 0)) {
        link = &(*link)->next;
    }
    return link;
}

/** Under the lock of the contexts: the entry of `plugin` under `id`, made empty when there is none, or NULL. */
static weivel_c_offer *entry_of(weivel_c_contexts *contexts, weivel_handle plugin, const char *id) {
    weivel_c_offer *entry = *link_of(contexts, plugin, id);
    size_t length = strlen(id);
    if (entry != NULL) {
        return entry;
    }
    entry = calloc(1, sizeof *entry + length);
    if (entry != NULL) {
        entry->plugin = plugin;
        memcpy(entry->id, id, length + 1);
        entry->next = contexts->offers;
        contexts->offers = entry;
    }
    return entry;
}

weivel_c_status weivel_c_contexts_offer(weivel_c_contexts *contexts, weivel_handle plugin, const char *id,
                                        void *object) {
    weivel_c_offer *entry;
    weivel_c_status status = WEIVEL_C_STATUS_OK;
    weivel_c_mutex_lock(&contexts->lock);
    entry = entry_of(contexts, plugin, id);
    if (entry == NULL) {
        status = WEIVEL_C_STATUS_OUT_OF_MEMORY;
    } else if (entry->object != NULL) {
        status = WEIVEL_C_STATUS_MISUSE;
    } else {
        entry->object = object;
    }
    weivel_c_mutex_unlock(&contexts->lock);
    return status;
}

weivel_c_status weivel_c_contexts_withhold(weivel_c_contexts *contexts, weivel_handle plugin, const char *id) {
    weivel_c_offer *entry;
    weivel_c_mutex_lock(&contexts->lock);
    entry = entry_of(contexts, plugin, id);
    if (entry != NULL) {
        entry->withheld = 1;
    }
    weivel_c_mutex_unlock(&contexts->lock);
    return entry == NULL ? WEIVEL_C_STATUS_OUT_OF_MEMORY : WEIVEL_C_STATUS_OK;
}

int weivel_c_contexts_is_withheld(weivel_c_contexts *contexts, weivel_handle plugin, const char *id) {
    const weivel_c_offer *entry = *link_of(contexts, plugin, id);
    return entry != NULL && entry->withheld;
}

void weivel_c_contexts_forget_withheld(weivel_c_contexts *contexts, weivel_handle plugin) {
    weivel_c_offer **link = &contexts->offers;
    while (*link != NULL) {
        weivel_c_offer *entry = *link;
        if (entry->plugin == plugin && entry->object == NULL) {
            *link = entry->next;
            free(entry);
            continue;
        }
        entry->withheld = entry->withheld && entry->plugin != plugin;
        link = &entry->next;
    }
}

int weivel_c_contexts_withdraw_offer(weivel_c_contexts *contexts, weivel_handle plugin, const char *id) {
    weivel_c_offer **link;
    weivel_c_offer *entry;
    int withdrawn;
    weivel_c_mutex_lock(&contexts->lock);
    link = link_of(contexts, plugin, id);
    entry = *link;
    withdrawn = entry != NULL && entry->object != NULL;
    if (withdrawn && entry->withheld) {
        entry->object = NULL;
    } else if (withdrawn) {
        *link = entry->next;
        free(entry);
    }
    weivel_c_mutex_unlock(&contexts->lock);
    return withdrawn;
}

int weivel_c_contexts_offer_stands(weivel_c_contexts *contexts, const char *id) {
    const weivel_c_offer *offer;
    int stands = 0;
    weivel_c_mutex_lock(&contexts->lock);
    for (offer = contexts->offers; offer != NULL && !stands; offer = offer->next) {
        stands = offer->object != NULL && strcmp(offer->id, id) == 0;
    }
    weivel_c_mutex_unlock(&contexts->lock);
    return stands;
}

void *weivel_c_contexts_offered_to(weivel_c_contexts *contexts, weivel_handle plugin, const char *id) {
    const weivel_c_offer *entry = *link_of(contexts, plugin, id);
    return entry == NULL || entry->withheld ? NULL : entry->object;
}

void weivel_c_contexts_free_offers(weivel_c_contexts *contexts) {
    while (contexts->offers != NULL) {
        weivel_c_offer *next = contexts->offers->next;
        free(contexts->offers);
        contexts->offers = next;
    }
}

/** Under the lock of the contexts: whether `record` is a live record of `kind` of `plugin`'s under `id`. */
static int is_live_record_of(const weivel_c_record *record, uint32_t kind, weivel_handle plugin, const char *id) {
    return record->kind == kind && record->plugin == plugin && !record->ended && strcmp(record->id, id) == 0;
}

/** Under the lock of the contexts: whether `record` is a live registration of `plugin`'s under `id`. */
static int is_registered_by(const weivel_c_record *record, weivel_handle plugin, const char *id, int flavour) {
    return is_live_record_of(record, WEIVEL_C_RECORD_SERVICE, plugin, id) &&
           (flavour < 0 || record->flavour == (uint32_t)flavour);
}

/**
 * The object of the first live record of `kind` that `plugin` holds under `id`, a registration only of `flavour`
 * unless that is -1; NULL for none.
 */
static void *first_object_of(weivel_c_contexts *contexts, weivel_handle plugin, const char *id, uint32_t kind,
                             int flavour) {
    const weivel_c_context *context;
    const weivel_c_record *record;
    void *object = NULL;
    weivel_c_mutex_lock(&contexts->lock);
    for (context = contexts->first; context != NULL && object == NULL; context = context->next) {
        if (context->plugin != plugin || context->detached) {
            continue;
        }
        for (record = context->records; record != NULL && object == NULL; record = record->next) {
            int matches = kind == WEIVEL_C_RECORD_SERVICE ? is_registered_by(record, plugin, id, flavour)
                                                          : is_live_record_of(record, kind, plugin, id);
            if (matches) {
                object = record->object;
            }
        }
    }
    weivel_c_mutex_unlock(&contexts->lock);
    return object;
}

weivel_c_status weivel_c_contexts_registered_by(weivel_c_contexts *contexts, weivel_handle plugin, const char *id,
                                                int flavour, void **object) {
    *object = first_object_of(contexts, plugin, id, WEIVEL_C_RECORD_SERVICE, flavour);
    return *object == NULL ? WEIVEL_C_STATUS_NONE : WEIVEL_C_STATUS_OK;
}

weivel_c_status weivel_c_contexts_implemented_by(weivel_c_contexts *contexts, weivel_handle plugin, const char *id,
                                                 void **object) {
    *object = first_object_of(contexts, plugin, id, WEIVEL_C_RECORD_IMPLEMENTATION, -1);
    return *object == NULL ? WEIVEL_C_STATUS_NONE : WEIVEL_C_STATUS_OK;
}

weivel_c_status weivel_c_operations_find(const weivel_c_operation *const *operations, uint32_t count,
                                         const char *name, const weivel_c_operation **found) {
    uint32_t index;
    if (found == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *found = NULL;
    if (name == NULL || (operations == NULL && count > 0)) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    for (index = 0; index < count; index++) {
        const weivel_c_operation *operation = operations[index];
        if (operation != NULL && operation->size >= FIRST_OPERATION_SIZE && operation->name != NULL &&
            strcmp(operation->name, name) == 0) {
            *found = operation;
            return WEIVEL_C_STATUS_OK;
        }
    }
    return WEIVEL_C_STATUS_NONE;
}
