/**
 * @file
 * The export: a run serving, on each endpoint its plan names, every implementation its activated plugins provide of
 * each capability that export names, to programs that prove the export's secret. Each connection is read by a thread
 * of its own, which answers an operation that cannot block, a release or a `cancel`, itself, so it reaches a call in
 * flight, and hands each blocking one to a worker thread of its own (export_calls.c).
 */

#include "exports.h"

#include <stdlib.h>
#include <string.h>

static const char *export_endpoint(const served_export *export) {
    return export->planned->endpoint == NULL ? "(no endpoint)" : export->planned->endpoint;
}

/** Answers 1 when the run's export at `export` may serve `capability`, its contract made ready in `contract`. */
static int prepares_contract(served_export *export, const char *capability, crossing_contract *contract) {
    char *why = NULL;
    if (crossing_contract_find(export->run, capability, contract, &why)) {
        return 1;
    }
    program_log(&export->run->options.log, WEIVEL_LOG_ERROR, "The export at %s cannot serve %s: %s",
                export_endpoint(export), capability, why == NULL ? PROGRAM_UNMADE_DETAIL : why);
    free(why);
    return 0;
}

static void prepares_contracts(served_export *export) {
    const weivel_standard_host_export *planned = export->planned;
    size_t at;
    if (planned->capabilities == NULL || planned->capability_count == 0) {
        return;
    }
    export->contracts = calloc(planned->capability_count, sizeof *export->contracts);
    if (export->contracts == NULL) {
        return;
    }
    for (at = 0; at < planned->capability_count; at++) {
        const char *capability = planned->capabilities[at];
        if (capability != NULL && prepares_contract(export, capability, &export->contracts[export->contract_count])) {
            export->contract_count++;
        }
    }
}

static void accept_connections(void *data);

static int listens(served_export *export) {
    const weivel_c_log *log = &export->run->options.log;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_standard_wire_outcome outcome =
        export->planned->endpoint == NULL
            ? WEIVEL_STANDARD_WIRE_MALFORMED
            : weivel_standard_wire_listen(export->planned->endpoint, &export->listener, &refusal);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        program_log(log, WEIVEL_LOG_ERROR, "The export at %s could not listen: %s", export_endpoint(export),
                    refusal.detail == NULL ? "no detail" : refusal.detail);
        weivel_standard_refusal_release(&refusal);
        export->listener = NULL;
        return 0;
    }
    weivel_standard_wire_listener_retain(export->listener);
    export->accepting = program_thread_start(accept_connections, export);
    if (export->accepting == NULL) {
        weivel_standard_wire_listener_close(export->listener);
        weivel_standard_wire_listener_close(export->listener);
        export->listener = NULL;
        program_log(log, WEIVEL_LOG_ERROR, "The export at %s could not start accepting", export_endpoint(export));
        return 0;
    }
    return 1;
}

void program_listen(program_run *run) {
    const weivel_standard_host_plan *plan = &run->plan;
    size_t at;
    if (!WEIVEL_STANDARD_HOLDS(weivel_standard_host_plan, plan, export_count) || plan->export_count == 0 ||
        plan->exports == NULL) {
        return;
    }
    run->exports = calloc(1, sizeof *run->exports);
    if (run->exports == NULL || (run->exports->items = calloc(plan->export_count, sizeof(served_export))) == NULL) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "The exports could not be made: out of memory");
        free(run->exports);
        run->exports = NULL;
        return;
    }
    for (at = 0; at < plan->export_count; at++) {
        served_export *export = &run->exports->items[run->exports->count];
        export->run = run;
        export->planned = &plan->exports[at];
        export->signal = program_signal_make();
        if (export->signal == NULL) {
            continue;
        }
        prepares_contracts(export);
        if (listens(export)) {
            run->exports->count++;
        } else {
            served_export_free(export);
        }
    }
}

/** The identity the core keeps for a plugin, its import name when it was given none. */
static char *identity_of(program_run *run, const run_plugin *plugin) {
    weivel_ledger_row row = WEIVEL_INIT(weivel_ledger_row);
    char *identity = NULL;
    if (weivel_c_host_ledger_row(run->host, plugin->handle, &row, NULL) == WEIVEL_C_STATUS_OK) {
        identity = program_copy_text(row.identity != NULL ? row.identity : row.import_name);
        weivel_c_host_ledger_row_release(run->host, &row);
    }
    return identity;
}

