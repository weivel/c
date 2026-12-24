#ifndef WEIVEL_C_HOST_LIBRARIES_H
#define WEIVEL_C_HOST_LIBRARIES_H

/**
 * @file
 * What the sources of C libraries as host services share. None of it is exported from the shared library.
 *
 * A library's record, its services and their objects live until weivel_c_host_free, so an object a consumer still
 * holds after the library was unloaded is still memory it may read, and a call through it is refused by the record's
 * references rather than reaching a closed binary.
 */

#include <stddef.h>
#include <stdint.h>

#include <weivel/c/host/library.h>

#include "host.h"
#include "references.h"

/** A declared function of the bytes kind, as WEIVEL_STANDARD_FUNCTION_BYTES gives its signature. */
typedef int32_t (*library_function)(const uint8_t *input, size_t input_length, uint8_t **output,
                                    size_t *output_length);

/** A declaration's release symbol. */
typedef void (*library_release)(uint8_t *buffer);

/** A declared function of the definition kind, as WEIVEL_STANDARD_FUNCTION_DEFINITION gives its signature. */
typedef const void *(*library_definition)(void);

/** A definition's declared description, as the declaration's `descriptions` gives its signature. */
typedef const struct weivel_standard_description *(*library_description)(void);

/** The smallest `size` a definition's struct may have: the `size` and one pointer under the platform's alignment. */
#define WEIVEL_C_DEFINITION_FLOOR (2 * sizeof(void *))

/**
 * One declared service. Its object comes first, so the object a consumer calls through leads back to it. A service
 * that declares a definition is registered as `definition` instead, and its object is left empty.
 */
typedef struct library_service {
    weivel_c_library_service object;
    weivel_c_library *library;
    library_function *functions;
    char **names;
    char *id;
    /** What its definition's symbol answered, the very pointer registered; NULL for a service of bytes functions. */
    const void *definition;
    /** The description declared for the definition, checked; NULL for a service that declares none. */
    const struct weivel_standard_description *description;
    weivel_handle registration;
    /** 1 while its registration under WEIVEL_HOST stands. */
    uint32_t registered;
    /** 1 for a service its load withheld: bound and never registered, so only the loader reaches it. */
    uint32_t withheld;
    /**
     * 1 while a definition service holds a reference on its library: from its load until the core tells the host
     * nothing holds it any more, or until the host is freed; guarded by the host's lock.
     */
    uint32_t holds_reference;
} library_service;

/** A contract the declaration publishes, its description answered once at the load and checked. */
typedef struct library_contract {
    char *capability;
    const struct weivel_standard_description *description;
} library_contract;

struct weivel_c_library {
    weivel_c_host *host;
    /** The host's next library, the one loaded before; guarded by the host's lock. */
    weivel_c_library *next;
    weivel_c_references references;
    void *binary;
    library_release release;
    /** 1 once an unload or the destroy took the library; guarded by the host's lock. */
    uint32_t unloaded;
    /** How many of its definition services hold a reference on it; guarded by the host's lock. */
    uint32_t definitions_holding;
    uint32_t service_count;
    library_service *services;
    uint32_t contract_count;
    library_contract *contracts;
};

/** Calls one declared function through a service's object; what every object's `call` is. */
weivel_c_status weivel_c_host_call_library(const weivel_c_library_service *service, uint32_t function,
                                           const uint8_t *input, size_t input_length,
                                           weivel_c_library_answer *answer);

/** Closes the binary of a library, a plugin entry's or one loaded as host services. Answers 1, or 0 when refused. */
int weivel_c_host_close_library_binary(void *binary);

/** Closes the binary of a library loaded as host services, as weivel_c_host_close_library_binary answers. */
int weivel_c_host_close_service_library(weivel_c_library *library);

/** Tells the sink that a library's binary did not close, unless the host has been destroyed, which is quiet after. */
void weivel_c_host_report_unclosed(weivel_c_host *host, const char *text);

/** Drops a reference on a library, closing its binary when it was the last one, and reports when that fails. */
void weivel_c_host_drop_library_reference(weivel_c_library *library);

/**
 * Lets go of the reference a definition service holds, closing the binary when it was the last one. Answers 1 when it
 * held one, which only one caller is ever answered.
 */
int weivel_c_host_release_definition(library_service *service);

/** The service ids a load binds without registering them, each read only during the load. */
typedef struct library_withholding {
    const char *const *ids;
    uint32_t count;
} library_withholding;

/** 1 when `withholding` names `id`, else 0. */
int weivel_c_host_is_withheld(const library_withholding *withholding, const char *id);

/** The id a later service of the declaration repeats from an earlier one, the declaration's own text, or NULL. */
const char *weivel_c_host_repeated_id(const weivel_standard_library *declaration);

/**
 * The first declared id a registration under the host's core stands for now, whoever owns it, the declaration's own
 * text; NULL when none does.
 *
 * @implNote It reads the layer's records of every context rather than getting the id as WEIVEL_HOST: the host holds
 * what a get hands it, so a get would leave it holding the registration it found and hearing it revoked later.
 * Every registration under the core is made through a context, so the records see each one; a registration whose
 * ending the layer has not yet taken in reads as standing, which refuses a load the core would have taken.
 */
const char *weivel_c_host_find_registered_id(weivel_c_host *host, const weivel_standard_library *declaration,
                                             const library_withholding *withholding);

/** Under the host's lock: 1 when a library the host loaded and has not unloaded declares `id` and does not withhold it. */
int weivel_c_host_a_live_library_declares_held(weivel_c_host *host, const char *id);

/**
 * Under the host's lock: the service of `library`, not withheld, whose id another library on the host's list, not yet
 * unloaded, declares too and does not withhold, or a service the host registered or is registering holds, or NULL. It covers a library whose load
 * has kept it and not finished registering, and a host registration whose core call has not answered yet, which no
 * record and no get sees.
 */
const library_service *weivel_c_host_service_already_held(weivel_c_host *host, const weivel_c_library *library);

#endif
