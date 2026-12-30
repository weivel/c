#ifndef WEIVEL_C_TEST_PROGRAM_JOINING_HOST_H
#define WEIVEL_C_TEST_PROGRAM_JOINING_HOST_H

/**
 * @file
 * The host library joining_test.c drives, which is its run's one plugin too: a `weivel.host` whose ticks answer the
 * joins the test queued and which notes every call the program makes, and a plugin that watches the relay. The test
 * loads the same binary, so both read one joining_shared, which `joining_host_shared` answers.
 */

#include <stddef.h>
#include <stdint.h>

#include <weivel/host.h>

#include "../threads.h"
#include "stub_host_relay.h"

#if !defined(JOINING_HOST_BUILDING)
#define JOINING_HOST_API
#elif defined(_WIN32)
#define JOINING_HOST_API __declspec(dllexport)
#else
#define JOINING_HOST_API __attribute__((visibility("default")))
#endif

#define JOINING_TEXT 1024
#define JOINING_MOST_QUEUED 64
#define JOINING_MOST_TOLD 512

/** A join the next tick answers. */
typedef struct joining_queued {
    uint64_t id;
    char endpoint[JOINING_TEXT];
    char secret[JOINING_TEXT];
    size_t secret_length;
    /** 1 to answer it with no endpoint, 2 with no secret. */
    int without;
} joining_queued;

/** One `joined`, copied, and how many ticks the program had made before it. */
typedef struct joining_told {
    uint64_t id;
    uint32_t state;
    uint32_t why;
    uint32_t was_listed;
    /** Its capabilities, a comma between two. */
    char capabilities[JOINING_TEXT];
    char detail[JOINING_TEXT];
    int64_t at;
    unsigned ticks_before;
} joining_told;

/** What the test sets and reads, under `lock` while a run is open. */
typedef struct joining_shared {
    test_mutex lock;
    /** The library publishing the relay's contract, its declaration, and the plugin of the plan. */
    char library[JOINING_TEXT];
    char declaration[JOINING_TEXT];
    char plugin_directory[JOINING_TEXT];
    char manifest[JOINING_TEXT * 2];
    char entry[JOINING_TEXT];
    /** An import of the plan, none when empty. */
    char planned_import[JOINING_TEXT];
    /** One more after it, none when empty. */
    char second_planned_import[JOINING_TEXT];
    /** How long after one tick the next is, 0 for a `has_next` of 0. */
    uint32_t tick_every;
    /** 1 to serve no `joined`, set before the run starts. */
    int serves_no_joined;
    /** 1 to answer one join more than none with no array. */
    int answers_no_array;
    /** The state at whose `joined` the provider refuses, 0 for none. */
    uint32_t refuses_at;
    /** Where the provider joins again from within the `joined` of an end, as the next id, none when empty. */
    char rejoins_at[JOINING_TEXT];
    unsigned rejoins_left;
    /** Called during each tick that answers a join, when set. */
    void (*as_joins_are_answered)(void);
    /** Called at the end of each `joined`, without the lock, when set. */
    void (*as_a_state_is_told)(uint64_t id, uint32_t state);
    /** 1, set before the run starts, to have the plugin publish an event each time it hears one, from its activation. */
    int publishes_without_end;

    joining_queued queued[JOINING_MOST_QUEUED];
    size_t queued_count;
    joining_told told[JOINING_MOST_TOLD];
    size_t told_count;
    unsigned ticks;
    int64_t last_tick_at;
    /** The longest time between two ticks since the test cleared it, in milliseconds. */
    int64_t longest_tick_gap;
    int64_t started_at;
    int started;
    int stopped;
    /** How many calls came beside another, from another thread than `start` or out of their order. */
    unsigned misplaced_calls;
    /** One `+` for each relay the plugin heard join, one `-` for each it heard leave. */
    char watched[JOINING_TEXT];

    /** The implementation of the relay the plugin finds first, or NULL. */
    const stub_host_relay *(*relay)(void);
    /** Holds the host's dispatch for `millis` on the calling thread, `held` set to 1 once it is held. */
    void (*holds_the_dispatch)(uint32_t millis);
    int held;
} joining_shared;

JOINING_HOST_API joining_shared *joining_host_shared(void);

/** The definition its text names. */
JOINING_HOST_API const void *joining_host_definition(void);

#endif