/** Adds the implementation `plugin` provides of the contract's capability, when it is activated and provides one. */
static void adds_entry(served_export *export, const crossing_contract *contract, const run_plugin *plugin) {
    void *implementation = NULL;
    export_entry *entry;
    if (!plugin->activated || plugin->import_name == NULL ||
        weivel_c_host_plugin_implementation(export->run->host, plugin->handle, contract->capability, &implementation) !=
            WEIVEL_C_STATUS_OK) {
        return;
    }
    entry = &export->entries[export->entry_count];
    entry->export = export;
    entry->plugin = plugin->handle;
    entry->contract = contract;
    entry->implementation = implementation;
    entry->import_name = program_copy_text(plugin->import_name);
    entry->identity = identity_of(export->run, plugin);
    if (entry->import_name == NULL || entry->identity == NULL) {
        free(entry->import_name);
        free(entry->identity);
        return;
    }
    export->entry_count++;
}

static void finds_entries(served_export *export) {
    program_run *run = export->run;
    size_t contract;
    uint32_t plugin;
    export->entries = calloc(export->contract_count * run->plugin_count + 1, sizeof *export->entries);
    if (export->entries == NULL) {
        return;
    }
    for (contract = 0; contract < export->contract_count; contract++) {
        for (plugin = 0; plugin < run->plugin_count; plugin++) {
            adds_entry(export, &export->contracts[contract], &run->plugins[plugin]);
        }
    }
}

void program_open_exports(program_run *run) {
    size_t at;
    if (run->exports == NULL) {
        return;
    }
    for (at = 0; at < run->exports->count; at++) {
        served_export *export = &run->exports->items[at];
        finds_entries(export);
        program_signal_lock(export->signal);
        export->open = 1;
        program_signal_wake(export->signal);
        program_signal_unlock(export->signal);
    }
}

/** Joins and frees every worker that has finished. Under nothing; it takes the connection's lock itself. */
static void reap_workers(served_connection *served, int every) {
    for (;;) {
        served_worker **link;
        served_worker *done = NULL;
        program_signal_lock(served->signal);
        for (link = &served->workers; *link != NULL; link = &(*link)->next) {
            if ((*link)->thread != NULL && ((*link)->finished || every)) {
                done = *link;
                *link = done->next;
                break;
            }
        }
        program_signal_unlock(served->signal);
        if (done == NULL) {
            return;
        }
        program_thread_join(done->thread);
        free(done);
    }
}

static int handshakes(served_connection *served) {
    const weivel_standard_host_export *planned = served->export->planned;
    weivel_standard_wire_session session = WEIVEL_INIT(weivel_standard_wire_session);
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_standard_wire_outcome outcome;
    session.secret = planned->secret;
    session.secret_length = planned->secret_length;
    outcome = weivel_standard_wire_handshake(served->connection, &session, &refusal);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        program_log(&served->export->run->options.log, WEIVEL_LOG_WARNING, "The export at %s refused a connection: %s",
                    export_endpoint(served->export), refusal.detail == NULL ? "no detail" : refusal.detail);
    }
    weivel_standard_refusal_release(&refusal);
    return outcome == WEIVEL_STANDARD_WIRE_DONE;
}

/** Waits until the export serves or closes. Answers 1 once it serves. */
static int waits_until_open(served_export *export) {
    int open;
    program_signal_lock(export->signal);
    while (!export->open && !export->closing) {
        program_signal_wait(export->signal, -1);
    }
    open = export->open && !export->closing;
    program_signal_unlock(export->signal);
    return open;
}

/** Writes a frame unless the connection was dropped, holding a reference of its own for the length of the write. */
int served_write(served_connection *served, const crossing_bytes *frame) {
    weivel_standard_wire_outcome outcome;
    program_signal_lock(served->signal);
    if (served->dropped) {
        program_signal_unlock(served->signal);
        return 0;
    }
    weivel_standard_wire_connection_retain(served->connection);
    program_signal_unlock(served->signal);
    outcome = weivel_standard_wire_write_frame(served->connection, frame->bytes, frame->length);
    weivel_standard_wire_connection_close(served->connection);
    return outcome == WEIVEL_STANDARD_WIRE_DONE;
}

