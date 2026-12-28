/**
 * @file
 * The C plugin's relay: the implementation of `stub-host.relay` an exporting plugin provides, and the steps an
 * importing plugin calls it through, each as the kit's docs/vectors/layer/host.md states.
 *
 * @implNote MSVC calls the standard `snprintf` family unsafe unless told not to before any header is read, and strict
 * C11 declares `clock_gettime` and `nanosleep` only with _POSIX_C_SOURCE.
 */

#define _CRT_SECURE_NO_WARNINGS
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "host_plugin_relay.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#endif

#include <weivel/services.h>

#include "stub_host_relay.h"

#define RELAY_CAPABILITY "stub-host.relay"
#define RELAY_LINE 512
#define WAIT_BOUND_MILLIS 10000
#define POLL_MILLIS 10
#define MOST_WAITS 32
#define MOST_RUNS 64
#define REFUSAL_FIX "do as the kit's docs/vectors/layer/host.md says of stub-host.relay"

struct stub_host_relay_run {
    uint64_t from;
    uint64_t to;
    uint64_t next;
};

/** One wait in flight, which a cancel of its ticket ends. */
typedef struct waiting {
    uint64_t ticket;
    int in_flight;
    int cancelled;
} waiting;

static weivel_c_context *relay_context;
static char relay_name[RELAY_LINE];
static relay_log write_line;

#if defined(_WIN32)
static SRWLOCK lock = SRWLOCK_INIT;
static CONDITION_VARIABLE woken = CONDITION_VARIABLE_INIT;
#else
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t woken = PTHREAD_COND_INITIALIZER;
#endif

/** Guarded by `lock`, as `waits` and `runs`. */
static int stopping;
static waiting waits[MOST_WAITS];
/** Every run `count` answered and `release_run` has not freed, so a second release of one is seen, never followed. */
static stub_host_relay_run *runs[MOST_RUNS];
/** How many calls reached the relay after its plugin was deactivated, which a consumer heeding the stop makes none of.
 */
static unsigned calls_after_stop;

/**
 * Writes a format into a buffer, cut short when it does not fit.
 *
 * @implNote Every text the relay writes is cut short on purpose when it is long, which an optimised gcc warns of for a
 * bounded call it can see into, so the call goes through a list it cannot, as host_plugin.c's write_bounded does.
 */
static void write_bounded(char *to, size_t capacity, const char *format, ...) {
    va_list listed;
    va_start(listed, format);
    vsnprintf(to, capacity, format, listed);
    va_end(listed);
}

static void take_lock(void) {
#if defined(_WIN32)
    AcquireSRWLockExclusive(&lock);
#else
    pthread_mutex_lock(&lock);
#endif
}

static void give_lock(void) {
#if defined(_WIN32)
    ReleaseSRWLockExclusive(&lock);
#else
    pthread_mutex_unlock(&lock);
#endif
}

static void wake_every_wait(void) {
#if defined(_WIN32)
    WakeAllConditionVariable(&woken);
#else
    pthread_cond_broadcast(&woken);
#endif
}

static unsigned long long now_millis(void) {
#if defined(_WIN32)
    return (unsigned long long)GetTickCount64();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (unsigned long long)now.tv_sec * 1000ULL + (unsigned long long)now.tv_nsec / 1000000ULL;
#endif
}

