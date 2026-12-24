#include "program.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <weivel/description.h>
#include <weivel/events.h>
#include <weivel/services.h>
#include <weivel/standard.h>

#define STANDARD_MEMBERS 4

#if defined(WEIVEL_C_TESTING)
char weivel_c_testing_scope_steps[WEIVEL_C_TESTING_SCOPE_STEPS];

void program_record_scope_step(char step) {
    size_t length = strlen(weivel_c_testing_scope_steps);
    if (length + 1 < sizeof weivel_c_testing_scope_steps) {
        weivel_c_testing_scope_steps[length] = step;
        weivel_c_testing_scope_steps[length + 1] = '\0';
    }
}
#endif


/** A definition a scope answers, and the id the program offers it under. */
typedef struct scope_member {
    const char *id;
    const void *definition;
} scope_member;

static void standard_members_of(const weivel_standard_scope *scope, scope_member members[STANDARD_MEMBERS]) {
    members[0].id = weivel_standard_service_config();
    members[0].definition = scope->config;
    members[1].id = weivel_standard_service_secrets();
    members[1].definition = scope->secrets;
    members[2].id = weivel_standard_service_paths();
    members[2].definition = scope->paths;
    members[3].id = weivel_standard_service_log();
    members[3].definition = scope->log;
}

/** How many further services the scope answers: none when the provider wrote nothing past its first shape. */
static size_t further_service_count(const weivel_standard_scope *scope) {
    return WEIVEL_STANDARD_HOLDS(weivel_standard_scope, scope, service_count) ? scope->service_count : 0;
}

static int is_standard_id(const char *id) {
    const char *standard_ids[7];
    size_t at;
    standard_ids[0] = weivel_standard_service_config();
    standard_ids[1] = weivel_standard_service_secrets();
    standard_ids[2] = weivel_standard_service_paths();
    standard_ids[3] = weivel_standard_service_log();
    standard_ids[4] = weivel_standard_service_host();
    standard_ids[5] = weivel_standard_service_scope();
    standard_ids[6] = weivel_standard_service_events();
    for (at = 0; at < sizeof standard_ids / sizeof standard_ids[0]; at++) {
        if (strcmp(id, standard_ids[at]) == 0) {
            return 1;
        }
    }
    return 0;
}

static const char *shown_id(const char *id) {
    return id == NULL ? "(no id)" : id;
}

/** Answers 1 when the check refuses the service's description, `*why` then the detail, or NULL when none was made. */
static int description_refused(const weivel_standard_scope_service *service, char **why) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    if (weivel_standard_description_check(service->description, &refusal) == WEIVEL_STATUS_OK) {
        return 0;
    }
    *why = program_detail("its scope answers the further service %s with a description the standard refuses at "
                        "\"%s\": %s",
                        shown_id(service->id), refusal.path == NULL ? "" : refusal.path,
                        refusal.detail == NULL ? "it is malformed" : refusal.detail);
    weivel_standard_refusal_release(&refusal);
    return 1;
}