static int sends_the_list(served_connection *served) {
    const served_export *export = served->export;
    weivel_standard_wire_header header = WEIVEL_INIT(weivel_standard_wire_header);
    crossing_bytes payload = {NULL, 0, 0, 0};
    crossing_bytes frame = {NULL, 0, 0, 0};
    weivel_standard_wire_buffer part = WEIVEL_INIT(weivel_standard_wire_buffer);
    size_t at;
    int sent;
    crossing_bytes_append_u32(&payload, WEIVEL_STANDARD_WIRE_VERSION);
    crossing_bytes_append_u32(&payload, (uint32_t)export->entry_count);
    for (at = 0; at < export->entry_count; at++) {
        const export_entry *entry = &export->entries[at];
        crossing_bytes_append_text(&payload, entry->contract->capability);
        crossing_bytes_append_text(&payload, entry->import_name);
        crossing_bytes_append_text(&payload, entry->identity);
        crossing_bytes_append(&payload, entry->contract->fingerprint, sizeof entry->contract->fingerprint);
    }
    header.kind = WEIVEL_STANDARD_WIRE_LIST;
    header.status = WEIVEL_STATUS_OK;
    sent = !payload.failed && crossing_frame_make(&frame, &header, payload.bytes, payload.length, &part) &&
           served_write(served, &frame);
    crossing_bytes_free(&payload);
    crossing_bytes_free(&frame);
    return sent;
}

static void reads_calls(served_connection *served) {
    weivel_standard_wire_buffer frame = WEIVEL_INIT(weivel_standard_wire_buffer);
    while (weivel_standard_wire_read_frame(served->connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_header header = WEIVEL_INIT(weivel_standard_wire_header);
        const uint8_t *payload = NULL;
        size_t payload_length = 0;
        if (weivel_standard_wire_frame_parse(frame.bytes, frame.length, &header, &payload, &payload_length) !=
                WEIVEL_STATUS_OK ||
            !served_dispatch(served, &header, payload, payload_length)) {
            break;
        }
        reap_workers(served, 0);
    }
    weivel_standard_wire_buffer_release(&frame);
}

static void read_connection(void *data) {
    served_connection *served = data;
    if (handshakes(served) && waits_until_open(served->export) && sends_the_list(served)) {
        reads_calls(served);
    }
    served_drop(served);
    weivel_standard_wire_connection_close(served->connection);
    program_signal_lock(served->signal);
    served->reading_ended = 1;
    program_signal_unlock(served->signal);
}

/** Whether a connection's reader has ended and every worker it started has finished, so it may be freed. */
static int is_finished(served_connection *served) {
    const served_worker *worker;
    int finished;
    program_signal_lock(served->signal);
    finished = (int)served->reading_ended;
    for (worker = served->workers; worker != NULL && finished; worker = worker->next) {
        finished = (int)worker->finished && worker->thread != NULL;
    }
    program_signal_unlock(served->signal);
    return finished;
}

void served_connection_free(served_connection *served) {
    if (served->reading != NULL) {
        program_thread_join(served->reading);
    }
    reap_workers(served, 1);
    served_free_handles(served);
    program_signal_free(served->signal);
    free(served);
}

/** Under the export's lock: frees each connection that has finished, so a long serve keeps none it no longer reads. */
static void reap_connections(served_export *export) {
    served_connection **link = &export->connections;
    while (*link != NULL) {
        served_connection *served = *link;
        if (is_finished(served)) {
            *link = served->next;
            served_connection_free(served);
        } else {
            link = &served->next;
        }
    }
}

static void serves(served_export *export, weivel_standard_wire_connection *connection) {
    served_connection *served = calloc(1, sizeof *served);
    if (served == NULL || (served->signal = program_signal_make()) == NULL) {
        free(served);
        weivel_standard_wire_connection_close(connection);
        return;
    }
    served->export = export;
    served->connection = connection;
    program_signal_lock(export->signal);
    reap_connections(export);
    if (export->closing) {
        program_signal_unlock(export->signal);
        weivel_standard_wire_connection_close(connection);
        program_signal_free(served->signal);
        free(served);
        return;
    }
    served->reading = program_thread_start(read_connection, served);
    if (served->reading == NULL) {
        program_signal_unlock(export->signal);
        weivel_standard_wire_connection_close(connection);
        program_signal_free(served->signal);
        free(served);
        return;
    }
    served->next = export->connections;
    export->connections = served;
    program_signal_unlock(export->signal);
}

static void accept_connections(void *data) {
    served_export *export = data;
    for (;;) {
        weivel_standard_wire_connection *connection = NULL;
        weivel_standard_wire_outcome outcome = weivel_standard_wire_accept(export->listener, &connection, NULL);
        if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
            serves(export, connection);
        } else if (outcome != WEIVEL_STANDARD_WIRE_REFUSED) {
            break;
        }
    }
    weivel_standard_wire_listener_close(export->listener);
}

