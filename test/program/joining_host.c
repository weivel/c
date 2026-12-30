#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "joining_host.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <time.h>
#endif

#include <weivel/c/context.h>
#include <weivel/c/host/entry.h>
#include <weivel/events.h>

#define HELD_SERVICE "beta:held"

static joining_shared shared;
static weivel_c_context *plugin_context;
static uint32_t hold_millis;

/** 1 while a call of the program runs, and the thread `start` came on. */
static int in_a_call;
#if defined(_WIN32)
static DWORD run_thread;
#else
static pthread_t run_thread;
#endif

static int64_t now_millis(void) {
#if defined(_WIN32)
    LARGE_INTEGER frequency;
    LARGE_INTEGER counted;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counted);
    return counted.QuadPart * 1000 / frequency.QuadPart;
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
#endif
}

static void pause_millis(uint32_t millis) {
#if defined(_WIN32)
    Sleep(millis);
#else
    struct timespec wait;
    wait.tv_sec = (time_t)(millis / 1000);
    wait.tv_nsec = (long)(millis % 1000) * 1000000L;
    nanosleep(&wait, NULL);
#endif
}

static int is_on_the_runs_thread(void) {
#if defined(_WIN32)
    return run_thread == GetCurrentThreadId();
#else
    return pthread_equal(run_thread, pthread_self()) != 0;
#endif
}

/** Notes a call as begun, and one made where the contract has none. Leaves the lock held. */
static void begins_call(int in_its_place) {
    lock_test_mutex(&shared.lock);
    shared.misplaced_calls += in_a_call || !is_on_the_runs_thread() || !in_its_place;
    in_a_call = 1;
}

/** Under the lock, which it gives back. */
static void ends_call(void) {
    in_a_call = 0;
    unlock_test_mutex(&shared.lock);
}

static void plans_an_import(weivel_standard_host_plan *plan, const char *endpoint) {
    static weivel_standard_host_import imports[2];
    weivel_standard_host_import *import = &imports[plan->import_count++];
    import->endpoint = endpoint;
    import->secret = (const uint8_t *)"the-crossing-test-secret-of-thirty-two-bytes";
    import->secret_length = strlen("the-crossing-test-secret-of-thirty-two-bytes");
    plan->imports = imports;
}

static weivel_status start(void *context, const char *const *arguments, size_t argument_count,
                           weivel_standard_host_plan *plan, weivel_standard_service_refusal *refusal) {
    static weivel_standard_host_library library;
    static weivel_standard_host_plugin plugin;
    (void)context;
    (void)arguments;
    (void)argument_count;
    (void)refusal;
#if defined(_WIN32)
    run_thread = GetCurrentThreadId();
#else
    run_thread = pthread_self();
#endif
    begins_call(1);
    library.binary = shared.library;
    library.declaration = shared.declaration;
    plugin.directory = shared.plugin_directory;
    plugin.manifest = shared.manifest;
    plugin.entry = shared.entry;
    plan->mode = WEIVEL_STANDARD_HOST_SERVE;
    plan->libraries = &library;
    plan->library_count = 1;
    plan->plugins = &plugin;
    plan->plugin_count = 1;
    plan->event_queue_capacity = 16;
    if (shared.planned_import[0] != '\0') {
        plans_an_import(plan, shared.planned_import);
    }
    if (shared.second_planned_import[0] != '\0') {
        plans_an_import(plan, shared.second_planned_import);
    }
    ends_call();
    return WEIVEL_STATUS_OK;
}

static weivel_status started(void *context, const weivel_standard_host_outcome *outcomes, size_t outcome_count,
                             weivel_standard_service_refusal *refusal) {
    size_t at;
    (void)context;
    (void)refusal;
    begins_call(!shared.started && !shared.stopped);
    for (at = 0; at < outcome_count; at++) {
        if (outcomes[at].state != WEIVEL_STANDARD_HOST_ACTIVATED) {
            fprintf(stderr, "%s: %s\n", outcomes[at].manifest, outcomes[at].detail);
            shared.misplaced_calls++;
        }
    }
    shared.started = 1;
    shared.started_at = now_millis();
    ends_call();
    return WEIVEL_STATUS_OK;
}

/** The queued joins as one answer, which holds copies of their texts; NULL for none. */
typedef struct joining_answer {
    joining_queued queued[JOINING_MOST_QUEUED];
    weivel_standard_host_join joins[JOINING_MOST_QUEUED];
} joining_answer;

