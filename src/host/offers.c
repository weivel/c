#include "host.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <weivel/c/context/operations.h>

#include "../context/contexts.h"

#define END_OF(type, field) (offsetof(type, field) + sizeof(((type *)0)->field))
#define ENTRY_WITH_ACTIONS_SIZE END_OF(weivel_c_entry, action_count)

/** Under the offering lock: the link holding the record of `id`, or the list's end. */
static host_offered **offered_link(weivel_c_host *host, const char *id) {
    host_offered **link = &host->offered;
    while (*link != NULL && strcmp((*link)->id, id) != 0) {
        link = &(*link)->next;
    }
    return link;
}

/** Under the offering lock: the record of `id`, registering it first when none stands. */
static weivel_c_status standing_of(weivel_c_host *host, const char *id, host_offered **standing,
                                   weivel_c_refusal *refusal) {
    size_t length = strlen(id);
    host_offered *made;
    weivel_c_status status;
    *standing = *offered_link(host, id);
    if (*standing != NULL) {
        return WEIVEL_C_STATUS_OK;
    }
    made = calloc(1, sizeof *made + length);
    if (made == NULL) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    memcpy(made->id, id, length + 1);
    status = weivel_c_host_register_offered(host, id, &made->registration, refusal);
    if (status != WEIVEL_C_STATUS_OK) {
        free(made);
        return status;
    }
    made->next = host->offered;
    host->offered = made;
    *standing = made;
    return WEIVEL_C_STATUS_OK;
}

/** Under the offering lock: unregisters an id no offer stands for any more, and forgets it. */
static weivel_c_status end_standing(weivel_c_host *host, host_offered *standing, weivel_c_refusal *refusal) {
    host_offered **link = offered_link(host, standing->id);
    weivel_c_status status = weivel_c_host_unregister_service(host, standing->registration, refusal);
    *link = standing->next;
    free(standing);
    return status;
}

static weivel_c_status offer_under_lock(weivel_c_host *host, weivel_c_plugin_offer *made, void *service,
                                        weivel_c_refusal *refusal) {
    host_offered *standing;
    weivel_c_status status = standing_of(host, made->id, &standing, refusal);
    if (status != WEIVEL_C_STATUS_OK) {
        return status;
    }
    status = weivel_c_contexts_offer(host->contexts, made->plugin, made->id, service);
    if (status == WEIVEL_C_STATUS_OK) {
        standing->offers++;
    } else if (standing->offers == 0) {
        weivel_c_host_report_call(host, end_standing(host, standing, NULL),
                                  "the host did not unregister an id it could not offer");
    }
    return status;
}

