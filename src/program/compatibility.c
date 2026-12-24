#include "program.h"

#include <stdlib.h>
#include <string.h>

#include <weivel/description.h>
#include <weivel/descriptions.h>
#include <weivel/services.h>

#define END_OF(type, field) (offsetof(type, field) + sizeof(((type *)0)->field))
#define REVISED_DESCRIPTION_SIZE END_OF(weivel_standard_description, revision)

/** How many contracts are offered beside those of the libraries and a scope's further services. */
#define OWN_OFFERS 6

/** The contracts one plugin is offered, in room made for the most there can be. */
typedef struct offering {
    weivel_contract *items;
    uint32_t count;
    /** The first id offered whose description states no revision, or NULL. */
    const char *unstated;
} offering;

/** Offers `id` at `revision`; one of no revision states nothing a plugin could be judged by, so it is kept apart. */
static void offers(offering *offered, const char *id, uint32_t revision) {
    weivel_contract *item = &offered->items[offered->count];
    if (id == NULL) {
        return;
    }
    if (revision == 0) {
        offered->unstated = offered->unstated == NULL ? id : offered->unstated;
        return;
    }
    item->size = (uint32_t)sizeof *item;
    item->id = id;
    item->revision = revision;
    offered->count++;
}

static uint32_t revision_of(const weivel_standard_description *description) {
    return description == NULL || description->size < REVISED_DESCRIPTION_SIZE ? 0 : description->revision;
}

/** The revision the scope's provider was built with of the definition `name`, as the description of its scopes says. */
static uint32_t scope_revision_of(const program_run *run, const char *name) {
    const weivel_standard_description *scopes = run->scopes_description;
    size_t at;
    for (at = 0; scopes != NULL && at < scopes->definition_count; at++) {
        if (strcmp(scopes->definitions[at]->definition, name) == 0) {
            return revision_of(scopes->definitions[at]);
        }
    }
    return 0;
}

static size_t further_service_count(const weivel_standard_scope *scope) {
    return WEIVEL_STANDARD_HOLDS(weivel_standard_scope, scope, service_count) ? scope->service_count : 0;
}

static void offers_the_scope(program_run *run, const run_plugin *plugin, offering *offered) {
    const weivel_standard_scope *scope = &plugin->scope.scope;
    size_t at;
    if (!plugin->scope.held) {
        return;
    }
    if (scope->config != NULL) {
        offers(offered, weivel_standard_service_config(), scope_revision_of(run, "weivel_standard_config"));
    }
    if (scope->secrets != NULL) {
        offers(offered, weivel_standard_service_secrets(), scope_revision_of(run, "weivel_standard_secrets"));
    }
    if (scope->paths != NULL) {
        offers(offered, weivel_standard_service_paths(), scope_revision_of(run, "weivel_standard_paths"));
    }
    if (scope->log != NULL) {
        offers(offered, weivel_standard_service_log(), scope_revision_of(run, "weivel_standard_log"));
    }
    for (at = 0; at < further_service_count(scope); at++) {
        offers(offered, scope->services[at].id, revision_of(scope->services[at].description));
    }
}

static const weivel_service_offer *provided_at(const weivel_manifest *manifest, uint32_t at) {
    return (const weivel_service_offer *)(const void *)((const char *)manifest->services.provides.items +
                                                        (size_t)at * manifest->services.provides.items->size);
}

/** What the manifest of `plugin` provides, or NULL for one that brings the run nothing: unread, refused or failed. */
static const weivel_manifest *brings(const run_plugin *plugin) {
    return plugin->manifest == NULL || (plugin->told && !plugin->activated)
               ? NULL
               : weivel_standard_manifest_view(plugin->manifest);
}

static uint32_t revision_named(const weivel_manifest *manifest, const char *id) {
    uint32_t at;
    for (at = 0; at < manifest->contracts.count; at++) {
        const weivel_contract *contract =
            (const weivel_contract *)(const void *)((const char *)manifest->contracts.items +
                                                    (size_t)at * manifest->contracts.items->size);
        if (strcmp(contract->id, id) == 0) {
            return contract->revision;
        }
    }
    return 0;
}

static weivel_contract *offer_under(const offering *offered, const char *id) {
    uint32_t at;
    for (at = 0; at < offered->count; at++) {
        if (strcmp(offered->items[at].id, id) == 0) {
            return &offered->items[at];
        }
    }
    return NULL;
}

/** Offers what one other plugin provides; from `own` on, the offers are of plugins, and the latest of two counts. */
static void offers_of_plugin(const weivel_manifest *manifest, offering *offered, uint32_t own) {
    uint32_t at;
    for (at = 0; at < manifest->services.provides.count; at++) {
        const char *id = provided_at(manifest, at)->id;
        uint32_t revision = revision_named(manifest, id);
        weivel_contract *standing = offer_under(offered, id);
        if (standing == NULL && revision > 0) {
            offers(offered, id, revision);
        } else if (standing != NULL && standing >= &offered->items[own] && standing->revision < revision) {
            standing->revision = revision;
        }
    }
}

