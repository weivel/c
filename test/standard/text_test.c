/**
 * @file
 * The text a C library carries: the host calls the function the declaration names, has the text read and the library
 * held to it by the reader of its options, and registers each definition as the very pointer its function answered only
 * once nothing was refused. A text that is missing, NULL or refused, one the host was given no reader for, and a
 * function the text names that the library lacks each refuse the load with nothing registered and the binary closed; a
 * reader that runs out of memory answers that. A table bound through what the text says outlives whatever its consumer
 * and its loader let go of.
 */

#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "text_reader.h"

#include <weivel/calls.h>

#include "../../src/context/contexts.h"
#include "../../src/core/binary.h"
#include "../../src/host/host.h"

static const char *library_path_of_described;
static const char *library_path_of_echo;

enum { MIRROR, WALKER, DESCRIBED_SERVICES };

/** The described library declared as a caller builds it. */
typedef struct described {
    weivel_standard_library_service services[DESCRIBED_SERVICES];
    weivel_standard_library_contract contract;
    weivel_standard_library library;
} described;

static void declare_described(described *self, const char *text) {
    memset(self, 0, sizeof *self);
    self->services[MIRROR].id = "described-mirror";
    self->services[MIRROR].revision = 1;
    self->services[WALKER].id = "described-walker";
    self->services[WALKER].revision = 1;
    self->contract.capability = "described.mirroring";
    self->contract.revision = 1;
    self->library = (weivel_standard_library)WEIVEL_INIT(weivel_standard_library);
    self->library.import_name = "described";
    self->library.version = "1.0.0";
    self->library.described_by = text;
    self->library.services = self->services;
    self->library.service_count = DESCRIBED_SERVICES;
    self->library.contracts = &self->contract;
    self->library.contract_count = 1;
}

/** What a symbol of the described library answers, read through the platform's loader while the host holds it. */
static const void *answered_by(const char *symbol) {
    void *binary = NULL;
    const void *answered = NULL;
    weivel_c_binary_function found;
    CHECK(weivel_c_binary_open(library_path_of_described, &binary) == WEIVEL_C_STATUS_OK);
    found = weivel_c_binary_find(binary, symbol);
    CHECK(found != NULL);
    if (found != NULL) {
        answered = ((const void *(*)(void))found)();
    }
    weivel_c_binary_close(binary);
    return answered;
}

static void each_definition_is_registered_as_its_own_pointer(void) {
    host_world in;
    described declared;
    weivel_c_library *library = NULL;
    const struct weivel_standard_description *description = NULL;
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    begin_reading_world(&in);
    declare_described(&declared, "described_contracts");
    CHECK(weivel_c_host_load_library(in.host, library_path_of_described, &declared.library, &library, &failure, NULL) ==
          WEIVEL_C_STATUS_OK);
    CHECK(failure.refused_text == NULL && failure.missing_symbol == NULL && failure.missing_table == NULL);
    CHECK((const void *)service_of(&in, "described-mirror") == answered_by("described_mirror_definition"));
    CHECK((const void *)service_of(&in, "described-walker") == answered_by("described_walker_definition"));
    CHECK(weivel_c_library_description(library, "described-walker", &description) == WEIVEL_C_STATUS_OK);
    CHECK(description != NULL && strcmp(description->definition, "described_walker") == 0);
    CHECK(sink_count(&in) == 0);
    end_host_world(&in);
}

/** The load answers `expected` with nothing registered, and `closed` binaries closed. */
static void refused_as(host_world *in, const weivel_standard_library *declaration, weivel_c_status expected,
                       weivel_c_library_load_failure *failure, uint32_t closed) {
    weivel_c_library *library = NULL;
    uint32_t closes = weivel_c_testing_closes_made;
    CHECK(weivel_c_host_load_library(in->host, library_path_of_described, declaration, &library, failure, NULL) ==
          expected);
    CHECK(library == NULL && weivel_c_testing_closes_made == closes + closed);
    CHECK(service_of(in, "described-mirror") == NULL && service_of(in, "described-walker") == NULL);
    CHECK(sink_count(in) == 0);
}

static void a_host_given_no_reader_refuses_a_text_before_opening_the_library(void) {
    host_world in;
    described declared;
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    begin_host_world(&in);
    declare_described(&declared, "described_contracts");
    refused_as(&in, &declared.library, WEIVEL_C_STATUS_MISUSE, &failure, 0);
    check_text(failure.refused_text, "described_contracts", "the text the host cannot read");
    end_host_world(&in);
}

