#include "program.h"

#include <stdlib.h>
#include <string.h>

/** The plugin the plan's action names by its manifest, when it was activated, or NULL. */
static const run_plugin *activated_named(program_run *run, const char *manifest) {
    uint32_t at;
    for (at = 0; manifest != NULL && at < run->plugin_count; at++) {
        if (run->plugins[at].activated && strcmp(run->plugins[at].planned->manifest, manifest) == 0) {
            return &run->plugins[at];
        }
    }
    return NULL;
}

/** Finds the method the plan names. Answers 1 with `*found` set, or 0 with `*why` the detail, or NULL. */
static int method_of(program_run *run, const run_plugin *plugin, const weivel_c_operation **found, char **why) {
    const weivel_standard_host_plan *plan = &run->plan;
    const weivel_c_methods *methods = NULL;
    if (weivel_c_host_plugin_methods(run->host, plugin->handle, plan->action_service, &methods) !=
        WEIVEL_C_STATUS_OK) {
        *why = program_detail("the plugin %s does not provide %s", plan->action_plugin, plan->action_service);
        return 0;
    }
    if (weivel_c_operations_find(methods->operations, methods->count, plan->action_method, found) !=
        WEIVEL_C_STATUS_OK) {
        *why = program_detail("the service %s of %s offers no method %s", plan->action_service, plan->action_plugin,
                              plan->action_method);
        return 0;
    }
    return 1;
}

/** Finds the entry's action the plan names. Answers 1 with `*found` set, or 0 with `*why` the detail, or NULL. */
static int action_of(program_run *run, const run_plugin *plugin, const weivel_c_operation **found, char **why) {
    const weivel_standard_host_plan *plan = &run->plan;
    if (plan->action_name == NULL) {
        *why = program_detail("the plan names no action to run");
        return 0;
    }
    if (weivel_c_host_entry_action(run->host, plugin->handle, plan->action_name, found) != WEIVEL_C_STATUS_OK) {
        *why = program_detail("the plugin %s offers no action %s", plan->action_plugin, plan->action_name);
        return 0;
    }
    return 1;
}

/**
 * Which operation runs is decided by `action_service` and `action_method` alone: both set, the method of the service
 * the plugin itself registered, `action_name` unread; neither set, the entry's action `action_name`. Answers 1 with
 * `*found` set, or 0 with `*why` the detail, or NULL when none could be made.
 */
static int planned_operation(program_run *run, const weivel_c_operation **found, char **why) {
    const weivel_standard_host_plan *plan = &run->plan;
    const run_plugin *plugin = activated_named(run, plan->action_plugin);
    if (plugin == NULL) {
        *why = program_detail("the plugin %s was not activated",
                              plan->action_plugin == NULL ? "the plan names" : plan->action_plugin);
        return 0;
    }
    if (plan->action_service != NULL && plan->action_method != NULL) {
        return method_of(run, plugin, found, why);
    }
    return action_of(run, plugin, found, why);
}

static weivel_status tell_finished(program_run *run, const weivel_standard_value *result, const char *failure) {
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_status status = run->provider->finished(run->provider->context, result, failure, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        program_log(&run->options.log, WEIVEL_LOG_WARNING, "finished refused: %s", program_refusal_text(&refusal));
        run->provider->release_refusal(run->provider->context, &refusal);
    }
    return status;
}

static void notes_action(program_run *run) {
    const weivel_standard_host_plan *plan = &run->plan;
    int is_method = plan->action_service != NULL && plan->action_method != NULL;
    program_stop_note_holding(run->options.stop,
                              is_method ? program_format("the action %s.%s of %s has not ended", plan->action_service,
                                                         plan->action_method, plan->action_plugin)
                                        : program_format("the action %s of %s has not ended", plan->action_name,
                                                         plan->action_plugin));
}

static weivel_status calls(program_run *run, const weivel_c_operation *operation) {
    weivel_c_operation_answer answer = WEIVEL_INIT(weivel_c_operation_answer);
    weivel_status told;
    weivel_c_status status;
    notes_action(run);
    status = operation->call(operation->data, &run->plan.action_arguments, &answer);
    program_stop_note_holding(run->options.stop, NULL);
    program_deliver(run);
    if (status == WEIVEL_C_STATUS_OK) {
        told = tell_finished(run, &answer.result, NULL);
    } else {
        told = tell_finished(run, NULL, answer.reason != NULL && answer.reason[0] != '\0'
                                            ? answer.reason
                                            : "the operation failed and gave no reason");
    }
    if (answer.release != NULL) {
        answer.release(answer.release_data, &answer);
    }
    return told;
}

weivel_status program_run_the_action(program_run *run) {
    const weivel_c_operation *operation = NULL;
    char *why = NULL;
    weivel_status told;
    if (planned_operation(run, &operation, &why)) {
        return calls(run, operation);
    }
    told = tell_finished(run, NULL, why != NULL ? why : PROGRAM_UNMADE_DETAIL);
    free(why);
    return told;
}