weivel_c_status weivel_c_host_offer_to_plugin(weivel_c_host *host, weivel_handle plugin, const char *id,
                                              void *service, weivel_c_plugin_offer **offer,
                                              weivel_c_refusal *refusal) {
    weivel_c_plugin_offer *made;
    weivel_c_status status;
    if (offer == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *offer = NULL;
    if (host == NULL || id == NULL || id[0] == '\0' || service == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    if (!weivel_c_host_is_running(host)) {
        return WEIVEL_C_STATUS_DESTROYED;
    }
    if (weivel_c_host_plugin_of(host, plugin) == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    made = calloc(1, sizeof *made + strlen(id));
    if (made == NULL) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    made->host = host;
    made->plugin = plugin;
    memcpy(made->id, id, strlen(id) + 1);
    weivel_c_mutex_lock(&host->offering);
    status = offer_under_lock(host, made, service, refusal);
    weivel_c_mutex_unlock(&host->offering);
    if (status != WEIVEL_C_STATUS_OK) {
        free(made);
        return status;
    }
    *offer = made;
    return WEIVEL_C_STATUS_OK;
}

weivel_c_status weivel_c_plugin_offer_withdraw(weivel_c_plugin_offer *offer, weivel_c_refusal *refusal) {
    weivel_c_host *host;
    host_offered *standing;
    weivel_c_status status = WEIVEL_C_STATUS_OK;
    if (offer == NULL) {
        return WEIVEL_C_STATUS_OK;
    }
    host = offer->host;
    if (!weivel_c_host_is_running(host)) {
        free(offer);
        return WEIVEL_C_STATUS_DESTROYED;
    }
    weivel_c_mutex_lock(&host->offering);
    standing = *offered_link(host, offer->id);
    if (weivel_c_contexts_withdraw_offer(host->contexts, offer->plugin, offer->id) && standing != NULL &&
        --standing->offers == 0) {
        status = end_standing(host, standing, refusal);
    }
    weivel_c_mutex_unlock(&host->offering);
    free(offer);
    return status;
}

weivel_c_status weivel_c_host_withhold_from_plugin(weivel_c_host *host, weivel_handle plugin, const char *id) {
    if (host == NULL || id == NULL || id[0] == '\0') {
        return WEIVEL_C_STATUS_MISUSE;
    }
    if (!weivel_c_host_is_running(host)) {
        return WEIVEL_C_STATUS_DESTROYED;
    }
    return weivel_c_host_plugin_of(host, plugin) == NULL ? WEIVEL_C_STATUS_MISUSE
                                                         : weivel_c_contexts_withhold(host->contexts, plugin, id);
}

void weivel_c_host_free_offered(weivel_c_host *host) {
    while (host->offered != NULL) {
        host_offered *next = host->offered->next;
        free(host->offered);
        host->offered = next;
    }
}

/** Answers WEIVEL_C_STATUS_OK for a host a lookup may read, or the status the lookup answers. */
static weivel_c_status readable(weivel_c_host *host, const void *asked, const void *answer) {
    if (host == NULL || asked == NULL || answer == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    return weivel_c_host_is_running(host) ? WEIVEL_C_STATUS_OK : WEIVEL_C_STATUS_DESTROYED;
}

weivel_c_status weivel_c_host_plugin_service(weivel_c_host *host, weivel_handle plugin, const char *id,
                                             void **service) {
    weivel_c_status status = readable(host, id, service);
    if (service != NULL) {
        *service = NULL;
    }
    if (status != WEIVEL_C_STATUS_OK) {
        return status;
    }
    return weivel_c_contexts_registered_by(host->contexts, plugin, id, -1, service);
}

weivel_c_status weivel_c_host_plugin_implementation(weivel_c_host *host, weivel_handle plugin, const char *id,
                                                    void **implementation) {
    weivel_c_status status = readable(host, id, implementation);
    if (implementation != NULL) {
        *implementation = NULL;
    }
    if (status != WEIVEL_C_STATUS_OK) {
        return status;
    }
    return weivel_c_contexts_implemented_by(host->contexts, plugin, id, implementation);
}

weivel_c_status weivel_c_host_plugin_methods(weivel_c_host *host, weivel_handle plugin, const char *id,
                                             const weivel_c_methods **methods) {
    void *found = NULL;
    weivel_c_status status = readable(host, id, methods);
    if (methods != NULL) {
        *methods = NULL;
    }
    if (status != WEIVEL_C_STATUS_OK) {
        return status;
    }
    status = weivel_c_contexts_registered_by(host->contexts, plugin, id, WEIVEL_C_REGISTRATION_METHODS, &found);
    *methods = found;
    return status;
}

weivel_c_status weivel_c_host_entry_action(weivel_c_host *host, weivel_handle plugin, const char *name,
                                           const weivel_c_operation **action) {
    const host_plugin *record;
    weivel_c_status status = readable(host, name, action);
    if (action != NULL) {
        *action = NULL;
    }
    if (status != WEIVEL_C_STATUS_OK) {
        return status;
    }
    record = weivel_c_host_plugin_of(host, plugin);
    if (record == NULL || record->entry.size < ENTRY_WITH_ACTIONS_SIZE) {
        return WEIVEL_C_STATUS_NONE;
    }
    status = weivel_c_operations_find(record->entry.actions, record->entry.action_count, name, action);
    return status == WEIVEL_C_STATUS_MISUSE ? WEIVEL_C_STATUS_NONE : status;
}
