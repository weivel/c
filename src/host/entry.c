#include "host.h"
#include "libraries.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "../core/binary.h"

#define END_OF(type, field) (offsetof(type, field) + sizeof(((type *)0)->field))
#define FIRST_ENTRY_SIZE END_OF(weivel_c_entry, library)
#define FIRST_FAILURE_SIZE END_OF(weivel_c_entry_load_failure, provided)

static weivel_c_status tell_the_outcome(void *data, weivel_c_core *core);

void weivel_c_host_ready_completion(weivel_c_completion *completion, host_plugin *plugin, uint32_t purpose) {
    memset(completion, 0, sizeof *completion);
    completion->host = plugin->host;
    completion->plugin = plugin;
    completion->purpose = purpose;
}

static void ready_the_outcome(host_outcome *outcome, weivel_c_completion *activation, weivel_handle plugin) {
    outcome->step = (weivel_c_step)WEIVEL_INIT(weivel_c_step);
    outcome->step.run = tell_the_outcome;
    outcome->step.data = activation;
    outcome->refusal = (weivel_c_refusal)WEIVEL_INIT(weivel_c_refusal);
    outcome->plugin = plugin;
}

void weivel_c_host_ready_ending(host_ending *ending, host_plugin *plugin) {
    ending->step = (weivel_c_step)WEIVEL_INIT(weivel_c_step);
    ending->step.run = weivel_c_host_end_quarantined_entries;
    ending->step.data = ending;
    ending->plugin = plugin;
    ending->activation = 0;
}

static weivel_c_completion *make_unlisted(weivel_c_host *host, weivel_handle handle,
                                          const weivel_c_outcome_listener *listener) {
    weivel_c_completion *made = host->allocator.allocate(host->allocator.data, sizeof *made);
    if (made == NULL) {
        return NULL;
    }
    memset(made, 0, sizeof *made);
    made->host = host;
    made->plugin = weivel_c_host_plugin_of(host, handle);
    made->purpose = COMPLETION_OF_AN_ACTIVATE;
    ready_the_outcome(&made->outcome, made, handle);
    made->outcome.listener = *listener;
    weivel_c_host_ready_ending(&made->ending, made->plugin);
    return made;
}

static void release_made(weivel_c_host *host, weivel_c_completion **made, uint32_t count) {
    uint32_t index;
    for (index = 0; index < count; index++) {
        host->allocator.release(host->allocator.data, made[index]);
    }
    host->allocator.release(host->allocator.data, made);
}

static void list_made(weivel_c_host *host, weivel_c_completion **made, uint32_t count) {
    uint32_t index;
    weivel_c_mutex_lock(&host->lock);
    for (index = 0; index < count; index++) {
        made[index]->next = host->completions;
        host->completions = made[index];
    }
    weivel_c_mutex_unlock(&host->lock);
}

weivel_c_completion **weivel_c_host_make_completions(weivel_c_host *host, const weivel_handle *order, uint32_t count,
                                                     const weivel_c_outcome_listener *listener) {
    weivel_c_completion **made = host->allocator.allocate(host->allocator.data, (count == 0 ? 1 : count) * sizeof *made);
    uint32_t index;
    if (made == NULL) {
        return NULL;
    }
    for (index = 0; index < count; index++) {
        made[index] = make_unlisted(host, order[index], listener);
        if (made[index] == NULL) {
            release_made(host, made, index);
            return NULL;
        }
    }
    list_made(host, made, count);
    return made;
}


int weivel_c_host_choose_outcome(weivel_c_completion *activation, uint32_t kind) {
    if (activation->outcome.kind != 0) {
        return 0;
    }
    activation->outcome.kind = kind;
    return 1;
}

static int tells_a_refusal(uint32_t kind) {
    return kind == WEIVEL_C_OUTCOME_REFUSED || kind == WEIVEL_C_OUTCOME_QUARANTINED;
}

/** The step that tells an outcome: it runs in the dispatch, once, and then releases the refusal it told. */
static weivel_c_status tell_the_outcome(void *data, weivel_c_core *core) {
    weivel_c_completion *activation = data;
    host_outcome *outcome = &activation->outcome;
    weivel_c_outcome told = WEIVEL_INIT(weivel_c_outcome);
    weivel_c_status heard;
    (void)core;
    told.plugin = outcome->plugin;
    told.import_name = activation->plugin == NULL ? NULL : activation->plugin->manifest->import_name;
    told.kind = outcome->kind;
    if (tells_a_refusal(outcome->kind)) {
        told.refusal = outcome->refusal;
    }
    heard = outcome->listener.hear(outcome->listener.data, &told);
    weivel_c_refusal_release(&outcome->refusal);
    if (heard != WEIVEL_C_STATUS_OK) {
        weivel_c_host_report(activation->host, WEIVEL_C_FAILURE_OUTCOME_LISTENER, heard,
                             "an activation's outcome listener answered a failure");
    }
    return WEIVEL_C_STATUS_OK;
}

