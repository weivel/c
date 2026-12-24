#ifndef WEIVEL_C_CONTEXT_CONTEXTS_H
#define WEIVEL_C_CONTEXT_CONTEXTS_H

/**
 * @file
 * What the sources of the `context` module share. None of it is exported from the shared library.
 *
 * The locks, in the one order they are ever taken: the layer lock, which only the wrapper takes and under which a
 * call's answered step runs; then the lock of the contexts; then the lock of the handles table. Nothing here calls
 * into the core, a callback, the log or the error sink while it holds the lock of the contexts.
 *
 * Every entry of the handles table that is not a plugin's is a weivel_c_record of these contexts, so the table a
 * host gives its contexts is used for nothing else of those kinds.
 */

#include <weivel/c/context.h>

#include "../core/mutex.h"
#include "../core/wrapper.h"

/** What a registration's object is. */
typedef enum weivel_c_registration_flavour {
    WEIVEL_C_REGISTRATION_PLAIN = 0,
    /** A weivel_c_methods, registered by weivel_c_context_register_methods. */
    WEIVEL_C_REGISTRATION_METHODS = 1,
    /**
     * The host's registration of an id it offers each plugin on its own: a plugin reaching it is answered the object
     * offered to it (weivel_c_contexts_offer), and a plugin offered none is answered nothing.
     */
    WEIVEL_C_REGISTRATION_OFFERED_TO_EACH = 2
} weivel_c_registration_flavour;

/**
 * What the contexts keep for one plugin under an id: the object offered to it alone, NULL for none, and whether the id
 * is withheld from it, when it is answered nothing under it whoever registered it. An offer stands beside a withholding.
 */
typedef struct weivel_c_offer {
    struct weivel_c_offer *next;
    weivel_handle plugin;
    void *object;
    int withheld;
    char id[1];
} weivel_c_offer;

/**
 * A contract a loaded library publishes: the description an implementation of `capability` is checked against at its
 * provide, kept until its `publisher` withdraws it.
 */
typedef struct weivel_c_contract {
    struct weivel_c_contract *next;
    const void *publisher;
    const struct weivel_standard_description *description;
    char capability[1];
} weivel_c_contract;

/** What a record stands for. */
typedef enum weivel_c_record_kind {
    WEIVEL_C_RECORD_SERVICE = 1,
    WEIVEL_C_RECORD_IMPLEMENTATION = 2,
    WEIVEL_C_RECORD_SERVICE_WATCH = 3,
    WEIVEL_C_RECORD_CAPABILITY_WATCH = 4,
    WEIVEL_C_RECORD_WANT = 5
} weivel_c_record_kind;

typedef struct weivel_c_record weivel_c_record;

/**
 * The layer's object for one handle the core answered a plugin: a registration, an implementation, a watch or a want,
 * with the id it was asked under and what the plugin gave with it.
 *
 * @implNote A record is freed only by the thread dispatching, or once the core is destroyed: by the step it carries,
 * by the listener that settled its want or called back with it, or by its context ending its entries. A callback
 * therefore never has a record, or the id text it was handed from one, freed under it by another thread.
 *
 * - `ended` is 1 once what the record stands for ended, so no callback is begun for it afterwards. A plugin's own
 *   ending sets it only once the core has answered that ending OK, under the layer lock, so a settlement the core had
 *   already queued still finds the record and settles it.
 * - `retiring` is 1 while the freeing belongs to one path that has not run yet: the step an ending queued, or the
 *   dispatch that claimed a want to settle it.
 * - `calling` is 1 while the dispatch is inside a callback that was handed the record's id; whoever ends the record
 *   meanwhile leaves the freeing to the dispatch, which frees it once the callback returns.
 *
 * Whoever would free a record that is retiring or calling instead leaves it, moving it to the orphans when its
 * context is freed.
 */
