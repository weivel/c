/**
 * @file
 * The import: a run connecting to each endpoint its plan names with that import's secret, reading what the other
 * program exports, and standing a mirror plugin in its own core for each implementation whose contract a library it
 * loaded publishes alike. A thread of its own reads each connection: it hands each answer to the call waiting on it,
 * and when the connection ends it fails every call still waiting and releases every mirror, so whoever holds one hears
 * it revoked.
 */

#include "imports.h"

#include <stdlib.h>
#include <string.h>

#include <weivel/c/host/entry.h>

/** How often a run waiting for an export list looks again at its stop request, in milliseconds. */
#define LIST_POLL_MILLIS 20

/**
 * How long a run waits for an export list once connected, in milliseconds: the handshake's own deadline, so a program
 * that never lists, or one importing from this run in turn, holds the run up no longer than a handshake may.
 */
#define LIST_DEADLINE_MILLIS WEIVEL_STANDARD_WIRE_HANDSHAKE_DEADLINE

#if defined(WEIVEL_C_TESTING)
void (*weivel_c_testing_before_mirrors)(program_signal *signal, const uint32_t *ended);
#endif

static const char *import_endpoint(const imported *import) {
    return import->planned->endpoint == NULL ? "(no endpoint)" : import->planned->endpoint;
}

static int connects(imported *import) {
    weivel_standard_wire_session session = WEIVEL_INIT(weivel_standard_wire_session);
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_standard_wire_outcome outcome;
    session.secret = import->planned->secret;
    session.secret_length = import->planned->secret_length;
    outcome = import->planned->endpoint == NULL
                  ? WEIVEL_STANDARD_WIRE_MALFORMED
                  : weivel_standard_wire_connect(import->planned->endpoint, &session, &import->connection, &refusal);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        program_log(&import->run->options.log, WEIVEL_LOG_ERROR, "The import from %s was refused: %s",
                    import_endpoint(import), refusal.detail == NULL ? "no detail" : refusal.detail);
        import->connection = NULL;
    }
    weivel_standard_refusal_release(&refusal);
    return outcome == WEIVEL_STANDARD_WIRE_DONE;
}

/** Hands an answer to the call waiting on its id; an answer no call waits on is dropped. */
static void hands_over(imported *import, const weivel_standard_wire_header *header, const uint8_t *payload,
                       size_t payload_length) {
    import_pending *pending;
    program_signal_lock(import->signal);
    for (pending = import->pending; pending != NULL && pending->call != header->call; pending = pending->next) {
    }
    if (pending != NULL && !pending->done) {
        crossing_bytes_append(&pending->answer, payload, payload_length);
        pending->status = header->status;
        pending->broken = pending->answer.failed;
        pending->done = 1;
        program_signal_wake(import->signal);
    }
    program_signal_unlock(import->signal);
}

static void keeps_the_list(imported *import, const uint8_t *payload, size_t payload_length) {
    program_signal_lock(import->signal);
    if (!import->listed) {
        crossing_bytes_append(&import->list, payload, payload_length);
        import->listed = 1;
        program_signal_wake(import->signal);
    }
    program_signal_unlock(import->signal);
}

static void releases_mirror(imported *import, mirror *released) {
    int releasing;
    program_signal_lock(import->signal);
    releasing = released->registered && !released->released;
    released->released = 1;
    program_signal_unlock(import->signal);
    if (releasing) {
        weivel_c_host_release(import->run->host, released->plugin, NULL);
    }
}

/**
 * Ends the import's traffic: no call is made across from now on, every call waiting fails, and every mirror is
 * released, so its holders hear it revoked; while the run is still standing its mirrors, the run releases them.
 */
