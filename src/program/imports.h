#ifndef WEIVEL_C_PROGRAM_IMPORTS_H
#define WEIVEL_C_PROGRAM_IMPORTS_H

/**
 * @file
 * What the import's two sources share: one import of the plan, the calls waiting on its connection, and the mirrors
 * standing in for the implementations the other program exports. None of it is exported.
 */

#include "crossing.h"

/** A call made across and waiting for its answer. */
typedef struct import_pending {
    struct import_pending *next;
    uint64_t call;
    /** 1 once answered or failed. */
    uint32_t done;
    /** 1 when the connection ended before the answer came. */
    uint32_t broken;
    uint32_t status;
    /** The answer's payload, its own copy. */
    crossing_bytes answer;
} import_pending;

/** A block a decoded answer holds that no release of the contract frees, kept until the mirror is freed. */
typedef struct kept_block {
    struct kept_block *next;
    void *block;
} kept_block;

typedef struct imported imported;
typedef struct mirror mirror;

/**
 * One capability a mirror provides: a stand-in definition laid out by the contract's description, its context this
 * record, each of whose operations is made in the other program against one entry of its list.
 */
typedef struct mirrored {
    mirror *mirror;
    crossing_contract contract;
    /** Its index in the other program's list, which every call it makes names. */
    uint32_t entry;
    void *definition;
} mirrored;

/**
 * A mirror plugin: registered with the provider's import name and identity, it provides each capability that provider
 * exports, as the other program's list names them.
 */
struct mirror {
    imported *import;
    char *import_name;
    char *identity;
    mirrored **capabilities;
    size_t capability_count;
    weivel_handle plugin;
    /** Guarded by the import's lock, as every field below. */
    uint32_t registered;
    uint32_t released;
    kept_block *kept;
};

/** One import of the plan, from its connect until the host is gone. */
struct imported {
    program_run *run;
    const weivel_standard_host_import *planned;
    /** The run's reference, given back at the import's end, after the reader's own. */
    weivel_standard_wire_connection *connection;
    program_thread *reading;
    /** Guards every field below. */
    program_signal *signal;
    uint32_t listed;
    /**
     * 1 while the run reads the list and stands its mirrors, during which a connection ending leaves releasing them to
     * the run, which does so before it activates the plan's plugins.
     */
    uint32_t setting_up;
    /** The kind of the outcome a mirror's activation was heard with, 0 until it was. */
    uint32_t outcome;
    /** 1 once the connection ended, after which no call is made across. */
    uint32_t ended;
    crossing_bytes list;
    import_pending *pending;
    uint64_t last_call;
    mirror **mirrors;
    size_t mirror_count;
};

struct crossing_imports {
    imported *items;
    size_t count;
};

/** Lays out a capability's stand-in definition. Answers 1, or 0 once memory ran out. */
int mirror_make_definition(mirrored *made);

/** Frees what a mirror holds, the mirror included. */
void mirror_free(mirror *mirror);

#endif