struct weivel_c_record {
    weivel_c_step step;
    weivel_c_contexts *contexts;
    /** NULL once the context was freed while the record's step still waited. */
    weivel_c_context *context;
    weivel_c_record *previous;
    weivel_c_record *next;
    weivel_handle handle;
    weivel_handle plugin;
    uint32_t kind;
    uint32_t ended;
    uint32_t retiring;
    uint32_t calling;
    /** 1 while a want holds the reservation of the one holding its settlement may hand over. */
    uint32_t holding_reserved;
    /** For a registration, a weivel_c_registration_flavour. */
    uint32_t flavour;
    /** For a registration, 1 when the core keeps its holdings until each is released. */
    uint32_t awaits_releases;
    /** The provider's object, for a registration and an implementation. */
    void *object;
    weivel_c_capacity_answerer answerer;
    weivel_c_want_callback want_callback;
    weivel_c_service_watcher service_watcher;
    weivel_c_capability_watcher capability_watcher;
    /** The service or capability id, in the record's own block. */
    const char *id;
};

typedef struct weivel_c_listener_slot {
    uint64_t registration;
    weivel_c_plugin_listener listener;
} weivel_c_listener_slot;

struct weivel_c_context {
    weivel_c_contexts *contexts;
    weivel_c_context *previous;
    weivel_c_context *next;
    weivel_handle plugin;
    const weivel_manifest *manifest;
    uint64_t token;
    weivel_c_record *records;
    weivel_c_listener_slot *slots;
    uint32_t slot_count;
    uint32_t slot_capacity;
    uint64_t last_registration;
    /** 1 once weivel_c_context_detach was called; guarded by the lock of the contexts. */
    uint32_t detached;
    /**
     * The sequence of the last event drained before the context was made. An event at or before it that names the
     * context's plugin named an earlier plugin the core issued the same handle to, and never reaches this one.
     */
    uint64_t first_sequence;
};

/** @implNote `lock` guards every list and count here, each context's lists, and each record's flags. */
struct weivel_c_contexts {
    weivel_c_mutex lock;
    weivel_c_core *core;
    weivel_c_handles *handles;
    weivel_c_timer *timer;
    weivel_c_log log;
    /** Where the memory of the records and of the contexts comes from. */
    weivel_c_allocator allocator;
    weivel_c_context *first;
    /** Records whose context was freed while their step waited. */
    weivel_c_record *orphans;
    /** Every object offered to one plugin alone, the last offered first. */
    weivel_c_offer *offers;
    /** Every contract published, the last published first, no two of one capability. */
    weivel_c_contract *contracts;
    uint32_t context_count;
    uint32_t record_count;
};

/** A registration's answered step and what it works on: the context to keep under the plugin the core answered. */
typedef struct weivel_c_context_keeping {
    weivel_c_context *context;
    const weivel_handle *answered;
    /** 1 once the step made the context's entry. */
    uint32_t kept;
} weivel_c_context_keeping;

/**
 * Makes a context for a plugin not registered yet and reserves its entry in the handles table, so the registration's
 * answered step, weivel_c_context_keep_answered, needs no memory. WEIVEL_C_STATUS_OUT_OF_MEMORY, nothing made and
 * nothing reserved, when memory ran out.
 */
weivel_c_status weivel_c_context_prepare(weivel_c_contexts *contexts, const weivel_manifest *manifest,
                                         weivel_c_context **context);

/**
 * The answered step of a plugin's registration: `data` is a weivel_c_context_keeping. It keeps the prepared context
 * under the handle the core answered, in the reserved entry, before any event naming that plugin can be heard, and
 * hears nothing drained before it.
 */
weivel_c_status weivel_c_context_keep_answered(void *data);

/** Gives back what weivel_c_context_prepare took, for a context its answered step did not keep. */
void weivel_c_context_discard_prepared(weivel_c_context *context);

/** A call's answered step and what it works on: the record to keep under the handle the core just answered. */
typedef struct weivel_c_keeping {
    weivel_c_record *record;
    const weivel_handle *answered;
    /** 1 once the step used the record's reservation, whatever the addition into it answered. */
    int reservation_used;
} weivel_c_keeping;

/**
 * Replaces the allocator the records and the contexts are made with: the seam a test fails an allocation through.
 * What was made before must have been made by an allocator whose memory the new one releases.
 */