static void ends(imported *import) {
    import_pending *pending;
    mirror **mirrors;
    size_t at;
    size_t count;
    program_signal_lock(import->signal);
    import->ended = 1;
    for (pending = import->pending; pending != NULL; pending = pending->next) {
        if (!pending->done) {
            pending->broken = 1;
            pending->done = 1;
        }
    }
    program_signal_wake(import->signal);
    count = import->setting_up ? 0 : import->mirror_count;
    mirrors = count == 0 ? NULL : malloc(count * sizeof *mirrors);
    if (mirrors != NULL) {
        memcpy(mirrors, import->mirrors, count * sizeof *mirrors);
    }
    program_signal_unlock(import->signal);
    for (at = 0; mirrors != NULL && at < count; at++) {
        releases_mirror(import, mirrors[at]);
    }
    free(mirrors);
}

static void read_import(void *data) {
    imported *import = data;
    weivel_standard_wire_buffer frame = WEIVEL_INIT(weivel_standard_wire_buffer);
    while (weivel_standard_wire_read_frame(import->connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_header header = WEIVEL_INIT(weivel_standard_wire_header);
        const uint8_t *payload = NULL;
        size_t payload_length = 0;
        if (weivel_standard_wire_frame_parse(frame.bytes, frame.length, &header, &payload, &payload_length) !=
            WEIVEL_STATUS_OK) {
            break;
        }
        if (header.kind == WEIVEL_STANDARD_WIRE_LIST) {
            keeps_the_list(import, payload, payload_length);
        } else if (header.kind == WEIVEL_STANDARD_WIRE_ANSWER) {
            hands_over(import, &header, payload, payload_length);
        }
    }
    weivel_standard_wire_buffer_release(&frame);
    ends(import);
    weivel_standard_wire_connection_close(import->connection);
}

/**
 * Waits until the list came or the connection ended, within LIST_DEADLINE_MILLIS, ending the wait for a stop request.
 * Answers 1 once listed; a list that has not come by then refuses the import, its connection ended.
 */
static int waits_for_the_list(imported *import) {
    int64_t deadline = program_now_millis() + LIST_DEADLINE_MILLIS;
    int listed;
    int late = 0;
    program_signal_lock(import->signal);
    while (!import->listed && !import->ended && !late) {
        program_signal_unlock(import->signal);
        late = program_now_millis() >= deadline;
        if (late || program_stop_is_requested(import->run->options.stop)) {
            weivel_standard_wire_interrupt(import->connection);
        }
        program_signal_lock(import->signal);
        if (!import->listed && !import->ended && !late) {
            program_signal_wait(import->signal, program_now_millis() + LIST_POLL_MILLIS);
        }
    }
    listed = (int)import->listed;
    program_signal_unlock(import->signal);
    if (!listed && late) {
        program_log(&import->run->options.log, WEIVEL_LOG_ERROR,
                    "The import from %s was refused: it listed nothing within %u milliseconds", import_endpoint(import),
                    (unsigned)LIST_DEADLINE_MILLIS);
    }
    return listed;
}

/** What one entry of the list says. */
typedef struct listed_entry {
    char *capability;
    char *import_name;
    char *identity;
    uint8_t fingerprint[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
} listed_entry;

static void free_listed(listed_entry *entry) {
    free(entry->capability);
    free(entry->import_name);
    free(entry->identity);
    memset(entry, 0, sizeof *entry);
}

static int reads_entry(crossing_reader *reader, listed_entry *entry) {
    memset(entry, 0, sizeof *entry);
    entry->capability = crossing_read_text(reader);
    entry->import_name = entry->capability == NULL ? NULL : crossing_read_text(reader);
    entry->identity = entry->import_name == NULL ? NULL : crossing_read_text(reader);
    if (entry->identity == NULL || entry->capability[0] == '\0' || entry->import_name[0] == '\0' ||
        entry->identity[0] == '\0' || !crossing_read_bytes(reader, entry->fingerprint, sizeof entry->fingerprint)) {
        free_listed(entry);
        return 0;
    }
    return 1;
}

static weivel_c_status hear_mirror_outcome(void *data, const weivel_c_outcome *outcome) {
    imported *import = data;
    program_signal_lock(import->signal);
    import->outcome = outcome->kind;
    program_signal_wake(import->signal);
    program_signal_unlock(import->signal);
    return WEIVEL_C_STATUS_OK;
}

static uint32_t mirror_activate(void *data, weivel_c_context *context, weivel_c_completion *completion,
                                const char **reason) {
    mirror *activated = data;
    size_t at;
    (void)completion;
    for (at = 0; at < activated->capability_count; at++) {
        mirrored *stand_in = activated->capabilities[at];
        if (weivel_c_context_provide_capability(context, stand_in->contract.capability, stand_in->definition, NULL,
                                                NULL) != WEIVEL_C_STATUS_OK) {
            *reason = "the mirror could not provide a capability it stands for";
            return WEIVEL_C_ENTRY_FAILED;
        }
    }
    return WEIVEL_C_ENTRY_DONE;
}

static int registers(imported *import, mirror *made) {
    weivel_manifest manifest = WEIVEL_INIT(weivel_manifest);
    weivel_c_entry entry = WEIVEL_INIT(weivel_c_entry);
    weivel_c_refusal refusal = WEIVEL_INIT(weivel_c_refusal);
    const char **provided = calloc(made->capability_count, sizeof *provided);
    weivel_c_status status;
    size_t at;
    if (provided == NULL) {
        return 0;
    }
    for (at = 0; at < made->capability_count; at++) {
        provided[at] = made->capabilities[at]->contract.capability;
    }
    manifest.import_name = made->import_name;
    manifest.api = 1;
    manifest.identity = made->identity;
    manifest.capabilities.provides.items = provided;
    manifest.capabilities.provides.count = (uint32_t)made->capability_count;
    entry.activate = mirror_activate;
    entry.data = made;
    status = weivel_c_host_register(import->run->host, &manifest, &entry, &made->plugin, &refusal);
    free(provided);
    if (status != WEIVEL_C_STATUS_OK) {
        program_log(&import->run->options.log, WEIVEL_LOG_ERROR,
                    "The mirror of %s, exported at %s, could not be registered: %s", made->import_name,
                    import_endpoint(import), refusal.detail != NULL ? refusal.detail : "the core refused it");
    }
    weivel_c_refusal_release(&refusal);
    program_signal_lock(import->signal);
    made->registered = status == WEIVEL_C_STATUS_OK;
    program_signal_unlock(import->signal);
    return status == WEIVEL_C_STATUS_OK;
}

/** Activates a registered mirror alone and waits for its outcome. Answers 1 once it is active. */
static int activates(imported *import, mirror *made) {
    weivel_c_activation activation = WEIVEL_INIT(weivel_c_activation);
    weivel_activation_plan plan = WEIVEL_INIT(weivel_activation_plan);
    uint32_t heard;
    activation.plugins = &made->plugin;
    activation.count = 1;
    activation.edge_source = WEIVEL_EDGES_CAPABILITIES;
    activation.listener.hear = hear_mirror_outcome;
    activation.listener.data = import;
    program_signal_lock(import->signal);
    import->outcome = 0;
    program_signal_unlock(import->signal);
    if (weivel_c_host_activate(import->run->host, &activation, &plan, NULL) != WEIVEL_C_STATUS_OK) {
        return 0;
    }
    heard = plan.order_count == 0 || plan.refusal_count > 0 ? WEIVEL_C_OUTCOME_REFUSED : 0;
    weivel_c_host_plan_release(import->run->host, &plan);
    program_signal_lock(import->signal);
    while (heard == 0 && import->outcome == 0) {
        program_signal_wait(import->signal, -1);
    }
    heard = heard != 0 ? heard : import->outcome;
    program_signal_unlock(import->signal);
    return heard == WEIVEL_C_OUTCOME_ACTIVE;
}

/** Answers 1 when a loaded library publishes the entry's contract alike, `contract` then made ready to cross. */
static int finds_contract(imported *import, const listed_entry *entry, crossing_contract *contract) {
    char *why = NULL;
    if (!crossing_contract_find(import->run, entry->capability, contract, &why)) {
        program_log(&import->run->options.log, WEIVEL_LOG_WARNING, "%s, exported at %s, is not imported: %s",
                    entry->capability, import_endpoint(import), why == NULL ? PROGRAM_UNMADE_DETAIL : why);
        free(why);
        return 0;
    }
    if (memcmp(contract->fingerprint, entry->fingerprint, sizeof contract->fingerprint) != 0) {
        program_log(&import->run->options.log, WEIVEL_LOG_WARNING,
                    "%s, exported at %s, is not imported: its contract there differs from the one a library loaded "
                    "here publishes",
                    entry->capability, import_endpoint(import));
        crossing_contract_free(contract);
        return 0;
    }
    return 1;
}

/** The mirror standing for the entry's provider, made and kept when there is none yet; NULL once memory ran out. */
static mirror *mirror_of(imported *import, listed_entry *entry) {
    mirror **grown;
    mirror *made;
    size_t at;
    for (at = 0; at < import->mirror_count; at++) {
        if (strcmp(import->mirrors[at]->import_name, entry->import_name) == 0) {
            return import->mirrors[at];
        }
    }
    made = calloc(1, sizeof *made);
    if (made == NULL) {
        return NULL;
    }
    made->import = import;
    program_signal_lock(import->signal);
    grown = realloc(import->mirrors, (import->mirror_count + 1) * sizeof *grown);
    if (grown != NULL) {
        import->mirrors = grown;
        import->mirrors[import->mirror_count++] = made;
    }
    program_signal_unlock(import->signal);
    if (grown == NULL) {
        free(made);
        return NULL;
    }
    made->import_name = entry->import_name;
    made->identity = entry->identity;
    entry->import_name = NULL;
    entry->identity = NULL;
    return made;
}

/** Adds one entry of the list to the mirror of its provider, as a stand-in for its capability. */
static void mirrors_entry(imported *import, listed_entry *entry, uint32_t index) {
    mirrored *stand_in = calloc(1, sizeof *stand_in);
    mirrored **grown;
    mirror *owner;
    if (stand_in == NULL || !finds_contract(import, entry, &stand_in->contract)) {
        free(stand_in);
        return;
    }
    stand_in->entry = index;
    owner = mirror_of(import, entry);
    grown = owner == NULL ? NULL : realloc(owner->capabilities, (owner->capability_count + 1) * sizeof *grown);
    if (grown != NULL) {
        owner->capabilities = grown;
        stand_in->mirror = owner;
    }
    if (grown == NULL || !mirror_make_definition(stand_in)) {
        crossing_contract_free(&stand_in->contract);
        free(stand_in->definition);
        free(stand_in);
        return;
    }
    owner->capabilities[owner->capability_count++] = stand_in;
}

/** Registers and activates each mirror the list made, each standing for one provider there. */
static void activates_mirrors(imported *import) {
    size_t at;
    for (at = 0; at < import->mirror_count; at++) {
        mirror *made = import->mirrors[at];
        int ended;
        program_signal_lock(import->signal);
        ended = (int)import->ended;
        program_signal_unlock(import->signal);
        if (ended || !registers(import, made)) {
            continue;
        }
        if (activates(import, made)) {
            program_log(&import->run->options.log, WEIVEL_LOG_INFO,
                        "%s, exported at %s, is provided here by a mirror standing for it", made->import_name,
                        import_endpoint(import));
        } else {
            program_log(&import->run->options.log, WEIVEL_LOG_ERROR,
                        "The mirror of %s, exported at %s, did not come out active", made->import_name,
                        import_endpoint(import));
        }
    }
}

static void mirrors_the_list(imported *import) {
    const weivel_c_log *log = &import->run->options.log;
    crossing_reader reader;
    uint32_t version = 0;
    uint32_t count = 0;
    uint32_t at;
    reader.at = import->list.bytes;
    reader.left = import->list.length;
    if (!crossing_read_u32(&reader, &version) || !crossing_read_u32(&reader, &count)) {
        program_log(log, WEIVEL_LOG_ERROR, "The import from %s is refused: its export list cannot be read",
                    import_endpoint(import));
        return;
    }
    if (version != WEIVEL_STANDARD_WIRE_VERSION) {
        program_log(log, WEIVEL_LOG_ERROR,
                    "The import from %s is refused: the program there speaks wire version %u, and this one %u",
                    import_endpoint(import), (unsigned)version, (unsigned)WEIVEL_STANDARD_WIRE_VERSION);
        return;
    }
    for (at = 0; at < count; at++) {
        listed_entry entry;
        if (!reads_entry(&reader, &entry)) {
            program_log(log, WEIVEL_LOG_ERROR, "The import from %s stops at an entry of its export list it cannot read",
                        import_endpoint(import));
            break;
        }
        mirrors_entry(import, &entry, at);
        free_listed(&entry);
    }
    activates_mirrors(import);
}

/** Ends the import's setting up, releasing its mirrors at once when its connection ended meanwhile. */
static void ends_its_setting_up(imported *import) {
    int ended;
    program_signal_lock(import->signal);
    import->setting_up = 0;
    ended = (int)import->ended;
    program_signal_unlock(import->signal);
    if (ended) {
        ends(import);
    }
}

static int starts_reading(imported *import) {
    import->setting_up = 1;
    weivel_standard_wire_connection_retain(import->connection);
    import->reading = program_thread_start(read_import, import);
    if (import->reading == NULL) {
        weivel_standard_wire_connection_close(import->connection);
        return 0;
    }
    return 1;
}

static void imports_one(program_run *run, const weivel_standard_host_import *planned) {
    imported *import = &run->imports->items[run->imports->count];
    import->run = run;
    import->planned = planned;
    import->signal = program_signal_make();
    if (import->signal == NULL || !connects(import)) {
        program_signal_free(import->signal);
        memset(import, 0, sizeof *import);
        return;
    }
    if (!starts_reading(import)) {
        weivel_standard_wire_connection_close(import->connection);
        program_signal_free(import->signal);
        memset(import, 0, sizeof *import);
        return;
    }
    run->imports->count++;
    if (waits_for_the_list(import)) {
#if defined(WEIVEL_C_TESTING)
        if (weivel_c_testing_before_mirrors != NULL) {
            weivel_c_testing_before_mirrors(import->signal, &import->ended);
        }
#endif
        mirrors_the_list(import);
    }
    ends_its_setting_up(import);
}

void program_import(program_run *run) {
    const weivel_standard_host_plan *plan = &run->plan;
    size_t at;
    if (!WEIVEL_STANDARD_HOLDS(weivel_standard_host_plan, plan, import_count) || plan->import_count == 0 ||
        plan->imports == NULL) {
        return;
    }
    run->imports = calloc(1, sizeof *run->imports);
    if (run->imports == NULL || (run->imports->items = calloc(plan->import_count, sizeof(imported))) == NULL) {
        program_log(&run->options.log, WEIVEL_LOG_ERROR, "The imports could not be made: out of memory");
        free(run->imports);
        run->imports = NULL;
        return;
    }
    for (at = 0; at < plan->import_count; at++) {
        imports_one(run, &plan->imports[at]);
    }
}

void program_end_imports(program_run *run) {
    size_t at;
    for (at = 0; run->imports != NULL && at < run->imports->count; at++) {
        imported *import = &run->imports->items[at];
        program_signal_lock(import->signal);
        import->ended = 1;
        program_signal_unlock(import->signal);
        weivel_standard_wire_interrupt(import->connection);
        program_thread_join(import->reading);
        import->reading = NULL;
        ends(import);
        weivel_standard_wire_connection_close(import->connection);
        import->connection = NULL;
    }
}

void program_free_imports(program_run *run) {
    size_t at;
    size_t mirror;
    if (run->imports == NULL) {
        return;
    }
    for (at = 0; at < run->imports->count; at++) {
        imported *import = &run->imports->items[at];
        for (mirror = 0; mirror < import->mirror_count; mirror++) {
            mirror_free(import->mirrors[mirror]);
        }
        free(import->mirrors);
        crossing_bytes_free(&import->list);
        program_signal_free(import->signal);
    }
    free(run->imports->items);
    free(run->imports);
    run->imports = NULL;
}
