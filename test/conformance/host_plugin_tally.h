#ifndef WEIVEL_C_TEST_CONFORMANCE_HOST_PLUGIN_TALLY_H
#define WEIVEL_C_TEST_CONFORMANCE_HOST_PLUGIN_TALLY_H

/**
 * @file
 * The C plugin's implementation of the kit's `stub-host.tally` (`test/stub-host/stub_host_tally.h` of the kit), which
 * a `host/contract/` vector's plugin provides offering only the operations its `implements` names, every other one
 * left NULL, so the host's check of it against the contract is what the vector witnesses. `reset`, which the contract
 * does not list, is offered past the contract's struct, the implementation's `size` then covering it.
 */

/** The capability the tally is provided as. */
#define TALLY_CAPABILITY "stub-host.tally"

/** Offers the operation `name` in the tally. Answers 1, or 0 for a name the tally has no place for. */
int tally_offer(const char *name);

/** The tally, offering every operation tally_offer was handed and no other. */
void *tally_implementation(void);

#endif