static void answers_joins(weivel_standard_host_next *next) {
    joining_answer *answer;
    size_t at;
    if (shared.answers_no_array) {
        next->join_count = 1;
        return;
    }
    if (shared.queued_count == 0) {
        return;
    }
    if (shared.as_joins_are_answered != NULL) {
        shared.as_joins_are_answered();
    }
    answer = calloc(1, sizeof *answer);
    if (answer == NULL) {
        abort();
    }
    memcpy(answer->queued, shared.queued, shared.queued_count * sizeof *shared.queued);
    for (at = 0; at < shared.queued_count; at++) {
        const joining_queued *queued = &answer->queued[at];
        answer->joins[at].id = queued->id;
        answer->joins[at].endpoint = queued->without == 1 ? NULL : queued->endpoint;
        answer->joins[at].secret = queued->without == 2 ? NULL : (const uint8_t *)queued->secret;
        answer->joins[at].secret_length = queued->secret_length;
    }
    next->joins = answer->joins;
    next->join_count = shared.queued_count;
    next->storage = answer;
    shared.queued_count = 0;
}

static weivel_status tick(void *context, int64_t now, weivel_standard_host_next *next,
                          weivel_standard_service_refusal *refusal) {
    int64_t read = now_millis();
    (void)context;
    (void)refusal;
    begins_call(shared.started && !shared.stopped);
    if (shared.ticks > 0 && read - shared.last_tick_at > shared.longest_tick_gap) {
        shared.longest_tick_gap = read - shared.last_tick_at;
    }
    shared.last_tick_at = read;
    shared.ticks++;
    next->has_next = shared.tick_every > 0;
    next->next = now + shared.tick_every;
    answers_joins(next);
    ends_call();
    return WEIVEL_STATUS_OK;
}

static void copies_capabilities(joining_told *told, const weivel_standard_host_joined *change) {
    size_t at;
    for (at = 0; at < change->capability_count; at++) {
        size_t used = strlen(told->capabilities);
        snprintf(told->capabilities + used, sizeof told->capabilities - used, "%s%s", at == 0 ? "" : ",",
                 change->capabilities[at]);
    }
}

/** Queues the join of the next id at `rejoins_at`. Under the lock. */
static void rejoins(uint64_t ended) {
    joining_queued *queued = &shared.queued[shared.queued_count++];
    memset(queued, 0, sizeof *queued);
    queued->id = ended + 1;
    snprintf(queued->endpoint, sizeof queued->endpoint, "%s", shared.rejoins_at);
    snprintf(queued->secret, sizeof queued->secret, "the-crossing-test-secret-of-thirty-two-bytes");
    queued->secret_length = strlen(queued->secret);
    shared.rejoins_left--;
}

static weivel_status joined(void *context, const weivel_standard_host_joined *change,
                            weivel_standard_service_refusal *refusal) {
    joining_told *told;
    weivel_status answered;
    (void)context;
    begins_call(shared.started && !shared.stopped && shared.told_count < JOINING_MOST_TOLD);
    told = &shared.told[shared.told_count < JOINING_MOST_TOLD ? shared.told_count++ : JOINING_MOST_TOLD - 1];
    memset(told, 0, sizeof *told);
    told->id = change->id;
    told->state = change->state;
    told->why = change->why;
    told->was_listed = change->was_listed;
    told->at = now_millis();
    told->ticks_before = shared.ticks;
    copies_capabilities(told, change);
    snprintf(told->detail, sizeof told->detail, "%s", change->detail == NULL ? "" : change->detail);
    if (change->state == WEIVEL_STANDARD_HOST_JOIN_ENDED && shared.rejoins_left > 0) {
        rejoins(change->id);
    }
    answered = shared.refuses_at == change->state ? WEIVEL_STATUS_REFUSED : WEIVEL_STATUS_OK;
    if (answered == WEIVEL_STATUS_REFUSED && refusal != NULL) {
        refusal->detail = "the test's provider will not run on";
    }
    ends_call();
    if (shared.as_a_state_is_told != NULL) {
        shared.as_a_state_is_told(change->id, change->state);
    }
    return answered;
}

static weivel_status finished(void *context, const struct weivel_standard_value *result, const char *failure,
                              weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)result;
    (void)failure;
    (void)refusal;
    begins_call(0);
    ends_call();
    return WEIVEL_STATUS_OK;
}

static weivel_status stop(void *context, uint32_t *exit_code, weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)refusal;
    begins_call(!shared.stopped);
    shared.stopped = 1;
    *exit_code = 0;
    ends_call();
    return WEIVEL_STATUS_OK;
}

static void release_plan(void *context, weivel_standard_host_plan *plan) {
    (void)context;
    plan->libraries = NULL;
    plan->plugins = NULL;
}

static void release_next(void *context, weivel_standard_host_next *next) {
    (void)context;
    free(next->storage);
    next->storage = NULL;
    next->joins = NULL;
    next->join_count = 0;
}