static void offers_of_other_plugins(const program_run *run, const run_plugin *plugin, offering *offered) {
    uint32_t own = offered->count;
    uint32_t at;
    for (at = 0; at < run->plugin_count; at++) {
        const weivel_manifest *manifest = &run->plugins[at] == plugin ? NULL : brings(&run->plugins[at]);
        if (manifest != NULL) {
            offers_of_plugin(manifest, offered, own);
        }
    }
}

static size_t most_offers(const program_run *run, const run_plugin *plugin) {
    size_t most = OWN_OFFERS + (plugin->scope.held ? further_service_count(&plugin->scope.scope) : 0);
    uint32_t at;
    for (at = 0; at < run->library_count; at++) {
        most += run->libraries[at].service_count;
    }
    for (at = 0; at < run->plugin_count; at++) {
        const weivel_manifest *manifest = brings(&run->plugins[at]);
        most += manifest == NULL ? 0 : manifest->services.provides.count;
    }
    return most;
}

/** Everything the plugin could be given in this run. Answers 1, or 0 once memory ran out. */
static int gathers(program_run *run, const run_plugin *plugin, offering *offered) {
    uint32_t library;
    size_t at;
    offered->count = 0;
    offered->unstated = NULL;
    offered->items = calloc(most_offers(run, plugin), sizeof *offered->items);
    if (offered->items == NULL) {
        return 0;
    }
    offers(offered, WEIVEL_C_CONTRACT, WEIVEL_C_CONTRACT_REVISION);
    offers(offered, weivel_standard_service_events(), revision_of(weivel_standard_events_description()));
    for (library = 0; library < run->library_count; library++) {
        for (at = 0; at < run->libraries[library].service_count; at++) {
            offers(offered, run->libraries[library].services[at].id, run->libraries[library].services[at].revision);
        }
    }
    offers_the_scope(run, plugin, offered);
    offers_of_other_plugins(run, plugin, offered);
    return 1;
}

static int consumes_service(const weivel_manifest *manifest, const char *id) {
    uint32_t at;
    for (at = 0; at < manifest->services.consumes.count; at++) {
        const weivel_service_want *want =
            (const weivel_service_want *)(const void *)((const char *)manifest->services.consumes.items +
                                                        (size_t)at * manifest->services.consumes.items->size);
        if (strcmp(want->id, id) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Withholds each optional service offered at an earlier revision than the plugin was built with. Answers 1, or 0. */
static int withholds_shortfalls(program_run *run, const run_plugin *plugin, const weivel_support *support) {
    const weivel_manifest *manifest = weivel_standard_manifest_view(plugin->manifest);
    uint32_t at;
    for (at = 0; at < support->shortfall_count; at++) {
        const weivel_shortfall *shortfall =
            (const weivel_shortfall *)(const void *)((const char *)support->shortfalls +
                                                     (size_t)at * support->shortfalls->size);
        if (shortfall->offered == 0 || !consumes_service(manifest, shortfall->id)) {
            continue;
        }
        if (weivel_c_host_withhold_from_plugin(run->host, plugin->handle, shortfall->id) != WEIVEL_C_STATUS_OK) {
            return 0;
        }
        program_log(&run->options.log, WEIVEL_LOG_WARNING,
                    "%s runs without %s: it was built with revision %u and revision %u is offered", manifest->import_name,
                    shortfall->id, (unsigned)shortfall->built_with, (unsigned)shortfall->offered);
    }
    return 1;
}

int program_supports(program_run *run, run_plugin *plugin, char **why) {
    weivel_support support = WEIVEL_INIT(weivel_support);
    weivel_offers asked = WEIVEL_INIT(weivel_offers);
    weivel_c_refusal refusal = WEIVEL_INIT(weivel_c_refusal);
    offering offered;
    weivel_c_status status;
    int supported;
    *why = NULL;
    if (!gathers(run, plugin, &offered)) {
        *why = program_detail("what it was built with could not be compared: out of memory");
        return 0;
    }
    if (offered.unstated != NULL) {
        *why = program_detail("its scope answers %s with a description that states no revision", offered.unstated);
        free(offered.items);
        return 0;
    }
    asked.contracts.items = offered.items;
    asked.contracts.count = offered.count;
    asked.complete = 1;
    status = weivel_c_host_supports(run->host, weivel_standard_manifest_view(plugin->manifest), &asked, &support,
                                    &refusal);
    free(offered.items);
    if (status != WEIVEL_C_STATUS_OK) {
        *why = program_detail("what it was built with could not be compared: %s",
                              refusal.detail == NULL ? "the core did not answer" : refusal.detail);
        weivel_c_refusal_release(&refusal);
        return 0;
    }
    supported = support.supported != 0;
    if (!supported) {
        *why = program_detail("%s", support.refusal.detail == NULL ? "the core does not support it" : support.refusal.detail);
    } else if (!withholds_shortfalls(run, plugin, &support)) {
        *why = program_detail("a service offered at an earlier revision could not be withheld from it");
        supported = 0;
    }
    weivel_c_host_support_release(run->host, &support);
    return supported;
}