void weivel_c_contexts_replace_allocator(weivel_c_contexts *contexts, const weivel_c_allocator *allocator);

/**
 * Makes a record of `kind` for `context` with its own copy of `id`, and reserves its entry in the handles table, and
 * for a want the one holding its settlement may hand over: everything a call that answers a handle of the plugin's
 * own needs, taken before the core is asked, so nothing can fail once the core has answered. NULL when memory ran
 * out, with nothing made and nothing reserved.
 */
weivel_c_record *weivel_c_record_prepare(weivel_c_context *context, uint32_t kind, const char *id);

/**
 * Frees a prepared record the core answered no handle for, or one its answered step could not keep, and gives back
 * each reservation it took that was not used.
 */
void weivel_c_record_abandon(const weivel_c_keeping *keeping);

/**
 * The answered step of a call that answers a handle of the plugin's own: `data` is a weivel_c_keeping. It fills the
 * entry its record reserved and needs no memory, so no event names a handle the table lacks for want of it. It fails
 * only for a handle the table already holds, and says in the keeping whether it used the reservation.
 */
weivel_c_status weivel_c_record_keep_answered(void *data);

/** Under the lock of the contexts: the record kept under `handle` when it is of `kind`, ended or not; else NULL. */
weivel_c_record *weivel_c_record_find(weivel_c_contexts *contexts, weivel_handle handle, uint32_t kind);

/** Copies the record kept under `handle` when it is of `kind` and not ended. Answers 0 when there is none. */
int weivel_c_record_read(weivel_c_contexts *contexts, weivel_handle handle, uint32_t kind, weivel_c_record *copy);

/**
 * The record kept under `handle` when it is of `kind` and not ended, marked as called back with until
 * weivel_c_record_put_back; else NULL. Only the dispatching thread calls it, around one callback.
 */
weivel_c_record *weivel_c_record_borrow(weivel_c_contexts *contexts, weivel_handle handle, uint32_t kind);

/** Ends a borrowing, and frees the record when it was ended meanwhile and no step is left to free it. */
void weivel_c_record_put_back(weivel_c_record *record);

/** As weivel_c_record_borrow, and ends the record for every later reader: what settles a want exactly once. */
weivel_c_record *weivel_c_record_claim(weivel_c_contexts *contexts, weivel_handle handle, uint32_t kind);

/**
 * Hands a claimed want's settlement over: records that its plugin holds the registration `implementation`, into the
 * room the want reserved for it, and answers the provider's object, as weivel_c_contexts_hold answers it.
 */
weivel_c_status weivel_c_record_hold_settled(weivel_c_record *want, weivel_handle plugin,
                                             weivel_handle implementation, void **object);

/** Ends and frees a claimed record at once. Only the dispatching thread calls it. */
void weivel_c_record_end_in_dispatch(weivel_c_record *record);

/**
 * 1 while a registration of `id` that a context keeps stands, the host's own context's among them; else 0. It reads the
 * layer's records and asks the core nothing, so nobody comes to hold the registration by it, as a get would.
 */
int weivel_c_contexts_have_registered(weivel_c_contexts *contexts, const char *id);

/** Ends every record of a context. With `freeing`, a record whose step still waits is moved to the orphans. */
void weivel_c_records_end(weivel_c_context *context, int freeing);

/** Frees the records of a list whose entries have ended and whose steps can no longer run. */
void weivel_c_records_free(weivel_c_record *first);

/**
 * Ends the entries of the records of a list, each only while the table still keeps that very record, and frees them:
 * what freeing the contexts does once the core is destroyed.
 */
void weivel_c_records_discard(weivel_c_record *first);

/**
 * Records that `plugin` holds the registration or implementation `handle`, and answers the provider's object.
 * Answers WEIVEL_C_STATUS_FAILED, `*object` NULL and no reservation used, when the layer holds no record of `kind`
 * for the handle; WEIVEL_C_STATUS_NONE, `*object` NULL, nothing recorded and no reservation used, for a registration
 * offered to each plugin on its own that offers `plugin` nothing; any other failure is the table's, with `*object`
 * still answered. With `reserved` the holding goes
 * into room its caller reserved in the handles table, and then the table cannot fail.
 */