/** Ends a connection's traffic, so its reader stops, unless its reader has dropped it already. */
static void interrupts(served_connection *served) {
    program_signal_lock(served->signal);
    if (!served->dropped) {
        weivel_standard_wire_connection_retain(served->connection);
        program_signal_unlock(served->signal);
        weivel_standard_wire_interrupt(served->connection);
        weivel_standard_wire_connection_close(served->connection);
        return;
    }
    program_signal_unlock(served->signal);
}

static int is_active(const export_entry *entry) {
    uint32_t state = 0;
    return weivel_c_host_plugin_state(entry->export->run->host, entry->plugin, &state) == WEIVEL_C_STATUS_OK &&
           state == WEIVEL_C_PLUGIN_ACTIVE;
}

int served_begin_provider_call(const export_entry *entry, int counted) {
    served_export *export = entry->export;
    int may;
    program_signal_lock(export->signal);
    may = !export->withdrawn && is_active(entry);
    if (may && counted) {
        export->releasing++;
    }
    program_signal_unlock(export->signal);
    return may;
}

void served_end_provider_call(const export_entry *entry) {
    served_export *export = entry->export;
    program_signal_lock(export->signal);
    export->releasing--;
    program_signal_wake(export->signal);
    program_signal_unlock(export->signal);
}

/** Calls no provider from now on, once every release into one that is running has returned. */
static void withdraws(served_export *export) {
    program_signal_lock(export->signal);
    export->withdrawn = 1;
    while (export->releasing > 0) {
        program_signal_wait(export->signal, -1);
    }
    program_signal_unlock(export->signal);
}

static void stops(served_export *export) {
    served_connection *served;
    program_signal_lock(export->signal);
    export->closing = 1;
    program_signal_wake(export->signal);
    program_signal_unlock(export->signal);
    weivel_standard_wire_listener_interrupt(export->listener);
    program_thread_join(export->accepting);
    export->accepting = NULL;
    for (served = export->connections; served != NULL; served = served->next) {
        interrupts(served);
    }
    for (served = export->connections; served != NULL; served = served->next) {
        program_thread_join(served->reading);
        served->reading = NULL;
    }
    withdraws(export);
    weivel_standard_wire_listener_close(export->listener);
    export->listener = NULL;
}

void program_stop_serving(program_run *run) {
    size_t at;
    for (at = 0; run->exports != NULL && at < run->exports->count; at++) {
        stops(&run->exports->items[at]);
    }
}

void served_export_free(served_export *export) {
    size_t at;
    while (export->connections != NULL) {
        served_connection *served = export->connections;
        export->connections = served->next;
        served_connection_free(served);
    }
    for (at = 0; at < export->entry_count; at++) {
        free(export->entries[at].import_name);
        free(export->entries[at].identity);
    }
    free(export->entries);
    for (at = 0; at < export->contract_count; at++) {
        crossing_contract_free(&export->contracts[at]);
    }
    free(export->contracts);
    program_signal_free(export->signal);
    memset(export, 0, sizeof *export);
}

void program_end_exports(program_run *run) {
    size_t at;
    if (run->exports == NULL) {
        return;
    }
    for (at = 0; at < run->exports->count; at++) {
        served_export_free(&run->exports->items[at]);
    }
    free(run->exports->items);
    free(run->exports);
    run->exports = NULL;
}
