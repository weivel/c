#ifndef WEIVEL_C_TEST_STANDARD_TEXT_READER_H
#define WEIVEL_C_TEST_STANDARD_TEXT_READER_H

/**
 * @file
 * A host that reads a library's text through the standard's functions, set by hand, since the tests of the host's own
 * testing build do not link the standard module, whose weivel_c_standard_contracts_reader answers the same.
 */

#include <weivel/contracts.h>

#include "host/libraries.h"

static inline weivel_c_contracts_reader standards_reader(void) {
    weivel_c_contracts_reader reader = {weivel_standard_read_contracts, weivel_standard_contract_named,
                                        weivel_standard_library_check, weivel_standard_library_check_tables,
                                        weivel_standard_contracts_release};
    return reader;
}

static inline void begin_world_reading_with(host_world *in, const weivel_c_contracts_reader *reader) {
    weivel_c_scheduler scheduler;
    weivel_c_host_options options;
    start_host_world(in);
    options = host_options_of(in, &counting_table, &scheduler);
    options.contracts_reader = *reader;
    CHECK(weivel_c_host_create(&options, &in->host, NULL) == WEIVEL_C_STATUS_OK);
}

static inline void begin_reading_world(host_world *in) {
    weivel_c_contracts_reader reader = standards_reader();
    begin_world_reading_with(in, &reader);
}

#endif