static int provides(const weivel_manifest *manifest, const char *id) {
    uint32_t at;
    for (at = 0; at < manifest->services.provides.count; at++) {
        const weivel_service_offer *offer =
            (const weivel_service_offer *)(const void *)((const char *)manifest->services.provides.items +
                                                         (size_t)at * manifest->services.provides.items->size);
        if (strcmp(offer->id, id) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Whether the manifest of a plugin of the plan other than `plugin` provides `id`. */
static int another_plugin_provides(const program_run *run, const run_plugin *plugin, const char *id) {
    uint32_t at;
    for (at = 0; at < run->plugin_count; at++) {
        const run_plugin *other = &run->plugins[at];
        if (other != plugin && other->manifest != NULL &&
            provides(weivel_standard_manifest_view(other->manifest), id)) {
            return 1;
        }
    }
    return 0;
}

/** Answers 1 when one further service is refused before anything is offered, `*why` then the detail or NULL. */
static int further_service_refused(program_run *run, const run_plugin *plugin,
                                   const weivel_standard_scope_service *service, char **why) {
    if (service->id != NULL && is_standard_id(service->id)) {
        *why = program_detail("its scope answers a further service under %s, one of the standard's own ids",
                            service->id);
        return 1;
    }
    if (service->id != NULL && another_plugin_provides(run, plugin, service->id)) {
        *why = program_detail("its scope answers a further service under %s, which another plugin provides",
                            service->id);
        return 1;
    }
    return description_refused(service, why);
}

/**
 * Answers 1 when the scope's further services cannot be offered as the provider answered them, judged before anything
 * is offered, `*why` then the detail, or NULL when none could be made.
 *
 * @implNote A NULL or empty id, a NULL definition, an id given twice and an id a loaded library declares are each
 * refused by weivel_c_host_offer_to_plugin as it is offered, so none is judged twice here.
 */
static int further_services_refused(program_run *run, const run_plugin *plugin, char **why) {
    const weivel_standard_scope *scope = &plugin->scope.scope;
    size_t count = further_service_count(scope);
    size_t at;
    if (count > 0 && scope->services == NULL) {
        *why = program_detail("its scope answers %lu further services as no list", (unsigned long)count);
        return 1;
    }
    if (count > SIZE_MAX / sizeof(weivel_c_plugin_offer *) - STANDARD_MEMBERS) {
        *why = program_detail("its scope answers more further services than can be offered");
        return 1;
    }
    for (at = 0; at < count; at++) {
        if (further_service_refused(run, plugin, &scope->services[at], why)) {
            return 1;
        }
    }
    return 0;
}

void program_release_scope(program_run *run, run_plugin *plugin) {
    run_scope *opened = &plugin->scope;
    size_t at;
    for (at = 0; at < opened->offer_count; at++) {
        weivel_c_status status = weivel_c_plugin_offer_withdraw(opened->offers[at], NULL);
#if defined(WEIVEL_C_TESTING)
        program_record_scope_step('w');
#endif
        if (status != WEIVEL_C_STATUS_OK) {
            program_log(&run->options.log, WEIVEL_LOG_ERROR,
                        "The scope of %s could not be withdrawn: status %u", plugin->planned->manifest,
                        (unsigned)status);
        }
    }
    free(opened->offers);
    opened->offers = NULL;
    opened->offer_count = 0;
    if (opened->held) {
        run->scopes->release_scope(run->scopes->context, &opened->scope);
        opened->held = 0;
#if defined(WEIVEL_C_TESTING)
        program_record_scope_step('r');
#endif
    }
}

/**
 * Offers one definition to the plugin alone, keeping the offer for the release. Answers 1 when the host refuses it,
 * `*why` then the detail, the core's refusal in it when the core gave one, or NULL when none could be made.
 */
static int offer_refused(program_run *run, run_plugin *plugin, const scope_member *member, char **why) {
    weivel_c_refusal refusal = WEIVEL_INIT(weivel_c_refusal);
    weivel_c_plugin_offer **offer = &plugin->scope.offers[plugin->scope.offer_count];
    weivel_c_status status = weivel_c_host_offer_to_plugin(run->host, plugin->handle, member->id,
                                                           (void *)member->definition, offer, &refusal);
    if (status == WEIVEL_C_STATUS_OK) {
        plugin->scope.offer_count++;
    } else if (refusal.detail != NULL && refusal.detail[0] != '\0') {
        *why = program_detail("its scope could not be offered: %s could not be offered to it: %s",
                            shown_id(member->id), refusal.detail);
    } else {
        *why = program_detail("its scope could not be offered: %s could not be offered to it, status %u",
                            shown_id(member->id), (unsigned)status);
    }
    weivel_c_refusal_release(&refusal);
    return status != WEIVEL_C_STATUS_OK;
}

static int every_member_refused(program_run *run, run_plugin *plugin, char **why) {
    const weivel_standard_scope *scope = &plugin->scope.scope;
    scope_member standard[STANDARD_MEMBERS];
    size_t count = further_service_count(scope);
    size_t at;
    standard_members_of(scope, standard);
    for (at = 0; at < STANDARD_MEMBERS; at++) {
        if (standard[at].definition != NULL && offer_refused(run, plugin, &standard[at], why)) {
            return 1;
        }
    }
    for (at = 0; at < count; at++) {
        scope_member further;
        further.id = scope->services[at].id;
        further.definition = scope->services[at].definition;
        if (offer_refused(run, plugin, &further, why)) {
            return 1;
        }
    }
    return 0;
}

static int offers_refused(program_run *run, run_plugin *plugin, char **why) {
    int refused = further_services_refused(run, plugin, why);
    if (!refused) {
        plugin->scope.offers =
            calloc(STANDARD_MEMBERS + further_service_count(&plugin->scope.scope), sizeof *plugin->scope.offers);
        if (plugin->scope.offers == NULL) {
            *why = program_detail("its scope could not be offered: out of memory");
            refused = 1;
        } else {
            refused = every_member_refused(run, plugin, why);
        }
    }
    if (refused) {
        program_release_scope(run, plugin);
    }
    return refused;
}

int program_open_scope(program_run *run, run_plugin *plugin, char **why) {
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_status status;
    *why = NULL;
    if (run->scopes == NULL) {
        return 1;
    }
    plugin->scope.scope = (weivel_standard_scope)WEIVEL_INIT(weivel_standard_scope);
    status = run->scopes->open(run->scopes->context, plugin->planned->manifest, &plugin->scope.scope, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        *why = program_detail("%s", program_refusal_text(&refusal));
        run->scopes->release_refusal(run->scopes->context, &refusal);
        return 0;
    }
    plugin->scope.held = 1;
    return !offers_refused(run, plugin, why);
}