/** Under the lock: waits until woken or `millis` passed. */
static void wait_woken(unsigned long long millis) {
#if defined(_WIN32)
    SleepConditionVariableSRW(&woken, &lock, (DWORD)millis, 0);
#else
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec += (time_t)(millis / 1000);
    deadline.tv_nsec += (long)(millis % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    pthread_cond_timedwait(&woken, &lock, &deadline);
#endif
}

static void sleep_for(unsigned millis) {
#if defined(_WIN32)
    Sleep(millis);
#else
    struct timespec wait;
    wait.tv_sec = (time_t)(millis / 1000);
    wait.tv_nsec = (long)(millis % 1000) * 1000000L;
    nanosleep(&wait, NULL);
#endif
}

/** Counts a call that reached the relay after its plugin was deactivated. */
static void notes_a_call(void) {
    take_lock();
    calls_after_stop += stopping ? 1u : 0u;
    give_lock();
}

unsigned relay_calls_after_stop(void) {
    unsigned counted;
    take_lock();
    counted = calls_after_stop;
    give_lock();
    return counted;
}

static int log_number(const char *format, unsigned long long value) {
    char line[RELAY_LINE];
    write_bounded(line, sizeof line, format, value);
    return write_line(line);
}

static weivel_status refuse(weivel_standard_service_refusal *refusal, const char *detail) {
    size_t detail_length = strlen(detail) + 1;
    char *storage;
    if (refusal == NULL) {
        return WEIVEL_STATUS_REFUSED;
    }
    storage = malloc(detail_length + sizeof REFUSAL_FIX);
    if (storage == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    memcpy(storage, detail, detail_length);
    memcpy(storage + detail_length, REFUSAL_FIX, sizeof REFUSAL_FIX);
    refusal->detail = storage;
    refusal->fix = storage + detail_length;
    refusal->storage = storage;
    return WEIVEL_STATUS_REFUSED;
}

static void release_refusal(void *context, weivel_standard_service_refusal *refusal) {
    (void)context;
    notes_a_call();
    if (refusal != NULL) {
        free(refusal->storage);
        refusal->detail = NULL;
        refusal->fix = NULL;
        refusal->storage = NULL;
    }
}

static weivel_status greet(void *context, const char *name, stub_host_relay_greeting *greeting,
                           weivel_standard_service_refusal *refusal) {
    char detail[RELAY_LINE];
    size_t length;
    char *text;
    (void)context;
    notes_a_call();
    if (name == NULL || greeting == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (name[0] == '\0') {
        write_bounded(detail, sizeof detail, "%s greets no one nameless", relay_name);
        return refuse(refusal, detail);
    }
    length = strlen(name) + strlen(relay_name) + sizeof "hello  from ";
    text = malloc(length);
    if (text == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    write_bounded(text, length, "hello %s from %s", name, relay_name);
    greeting->text = text;
    greeting->storage = text;
    return WEIVEL_STATUS_OK;
}

static void release_greeting(void *context, stub_host_relay_greeting *greeting) {
    (void)context;
    notes_a_call();
    if (greeting != NULL) {
        free(greeting->storage);
        greeting->text = NULL;
        greeting->storage = NULL;
    }
}

static int keeps_run(stub_host_relay_run *run) {
    size_t at;
    int kept = 0;
    take_lock();
    for (at = 0; at < MOST_RUNS && !kept; at++) {
        if (runs[at] == NULL) {
            runs[at] = run;
            kept = 1;
        }
    }
    give_lock();
    return kept;
}

static int forgets_run(const stub_host_relay_run *run) {
    size_t at;
    int held = 0;
    take_lock();
    for (at = 0; at < MOST_RUNS && !held; at++) {
        if (runs[at] == run) {
            runs[at] = NULL;
            held = 1;
        }
    }
    give_lock();
    return held;
}

static weivel_status count(void *context, uint64_t from, uint64_t to, stub_host_relay_run **run,
                           weivel_standard_service_refusal *refusal) {
    stub_host_relay_run *made;
    (void)context;
    (void)refusal;
    notes_a_call();
    if (run == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    made = malloc(sizeof *made);
    if (made == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    made->from = from;
    made->to = to;
    made->next = from;
    if (!keeps_run(made)) {
        free(made);
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    *run = made;
    return WEIVEL_STATUS_OK;
}

static weivel_status next(void *context, stub_host_relay_run *run, uint64_t *value, uint32_t *ended) {
    (void)context;
    notes_a_call();
    if (run == NULL || value == NULL || ended == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    *ended = run->next >= run->to;
    *value = *ended ? 0 : run->next++;
    return WEIVEL_STATUS_OK;
}

static void release_run(void *context, stub_host_relay_run *run) {
    char line[RELAY_LINE];
    (void)context;
    notes_a_call();
    if (run == NULL) {
        return;
    }
    if (!forgets_run(run)) {
        write_line("released a run it does not hold");
        return;
    }
    write_bounded(line, sizeof line, "released run %llu %llu", (unsigned long long)run->from,
                  (unsigned long long)run->to);
    write_line(line);
    free(run);
}

/**
 * Refuses a wait its plugin's deactivate ended with texts the relay never frees, since a consumer heeding the stop
 * releases nothing of a stopped provider, and anything allocated now would be left to no one.
 */
static weivel_status refuses_as_it_stops(weivel_standard_service_refusal *refusal) {
    if (refusal != NULL) {
        refusal->detail = "the provider stopped";
        refusal->fix = REFUSAL_FIX;
        refusal->storage = NULL;
    }
    return WEIVEL_STATUS_REFUSED;
}

/** What ends every wait as never cancelled once it holds for `waits_end_on`; NULL for nothing. */
static int (*waits_end_when)(const char *argument);
static char waits_end_on[RELAY_LINE];
static int waits_linger;

void relay_end_waits_when(int (*holds)(const char *argument), const char *argument) {
    waits_end_when = holds;
    write_bounded(waits_end_on, sizeof waits_end_on, "%s", argument);
}

void relay_keep_waits_until(int (*holds)(const char *argument), const char *argument) {
    relay_end_waits_when(holds, argument);
    waits_linger = 1;
}

static int waits_ended(void) {
    return waits_end_when != NULL && waits_end_when(waits_end_on);
}

/** How a wait ended. */
typedef enum wait_end { WAIT_CANCELLED, WAIT_STOPPED, WAIT_UNCANCELLED } wait_end;

/** Under the lock: waits on `slot` until a cancel, the plugin's stop or the bound ends it. */
static wait_end waits_out(waiting *slot) {
    unsigned long long deadline = now_millis() + WAIT_BOUND_MILLIS;
    while (!slot->cancelled && !stopping && !waits_ended() && now_millis() < deadline) {
        unsigned long long left = deadline - now_millis();
        wait_woken(waits_end_when != NULL && left > POLL_MILLIS ? POLL_MILLIS : left);
    }
    return slot->cancelled ? WAIT_CANCELLED : stopping ? WAIT_STOPPED : WAIT_UNCANCELLED;
}

static void lingers(void) {
    unsigned long long deadline = now_millis() + WAIT_BOUND_MILLIS;
    while (waits_linger && !waits_ended() && now_millis() < deadline) {
        sleep_for(POLL_MILLIS);
    }
}

/** Waits until a cancel of `ticket`, logging `waiting <ticket>` before it is in flight, so no cancel precedes it. */
static weivel_status wait_for_ticket(void *context, uint64_t ticket, weivel_standard_service_refusal *refusal) {
    char detail[RELAY_LINE];
    waiting *slot = NULL;
    wait_end end;
    size_t at;
    (void)context;
    notes_a_call();
    log_number("waiting %llu", (unsigned long long)ticket);
    take_lock();
    for (at = 0; at < MOST_WAITS && slot == NULL; at++) {
        if (!waits[at].in_flight) {
            slot = &waits[at];
        }
    }
    if (slot == NULL) {
        give_lock();
        return refuse(refusal, "the relay waits on no more tickets at once");
    }
    slot->ticket = ticket;
    slot->in_flight = 1;
    slot->cancelled = 0;
    end = waits_out(slot);
    slot->in_flight = 0;
    give_lock();
    lingers();
    if (end == WAIT_STOPPED) {
        return refuses_as_it_stops(refusal);
    }
    if (end == WAIT_CANCELLED) {
        write_bounded(detail, sizeof detail, "ticket %llu was cancelled", (unsigned long long)ticket);
    } else {
        write_bounded(detail, sizeof detail, "ticket %llu was never cancelled", (unsigned long long)ticket);
    }
    return refuse(refusal, detail);
}

static weivel_status cancel(void *context, uint64_t ticket, uint32_t *cancelled) {
    size_t at;
    int reached = 0;
    (void)context;
    notes_a_call();
    if (cancelled == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    take_lock();
    for (at = 0; at < MOST_WAITS && !reached; at++) {
        if (waits[at].in_flight && !waits[at].cancelled && waits[at].ticket == ticket) {
            waits[at].cancelled = 1;
            reached = 1;
        }
    }
    wake_every_wait();
    give_lock();
    *cancelled = (uint32_t)reached;
    if (reached) {
        log_number("cancelled %llu", (unsigned long long)ticket);
    }
    return WEIVEL_STATUS_OK;
}

static stub_host_relay relay_definition = {
    sizeof(stub_host_relay), NULL, greet, count, next, wait_for_ticket, cancel, release_greeting, release_run, release_refusal};

void relay_bind(weivel_c_context *context, const char *plugin_name, relay_log log) {
    relay_context = context;
    write_bounded(relay_name, sizeof relay_name, "%s", plugin_name);
    write_line = log;
}

int relay_provide_as(const char *capability) {
    return weivel_c_context_provide_capability(relay_context, capability, &relay_definition, NULL, NULL) ==
           WEIVEL_C_STATUS_OK;
}

int relay_provide(void) {
    return weivel_c_context_provide_capability(relay_context, RELAY_CAPABILITY, &relay_definition, NULL, NULL) ==
           WEIVEL_C_STATUS_OK;
}

/** The greeting of a relay without `release_greeting`, which answers only what needs no release. */
static weivel_status greets_needing_no_release(void *context, const char *name, stub_host_relay_greeting *greeting,
                                              weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)name;
    (void)refusal;
    notes_a_call();
    if (greeting == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    greeting->text = "hello from a relay cut short";
    greeting->storage = NULL;
    return WEIVEL_STATUS_OK;
}

static weivel_status wait_past_its_size(void *context, uint64_t ticket, weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)ticket;
    (void)refusal;
    write_line("wait called past the size");
    return WEIVEL_STATUS_OK;
}

static weivel_status cancel_past_its_size(void *context, uint64_t ticket, uint32_t *cancelled) {
    (void)context;
    (void)ticket;
    (void)cancelled;
    write_line("cancel called past the size");
    return WEIVEL_STATUS_OK;
}

static void release_greeting_past_its_size(void *context, stub_host_relay_greeting *greeting) {
    (void)context;
    (void)greeting;
    write_line("release_greeting called past the size");
}

static void release_run_past_its_size(void *context, stub_host_relay_run *run) {
    (void)context;
    (void)run;
    write_line("release_run called past the size");
}

static void release_refusal_past_its_size(void *context, weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)refusal;
    write_line("release_refusal called past the size");
}

static const stub_host_relay *relay_reached(void);

/** Waits through the relay another plugin provides, and answers what that call answered. */
static weivel_status waits_through_another(void *context, uint64_t ticket, weivel_standard_service_refusal *refusal) {
    const stub_host_relay *relay = relay_reached();
    (void)context;
    return relay == NULL ? refuse(refusal, "no other relay is reached") : relay->wait(relay->context, ticket, refusal);
}

static stub_host_relay passing_on = {
    sizeof(stub_host_relay), NULL, greet, count, next, waits_through_another, cancel, release_greeting, release_run,
    release_refusal};

int relay_provide_passing_on(void) {
    return weivel_c_context_provide_capability(relay_context, RELAY_CAPABILITY, &passing_on, NULL, NULL) ==
           WEIVEL_C_STATUS_OK;
}

/**
 * Provides the relay as a provider built against an earlier shape would, its `size` ending before `wait`; every
 * operation past it writes that it was called, which no consumer reading the size does.
 */
static stub_host_relay cut_short = {(uint32_t)offsetof(stub_host_relay, wait),
                                    NULL,
                                    greets_needing_no_release,
                                    count,
                                    next,
                                    wait_past_its_size,
                                    cancel_past_its_size,
                                    release_greeting_past_its_size,
                                    release_run_past_its_size,
                                    release_refusal_past_its_size};

int relay_provide_cut_short(void) {
    return weivel_c_context_provide_capability(relay_context, RELAY_CAPABILITY, &cut_short, NULL, NULL) ==
           WEIVEL_C_STATUS_OK;
}

void relay_stop(void) {
    take_lock();
    stopping = 1;
    wake_every_wait();
    give_lock();
}

/** The first verified implementation of the relay the plugin reaches that is not its own passing on, or NULL. */
static const stub_host_relay *relay_reached(void) {
    weivel_c_implementations list = WEIVEL_INIT(weivel_c_implementations);
    const stub_host_relay *relay = NULL;
    size_t at;
    if (weivel_c_context_all_capabilities(relay_context, RELAY_CAPABILITY, &list, NULL) == WEIVEL_C_STATUS_OK) {
        for (at = 0; at < list.count && relay == NULL; at++) {
            relay = list.items[at] == (const void *)&passing_on ? NULL : list.items[at];
        }
    }
    weivel_c_implementations_release(&list);
    return relay;
}

static int greet_step(const stub_host_relay *relay, const char *name) {
    stub_host_relay_greeting greeting = WEIVEL_INIT(stub_host_relay_greeting);
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    char line[RELAY_LINE * 2];
    weivel_status status = relay->greet(relay->context, name, &greeting, &refusal);
    if (status == WEIVEL_STATUS_OK) {
        write_bounded(line, sizeof line, "greeted %s", greeting.text == NULL ? "(nothing)" : greeting.text);
        relay->release_greeting(relay->context, &greeting);
    } else if (status == WEIVEL_STATUS_REFUSED) {
        write_bounded(line, sizeof line, "refused greet %s", refusal.detail == NULL ? "(no detail)" : refusal.detail);
        relay->release_refusal(relay->context, &refusal);
    } else {
        write_bounded(line, sizeof line, "greet status-%u", (unsigned)status);
    }
    return write_line(line);
}

/** Reads a run of counts `from to read`, `read` how many to read, -1 for every one, and releases it once ended. */
static int count_step(const stub_host_relay *relay, const char *text) {
    stub_host_relay_run *run = NULL;
    char line[RELAY_LINE];
    unsigned long long from = 0;
    unsigned long long to = 0;
    long long read = -1;
    uint32_t ended = 0;
    long long done;
    if (sscanf(text, "%llu %llu %lld", &from, &to, &read) != 3 ||
        relay->count(relay->context, from, to, &run, NULL) != WEIVEL_STATUS_OK) {
        return write_line("refused count");
    }
    write_bounded(line, sizeof line, "counted");
    for (done = 0; (read < 0 || done < read) && !ended; done++) {
        uint64_t value = 0;
        if (relay->next(relay->context, run, &value, &ended) != WEIVEL_STATUS_OK) {
            break;
        }
        write_bounded(line + strlen(line), sizeof line - strlen(line), ended ? " end" : " %llu",
                      (unsigned long long)value);
    }
    if (ended) {
        relay->release_run(relay->context, run);
    }
    return write_line(line);
}

static int wait_step(const stub_host_relay *relay, uint64_t ticket) {
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    char line[RELAY_LINE * 2];
    weivel_status status = relay->wait(relay->context, ticket, &refusal);
    int has_detail = refusal.detail != NULL && refusal.detail[0] != '\0';
    if (status == WEIVEL_STATUS_OK) {
        write_bounded(line, sizeof line, "waited %llu ok", (unsigned long long)ticket);
    } else if (status == WEIVEL_STATUS_REFUSED) {
        write_bounded(line, sizeof line, "waited %llu refused%s%s", (unsigned long long)ticket, has_detail ? ": " : "",
                      has_detail ? refusal.detail : "");
    } else if (status == WEIVEL_STATUS_OUTCOME_UNKNOWN) {
        write_bounded(line, sizeof line, "waited %llu outcome-unknown", (unsigned long long)ticket);
    } else {
        write_bounded(line, sizeof line, "waited %llu status-%u", (unsigned long long)ticket, (unsigned)status);
    }
    relay->release_refusal(relay->context, &refusal);
    return write_line(line);
}

typedef struct canceller {
    const stub_host_relay *relay;
    uint64_t ticket;
    int reached;
} canceller;

static void cancels(canceller *cancelling) {
    unsigned waited;
    for (waited = 0; waited < WAIT_BOUND_MILLIS && !cancelling->reached; waited += POLL_MILLIS) {
        uint32_t cancelled = 0;
        if (cancelling->relay->cancel(cancelling->relay->context, cancelling->ticket, &cancelled) == WEIVEL_STATUS_OK &&
            cancelled) {
            cancelling->reached = 1;
        } else {
            sleep_for(POLL_MILLIS);
        }
    }
}

#if defined(_WIN32)
static DWORD WINAPI run_canceller(LPVOID data) {
    cancels(data);
    return 0;
}
#else
static void *run_canceller(void *data) {
    cancels(data);
    return NULL;
}
#endif

/** Waits on `ticket` while another thread cancels it, then writes whether the cancel reached the wait in flight. */
static int wait_and_cancel_step(const stub_host_relay *relay, uint64_t ticket) {
    canceller cancelling;
    int waited;
#if defined(_WIN32)
    HANDLE thread;
#else
    pthread_t thread;
#endif
    cancelling.relay = relay;
    cancelling.ticket = ticket;
    cancelling.reached = 0;
#if defined(_WIN32)
    thread = CreateThread(NULL, 0, run_canceller, &cancelling, 0, NULL);
    if (thread == NULL) {
        return 0;
    }
#else
    if (pthread_create(&thread, NULL, run_canceller, &cancelling) != 0) {
        return 0;
    }
#endif
    waited = wait_step(relay, ticket);
#if defined(_WIN32)
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
#else
    pthread_join(thread, NULL);
#endif
    return waited && log_number(cancelling.reached ? "cancel reached %llu" : "cancel never reached %llu",
                                (unsigned long long)ticket);
}

static int await_withdrawn_step(void) {
    unsigned waited;
    for (waited = 0; waited < WAIT_BOUND_MILLIS; waited += POLL_MILLIS) {
        if (relay_reached() == NULL) {
            return write_line("relay withdrawn");
        }
        sleep_for(POLL_MILLIS);
    }
    return write_line("relay still provided");
}

int relay_step(const char *kind, const char *text) {
    const stub_host_relay *relay;
    if (strcmp(kind, "await-withdrawn") == 0) {
        return await_withdrawn_step();
    }
    if (strcmp(kind, "greet") != 0 && strcmp(kind, "count") != 0 && strcmp(kind, "wait") != 0 &&
        strcmp(kind, "wait-and-cancel") != 0) {
        return -1;
    }
    relay = relay_reached();
    if (relay == NULL) {
        return write_line("relay absent");
    }
    if (strcmp(kind, "greet") == 0) {
        return greet_step(relay, text);
    }
    if (strcmp(kind, "count") == 0) {
        return count_step(relay, text);
    }
    if (strcmp(kind, "wait-and-cancel") == 0) {
        return wait_and_cancel_step(relay, strtoull(text, NULL, 10));
    }
    return wait_step(relay, strtoull(text, NULL, 10));
}
