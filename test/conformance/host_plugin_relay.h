#ifndef WEIVEL_C_TEST_CONFORMANCE_HOST_PLUGIN_RELAY_H
#define WEIVEL_C_TEST_CONFORMANCE_HOST_PLUGIN_RELAY_H

/**
 * @file
 * The C plugin's half of the kit's `stub-host.relay` (`test/stub-host/stub_host_relay.h` of the kit): the
 * implementation a `host/wire/` vector's exporting plugin provides, answering as the kit's docs/vectors/layer/host.md
 * states, and the steps an importing plugin calls it through.
 */

#include <weivel/c/context.h>

/** What the relay writes its lines through: the plugin's own log, which answers 1 once written. */
typedef int (*relay_log)(const char *line);

/** Binds the relay to the plugin's context, its name as its manifest gives it, and its log. */
void relay_bind(weivel_c_context *context, const char *plugin_name, relay_log log);

/** Provides the plugin's implementation of `stub-host.relay`. Answers 1, or 0 when the context refused it. */
int relay_provide(void);

/** Provides the plugin's implementation of the relay under `capability`. Answers 1, or 0 when the context refused it. */
int relay_provide_as(const char *capability);

/**
 * Provides an implementation of `stub-host.relay` whose `size` ends before `wait`, as a provider of an earlier shape,
 * every operation past it writing that it was called. Answers 1, or 0 when the context refused it.
 */
int relay_provide_cut_short(void);

/**
 * Provides an implementation of `stub-host.relay` whose `wait` calls the relay another plugin provides and answers what
 * that call answered. Answers 1, or 0 when the context refused it.
 */
int relay_provide_passing_on(void);

/** How many calls reached the relay after its plugin was deactivated. */
unsigned relay_calls_after_stop(void);

/** Wakes every wait in flight, which answers that the provider stopped, as the plugin is deactivated. */
void relay_stop(void);

/**
 * Runs a relay step of `kind` with its text. Answers 1 once it ran, 0 when it failed, and -1 for a kind that is no
 * relay step.
 */
int relay_step(const char *kind, const char *text);

/** Ends every wait in flight or to come, as never cancelled, once `holds(argument)` does. */
void relay_end_waits_when(int (*holds)(const char *argument), const char *argument);

/** Keeps every wait, cancelled or stopped too, from returning until `holds(argument)` does. */
void relay_keep_waits_until(int (*holds)(const char *argument), const char *argument);

#endif
