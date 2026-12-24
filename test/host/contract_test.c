/**
 * @file
 * Contracts a C library publishes for plugins to implement: the host resolves each contract's description symbol at
 * the load and hands what it answered to its description check with no definition, registering nothing, so a
 * misspelt symbol, one answering NULL, one the check refuses, an empty one and any at all on a host given no check
 * each refuse the load; a capability published twice is refused with the capability named; and every provide of a
 * published capability is
 * checked against the contract's description until the library is unloaded, an implementation offering an operation
 * by a function pointer that is not NULL and lies within its `size`. One missing an operation answering a status is
 * refused naming the first such operation in the description's order; one offering every such operation, with or
 * without the releases, or more, is provided; and a capability no loaded library publishes is provided unchecked.
 */

#include "libraries.h"

#include "described.h"

#include "../../src/core/binary.h"

#define MIRRORING "described.mirroring"

static const char *library_path_of_described;
static const char *library_path_of_echo;

/** A declaration of contracts alone, as a caller builds one. */
typedef struct contracted {
    weivel_standard_library_contract contracts[2];
    weivel_standard_library library;
} contracted;

static void declare_contract(contracted *self, const char *capability, const char *description) {
    memset(self, 0, sizeof *self);
    self->contracts[0].capability = capability;
    self->contracts[0].description = description;
    self->contracts[0].revision = 1;
    self->library = (weivel_standard_library)WEIVEL_INIT(weivel_standard_library);
    self->library.import_name = "described";
    self->library.version = "1.0.0";
    self->library.contracts = self->contracts;
    self->library.contract_count = 1;
}

/** What the test's check saw, and what it answers. */
typedef struct checking {
    const void *seen;
    const void *definition_seen;
    uint32_t calls;
    weivel_c_status answer;
} checking;

static weivel_c_status check_by_the_test(void *data, const struct weivel_standard_description *description,
                                         const void *definition) {
    checking *self = data;
    self->seen = description;
    self->definition_seen = definition;
    self->calls++;
    return self->answer;
}

static void begin_checking_world(host_world *in, checking *check) {
    weivel_c_scheduler scheduler;
    weivel_c_host_options options;
    start_host_world(in);
    options = host_options_of(in, &counting_table, &scheduler);
    if (check != NULL) {
        memset(check, 0, sizeof *check);
        options.description_check.check = check_by_the_test;
        options.description_check.data = check;
    }
    CHECK(weivel_c_host_create(&options, &in->host, NULL) == WEIVEL_C_STATUS_OK);
}

static weivel_c_status load_into(host_world *in, const char *path, contracted *declared, weivel_c_library **library,
                                 weivel_c_library_load_failure *failure) {
    weivel_c_status status;
    *failure = (weivel_c_library_load_failure)WEIVEL_INIT(weivel_c_library_load_failure);
    status = weivel_c_host_load_library(in->host, path, &declared->library, library, failure, NULL);
    CHECK((status == WEIVEL_C_STATUS_OK) == (*library != NULL));
    return status;
}