static void definitions_no_text_describes_are_refused_before_opening_the_library(void) {
    host_world in;
    described declared;
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    begin_reading_world(&in);
    declare_described(&declared, NULL);
    refused_as(&in, &declared.library, WEIVEL_C_STATUS_MISUSE, &failure, 0);
    declare_described(&declared, "described_contracts");
    declared.library.size = (uint32_t)offsetof(weivel_standard_library, described_by);
    refused_as(&in, &declared.library, WEIVEL_C_STATUS_MISUSE, &failure, 0);
    CHECK(failure.refused_text == NULL);
    end_host_world(&in);
}

static void what_the_reader_refuses_refuses_the_load(void) {
    static const struct {
        const char *text;
        const char *words;
    } FAULTS[] = {{"described_broken_count_contracts", "count"},
                  {"described_broken_definition_contracts", "names a definition"},
                  {"described_cut_off_contracts", "end"},
                  {"described_newer_contracts", "form 2"},
                  {"described_swapped_contracts", "the table of `described-mirror` is"},
                  {"described_published_contracts", "lists `described-mirror`"}};
    host_world in;
    size_t at;
    begin_reading_world(&in);
    for (at = 0; at < sizeof FAULTS / sizeof FAULTS[0]; at++) {
        weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
        weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
        described declared;
        failure.refusal = &refusal;
        declare_described(&declared, FAULTS[at].text);
        refused_as(&in, &declared.library, WEIVEL_C_STATUS_MISUSE, &failure, 1);
        check_text(failure.refused_text, FAULTS[at].text, "the text refused");
        CHECK(refusal.detail != NULL && strstr(refusal.detail, FAULTS[at].words) != NULL);
        weivel_standard_refusal_release(&refusal);
        failure = (weivel_c_library_load_failure)WEIVEL_INIT(weivel_c_library_load_failure);
        refused_as(&in, &declared.library, WEIVEL_C_STATUS_MISUSE, &failure, 1);
    }
    end_host_world(&in);
}

/** The echo library's `echo_null_definition` stands for a function that answers no text, since it answers NULL. */
static void a_missing_text_is_a_missing_symbol_and_a_null_one_is_refused(void) {
    host_world in;
    described declared;
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    begin_reading_world(&in);
    declare_described(&declared, "described_missing_contracts");
    refused_as(&in, &declared.library, WEIVEL_C_STATUS_MISSING_SYMBOL, &failure, 1);
    check_text(failure.missing_symbol, "described_missing_contracts", "the missing text");
    CHECK(failure.refused_text == NULL && failure.missing_table == NULL);
    declare_described(&declared, "echo_null_definition");
    CHECK(weivel_c_host_load_library(in.host, library_path_of_echo, &declared.library, &library, &failure, NULL) ==
          WEIVEL_C_STATUS_MISUSE);
    check_text(failure.refused_text, "echo_null_definition", "the text that is NULL");
    CHECK(library == NULL && failure.missing_symbol == NULL);
    end_host_world(&in);
}

/* Readers with a fault of the test's own. */

static weivel_status read_out_of_memory(const char *text, size_t length, weivel_standard_contracts **contracts,
                                        weivel_standard_refusal *refusal) {
    (void)text;
    (void)length;
    (void)contracts;
    (void)refusal;
    return WEIVEL_STATUS_OUT_OF_MEMORY;
}

/** Reads the text with the walker's function named otherwise, as an author misspells it. */
static weivel_status read_misspelt(const char *text, size_t length, weivel_standard_contracts **contracts,
                                   weivel_standard_refusal *refusal) {
    static char changed[32 * 1024];
    char *name;
    CHECK(length < sizeof changed);
    memcpy(changed, text, length + 1);
    name = strstr(changed, "answered-by described_walker_definition");
    CHECK(name != NULL);
    if (name != NULL) {
        name[strlen("answered-by ")] = 'x';
    }
    return weivel_standard_read_contracts(changed, length, contracts, refusal);
}

static void a_reader_out_of_memory_answers_out_of_memory(void) {
    host_world in;
    described declared;
    weivel_c_contracts_reader reader = standards_reader();
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    reader.read = read_out_of_memory;
    begin_world_reading_with(&in, &reader);
    declare_described(&declared, "described_contracts");
    refused_as(&in, &declared.library, WEIVEL_C_STATUS_OUT_OF_MEMORY, &failure, 1);
    CHECK(failure.refused_text == NULL);
    end_host_world(&in);
}