weivel_c_status weivel_c_contexts_hold(weivel_c_contexts *contexts, weivel_handle plugin, weivel_handle handle,
                                       uint32_t kind, int reserved, void **object);

/**
 * Registers under `id` through `context`, the host's own, the registration standing for every object offered under
 * `id` to one plugin alone. Answers as weivel_c_context_register_service does.
 */
weivel_c_status weivel_c_context_register_offered(weivel_c_context *context, const char *id,
                                                  weivel_handle *registration, weivel_c_refusal *refusal);

/**
 * Offers `object` to `plugin` alone under `id`, for every reach of a registration of `id` made by
 * weivel_c_context_register_offered. Answers WEIVEL_C_STATUS_OK; WEIVEL_C_STATUS_MISUSE for an id offered to `plugin`
 * already; WEIVEL_C_STATUS_OUT_OF_MEMORY.
 */
weivel_c_status weivel_c_contexts_offer(weivel_c_contexts *contexts, weivel_handle plugin, const char *id,
                                        void *object);

/**
 * Withholds `id` from `plugin`: every later reach of a service under it is answered nothing, one offered to the plugin
 * included. Answers WEIVEL_C_STATUS_OK or WEIVEL_C_STATUS_OUT_OF_MEMORY.
 */
weivel_c_status weivel_c_contexts_withhold(weivel_c_contexts *contexts, weivel_handle plugin, const char *id);

/** Under the lock of the contexts: 1 when `id` is withheld from `plugin`, else 0. */
int weivel_c_contexts_is_withheld(weivel_c_contexts *contexts, weivel_handle plugin, const char *id);

/** Under the lock of the contexts: forgets what was withheld from `plugin`, which the core has forgotten. */
void weivel_c_contexts_forget_withheld(weivel_c_contexts *contexts, weivel_handle plugin);

/** Withdraws what was offered to `plugin` under `id`. Answers 1 when an offer was withdrawn, else 0. */
int weivel_c_contexts_withdraw_offer(weivel_c_contexts *contexts, weivel_handle plugin, const char *id);

/** Under the lock of the contexts: what was offered to `plugin` under `id`, or NULL. */
void *weivel_c_contexts_offered_to(weivel_c_contexts *contexts, weivel_handle plugin, const char *id);

/** Frees every offer, once the contexts are freed. */
void weivel_c_contexts_free_offers(weivel_c_contexts *contexts);

/**
 * Publishes `description`, checked already, as the contract of `capability` on behalf of `publisher`, so every provide
 * of the capability is checked against it until weivel_c_contexts_withdraw_contracts. The description is read under
 * the lock of the contexts alone, so it may be closed with its library once the withdraw returned. Answers
 * WEIVEL_C_STATUS_OK; WEIVEL_C_STATUS_MISUSE for a capability a contract is published for already;
 * WEIVEL_C_STATUS_OUT_OF_MEMORY.
 */
weivel_c_status weivel_c_contexts_publish_contract(weivel_c_contexts *contexts, const void *publisher,
                                                   const char *capability,
                                                   const struct weivel_standard_description *description);

/** Withdraws every contract `publisher` published. */
void weivel_c_contexts_withdraw_contracts(weivel_c_contexts *contexts, const void *publisher);

/** Frees every contract, once the contexts are freed. */
void weivel_c_contexts_free_contracts(weivel_c_contexts *contexts);

/**
 * Checks `implementation` against the contract published for `capability`, if one is: it offers an operation of the
 * contract's description that answers a status when the function pointer at the operation's offset lies within its
 * `size` and is not NULL. An operation past the first shape of the contract's struct is never asked for, since a later
 * revision added it. Answers WEIVEL_C_STATUS_OK, with `*missing` NULL, when it offers every such operation or no
 * contract is published; WEIVEL_C_STATUS_CONTRACT_MISMATCH with `*missing` the caller's copy of the first such
 * operation's name, in the description's order, it does not offer; WEIVEL_C_STATUS_OUT_OF_MEMORY.
 */
