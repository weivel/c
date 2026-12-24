#include "host_plugin_tally.h"

#include <string.h>

#include "stub_host_tally.h"

/** The tally with one operation past the contract's struct, which no description of it lists. */
typedef struct tally_beyond_its_contract {
    stub_host_tally tally;
    void (*reset)(void *context);
} tally_beyond_its_contract;

static tally_beyond_its_contract implementation;

static weivel_status count(void *context, const char *label, uint64_t *total,
                           weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)label;
    (void)refusal;
    *total = 0;
    return WEIVEL_STATUS_OK;
}

static weivel_status run(void *context, uint64_t from, stub_host_tally_run **opened,
                         weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)from;
    (void)opened;
    (void)refusal;
    return WEIVEL_STATUS_REFUSED;
}

static weivel_status next(void *context, stub_host_tally_run *opened, uint64_t *value) {
    (void)context;
    (void)opened;
    *value = 0;
    return WEIVEL_STATUS_NONE;
}

static void release_run(void *context, stub_host_tally_run *opened) {
    (void)context;
    (void)opened;
}

static void release_refusal(void *context, weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)refusal;
}

static weivel_status last(void *context, uint64_t *total) {
    (void)context;
    *total = 0;
    return WEIVEL_STATUS_OK;
}

static void reset(void *context) {
    (void)context;
}

int tally_offer(const char *name) {
    if (strcmp(name, "count") == 0) {
        implementation.tally.count = count;
    } else if (strcmp(name, "run") == 0) {
        implementation.tally.run = run;
    } else if (strcmp(name, "next") == 0) {
        implementation.tally.next = next;
    } else if (strcmp(name, "release_run") == 0) {
        implementation.tally.release_run = release_run;
    } else if (strcmp(name, "release_refusal") == 0) {
        implementation.tally.release_refusal = release_refusal;
    } else if (strcmp(name, "last") == 0) {
        implementation.tally.last = last;
    } else if (strcmp(name, "reset") == 0) {
        implementation.reset = reset;
    } else {
        return 0;
    }
    return 1;
}

void *tally_implementation(void) {
    implementation.tally.size =
        (uint32_t)(implementation.reset == NULL ? sizeof implementation.tally : sizeof implementation);
    return &implementation;
}