static void release_refusal(void *context, weivel_standard_service_refusal *refusal) {
    (void)context;
    refusal->detail = NULL;
}

static weivel_standard_host host = {
    .size = (uint32_t)sizeof(weivel_standard_host),
    .start = start,
    .started = started,
    .tick = tick,
    .finished = finished,
    .stop = stop,
    .release_plan = release_plan,
    .release_next = release_next,
    .release_refusal = release_refusal,
    .joined = joined,
};

const void *joining_host_definition(void) {
    host.joined = shared.serves_no_joined ? NULL : joined;
    return &host;
}

static const stub_host_relay *relay(void) {
    weivel_c_implementations list = WEIVEL_INIT(weivel_c_implementations);
    const stub_host_relay *first = NULL;
    if (weivel_c_context_all_capabilities(plugin_context, "stub-host.relay", &list, NULL) == WEIVEL_C_STATUS_OK) {
        first = list.count == 0 ? NULL : list.items[0];
        weivel_c_implementations_release(&list);
    }
    return first;
}

static weivel_c_status hears_the_relay(void *data, const weivel_c_capability_change *change) {
    size_t used;
    (void)data;
    lock_test_mutex(&shared.lock);
    used = strlen(shared.watched);
    snprintf(shared.watched + used, sizeof shared.watched - used, "%s",
             change->change == WEIVEL_CAPABILITY_WITHDRAWN ? "-" : "+");
    unlock_test_mutex(&shared.lock);
    return WEIVEL_C_STATUS_OK;
}

static weivel_c_status holds(void *data, const weivel_c_service_change *change) {
    (void)data;
    if (change->change == WEIVEL_CHANGE_REGISTERED) {
        lock_test_mutex(&shared.lock);
        shared.held = 1;
        unlock_test_mutex(&shared.lock);
        pause_millis(hold_millis);
        lock_test_mutex(&shared.lock);
        shared.held = 0;
        unlock_test_mutex(&shared.lock);
    }
    return WEIVEL_C_STATUS_OK;
}

static void holds_the_dispatch(uint32_t millis) {
    static int service;
    weivel_handle registered = 0;
    hold_millis = millis;
    if (weivel_c_context_register_service(plugin_context, HELD_SERVICE, &service, NULL, &registered, NULL) ==
        WEIVEL_C_STATUS_OK) {
        weivel_c_context_unregister_service(plugin_context, registered, NULL);
    }
}

static const weivel_standard_events *events_offered(void) {
    void *events = NULL;
    weivel_c_context_get_service(plugin_context, weivel_standard_service_events(), &events, NULL);
    return events;
}

/** Publishes the event this hears, so each delivery leaves one waiting for the next. */
static weivel_status hears_itself(void *context, const weivel_standard_event *event) {
    const weivel_standard_events *events = context;
    return events->publish(events->context, event->topic, &event->payload, NULL);
}

static int publishes_without_end(void) {
    const weivel_standard_events *events = events_offered();
    weivel_standard_event_listener listener = WEIVEL_INIT(weivel_standard_event_listener);
    weivel_standard_event_subscription *subscription = NULL;
    weivel_standard_value nothing;
    memset(&nothing, 0, sizeof nothing);
    listener.context = (void *)events;
    listener.hear = hears_itself;
    return events != NULL &&
           events->subscribe(events->context, "beta.again", &listener, &subscription, NULL) == WEIVEL_STATUS_OK &&
           events->publish(events->context, "beta.again", &nothing, NULL) == WEIVEL_STATUS_OK;
}

static uint32_t activate(void *data, weivel_c_context *context, weivel_c_completion *completion, const char **reason) {
    weivel_c_capability_watcher relays;
    weivel_c_service_watcher held;
    (void)data;
    (void)completion;
    plugin_context = context;
    *reason = "the watches or the events could not be made";
    relays.hear = hears_the_relay;
    relays.data = NULL;
    held.hear = holds;
    held.data = NULL;
    return weivel_c_context_watch_capability(context, "stub-host.relay", &relays, NULL, NULL) == WEIVEL_C_STATUS_OK &&
                   weivel_c_context_watch_service(context, HELD_SERVICE, &held, NULL, NULL) == WEIVEL_C_STATUS_OK &&
                   (!shared.publishes_without_end || publishes_without_end())
               ? WEIVEL_C_ENTRY_DONE
               : WEIVEL_C_ENTRY_FAILED;
}

JOINING_HOST_API weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry) {
    entry->activate = activate;
    return WEIVEL_C_STATUS_OK;
}

joining_shared *joining_host_shared(void) {
    shared.relay = relay;
    shared.holds_the_dispatch = holds_the_dispatch;
    return &shared;
}