static void a_function_of_the_text_the_library_lacks_names_its_service(void) {
    host_world in;
    described declared;
    weivel_c_contracts_reader reader = standards_reader();
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    reader.read = read_misspelt;
    begin_world_reading_with(&in, &reader);
    declare_described(&declared, "described_contracts");
    refused_as(&in, &declared.library, WEIVEL_C_STATUS_MISSING_SYMBOL, &failure, 1);
    check_text(failure.missing_table, "described-walker", "the service whose function is missing");
    CHECK(failure.missing_symbol == NULL && failure.refused_text == NULL);
    end_host_world(&in);
}

static void a_reader_that_lacks_a_function_makes_no_host(void) {
    weivel_c_host_options options = WEIVEL_INIT(weivel_c_host_options);
    weivel_c_host *host = NULL;
    size_t lacking;
    options.table = &real_table;
    for (lacking = 0; lacking < 5; lacking++) {
        options.contracts_reader = standards_reader();
        switch (lacking) {
        case 0:
            options.contracts_reader.read = NULL;
            break;
        case 1:
            options.contracts_reader.named = NULL;
            break;
        case 2:
            options.contracts_reader.check = NULL;
            break;
        case 3:
            options.contracts_reader.check_tables = NULL;
            break;
        default:
            options.contracts_reader.release = NULL;
            break;
        }
        CHECK(weivel_c_host_create(&options, &host, NULL) == WEIVEL_C_STATUS_MISUSE && host == NULL);
    }
}

/** What an earlier load said stays the caller's, and neither refuses a sound library nor names a wrong one's fault. */
static void a_refusal_still_filled_is_left_and_refuses_nothing(void) {
    host_world in;
    described declared;
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    const char *said;
    failure.refusal = &refusal;
    begin_reading_world(&in);
    declare_described(&declared, "described_newer_contracts");
    refused_as(&in, &declared.library, WEIVEL_C_STATUS_MISUSE, &failure, 1);
    said = refusal.detail;
    CHECK(said != NULL);
    declare_described(&declared, "described_cut_off_contracts");
    refused_as(&in, &declared.library, WEIVEL_C_STATUS_MISUSE, &failure, 1);
    CHECK(refusal.detail == said);
    declare_described(&declared, "described_contracts");
    CHECK(weivel_c_host_load_library(in.host, library_path_of_described, &declared.library, &library, &failure, NULL) ==
          WEIVEL_C_STATUS_OK);
    CHECK(failure.refused_text == NULL && refusal.detail == said);
    weivel_standard_refusal_release(&refusal);
    refusal.size = 4;
    CHECK(weivel_c_host_load_library(in.host, library_path_of_described, &declared.library, &library, &failure, NULL) ==
          WEIVEL_C_STATUS_MISUSE);
    CHECK(failure.refused_text == NULL && failure.taken_id == NULL);
    end_host_world(&in);
}

static uint32_t sets_released;

static void count_a_release(weivel_standard_contracts *contracts) {
    sets_released++;
    weivel_standard_contracts_release(contracts);
}

/** A host that loads and unloads the same library all day keeps nothing of its text. */
static void a_text_is_let_go_of_with_its_library(void) {
    host_world in;
    described declared;
    weivel_c_library *library = NULL;
    const struct weivel_standard_description *description = NULL;
    weivel_c_contracts_reader reader = standards_reader();
    reader.release = count_a_release;
    begin_world_reading_with(&in, &reader);
    declare_described(&declared, "described_contracts");
    CHECK(weivel_c_host_load_library(in.host, library_path_of_described, &declared.library, &library, NULL, NULL) ==
          WEIVEL_C_STATUS_OK);
    CHECK(sets_released == 0);
    CHECK(weivel_c_host_unload_library(in.host, library) == WEIVEL_C_STATUS_OK);
    CHECK(sets_released == 1);
    CHECK(weivel_c_library_description(library, "described-mirror", &description) == WEIVEL_C_STATUS_UNLOADED);
    CHECK(weivel_c_library_contract(library, "described.mirroring", &description) == WEIVEL_C_STATUS_UNLOADED);
    CHECK(description == NULL);
    end_host_world(&in);
    CHECK(sets_released == 1);
}

static size_t operation_named(const struct weivel_standard_description *description, const char *name) {
    size_t at = 0;
    while (at < description->operation_count && strcmp(description->operations[at].name, name) != 0) {
        at++;
    }
    CHECK(at < description->operation_count);
    return at;
}

