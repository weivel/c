/**
 * @file
 * The contracts the run's loaded libraries publish, handed to the engine, which checks each, makes it ready to cross
 * and fingerprints it: an export serves, and an import mirrors, only a capability whose contract it took.
 */

#include "crossing.h"

#include <stdlib.h>
#include <string.h>

int crossing_took_contract(const crossing *crossing, const char *capability) {
    size_t at;
    for (at = 0; at < crossing->contract_count; at++) {
        if (strcmp(crossing->contracts[at], capability) == 0) {
            return 1;
        }
    }
    return 0;
}

static void keeps_contract(crossing *crossing, const char *capability) {
    char **grown = realloc(crossing->contracts, (crossing->contract_count + 1) * sizeof *grown);
    char *copy = program_copy_text(capability);
    if (grown == NULL || copy == NULL) {
        free(copy);
        if (grown != NULL) {
            crossing->contracts = grown;
        }
        program_log(&crossing->run->options.log, WEIVEL_LOG_ERROR,
                    "The contract of %s cannot be kept: out of memory", capability);
        return;
    }
    crossing->contracts = grown;
    crossing->contracts[crossing->contract_count++] = copy;
}

static void hands_in(crossing *crossing, weivel_c_library *library, const char *capability) {
    const struct weivel_standard_description *description = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    const weivel_c_log *log = &crossing->run->options.log;
    if (weivel_c_library_contract(library, capability, &description) != WEIVEL_C_STATUS_OK) {
        program_log(log, WEIVEL_LOG_WARNING,
                    "%s cannot cross: the library publishing its contract does not export the contract's description",
                    capability);
        return;
    }
    if (crossing->api->contract(crossing->engine, capability, description, &refusal) !=
        WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        program_log(log, WEIVEL_LOG_WARNING, "%s cannot cross: the wire refuses its contract at \"%s\": %s", capability,
                    refusal.path == NULL ? "" : refusal.path,
                    refusal.detail == NULL ? "no detail" : refusal.detail);
        weivel_standard_refusal_release(&refusal);
        return;
    }
    keeps_contract(crossing, capability);
}

void crossing_hand_in_contracts(crossing *crossing) {
    program_run *run = crossing->run;
    uint32_t library;
    size_t at;
    for (library = 0; library < run->library_count; library++) {
        const run_library *loaded = &run->libraries[library];
        for (at = 0; at < loaded->contract_count; at++) {
            if (!crossing_took_contract(crossing, loaded->contracts[at])) {
                hands_in(crossing, loaded->library, loaded->contracts[at]);
            }
        }
    }
}
