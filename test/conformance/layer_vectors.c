/**
 * @file
 * Each test reads its vector from the pinned kit at run time, drives it through the host's public surface on the real
 * core, and holds the run to the vector's `then` as a value, then to what the kit's docs/vectors/layer/
 * states beyond it.
 */

#include "layer_vectors.h"

#include <weivel/c/conformance.h>

#include "check.h"

const char *layer_core_path;
const char *layer_vector_directory;
const char *layer_library_path;
const char *layer_described_path;
const char *layer_stub_host_path;
const char *layer_stub_host_directory;
const char *layer_host_plugin_path;
const char *layer_run_directory;

/** Drives the vector; answers 1 when the run agrees with its `then`, printing both sides when it does not. */
static int witnessed(const char *id, weivel_c_conformance_witness *witness) {
    weivel_c_conformance_options options = WEIVEL_INIT(weivel_c_conformance_options);
    weivel_c_status status;
    options.core_path = layer_core_path;
    options.vector_directory = layer_vector_directory;
    options.library_path = layer_library_path;
    options.described_path = layer_described_path;
    options.stub_host_path = layer_stub_host_path;
    options.stub_host_directory = layer_stub_host_directory;
    options.host_plugin_path = layer_host_plugin_path;
    options.run_directory = layer_run_directory;
    status = weivel_c_conformance_witness_vector(&options, id, witness);
    if (status == WEIVEL_C_STATUS_OK && witness->agrees) {
        return 1;
    }
    fprintf(stderr, "%s: not witnessed (status %u)\n  problem:  %s\n  expected: %s\n  observed: %s\n", id,
            (unsigned)status, witness->problem == NULL ? "none" : witness->problem,
            witness->expected == NULL ? "" : witness->expected, witness->observed == NULL ? "" : witness->observed);
    check_failures++;
    return 0;
}

static void witness_alone(const char *id) {
    weivel_c_conformance_witness witness = WEIVEL_INIT(weivel_c_conformance_witness);
    if (witnessed(id, &witness)) {
        CHECK(witness.sink_failures == 0 && witness.error_lines == 0);
    }
    weivel_c_conformance_witness_release(&witness);
}

/** The throwing listener's every call reaches the sink as a listener's failure, and nothing else does. */
static void witness_a_throwing_listener(const char *id) {
    weivel_c_conformance_witness witness = WEIVEL_INIT(weivel_c_conformance_witness);
    if (witnessed(id, &witness)) {
        CHECK(witness.listener_failures == 1 && witness.sink_failures == 1);
    }
    weivel_c_conformance_witness_release(&witness);
}

/**
 * A run of the host program: what reaches its log is the run's own telling of a refusal or a malformed answer the
 * vector judges, so only the record and the exit code are held to.
 */
static void witness_a_host_run(const char *id) {
    weivel_c_conformance_witness witness = WEIVEL_INIT(weivel_c_conformance_witness);
    witnessed(id, &witness);
    weivel_c_conformance_witness_release(&witness);
}

