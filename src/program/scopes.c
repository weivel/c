#include "program.h"

#include <stdlib.h>

#include <weivel/services.h>

/** The scope's definitions, in the order of a run_scope's offers, and the standard's id for each. */
static void members_of(const weivel_standard_scope *scope, const void *members[4], const char *ids[4]) {
    members[0] = scope->config;
    members[1] = scope->secrets;
    members[2] = scope->paths;
    members[3] = scope->log;
    ids[0] = weivel_standard_service_config();
    ids[1] = weivel_standard_service_secrets();
    ids[2] = weivel_standard_service_paths();
    ids[3] = weivel_standard_service_log();
}

void program_release_scope(program_run *run, run_plugin *plugin) {
    run_scope *opened = &plugin->scope;
    uint32_t at;
    for (at = 0; at < 4; at++) {
        weivel_c_status status = weivel_c_plugin_offer_withdraw(opened->offers[at], NULL);
        if (status != WEIVEL_C_STATUS_OK) {
            program_log(&run->options.log, WEIVEL_LOG_ERROR,
                        "The scope of %s could not be withdrawn: status %u", plugin->planned->manifest,
                        (unsigned)status);
        }
        opened->offers[at] = NULL;
    }
    if (opened->held) {
        run->scopes->release_scope(run->scopes->context, &opened->scope);
        opened->held = 0;
    }
}

static char *offers(program_run *run, run_plugin *plugin) {
    const void *members[4];
    const char *ids[4];
    uint32_t at;
    members_of(&plugin->scope.scope, members, ids);
    for (at = 0; at < 4; at++) {
        weivel_c_refusal refusal = WEIVEL_INIT(weivel_c_refusal);
        weivel_c_status status;
        if (members[at] == NULL) {
            continue;
        }
        status = weivel_c_host_offer_to_plugin(run->host, plugin->handle, ids[at], (void *)members[at],
                                               &plugin->scope.offers[at], &refusal);
        weivel_c_refusal_release(&refusal);
        if (status != WEIVEL_C_STATUS_OK) {
            program_release_scope(run, plugin);
            return program_format("its scope could not be offered: %s could not be offered to it, status %u",
                                  ids[at], (unsigned)status);
        }
    }
    return NULL;
}

char *program_open_scope(program_run *run, run_plugin *plugin) {
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_status status;
    char *why;
    if (run->scopes == NULL) {
        return NULL;
    }
    plugin->scope.scope = (weivel_standard_scope)WEIVEL_INIT(weivel_standard_scope);
    status = run->scopes->open(run->scopes->context, plugin->planned->manifest, &plugin->scope.scope, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        why = program_copy_text(program_refusal_text(&refusal));
        run->scopes->release_refusal(run->scopes->context, &refusal);
        return why;
    }
    plugin->scope.held = 1;
    return offers(run, plugin);
}
