/**
 * @file
 * Contracts a C library publishes for plugins to implement: the host reads them from the library's text and registers
 * nothing for them; a capability published twice is refused with the capability named; and every provide of a published
 * capability is checked against the contract until the library is unloaded, an implementation offering an operation by a
 * function pointer that is not NULL and lies within its `size`. One missing an operation answering a status is refused
 * naming the first such operation in the text's order; one offering every such operation, with or without the releases,
 * or more, is provided; and a capability no loaded library publishes is provided unchecked.
 */

#include "text_reader.h"

#include "described.h"

#define MIRRORING "described.mirroring"

static const char *library_path_of_described;

/** A declaration of contracts alone, as a caller builds one. */
typedef struct contracted {
    weivel_standard_library_contract contracts[2];
    weivel_standard_library library;
} contracted;

static void declare_contract(contracted *self, const char *capability) {
    memset(self, 0, sizeof *self);
    self->contracts[0].capability = capability;
    self->contracts[0].revision = 1;
    self->library = (weivel_standard_library)WEIVEL_INIT(weivel_standard_library);
    self->library.import_name = "described";
    self->library.version = "1.0.0";
    self->library.described_by = "described_published_contracts";
    self->library.contracts = self->contracts;
    self->library.contract_count = 1;
}

static weivel_c_status load_into(host_world *in, const char *path, contracted *declared, weivel_c_library **library,
                                 weivel_c_library_load_failure *failure) {
    weivel_c_status status;
    *failure = (weivel_c_library_load_failure)WEIVEL_INIT(weivel_c_library_load_failure);
    status = weivel_c_host_load_library(in->host, path, &declared->library, library, failure, NULL);
    CHECK((status == WEIVEL_C_STATUS_OK) == (*library != NULL));
    return status;
}

/** Loads the described library publishing the contract of MIRRORING. */
static weivel_c_library *publish_the_mirror(host_world *in) {
    contracted declared;
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure;
    declare_contract(&declared, MIRRORING);
    CHECK(load_into(in, library_path_of_described, &declared, &library, &failure) == WEIVEL_C_STATUS_OK);
    return library;
}

static void a_published_contract_is_read_from_the_text_and_registers_nothing(void) {
    host_world in;
    const struct weivel_standard_description *description = NULL;
    weivel_c_library *library;
    uint32_t closes;
    begin_reading_world(&in);
    library = publish_the_mirror(&in);
    CHECK(weivel_c_library_contract(library, MIRRORING, &description) == WEIVEL_C_STATUS_OK);
    CHECK(description != NULL && strcmp(description->definition, "described_mirror") == 0);
    CHECK(service_of(&in, MIRRORING) == NULL);
    closes = weivel_c_testing_closes_made;
    CHECK(weivel_c_host_unload_library(in.host, library) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_testing_closes_made == closes + 1 && sink_count(&in) == 0);
    end_host_world(&in);
}

static void a_contract_of_no_capability_or_revision_is_refused_before_opening(void) {
    host_world in;
    contracted declared;
    weivel_c_library *library = NULL;
    weivel_c_library_load_failure failure;
    uint32_t closes = weivel_c_testing_closes_made;
    begin_reading_world(&in);
    declare_contract(&declared, "");
    CHECK(load_into(&in, library_path_of_described, &declared, &library, &failure) == WEIVEL_C_STATUS_MISUSE);
    declare_contract(&declared, MIRRORING);
    declared.contracts[0].revision = 0;
    CHECK(load_into(&in, library_path_of_described, &declared, &library, &failure) == WEIVEL_C_STATUS_MISUSE);
    CHECK(failure.refused_text == NULL && weivel_c_testing_closes_made == closes && sink_count(&in) == 0);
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
    contracted declared;
    weivel_c_library *first;
    weivel_c_library *again = NULL;
    weivel_c_library_load_failure failure;
    begin_reading_world(&in);
    first = publish_the_mirror(&in);
    declare_contract(&declared, MIRRORING);
    taken_naming(&in, &declared);
    CHECK(weivel_c_host_unload_library(in.host, first) == WEIVEL_C_STATUS_OK);
    CHECK(load_into(&in, library_path_of_described, &declared, &again, &failure) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_host_unload_library(in.host, again) == WEIVEL_C_STATUS_OK);
    declare_contract(&declared, MIRRORING);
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

static void an_implementation_missing_an_operation_is_refused_naming_the_first_the_text_lists(void) {
    host_world in;
    test_plugin provider;
    described_mirror mirror = whole_mirror();
    begin_reading_world(&in);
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
    test_plugin providers[2];
    described_mirror lacking = whole_mirror();
    described_mirror first_shape = whole_mirror();
    begin_reading_world(&in);
    publish_the_mirror(&in);
    lacking.outline = NULL;
    provided(&in, &providers[0], "lacking", MIRRORING, &lacking);
    first_shape.size = (uint32_t)offsetof(described_mirror, outline);
    provided(&in, &providers[1], "first-shape", MIRRORING, &first_shape);
    CHECK(sink_count(&in) == 0);
    end_host_world(&in);
}

static void an_operation_past_the_size_is_not_offered(void) {
    host_world in;
    test_plugin provider;
    described_mirror mirror = whole_mirror();
    begin_reading_world(&in);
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
    described_mirror whole = whole_mirror();
    described_mirror without_releases = whole_mirror();
    mirror_beyond_its_contract beyond;
    test_plugin providers[3];
    begin_reading_world(&in);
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
    described_mirror empty;
    weivel_c_library *library;
    test_plugin providers[3];
    memset(&empty, 0, sizeof empty);
    empty.size = (uint32_t)offsetof(described_mirror, reflect);
    begin_reading_world(&in);
    provided(&in, &providers[0], "before", MIRRORING, &empty);
    library = publish_the_mirror(&in);
    provided(&in, &providers[1], "beside", "described.other", &empty);
    CHECK(weivel_c_host_unload_library(in.host, library) == WEIVEL_C_STATUS_OK);
    provided(&in, &providers[2], "after", MIRRORING, &empty);
    CHECK(sink_count(&in) == 0);
    end_host_world(&in);
}

int main(int argument_count, char **arguments) {
    if (argument_count != 3 || !load_tables(arguments[1])) {
        fprintf(stderr, "usage: standard_contract_test <core-library> <described-library>\n");
        return 2;
    }
    library_path_of_described = arguments[2];
    a_published_contract_is_read_from_the_text_and_registers_nothing();
    a_contract_of_no_capability_or_revision_is_refused_before_opening();
    a_capability_published_twice_refuses_the_later_load_until_the_first_is_unloaded();
    an_implementation_missing_an_operation_is_refused_naming_the_first_the_text_lists();
    an_implementation_lacking_only_an_appended_operation_is_provided();
    an_operation_past_the_size_is_not_offered();
    an_implementation_offering_every_operation_or_more_is_provided();
    a_capability_no_loaded_library_publishes_is_provided_unchecked();
    CHECK(weivel_c_core_unload(&real_table) == WEIVEL_C_STATUS_OK);
    return check_summary("standard contract");
}