weivel_c_status weivel_c_contexts_check_contract(weivel_c_contexts *contexts, const char *capability,
                                                 const void *implementation, char **missing);

/** 1 while anything is offered under `id` to any plugin, else 0. */
int weivel_c_contexts_offer_stands(weivel_c_contexts *contexts, const char *id);

/**
 * The object of a registration `plugin` made under `id` and has not ended, of `flavour` unless `flavour` is -1, as
 * `*object`. Answers WEIVEL_C_STATUS_OK, or WEIVEL_C_STATUS_NONE with `*object` NULL.
 */
weivel_c_status weivel_c_contexts_registered_by(weivel_c_contexts *contexts, weivel_handle plugin, const char *id,
                                                int flavour, void **object);

/**
 * The object of the implementation `plugin` provided of the capability `id` and has not ended, as `*object`. Answers
 * WEIVEL_C_STATUS_OK, or WEIVEL_C_STATUS_NONE with `*object` NULL.
 */
weivel_c_status weivel_c_contexts_implemented_by(weivel_c_contexts *contexts, weivel_handle plugin, const char *id,
                                                 void **object);

/** 1 once the context was detached from its plugin, so no call through it may reach the core. */
int weivel_c_context_is_detached(weivel_c_context *context);

/**
 * The guard every call through a context gives the wrapper (see weivel_c_answered_step): `data` is the context, and a
 * detached one answers WEIVEL_C_STATUS_DETACHED. It runs under the layer lock, where the forget's answered step
 * detaches it, so a call either reaches the core before the forget or not at all.
 *
 * @implNote A call also asks weivel_c_context_is_detached first, which spares its preparations; only this answer,
 * made under the lock the detach is made under, is the one that holds when the core is called.
 */
weivel_c_status weivel_c_context_guard(void *data);

/**
 * The context of the plugin `event` names as `plugin`, or NULL, also when the event was drained before the context
 * was made and so names an earlier plugin that held the handle. Only the dispatching thread may use what it answers.
 */
weivel_c_context *weivel_c_contexts_context_of(weivel_c_contexts *contexts, weivel_handle plugin,
                                               const weivel_c_event *event);

/** Tells the error sink of a failure met for `event`, which may be NULL. */
void weivel_c_contexts_report(weivel_c_contexts *contexts, uint32_t kind, weivel_c_status status,
                              const weivel_c_event *event, const char *text);

/** Reports a callback's answer to the error sink when it is a failure. */
void weivel_c_contexts_called_back(weivel_c_contexts *contexts, weivel_c_status answered,
                                   const weivel_c_event *event);

/** Hands the host's log one line. */
void weivel_c_contexts_write_log(weivel_c_contexts *contexts, const weivel_c_log_record *record,
                                 const weivel_c_event *event);

/** Has every listener of `context` hear `told`, in the order they were added; a NULL context hears nothing. */
void weivel_c_context_emit(weivel_c_context *context, const weivel_c_plugin_event *told, const weivel_c_event *event);

/** The one listener the contexts add to their core. */
weivel_c_status weivel_c_contexts_hear(void *data, weivel_c_core *core, const weivel_c_event *event);

/** Puts one capacity question to the registration it names and reports the answer. */
void weivel_c_contexts_answer_capacity(weivel_c_contexts *contexts, const weivel_c_event *event);

/** A refusal as a callback is handed it: the event's own texts, with nothing to release. */
weivel_c_refusal weivel_c_contexts_refusal_of(const weivel_refusal *refusal, const char *subject, uint32_t has_fix);

/**
 * Ends in the core what a handle of the context's own plugin stands for, of `kind` or `other_kind`, and retires its
 * record once the core has answered OK. Answers WEIVEL_C_STATUS_NONE, asking the core nothing, for a handle that names
 * no such record of the plugin's that has not ended.
 */
weivel_c_status weivel_c_context_end_handle(weivel_c_context *context, weivel_handle handle, uint32_t kind,
                                            uint32_t other_kind, weivel_c_refusal *refusal);

#endif
