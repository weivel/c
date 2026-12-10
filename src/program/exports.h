#ifndef WEIVEL_C_PROGRAM_EXPORTS_H
#define WEIVEL_C_PROGRAM_EXPORTS_H

/**
 * @file
 * What the export's two sources share: a served export, its connections, the handles each connection's calls
 * answered, and the threads its blocking calls run on. None of it is exported.
 */

#include "crossing.h"

/** One implementation an export serves, an entry of the list it writes first on every connection. */
typedef struct export_entry {
    const crossing_contract *contract;
    const void *implementation;
    char *import_name;
    char *identity;
} export_entry;

/**
 * A handle a call answered, kept by its connection under the id the other side names it by until it is released: by a
 * one-way release, or when the connection drops. A release asked while a call reading it is in flight waits until
 * that call returns.
 */
typedef struct served_handle {
    struct served_handle *next;
    uint64_t id;
    void *pointer;
    /** Its type, as the description names it, the contract's own text. */
    const char *type;
    const export_entry *entry;
    /** How many calls in flight read it now. */
    uint32_t uses;
    /** 1 once its release was asked, by the other side or by the drop. */
    uint32_t released;
} served_handle;

/** The thread a blocking call runs on. */
typedef struct served_worker {
    struct served_worker *next;
    program_thread *thread;
    uint32_t finished;
} served_worker;

typedef struct served_export served_export;

/** One connection an export accepted, read by a thread of its own. */
typedef struct served_connection {
    struct served_connection *next;
    served_export *export;
    /** The reader's reference; a writer takes its own while the connection is not dropped. */
    weivel_standard_wire_connection *connection;
    program_thread *reading;
    /** Guards every field below. */
    program_signal *signal;
    /** 1 once the reader stopped, after which nothing is written to the connection. */
    uint32_t dropped;
    /** 1 once the reader has given its reference back and returns. */
    uint32_t reading_ended;
    served_handle *handles;
    uint64_t last_id;
    served_worker *workers;
} served_connection;

/** One export of the plan, from its listen until the run ends. */
struct served_export {
    program_run *run;
    const weivel_standard_host_export *planned;
    weivel_standard_wire_listener *listener;
    program_thread *accepting;
    /** The contracts of the capabilities it may serve, each made ready at the listen. */
    crossing_contract *contracts;
    size_t contract_count;
    /** Guards every field below; its entries are written once, before `open`, and only read after. */
    program_signal *signal;
    uint32_t open;
    uint32_t closing;
    export_entry *entries;
    size_t entry_count;
    served_connection *connections;
};

struct crossing_exports {
    served_export *items;
    size_t count;
};

/**
 * Serves one frame the reader read: a call, made on the reader for an operation that cannot block and on a worker
 * for one that may, or a one-way release. Answers 0 for a frame no export takes, which ends the connection.
 */
int served_dispatch(served_connection *served, const weivel_standard_wire_header *header, const uint8_t *payload,
                    size_t payload_length);

/** Writes a frame unless the connection was dropped. Answers 1 once it was written. */
int served_write(served_connection *served, const crossing_bytes *frame);

/**
 * Drops a connection once its reader stopped: nothing is written to it after, and every handle it holds is released,
 * at once or as the last call reading it returns.
 */
void served_drop(served_connection *served);

/** Frees what is left of a connection's handles once nothing reads them. */
void served_free_handles(served_connection *served);

/** Frees a connection, once its reader has ended: joins its reader and every worker, waiting for those in flight. */
void served_connection_free(served_connection *served);

/** Frees an export and every connection it holds. */
void served_export_free(served_export *export);

#endif