const layer_vector_test LAYER_VECTOR_TESTS[] = {
    {"consume/a-throwing-listener-does-not-silence-the-others", witness_a_throwing_listener},
    {"consume/a-refused-verify-quarantines-the-plugin", witness_alone},
    {"want/a-registration-at-the-deadline-loses", witness_alone},
    {"want/a-timed-want-arms-the-timer-at-its-deadline", witness_alone},
    {"want/a-settled-want-disarms-the-timer", witness_alone},
    {"want/a-registration-past-an-unfired-deadline-loses", witness_alone},
    {"lifecycle/an-awaited-want-does-not-hold-back-a-later-plugin", witness_alone},
    {"lifecycle/a-release-deactivates-then-releases-then-forgets", witness_alone},
    {"lifecycle/destroy-releases-a-plugin-whose-activate-is-in-flight", witness_alone},
    {"lifecycle/events-of-an-activate-wait-for-every-activate-of-the-plan", witness_alone},
    {"lifecycle/an-activate-that-settles-at-once-is-verified-before-the-next-starts", witness_alone},
    {"lifecycle/an-activate-refused-at-once-is-quarantined-before-the-next-starts", witness_alone},
    {"library/a-definition-is-the-providers-own-pointer", witness_alone},
    {"library/a-null-definition-fails-the-load", witness_alone},
    {"library/a-definition-above-its-size-fails-the-load", witness_alone},
    {"library/a-definition-below-its-size-fails-the-load", witness_alone},
    {"library/a-definition-at-its-size-loads", witness_alone},
    {"library/an-unload-revokes-every-holding-of-a-definition", witness_alone},
    {"library/a-binary-stays-open-while-a-holding-lives", witness_alone},
    {"library/a-binary-closes-once-every-definition-service-is-released", witness_alone},
    {"library/a-binary-with-no-holding-closes-at-the-unload", witness_alone},
    {"library/a-holding-ended-with-its-holder-closes-the-binary", witness_alone},
    {"library/a-held-bytes-answer-keeps-the-binary-open-past-the-last-holding", witness_alone},
    {"library/an-owner-hears-the-release-its-own-release-queued", witness_alone},
    {"library/a-release-event-after-its-owner-was-quarantined-reaches-no-one", witness_alone},
    {"library/a-forgotten-holder-ends-its-late-holding", witness_alone},
    {"library/a-declaration-of-neither-a-service-nor-a-contract-fails-the-load", witness_alone},
    {"description/a-checked-description-registers-the-providers-own-pointer", witness_alone},
    {"description/a-broken-count-description-fails-the-load", witness_alone},
    {"description/a-description-of-another-revision-fails-the-load", witness_alone},
    {"description/a-contracts-description-of-another-revision-fails-the-load", witness_alone},
    {"description/a-contract-in-another-list-fails-the-load", witness_alone},
    {"description/a-contract-the-declaration-lacks-fails-the-load", witness_alone},
    {"description/a-contract-the-text-lacks-fails-the-load", witness_alone},
    {"description/a-table-of-another-size-fails-the-load", witness_alone},
    {"description/a-table-without-a-text-fails-the-load", witness_alone},
    {"description/a-text-cut-off-fails-the-load", witness_alone},
    {"description/a-text-of-a-newer-form-fails-the-load", witness_alone},
    {"description/a-text-the-library-does-not-export-fails-the-load", witness_alone},
    {"description/a-table-function-the-library-does-not-export-fails-the-load", witness_alone},
    {"description/a-declaration-of-two-faults-is-refused-at-the-first", witness_alone},
    {"description/a-declaration-is-compared-before-its-tables", witness_alone},
    {"description/a-text-is-read-before-the-release-is-looked-up", witness_alone},
    {"description/two-contracts-answered-by-one-table-fail-the-load", witness_alone},
    {"description/a-library-publishing-only-contracts-loads-and-registers-nothing", witness_alone},
    {"description/a-definition-described-without-its-nested-description-fails-the-load", witness_alone},
    {"host/a-library-declaring-a-scope-service-id-makes-the-scope-unofferable", witness_a_host_run},
    {"host/a-library-declaring-a-standard-id-makes-the-scope-unofferable", witness_a_host_run},
    {"host/a-malformed-next-ends-the-run", witness_a_host_run},
    {"host/a-malformed-plan-loads-none-of-its-libraries", witness_a_host_run},
    {"host/a-method-of-a-service-no-plugin-registered-reaches-finished-as-a-failure", witness_a_host_run},
    {"host/a-method-run-whose-plugin-was-not-activated-reaches-finished-as-a-failure", witness_a_host_run},
    {"host/a-method-the-service-does-not-offer-reaches-finished-as-a-failure", witness_a_host_run},
    {"host/a-null-scope-service-list-beside-a-count-refuses-its-plugin", witness_a_host_run},
    {"host/a-plan-library-that-will-not-load-still-stops", witness_a_host_run},
    {"host/a-plan-naming-a-method-without-a-service-is-malformed", witness_a_host_run},
    {"host/a-plan-naming-a-service-without-a-method-is-malformed", witness_a_host_run},
    {"host/a-plan-naming-an-empty-service-is-malformed", witness_a_host_run},
    {"host/a-plugin-given-no-scope-service-cannot-resolve-it", witness_a_host_run},
    {"host/a-plugin-is-offered-no-scope-or-host-service", witness_a_host_run},
    {"host/a-plugin-reads-its-own-scoped-config", witness_a_host_run},
    {"host/a-plugin-without-a-scope-is-offered-nothing", witness_a_host_run},
    {"host/a-refused-scope-quarantines-that-plugin-alone", witness_a_host_run},
    {"host/a-refused-scope-withdraws-the-services-it-already-offered", witness_a_host_run},
    {"host/a-refused-start-calls-nothing-else", witness_a_host_run},
    {"host/a-refused-started-still-stops", witness_a_host_run},
    {"host/a-refused-tick-still-stops", witness_a_host_run},
    {"host/a-scope-leaving-its-list-empty-offers-the-four-alone", witness_a_host_run},
    {"host/a-scope-service-answers-its-own-plugin-after-another-scope-opened", witness_a_host_run},
    {"host/a-scope-service-answers-its-plugins-name", witness_a_host_run},
    {"host/a-scope-service-id-given-twice-refuses-its-plugin", witness_a_host_run},
    {"host/a-scope-service-under-a-null-id-refuses-its-plugin", witness_a_host_run},
    {"host/a-scope-service-under-a-standard-id-refuses-its-plugin", witness_a_host_run},
    {"host/a-scope-service-under-a-withheld-standard-id-refuses-its-plugin", witness_a_host_run},
    {"host/a-scope-service-under-an-empty-id-refuses-its-plugin", witness_a_host_run},
    {"host/a-scope-service-under-an-id-another-plugin-provides-refuses-its-plugin", witness_a_host_run},
    {"host/a-scope-service-whose-description-breaks-only-a-convention-refuses-its-plugin", witness_a_host_run},
    {"host/a-scope-service-whose-description-fails-the-check-refuses-its-plugin", witness_a_host_run},
    {"host/a-scope-service-with-a-null-definition-refuses-its-plugin", witness_a_host_run},
    {"host/a-scope-service-without-a-description-refuses-its-plugin", witness_a_host_run},
    {"host/a-service-another-plugin-provides-reaches-finished-as-a-failure", witness_a_host_run},
    {"host/a-stop-request-during-activation-waits-for-started", witness_a_host_run},
    {"host/a-stop-request-during-an-action-waits-for-finished", witness_a_host_run},
    {"host/a-stop-request-stops-cleanly-while-a-tick-waits", witness_a_host_run},
    {"host/a-throwing-action-reaches-finished-as-a-failure", witness_a_host_run},
    {"host/a-throwing-method-reaches-finished-as-a-failure", witness_a_host_run},
    {"host/an-action-answering-nothing-reaches-finished-as-none", witness_a_host_run},
    {"host/an-action-calls-a-method-of-a-service-its-plugin-provides", witness_a_host_run},
    {"host/an-action-named-alone-runs-the-entrys-action-beside-a-provided-service", witness_a_host_run},
    {"host/an-action-runs-and-its-result-reaches-finished", witness_a_host_run},
    {"host/an-activation-that-throws-is-told-as-failed", witness_a_host_run},
    {"host/an-unreadable-manifest-is-refused-and-the-rest-activate", witness_a_host_run},
    {"host/contract/a-capability-no-loaded-library-publishes-is-provided-unchecked", witness_a_host_run},
    {"host/contract/an-implementation-lacking-next-is-refused-at-provide", witness_a_host_run},
    {"host/contract/an-implementation-missing-an-operation-is-refused-at-provide", witness_a_host_run},
    {"host/contract/an-implementation-offering-every-operation-is-accepted", witness_a_host_run},
    {"host/contract/an-implementation-lacking-only-an-appended-operation-is-accepted", witness_a_host_run},
    {"host/supports/a-plugin-built-with-a-contract-nobody-offers-is-refused", witness_a_host_run},
    {"host/supports/a-plugin-built-with-a-later-revision-of-its-language-is-refused", witness_a_host_run},
    {"host/supports/a-plugin-built-with-the-revisions-offered-activates", witness_a_host_run},
    {"host/supports/a-plugin-needing-a-later-revision-of-a-scope-service-is-refused", witness_a_host_run},
    {"host/supports/a-plugin-needing-a-later-revision-of-its-further-service-is-refused", witness_a_host_run},
    {"host/supports/an-optional-service-at-an-earlier-revision-is-absent", witness_a_host_run},
    {"host/supports/an-optional-service-nobody-offers-is-absent", witness_a_host_run},
    {"host/supports/a-plugin-needing-a-host-only-service-is-refused", witness_a_host_run},
    {"host/supports/a-host-only-service-is-absent-for-a-plugin-wishing-for-it", witness_a_host_run},
    {"host/supports/a-host-only-service-loads-after-a-library-serving-plugins-its-id", witness_a_host_run},
    {"host/supports/a-host-only-service-loads-before-a-library-serving-plugins-its-id", witness_a_host_run},
    {"host/supports/a-plugin-before-a-provider-that-lacks-its-own-need-is-refused", witness_a_host_run},
    {"host/supports/a-plugin-after-a-provider-that-lacks-its-own-need-is-refused", witness_a_host_run},
    {"host/supports/a-plugin-listed-twice-still-provides-what-another-needs", witness_a_host_run},
    {"host/a-scope-service-under-an-id-a-later-plugin-provides-refuses-its-plugin", witness_a_host_run},
    {"host/a-plugin-providing-a-foreign-id-is-refused-and-costs-no-other-its-scope", witness_a_host_run},
    {"host/supports/a-plugin-needing-a-service-nobody-offers-is-refused", witness_a_host_run},
    {"host/supports/a-plugin-needing-a-service-offered-only-under-its-next-contract-is-refused", witness_a_host_run},
    {"host/supports/a-plugin-needing-a-service-a-later-plugin-provides-activates", witness_a_host_run},
    {"host/supports/a-plugin-needing-a-later-revision-of-another-plugins-service-is-refused", witness_a_host_run},
    {"host/supports/a-plugin-needing-a-service-of-a-refused-plugin-is-refused", witness_a_host_run},
    {"host/supports/a-plugin-needing-a-later-revision-of-a-librarys-service-is-refused", witness_a_host_run},
    {"host/supports/a-plugin-needing-a-later-revision-of-its-events-is-refused", witness_a_host_run},
    {"host/supports/a-plugin-wishing-for-a-later-revision-of-a-librarys-service-runs-without-it", witness_a_host_run},
    {"host/supports/a-plugin-wishing-for-a-later-revision-of-its-events-runs-without-them", witness_a_host_run},
    {"host/supports/a-scope-service-stating-no-revision-refuses-the-plugin", witness_a_host_run},
    {"host/contract/an-implementation-offering-more-than-the-contract-is-accepted", witness_a_host_run},
    {"host/contract/the-first-missing-operation-the-description-lists-is-named", witness_a_host_run},
    {"host/events/a-full-queue-drops-its-oldest-and-the-next-event-counts-them", witness_a_host_run},
    {"host/events/a-library-declaring-weivel-events-is-withheld-and-the-bus-answers", witness_a_host_run},
    {"host/events/a-payload-is-heard-as-json", witness_a_host_run},
    {"host/events/a-plugin-declaring-no-events-is-offered-none", witness_a_host_run},
    {"host/events/a-plugin-whose-activation-fails-hears-nothing", witness_a_host_run},
    {"host/events/a-released-subscription-hears-nothing-more", witness_a_host_run},
    {"host/events/a-scope-answering-weivel-events-refuses-its-plugin", witness_a_host_run},
    {"host/events/a-subscriber-activated-after-the-publish-hears-nothing", witness_a_host_run},
    {"host/events/an-action-is-followed-by-one-delivery", witness_a_host_run},
    {"host/events/an-event-a-listener-publishes-is-heard-on-a-later-delivery", witness_a_host_run},
    {"host/events/an-event-an-action-publishes-is-heard-before-finished", witness_a_host_run},
    {"host/events/an-event-is-heard-once-the-activation-that-published-it-ended", witness_a_host_run},
    {"host/events/an-event-reaches-a-subscriber-with-its-publisher", witness_a_host_run},
    {"host/events/an-undeclared-publish-and-subscribe-are-refused-and-the-run-goes-on", witness_a_host_run},
    {"host/events/listeners-publishing-to-each-other-do-not-hold-back-a-tick", witness_a_host_run},
    {"host/events/one-publishers-events-are-heard-in-the-order-published", witness_a_host_run},
    {"host/start-hands-its-arguments-and-activates-the-plan-in-order", witness_a_host_run},
    {"host/stop-answers-the-exit-code", witness_a_host_run},
    {"host/tick-is-called-at-each-time-it-answered", witness_a_host_run},
    {"host/two-plugins-given-one-id-each-hear-their-own-name", witness_a_host_run},
    {"host/wire/a-cancel-reaches-a-blocking-call-in-flight", witness_a_host_run},
    {"host/wire/a-dropped-connection-cancels-the-wait-it-serves", witness_a_host_run},
    {"host/wire/a-dropped-connection-releases-its-handles", witness_a_host_run},
    {"host/wire/a-mirror-provider-answers", witness_a_host_run},
    {"host/wire/a-stream-is-read-to-its-end", witness_a_host_run},
    {"host/wire/a-wrong-secret-imports-nothing", witness_a_host_run},
    {"host/wire/the-provider-closing-fails-a-pending-call-and-withdraws-the-mirror", witness_a_host_run}};

const uint32_t LAYER_VECTOR_TEST_COUNT = sizeof LAYER_VECTOR_TESTS / sizeof LAYER_VECTOR_TESTS[0];

int run_layer_vector_tests(void) {
    uint32_t index;
    for (index = 0; index < LAYER_VECTOR_TEST_COUNT; index++) {
        int failures_before = check_failures;
        LAYER_VECTOR_TESTS[index].run(LAYER_VECTOR_TESTS[index].id);
        printf("%s %s\n", check_failures == failures_before ? "witnessed" : "FAILED", LAYER_VECTOR_TESTS[index].id);
    }
    return check_summary("conformance layer vectors");
}