void weivel_c_host_tell_outcome(weivel_c_completion *activation) {
    if (weivel_c_core_defer(activation->host->core, &activation->outcome.step, NULL) != WEIVEL_C_STATUS_OK) {
        weivel_c_refusal_release(&activation->outcome.refusal);
    }
}

static int is_an_answer(uint32_t answer) {
    return answer == WEIVEL_C_ENTRY_DONE || answer == WEIVEL_C_ENTRY_FAILED;
}

weivel_c_status weivel_c_completion_finish(weivel_c_completion *completion, uint32_t answer, const char *reason) {
    if (completion == NULL || !is_an_answer(answer)) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    if (completion->purpose == COMPLETION_OF_A_DEACTIVATE) {
        return weivel_c_host_settle_deactivation(completion, answer, reason);
    }
    return weivel_c_host_settle_activation(completion, answer, reason);
}

static int is_writable(const weivel_c_entry_load_failure *failure) {
    return failure != NULL && failure->size >= FIRST_FAILURE_SIZE;
}

static void tell_reason(weivel_c_entry_load_failure *failure, const char *reason) {
    if (failure != NULL && failure->size >= END_OF(weivel_c_entry_load_failure, reason)) {
        failure->reason = reason;
    }
}

static int is_loadable(const char *path, const char *symbol, const weivel_c_entry *entry,
                       const weivel_c_entry_load_failure *failure) {
    return path != NULL && path[0] != '\0' && symbol != NULL && symbol[0] != '\0' && entry != NULL &&
           entry->size >= FIRST_ENTRY_SIZE && entry->library == NULL && (failure == NULL || is_writable(failure));
}

static size_t covered_size(const weivel_c_entry *entry) {
    return entry->size < sizeof *entry ? entry->size : sizeof *entry;
}

/** Calls the provider `found` as `symbol`, NULL for none, into the layer's own entry, and answers what it filled. */
static weivel_c_status provide(weivel_c_binary_function found, const char *symbol, weivel_c_entry *read,
                               weivel_c_entry_load_failure *failure) {
    weivel_c_status provided;
    if (found == NULL) {
        if (failure != NULL) {
            failure->missing_symbol = symbol;
        }
        return WEIVEL_C_STATUS_MISSING_SYMBOL;
    }
    provided = ((weivel_c_entry_provider)found)(read);
    if (provided != WEIVEL_C_STATUS_OK || read->activate == NULL) {
        if (failure != NULL) {
            failure->provided = (uint32_t)provided;
        }
        return WEIVEL_C_STATUS_FAILED;
    }
    return WEIVEL_C_STATUS_OK;
}

weivel_c_status weivel_c_entry_load(const char *path, const char *symbol, weivel_c_entry *entry,
                                    weivel_c_entry_load_failure *failure) {
    weivel_c_entry read;
    weivel_c_plugin_binary opened;
    weivel_c_status status;
    if (is_writable(failure)) {
        failure->missing_symbol = NULL;
        failure->provided = WEIVEL_C_STATUS_OK;
        tell_reason(failure, NULL);
    }
    if (!is_loadable(path, symbol, entry, failure)) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    status = weivel_c_binary_open_plugin(path, symbol, &opened);
    if (status != WEIVEL_C_STATUS_OK) {
        tell_reason(failure, opened.reason);
        return status;
    }
    memset(&read, 0, sizeof read);
    read.size = (uint32_t)covered_size(entry);
    status = provide(opened.function, symbol, &read, failure);
    if (status != WEIVEL_C_STATUS_OK) {
        weivel_c_host_close_library_binary(opened.binary);
        return status;
    }
    read.size = entry->size;
    read.library = opened.binary;
    memcpy(entry, &read, covered_size(entry));
    return WEIVEL_C_STATUS_OK;
}

weivel_c_status weivel_c_entry_unload(weivel_c_entry *entry) {
    uint32_t size;
    int closed;
    if (entry == NULL || entry->size < FIRST_ENTRY_SIZE) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    if (entry->library == NULL) {
        return WEIVEL_C_STATUS_OK;
    }
    closed = weivel_c_host_close_library_binary(entry->library);
    size = entry->size;
    memset(entry, 0, covered_size(entry));
    entry->size = size;
    return closed ? WEIVEL_C_STATUS_OK : WEIVEL_C_STATUS_NOT_UNLOADED;
}

void weivel_c_host_close_library(host_plugin *plugin) {
    void *library = plugin->entry.library;
    plugin->entry.library = NULL;
    if (library != NULL && !weivel_c_host_close_library_binary(library)) {
        weivel_c_host_report(plugin->host, WEIVEL_C_FAILURE_UNLOAD, WEIVEL_C_STATUS_NOT_UNLOADED,
                             "the library a plugin's entry was read from could not be closed");
    }
}