/** Loads the described library publishing the mirror's description as the contract of MIRRORING. */
static weivel_c_library *publish_the_mirror(host_world *in) {
    contracted declared;
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure;
    declare_contract(&declared, MIRRORING, "described_mirror_description");
    CHECK(load_into(in, library_path_of_described, &declared, &library, &failure) == WEIVEL_C_STATUS_OK);
    return library;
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

static void a_contract_is_checked_at_the_load_as_a_description_of_no_definition(void) {
    host_world in;
    checking check;
    const struct weivel_standard_description *description = NULL;
    weivel_c_library *library;
    uint32_t closes;
    begin_checking_world(&in, &check);
    library = publish_the_mirror(&in);
    CHECK(check.calls == 1 && check.definition_seen == NULL);
    CHECK(check.seen == answered_by("described_mirror_description"));
    CHECK(weivel_c_library_contract(library, MIRRORING, &description) == WEIVEL_C_STATUS_OK);
    CHECK((const void *)description == check.seen);
    CHECK(service_of(&in, MIRRORING) == NULL);
    closes = weivel_c_testing_closes_made;
    CHECK(weivel_c_host_unload_library(in.host, library) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_testing_closes_made == closes + 1 && sink_count(&in) == 0);
    end_host_world(&in);
}

static void a_misspelt_contract_description_is_a_missing_symbol(void) {
    host_world in;
    checking check;
    contracted declared;
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure;
    uint32_t closes;
    begin_checking_world(&in, &check);
    declare_contract(&declared, MIRRORING, "described_mirrror_description");
    closes = weivel_c_testing_closes_made;
    CHECK(load_into(&in, library_path_of_described, &declared, &library, &failure) ==
          WEIVEL_C_STATUS_MISSING_SYMBOL);
    check_text(failure.missing_symbol, "described_mirrror_description", "the misspelt contract description");
    CHECK(failure.refused_description == NULL && check.calls == 0);
    CHECK(weivel_c_testing_closes_made == closes + 1 && sink_count(&in) == 0);
    end_host_world(&in);
}

static void refused_naming(host_world *in, const char *path, contracted *declared, const char *refused) {
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure;
    uint32_t closes = weivel_c_testing_closes_made;
    CHECK(load_into(in, path, declared, &library, &failure) == WEIVEL_C_STATUS_MISUSE);
    check_text(failure.refused_description, refused, "the contract description refused");
    CHECK(failure.missing_symbol == NULL && weivel_c_testing_closes_made == closes + 1);
}

static void a_contract_answering_null_or_refused_by_the_check_fails_the_load(void) {
    host_world in;
    checking check;
    contracted declared;
    begin_checking_world(&in, &check);
    declare_contract(&declared, "echo.nothing", "echo_null_definition");
    refused_naming(&in, library_path_of_echo, &declared, "echo_null_definition");
    CHECK(check.calls == 0);
    check.answer = WEIVEL_C_STATUS_REFUSED_BY_THE_STANDARD;
    declare_contract(&declared, MIRRORING, "described_mirror_description");
    refused_naming(&in, library_path_of_described, &declared, "described_mirror_description");
    CHECK(check.calls == 1 && sink_count(&in) == 0);
    end_host_world(&in);
}

static void refused_before_opening(host_world *in, contracted *declared, const char *refused) {
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure;
    uint32_t closes = weivel_c_testing_closes_made;
    CHECK(load_into(in, library_path_of_described, declared, &library, &failure) == WEIVEL_C_STATUS_MISUSE);
    if (refused == NULL) {
        CHECK(failure.refused_description == NULL);
    } else {
        check_text(failure.refused_description, refused, "the contract description refused before opening");
    }
    CHECK(weivel_c_testing_closes_made == closes);
}

static void a_contract_of_no_capability_or_description_or_check_is_refused_before_opening(void) {
    host_world in;
    checking check;
    contracted declared;
    begin_checking_world(&in, &check);
    declare_contract(&declared, "", "described_mirror_description");
    refused_before_opening(&in, &declared, NULL);
    declare_contract(&declared, MIRRORING, "");
    refused_before_opening(&in, &declared, "");
    CHECK(check.calls == 0 && sink_count(&in) == 0);
    end_host_world(&in);
    begin_checking_world(&in, NULL);
    declare_contract(&declared, MIRRORING, "described_mirror_description");
    refused_before_opening(&in, &declared, "described_mirror_description");
    end_host_world(&in);
}

static void taken_naming(host_world *in, contracted *declared) {
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure;
    CHECK(load_into(in, library_path_of_described, declared, &library, &failure) == WEIVEL_C_STATUS_MISUSE);
    check_text(failure.taken_id, MIRRORING, "the capability published twice");
}

static void a_capability_published_twice_refuses_the_later_load_until_the_first_is_unloaded(void) {
    host_world in;
    checking check;
    contracted declared;
    weivel_c_library *first;
    weivel_c_library *again = NULL;
    weivel_c_library_load_failure failure;
    begin_checking_world(&in, &check);
    first = publish_the_mirror(&in);
    declare_contract(&declared, MIRRORING, "described_walker_description");
    taken_naming(&in, &declared);
    CHECK(weivel_c_host_unload_library(in.host, first) == WEIVEL_C_STATUS_OK);
    CHECK(load_into(&in, library_path_of_described, &declared, &again, &failure) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_host_unload_library(in.host, again) == WEIVEL_C_STATUS_OK);
    declare_contract(&declared, MIRRORING, "described_mirror_description");
    declared.contracts[1] = declared.contracts[0];
    declared.library.contract_count = 2;
    taken_naming(&in, &declared);
    first = publish_the_mirror(&in);
    CHECK(first != NULL && sink_count(&in) == 0);
    end_host_world(&in);
}

/** What every function pointer of the test's implementations points at; none is ever called. */
static void any_operation(void) {
}

/** A mirror offering every operation, the releases among them. */
static described_mirror whole_mirror(void) {
    described_mirror mirror;
    void (*any)(void) = any_operation;
    size_t offset;
    memset(&mirror, 0, sizeof mirror);
    mirror.size = (uint32_t)sizeof mirror;
    for (offset = offsetof(described_mirror, reflect); offset + sizeof any <= sizeof mirror; offset += sizeof any) {
        memcpy((char *)&mirror + offset, &any, sizeof any);
    }
    return mirror;
}

/** A plugin whose activation waits, so it provides through its context before anything verifies it. */
static void open_provider(host_world *in, test_plugin *provider, const char *name) {
    test_plugin *only[1];
    name_acting_plugin(provider, in, name, activate_and_wait, NULL);
    register_test_plugin(provider);
    only[0] = provider;
    CHECK(activate_in_order(in, only, 1, WEIVEL_EDGES_CAPABILITIES));
    CHECK(provider->context != NULL);
}

/** Opens `provider` as a plugin named `name`, kept by the caller until the world ends, and provides through it. */
static void provided(host_world *in, test_plugin *provider, const char *name, const char *capability,
                     void *implementation) {
    open_provider(in, provider, name);
    CHECK(weivel_c_context_provide_capability(provider->context, capability, implementation, NULL, NULL) ==
          WEIVEL_C_STATUS_OK);
}

static void refused_as_missing(test_plugin *provider, described_mirror *mirror, const char *missing) {
    weivel_c_refusal refusal = WEIVEL_INIT(weivel_c_refusal);
    weivel_handle handle = 1;
    CHECK(weivel_c_context_provide_capability(provider->context, MIRRORING, mirror, &handle, &refusal) ==
          WEIVEL_C_STATUS_CONTRACT_MISMATCH);
    CHECK(handle == 0 && refusal.code == WEIVEL_REFUSAL_NONE && refusal.has_fix == 1);
    check_text(refusal.subject, missing, "the operation the implementation does not offer");
    CHECK(refusal.detail != NULL && strstr(refusal.detail, missing) != NULL);
    CHECK(weivel_c_refusal_release(&refusal) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_context_provide_capability(provider->context, MIRRORING, mirror, NULL, NULL) ==
          WEIVEL_C_STATUS_CONTRACT_MISMATCH);
}

static void an_implementation_missing_an_operation_is_refused_naming_the_first_the_description_lists(void) {
    host_world in;
    checking check;
    test_plugin provider;
    described_mirror mirror = whole_mirror();
    begin_checking_world(&in, &check);
    publish_the_mirror(&in);
    open_provider(&in, &provider, "lacking");
    mirror.negate = NULL;
    refused_as_missing(&provider, &mirror, "negate");
    mirror.tree = NULL;
    refused_as_missing(&provider, &mirror, "tree");
    CHECK(sink_count(&in) == 0);
    end_host_world(&in);
}

/** `outline` lies past the mirror's first shape, so a provider built before it was added goes on being one. */
static void an_implementation_lacking_only_an_appended_operation_is_provided(void) {
    host_world in;
    checking check;
    test_plugin providers[2];
    described_mirror lacking = whole_mirror();
    described_mirror first_shape = whole_mirror();
    begin_checking_world(&in, &check);
    publish_the_mirror(&in);
    lacking.outline = NULL;
    provided(&in, &providers[0], "lacking", MIRRORING, &lacking);
    first_shape.size = (uint32_t)offsetof(described_mirror, outline);
    provided(&in, &providers[1], "first-shape", MIRRORING, &first_shape);
    CHECK(sink_count(&in) == 0);
    end_host_world(&in);
}

static void a_contract_declared_at_another_revision_than_its_description_fails_the_load(void) {
    host_world in;
    checking check;
    contracted declared;
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure;
    begin_checking_world(&in, &check);
    declare_contract(&declared, MIRRORING, "described_mirror_description");
    declared.contracts[0].revision = 2;
    CHECK(load_into(&in, library_path_of_described, &declared, &library, &failure) == WEIVEL_C_STATUS_MISUSE);
    check_text(failure.refused_description, "described_mirror_description", "the description of another revision");
    end_host_world(&in);
}

static void an_operation_past_the_size_is_not_offered(void) {
    host_world in;
    checking check;
    test_plugin provider;
    described_mirror mirror = whole_mirror();
    begin_checking_world(&in, &check);
    publish_the_mirror(&in);
    open_provider(&in, &provider, "short");
    mirror.size = (uint32_t)offsetof(described_mirror, halve);
    refused_as_missing(&provider, &mirror, "halve");
    mirror.size = (uint32_t)(offsetof(described_mirror, halve) + sizeof mirror.halve - 1);
    refused_as_missing(&provider, &mirror, "halve");
    end_host_world(&in);
}

/** A mirror with one function pointer past the contract's struct, its `size` covering it. */
typedef struct mirror_beyond_its_contract {
    described_mirror mirror;
    void (*extra)(void);
} mirror_beyond_its_contract;

static void an_implementation_offering_every_operation_or_more_is_provided(void) {
    host_world in;
    checking check;
    described_mirror whole = whole_mirror();
    described_mirror without_releases = whole_mirror();
    mirror_beyond_its_contract beyond;
    test_plugin providers[3];
    begin_checking_world(&in, &check);
    publish_the_mirror(&in);
    provided(&in, &providers[0], "whole", MIRRORING, &whole);
    without_releases.release_reflection = NULL;
    without_releases.release_tree = NULL;
    without_releases.release_refusal = NULL;
    without_releases.release_outline = NULL;
    provided(&in, &providers[1], "unreleasing", MIRRORING, &without_releases);
    beyond.mirror = whole_mirror();
    beyond.extra = any_operation;
    beyond.mirror.size = (uint32_t)sizeof beyond;
    provided(&in, &providers[2], "beyond", MIRRORING, &beyond);
    CHECK(sink_count(&in) == 0);
    end_host_world(&in);
}

static void a_capability_no_loaded_library_publishes_is_provided_unchecked(void) {
    host_world in;
    checking check;
    described_mirror empty;
    weivel_c_library *library;
    test_plugin providers[3];
    memset(&empty, 0, sizeof empty);
    empty.size = (uint32_t)offsetof(described_mirror, reflect);
    begin_checking_world(&in, &check);
    provided(&in, &providers[0], "before", MIRRORING, &empty);
    library = publish_the_mirror(&in);
    provided(&in, &providers[1], "beside", "described.other", &empty);
    CHECK(weivel_c_host_unload_library(in.host, library) == WEIVEL_C_STATUS_OK);
    provided(&in, &providers[2], "after", MIRRORING, &empty);
    CHECK(sink_count(&in) == 0);
    end_host_world(&in);
}

int main(int argument_count, char **arguments) {
    if (argument_count != 4 || !load_tables(arguments[1])) {
        fprintf(stderr, "usage: host_contract_test <core-library> <described-library> <echo-library>\n");
        return 2;
    }
    library_path_of_described = arguments[2];
    library_path_of_echo = arguments[3];
    a_contract_is_checked_at_the_load_as_a_description_of_no_definition();
    a_misspelt_contract_description_is_a_missing_symbol();
    a_contract_answering_null_or_refused_by_the_check_fails_the_load();
    a_contract_of_no_capability_or_description_or_check_is_refused_before_opening();
    a_capability_published_twice_refuses_the_later_load_until_the_first_is_unloaded();
    an_implementation_missing_an_operation_is_refused_naming_the_first_the_description_lists();
    an_implementation_lacking_only_an_appended_operation_is_provided();
    a_contract_declared_at_another_revision_than_its_description_fails_the_load();
    an_operation_past_the_size_is_not_offered();
    an_implementation_offering_every_operation_or_more_is_provided();
    a_capability_no_loaded_library_publishes_is_provided_unchecked();
    CHECK(weivel_c_core_unload(&real_table) == WEIVEL_C_STATUS_OK);
    return check_summary("host contract");
}
