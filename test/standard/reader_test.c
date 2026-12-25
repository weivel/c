/**
 * @file
 * The standard module's reader as a host's: a declaration the standard read loads once the standard read the library's
 * text and found the two to agree, and one whose text it refuses is refused with nothing registered, the caller's
 * refusal naming the fault. One that only publishes a contract loads and registers nothing.
 */

#include <weivel/c/standard.h>
#include <weivel/library.h>

#include "host/libraries.h"

static const char SERVICES[] =
    "\"services\": [{\"id\": \"described-mirror\", \"revision\": 1, \"kind\": \"definition\"}, "
    "{\"id\": \"described-walker\", \"revision\": 1, \"kind\": \"definition\"}], ";

static const char *library_path_of_described;

static void begin_reading_world(host_world *in) {
    weivel_c_scheduler scheduler;
    weivel_c_host_options options;
    start_host_world(in);
    options = host_options_of(in, &counting_table, &scheduler);
    options.contracts_reader = weivel_c_standard_contracts_reader();
    CHECK(weivel_c_host_create(&options, &in->host, NULL) == WEIVEL_C_STATUS_OK);
}

/** Loads the described library declared by `text`, its `services` listed or none, releasing the declaration after. */
static weivel_c_status load_described(host_world *in, const char *text, const char *services,
                                      weivel_standard_refusal *refusal) {
    char json[1024];
    weivel_standard_library declaration = WEIVEL_INIT(weivel_standard_library);
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    weivel_c_library *library = NULL;
    weivel_c_status status;
    int length = snprintf(json, sizeof json,
                          "{\"importName\": \"described\", \"version\": \"1.0.0\", \"describedBy\": \"%s\", %s"
                          "\"contracts\": [{\"capability\": \"described.mirroring\", \"revision\": 1}]}",
                          text, services);
    CHECK(length > 0 && (size_t)length < sizeof json);
    CHECK(weivel_standard_read_library(json, (size_t)length, &declaration, NULL) == WEIVEL_STATUS_OK);
    failure.refusal = refusal;
    status = weivel_c_host_load_library(in->host, library_path_of_described, &declaration, &library, &failure, NULL);
    CHECK((status == WEIVEL_C_STATUS_OK) == (library != NULL) && (failure.refused_text == NULL) == (library != NULL));
    weivel_standard_library_release(&declaration);
    return status;
}

static int registered(host_world *in) {
    return (service_of(in, "described-mirror") != NULL) + (service_of(in, "described-walker") != NULL);
}

static void a_library_whose_text_the_standard_passes_loads(void) {
    host_world in;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    begin_reading_world(&in);
    CHECK(load_described(&in, "described_contracts", SERVICES, &refusal) == WEIVEL_C_STATUS_OK);
    CHECK(registered(&in) == 2 && refusal.storage == NULL && refusal.path == NULL && sink_count(&in) == 0);
    end_host_world(&in);
}

static void a_text_the_standard_refuses_refuses_the_load_naming_its_fault(void) {
    host_world in;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    begin_reading_world(&in);
    CHECK(load_described(&in, "described_broken_count_contracts", SERVICES, &refusal) == WEIVEL_C_STATUS_MISUSE);
    CHECK(refusal.path != NULL && strstr(refusal.path, ".count") != NULL);
    weivel_standard_refusal_release(&refusal);
    CHECK(load_described(&in, "described_swapped_contracts", SERVICES, &refusal) == WEIVEL_C_STATUS_MISUSE);
    check_text(refusal.path, "services[0]", "the service whose table is another's");
    weivel_standard_refusal_release(&refusal);
    CHECK(registered(&in) == 0 && sink_count(&in) == 0);
    end_host_world(&in);
}

static void a_contract_alone_loads_and_registers_nothing(void) {
    host_world in;
    begin_reading_world(&in);
    CHECK(load_described(&in, "described_published_contracts", "", NULL) == WEIVEL_C_STATUS_OK);
    CHECK(registered(&in) == 0 && service_of(&in, "described.mirroring") == NULL && sink_count(&in) == 0);
    end_host_world(&in);
}

int main(int argument_count, char **arguments) {
    if (argument_count != 3 || !load_tables(arguments[1])) {
        fprintf(stderr, "usage: standard_reader_test <core-library> <described-library>\n");
        return 2;
    }
    library_path_of_described = arguments[2];
    a_library_whose_text_the_standard_passes_loads();
    a_text_the_standard_refuses_refuses_the_load_naming_its_fault();
    a_contract_alone_loads_and_registers_nothing();
    CHECK(weivel_c_core_unload(&real_table) == WEIVEL_C_STATUS_OK);
    return check_summary("standard reader");
}
