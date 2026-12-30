/**
 * @file
 * The contracts the run's loaded libraries publish, handed to the engine, which checks each, makes it ready to cross
 * and fingerprints it: an export serves, and an import mirrors, only a capability whose contract it took.
 */

#include "crossing.h"

#include <stdlib.h>
#include <string.h>

#if defined(WEIVEL_C_TESTING)
uint32_t weivel_c_testing_contracts_to_lose;
const char *weivel_c_testing_contract_to_refuse;

static int contract_is_lost(void) {
    if (weivel_c_testing_contracts_to_lose == 0) {
        return 0;
    }
    weivel_c_testing_contracts_to_lose--;
    return 1;
}

static int contract_is_malformed(const char *capability) {
    return weivel_c_testing_contract_to_refuse != NULL &&
           strcmp(weivel_c_testing_contract_to_refuse, capability) == 0;
}
#else
static int contract_is_lost(void) {
    return 0;
}

static int contract_is_malformed(const char *capability) {
    (void)capability;
    return 0;
}
#endif

int crossing_took_contract(const crossing *crossing, const char *capability) {
    size_t at;
    for (at = 0; at < crossing->contract_count; at++) {
        if (crossing->contracts[at].state == CONTRACT_TAKEN &&
            strcmp(crossing->contracts[at].capability, capability) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Hands one contract in, and answers what became of it: CONTRACT_WAITS when memory ran out. */
static crossing_contract_state hands_in(crossing *crossing, weivel_c_library *library, const char *capability) {
    const struct weivel_standard_description *description = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    const weivel_c_log *log = &crossing->run->options.log;
    weivel_standard_wire_engine_outcome outcome;
    if (weivel_c_library_contract(library, capability, &description) != WEIVEL_C_STATUS_OK) {
        program_log(log, WEIVEL_LOG_WARNING, "%s cannot cross: the library publishing its contract no longer has it",
                    capability);
        return CONTRACT_REFUSED;
    }
    if (contract_is_malformed(capability)) {
        description = NULL;
    }
    outcome = contract_is_lost() ? WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY
                                 : crossing->api->contract(crossing->engine, capability, description, &refusal);
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return CONTRACT_TAKEN;
    }
    program_log(log, WEIVEL_LOG_WARNING, "%s cannot cross: the wire refuses its contract at \"%s\": %s", capability,
                refusal.path == NULL ? "" : refusal.path,
                outcome == WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY ? "out of memory"
                                                                     : crossing_detail_text(refusal.detail));
    weivel_standard_refusal_release(&refusal);
    return outcome == WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY ? CONTRACT_WAITS : CONTRACT_REFUSED;
}

/** Lists every contract the run's libraries publish, once. Answers 0 when memory ran out. */
static int lists_contracts(crossing *crossing) {
    const program_run *run = crossing->run;
    size_t count = 0;
    uint32_t library;
    size_t at;
    for (library = 0; library < run->library_count; library++) {
        count += run->libraries[library].contract_count;
    }
    if (crossing->contracts != NULL || count == 0) {
        return 1;
    }
    crossing->contracts = calloc(count, sizeof *crossing->contracts);
    if (crossing->contracts == NULL) {
        program_log(&run->options.log, WEIVEL_LOG_WARNING, "No contract can cross: out of memory");
        return 0;
    }
    for (library = 0; library < run->library_count; library++) {
        for (at = 0; at < run->libraries[library].contract_count; at++) {
            crossing_contract *contract = &crossing->contracts[crossing->contract_count++];
            contract->library = run->libraries[library].library;
            contract->capability = run->libraries[library].contracts[at];
        }
    }
    return 1;
}

int crossing_hand_in_contracts(crossing *crossing) {
    int none_waits = lists_contracts(crossing);
    size_t at;
    for (at = 0; at < crossing->contract_count; at++) {
        crossing_contract *contract = &crossing->contracts[at];
        if (contract->state == CONTRACT_WAITS) {
            contract->state = hands_in(crossing, contract->library, contract->capability);
            none_waits &= contract->state != CONTRACT_WAITS;
        }
    }
    return none_waits;
}