/** Calls the mirror's `negate` through the description alone, as a program in another language does. */
static void calls_through(const struct weivel_standard_description *description, const void *mirror) {
    weivel_standard_calls *calls = NULL;
    int64_t value = 7;
    int64_t answer = 0;
    int64_t *answered = &answer;
    void *arguments[2];
    weivel_status status = WEIVEL_STATUS_MALFORMED;
    arguments[0] = &value;
    arguments[1] = &answered;
    CHECK(weivel_standard_calls_make(description, NULL, &calls) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_calls_invoke(calls, mirror, operation_named(description, "negate"), arguments, &status) ==
          WEIVEL_STATUS_OK);
    CHECK(status == WEIVEL_STATUS_OK && answer == -7);
    weivel_standard_calls_release(calls);
}

/** The loader's declaration is gone, and then the library is unloaded, while a consumer still holds the table. */
static void a_bound_table_is_called_once_everybody_else_let_go(void) {
    host_world in;
    described *declared = malloc(sizeof *declared);
    weivel_c_library *library = NULL;
    const struct weivel_standard_description *description = NULL;
    const void *mirror;
    uint32_t closes;
    CHECK(declared != NULL);
    if (declared == NULL) {
        return;
    }
    begin_reading_world(&in);
    declare_described(declared, "described_contracts");
    CHECK(weivel_c_host_load_library(in.host, library_path_of_described, &declared->library, &library, NULL, NULL) ==
          WEIVEL_C_STATUS_OK);
    memset(declared, 0xDD, sizeof *declared);
    free(declared);
    mirror = service_of(&in, "described-mirror");
    CHECK(weivel_c_library_description(library, "described-mirror", &description) == WEIVEL_C_STATUS_OK);
    calls_through(description, mirror);
    closes = weivel_c_testing_closes_made;
    CHECK(weivel_c_host_unload_library(in.host, library) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_testing_closes_made == closes);
    calls_through(description, mirror);
    end_host_world(&in);
}

extern void (*weivel_c_testing_library_kept)(weivel_c_host *host);

static void destroy_the_host(weivel_c_host *host) {
    CHECK(weivel_c_host_destroy(host, NULL) == WEIVEL_C_STATUS_OK);
}

/** As when another thread destroys the host between a load's keeping its library and its publishing the contracts. */
static void a_destroy_during_a_load_leaves_no_contract_published(void) {
    host_world in;
    described declared;
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure = WEIVEL_INIT(weivel_c_library_load_failure);
    uint32_t closes = weivel_c_testing_closes_made;
    char *missing = NULL;
    begin_reading_world(&in);
    declare_described(&declared, "described_contracts");
    weivel_c_testing_library_kept = destroy_the_host;
    CHECK(weivel_c_host_load_library(in.host, library_path_of_described, &declared.library, &library, &failure, NULL) ==
          WEIVEL_C_STATUS_DESTROYED);
    weivel_c_testing_library_kept = NULL;
    CHECK(library == NULL);
    CHECK(weivel_c_contexts_publish_contract(in.host->contexts, &in, "described.mirroring", NULL) == WEIVEL_C_STATUS_OK);
    weivel_c_contexts_withdraw_contracts(in.host->contexts, &in);
    CHECK(weivel_c_contexts_check_contract(in.host->contexts, "described.mirroring", &in, &missing) ==
          WEIVEL_C_STATUS_OK);
    free(missing);
    end_host_world(&in);
    CHECK(weivel_c_testing_closes_made == closes + 1);
}

int main(int argument_count, char **arguments) {
    if (argument_count != 4 || !load_tables(arguments[1])) {
        fprintf(stderr, "usage: standard_text_test <core-library> <described-library> <echo-library>\n");
        return 2;
    }
    library_path_of_described = arguments[2];
    library_path_of_echo = arguments[3];
    each_definition_is_registered_as_its_own_pointer();
    a_host_given_no_reader_refuses_a_text_before_opening_the_library();
    definitions_no_text_describes_are_refused_before_opening_the_library();
    what_the_reader_refuses_refuses_the_load();
    a_missing_text_is_a_missing_symbol_and_a_null_one_is_refused();
    a_reader_out_of_memory_answers_out_of_memory();
    a_function_of_the_text_the_library_lacks_names_its_service();
    a_reader_that_lacks_a_function_makes_no_host();
    a_refusal_still_filled_is_left_and_refuses_nothing();
    a_text_is_let_go_of_with_its_library();
    a_bound_table_is_called_once_everybody_else_let_go();
    a_destroy_during_a_load_leaves_no_contract_published();
    CHECK(weivel_c_core_unload(&real_table) == WEIVEL_C_STATUS_OK);
    return check_summary("standard text");
}
