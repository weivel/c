#include "libraries.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <weivel/contracts.h>

#include "../context/contexts.h"
#include "../core/binary.h"

#define END_OF(type, field) (offsetof(type, field) + sizeof(((type *)0)->field))
#define FIRST_DECLARATION_SIZE END_OF(weivel_standard_library, storage)
#define FIRST_FAILURE_SIZE END_OF(weivel_c_library_load_failure, refusal)
#define FIRST_REFUSAL_SIZE END_OF(weivel_standard_refusal, storage)

#if defined(WEIVEL_C_TESTING)
/**
 * When not 0, how many registrations of a library's services from now the one refused as out of memory is: 1 refuses
 * the next. The seam a test fails a later service's registration through.
 */
uint32_t weivel_c_testing_registration_to_refuse;

/** Called, when set, once a load has kept its library on the host's list and published nothing yet. */
void (*weivel_c_testing_library_kept)(weivel_c_host *host);

static void tell_kept_for_testing(weivel_c_host *host) {
    if (weivel_c_testing_library_kept != NULL) {
        weivel_c_testing_library_kept(host);
    }
}

static int is_refused_for_testing(void) {
    if (weivel_c_testing_registration_to_refuse == 0) {
        return 0;
    }
    weivel_c_testing_registration_to_refuse--;
    return weivel_c_testing_registration_to_refuse == 0;
}
#else
static void tell_kept_for_testing(weivel_c_host *host) {
    (void)host;
}

static int is_refused_for_testing(void) {
    return 0;
}
#endif

static int is_text(const char *text) {
    return text != NULL && text[0] != '\0';
}

static int is_writable(const weivel_c_library_load_failure *failure) {
    return failure != NULL && failure->size >= FIRST_FAILURE_SIZE;
}

static int holds_some_items(const void *items, size_t count) {
    return items != NULL && count > 0 && count <= UINT32_MAX;
}

static void tell_taken_id(weivel_c_library_load_failure *failure, const char *id) {
    if (failure != NULL) {
        failure->taken_id = id;
    }
}

/** The declaration as far as its `size` reaches, every field past it empty. */
static weivel_standard_library whole_of(const weivel_standard_library *declaration) {
    weivel_standard_library whole = WEIVEL_INIT(weivel_standard_library);
    size_t reach = declaration->size < sizeof whole ? declaration->size : sizeof whole;
    memcpy(&whole, declaration, reach);
    whole.size = (uint32_t)sizeof whole;
    return whole;
}

static int is_definition(const weivel_standard_library_service *service) {
    return service->function_count == 0;
}

static weivel_c_status check_function(const weivel_standard_library_function *function,
                                      weivel_c_library_load_failure *failure) {
    if (!is_text(function->name) || !is_text(function->symbol)) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    if (function->kind != WEIVEL_STANDARD_FUNCTION_BYTES) {
        if (failure != NULL) {
            failure->wrong_kind = function->name;
        }
        return WEIVEL_C_STATUS_MISUSE;
    }
    return WEIVEL_C_STATUS_OK;
}

static weivel_c_status check_service(const weivel_standard_library_service *service,
                                     weivel_c_library_load_failure *failure) {
    weivel_c_status status = WEIVEL_C_STATUS_OK;
    size_t at;
    if (!is_text(service->id) || service->revision == 0 ||
        !(is_definition(service) || holds_some_items(service->functions, service->function_count))) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    for (at = 0; at < service->function_count && status == WEIVEL_C_STATUS_OK; at++) {
        status = check_function(&service->functions[at], failure);
    }
    return status;
}

static weivel_c_status check_contracts(const weivel_standard_library *declaration) {
    size_t at;
    for (at = 0; at < declaration->contract_count; at++) {
        if (!is_text(declaration->contracts[at].capability) || declaration->contracts[at].revision == 0) {
            return WEIVEL_C_STATUS_MISUSE;
        }
    }
    for (at = 0; at < declaration->made_at_run_time_count; at++) {
        if (!is_text(declaration->made_at_run_time[at].id) || declaration->made_at_run_time[at].revision == 0) {
            return WEIVEL_C_STATUS_MISUSE;
        }
    }
    return WEIVEL_C_STATUS_OK;
}

static int declares_bytes(const weivel_standard_library *declaration) {
    size_t at;
    for (at = 0; at < declaration->service_count; at++) {
        if (!is_definition(&declaration->services[at])) {
            return 1;
        }
    }
    return 0;
}

static int declares_a_contract(const weivel_standard_library *declaration) {
    size_t at;
    for (at = 0; at < declaration->service_count; at++) {
        if (is_definition(&declaration->services[at])) {
            return 1;
        }
    }
    return declaration->contract_count > 0 || declaration->made_at_run_time_count > 0;
}

static int is_list(const void *items, size_t count) {
    return count == 0 || holds_some_items(items, count);
}

/** 1 when every list the declaration counts is there, and one of them holds something. */
static int lists_something(const weivel_standard_library *declaration) {
    return is_list(declaration->services, declaration->service_count) &&
           is_list(declaration->contracts, declaration->contract_count) &&
           is_list(declaration->made_at_run_time, declaration->made_at_run_time_count) &&
           declaration->service_count + declaration->contract_count + declaration->made_at_run_time_count > 0;
}

/**
 * Checks everything of the declaration the host relies on before anything is opened: the caller's mistakes.
 *
 * @implNote A declaration of nothing, and a definition or a contract no text describes, are refused, as the standard's
 * reader refuses both, so a declaration the caller builds cannot load what a read one never could.
 */
static weivel_c_status check_declaration(const weivel_standard_library *declaration,
                                         weivel_c_library_load_failure *failure) {
    weivel_c_status status = WEIVEL_C_STATUS_OK;
    const char *repeated;
    size_t at;
    if ((declaration->release != NULL && !is_text(declaration->release)) || !lists_something(declaration)) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    for (at = 0; at < declaration->service_count && status == WEIVEL_C_STATUS_OK; at++) {
        status = check_service(&declaration->services[at], failure);
    }
    if (status == WEIVEL_C_STATUS_OK) {
        status = check_contracts(declaration);
    }
    if (status == WEIVEL_C_STATUS_OK &&
        ((declaration->release == NULL && declares_bytes(declaration)) ||
         declares_a_contract(declaration) != is_text(declaration->described_by))) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    repeated = status == WEIVEL_C_STATUS_OK ? weivel_c_host_repeated_id(declaration) : NULL;
    if (repeated != NULL) {
        tell_taken_id(failure, repeated);
        return WEIVEL_C_STATUS_MISUSE;
    }
    return status;
}

static weivel_c_status refuse_text(const weivel_standard_library *declaration, weivel_c_library_load_failure *failure) {
    if (failure != NULL) {
        failure->refused_text = declaration->described_by;
    }
    return WEIVEL_C_STATUS_MISUSE;
}

static weivel_c_status check_before_opening(weivel_c_host *host, const weivel_standard_library *declaration,
                                            const library_withholding *withholding,
                                            weivel_c_library_load_failure *failure) {
    const char *registered;
    weivel_c_status status = check_declaration(declaration, failure);
    status = status == WEIVEL_C_STATUS_OK && !weivel_c_host_is_running(host) ? WEIVEL_C_STATUS_DESTROYED : status;
    if (status != WEIVEL_C_STATUS_OK) {
        return status;
    }
    if (declaration->described_by != NULL && host->contracts_reader.read == NULL) {
        return refuse_text(declaration, failure);
    }
    registered = weivel_c_host_find_registered_id(host, declaration, withholding);
    if (registered != NULL) {
        tell_taken_id(failure, registered);
        return WEIVEL_C_STATUS_MISUSE;
    }
    return WEIVEL_C_STATUS_OK;
}

static weivel_c_status find_symbol(void *binary, const char *symbol, weivel_c_binary_function *found,
                                   weivel_c_library_load_failure *failure) {
    *found = weivel_c_binary_find(binary, symbol);
    if (*found == NULL) {
        if (failure != NULL) {
            failure->missing_symbol = symbol;
        }
        return WEIVEL_C_STATUS_MISSING_SYMBOL;
    }
    return WEIVEL_C_STATUS_OK;
}

static char *copy_text(const char *text) {
    size_t length = strlen(text) + 1;
    char *copy = malloc(length);
    if (copy != NULL) {
        memcpy(copy, text, length);
    }
    return copy;
}

static void fill_object(library_service *made) {
    made->object.size = (uint32_t)sizeof made->object;
    made->object.id = made->id;
    made->object.function_names = (const char *const *)made->names;
    made->object.call = weivel_c_host_call_library;
    made->object.release_bytes = weivel_c_bytes_release;
}

/** Where the reader says why; nowhere when the caller's refusal still holds an earlier one, which the reader keeps. */
static weivel_standard_refusal *refusal_of(weivel_c_library_load_failure *failure) {
    return failure == NULL || failure->refusal == NULL || failure->refusal->storage != NULL ? NULL : failure->refusal;
}

/** What the reader answered, as the load's: any refusal is the library's text's. */
static weivel_c_status take_reading(weivel_status read, const weivel_standard_library *declaration,
                                    weivel_c_library_load_failure *failure) {
    if (read == WEIVEL_STATUS_OK) {
        return WEIVEL_C_STATUS_OK;
    }
    return read == WEIVEL_STATUS_OUT_OF_MEMORY ? WEIVEL_C_STATUS_OUT_OF_MEMORY : refuse_text(declaration, failure);
}

/** Reads the library's text and has the declaration compared with it. */
static weivel_c_status read_text(weivel_c_library *made, const weivel_standard_library *declaration,
                                 weivel_c_library_load_failure *failure) {
    const weivel_c_contracts_reader *reader = &made->host->contracts_reader;
    weivel_c_binary_function found;
    const char *text;
    weivel_c_status status;
    if (declaration->described_by == NULL) {
        return WEIVEL_C_STATUS_OK;
    }
    status = find_symbol(made->binary, declaration->described_by, &found, failure);
    if (status != WEIVEL_C_STATUS_OK) {
        return status;
    }
    text = ((library_text)found)();
    if (text == NULL) {
        return refuse_text(declaration, failure);
    }
    status = take_reading(reader->read(text, strlen(text), &made->text, refusal_of(failure)), declaration, failure);
    if (status != WEIVEL_C_STATUS_OK) {
        return status;
    }
    return take_reading(reader->check(declaration, made->text, refusal_of(failure)), declaration, failure);
}

/** Calls the function of each definition once; the entry of a service of bytes functions stays NULL. */
static weivel_c_status ask_for_definitions(weivel_c_library *made, const weivel_standard_library *declaration,
                                           const void **definitions, weivel_c_library_load_failure *failure) {
    size_t at;
    for (at = 0; at < declaration->service_count; at++) {
        const weivel_standard_library_service *service = &declaration->services[at];
        weivel_c_binary_function found;
        if (!is_definition(service)) {
            continue;
        }
        found = weivel_c_binary_find(made->binary,
                                     made->host->contracts_reader.named(made->text, service->id)->answered_by);
        if (found == NULL) {
            if (failure != NULL) {
                failure->missing_table = service->id;
            }
            return WEIVEL_C_STATUS_MISSING_SYMBOL;
        }
        definitions[at] = ((library_definition)found)();
    }
    return WEIVEL_C_STATUS_OK;
}

/** Keeps the pointer a definition's function answered, which then holds a reference on the library until nothing holds
 * the service any more. */
static weivel_c_status bind_definition(library_service *made, weivel_c_library *library, const void *definition) {
    if (weivel_c_references_take(&library->references) != WEIVEL_C_REFERENCE_TAKEN) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    made->definition = definition;
    made->description = library->host->contracts_reader.named(library->text, made->id)->description;
    made->holds_reference = 1;
    library->definitions_holding++;
    return WEIVEL_C_STATUS_OK;
}

/** Binds each declared function of a service, or its definition, and copies every text it keeps. */
static weivel_c_status build_service(library_service *made, weivel_c_library *library,
                                     const weivel_standard_library_service *declared, const void *definition,
                                     weivel_c_library_load_failure *failure) {
    size_t count = declared->function_count;
    size_t at;
    made->library = library;
    made->id = copy_text(declared->id);
    if (made->id == NULL) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    if (is_definition(declared)) {
        return bind_definition(made, library, definition);
    }
    made->functions = calloc(count, sizeof *made->functions);
    made->names = calloc(count, sizeof *made->names);
    if (made->functions == NULL || made->names == NULL) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    made->object.function_count = (uint32_t)count;
    for (at = 0; at < count; at++) {
        weivel_c_binary_function found;
        weivel_c_status status = find_symbol(library->binary, declared->functions[at].symbol, &found, failure);
        if (status != WEIVEL_C_STATUS_OK) {
            return status;
        }
        made->functions[at] = (library_function)found;
        made->names[at] = copy_text(declared->functions[at].name);
        if (made->names[at] == NULL) {
            return WEIVEL_C_STATUS_OUT_OF_MEMORY;
        }
    }
    fill_object(made);
    return WEIVEL_C_STATUS_OK;
}

static weivel_c_status build_contracts(weivel_c_library *made, const weivel_standard_library *declaration) {
    size_t count = declaration->contract_count;
    size_t at;
    if (count == 0) {
        return WEIVEL_C_STATUS_OK;
    }
    made->contracts = calloc(count, sizeof *made->contracts);
    if (made->contracts == NULL) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    made->contract_count = (uint32_t)count;
    for (at = 0; at < count; at++) {
        const char *capability = declaration->contracts[at].capability;
        made->contracts[at].capability = copy_text(capability);
        if (made->contracts[at].capability == NULL) {
            return WEIVEL_C_STATUS_OUT_OF_MEMORY;
        }
        made->contracts[at].description = made->host->contracts_reader.named(made->text, capability)->description;
    }
    return WEIVEL_C_STATUS_OK;
}

static weivel_c_status build_services(weivel_c_library *made, const weivel_standard_library *declaration,
                                      const void *const *definitions, weivel_c_library_load_failure *failure) {
    weivel_c_status status = WEIVEL_C_STATUS_OK;
    size_t at;
    made->services = calloc(declaration->service_count, sizeof *made->services);
    if (made->services == NULL) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    made->service_count = (uint32_t)declaration->service_count;
    for (at = 0; at < declaration->service_count && status == WEIVEL_C_STATUS_OK; at++) {
        status = build_service(&made->services[at], made, &declaration->services[at], definitions[at], failure);
    }
    return status;
}

static weivel_c_status find_the_release(weivel_c_library *made, const weivel_standard_library *declaration,
                                        weivel_c_library_load_failure *failure) {
    weivel_c_binary_function release;
    weivel_c_status status;
    if (declaration->release == NULL) {
        return WEIVEL_C_STATUS_OK;
    }
    status = find_symbol(made->binary, declaration->release, &release, failure);
    made->release = (library_release)release;
    return status;
}

/** Calls each definition's function and holds what it answered to the text. */
static weivel_c_status check_definitions(weivel_c_library *made, const weivel_standard_library *declaration,
                                         const void **definitions, weivel_c_library_load_failure *failure) {
    weivel_c_status status = ask_for_definitions(made, declaration, definitions, failure);
    if (status != WEIVEL_C_STATUS_OK || made->text == NULL) {
        return status;
    }
    return take_reading(made->host->contracts_reader.check_tables(declaration, made->text, definitions,
                                                                  declaration->service_count, refusal_of(failure)),
                        declaration, failure);
}

/** Holds every definition to the text before a symbol of the declaration's is looked up or a service built. */
static weivel_c_status check_and_build_services(weivel_c_library *made, const weivel_standard_library *declaration,
                                                weivel_c_library_load_failure *failure) {
    const void **definitions = NULL;
    weivel_c_status status = WEIVEL_C_STATUS_OK;
    if (declaration->service_count > 0) {
        definitions = calloc(declaration->service_count, sizeof *definitions);
        status = definitions == NULL ? WEIVEL_C_STATUS_OUT_OF_MEMORY
                                     : check_definitions(made, declaration, definitions, failure);
    }
    if (status == WEIVEL_C_STATUS_OK) {
        status = find_the_release(made, declaration, failure);
    }
    if (status == WEIVEL_C_STATUS_OK && definitions != NULL) {
        status = build_services(made, declaration, definitions, failure);
    }
    free((void *)definitions);
    return status;
}

static weivel_c_status build_library(weivel_c_library *made, const weivel_standard_library *declaration,
                                     weivel_c_library_load_failure *failure) {
    weivel_c_status status = read_text(made, declaration, failure);
    if (status == WEIVEL_C_STATUS_OK) {
        status = build_contracts(made, declaration);
    }
    return status == WEIVEL_C_STATUS_OK ? check_and_build_services(made, declaration, failure) : status;
}

static void free_service(library_service *service) {
    uint32_t at;
    for (at = 0; service->names != NULL && at < service->object.function_count; at++) {
        free(service->names[at]);
    }
    free(service->names);
    free(service->functions);
    free(service->id);
}

static void free_library(weivel_c_library *library) {
    uint32_t at;
    for (at = 0; library->services != NULL && at < library->service_count; at++) {
        free_service(&library->services[at]);
    }
    free(library->services);
    for (at = 0; library->contracts != NULL && at < library->contract_count; at++) {
        free(library->contracts[at].capability);
    }
    free(library->contracts);
    free(library);
}

static weivel_c_status register_one(library_service *service, weivel_c_refusal *refusal) {
    weivel_c_status status;
    if (is_refused_for_testing()) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    if (service->withheld) {
        return WEIVEL_C_STATUS_OK;
    }
    status = weivel_c_host_register_library_service(
        service->library->host, service->id,
        service->definition != NULL ? (void *)service->definition : (void *)&service->object,
        service->definition != NULL, &service->registration, refusal);
    service->registered = status == WEIVEL_C_STATUS_OK;
    return status;
}

static weivel_c_status register_services(weivel_c_library *library, weivel_c_refusal *refusal) {
    uint32_t at;
    for (at = 0; at < library->service_count; at++) {
        weivel_c_status status = register_one(&library->services[at], refusal);
        if (status != WEIVEL_C_STATUS_OK) {
            return status;
        }
    }
    return WEIVEL_C_STATUS_OK;
}

/**
 * Unregisters every service a library registered. A definition registered is let go of once the core tells the host
 * nothing holds it, which may be at the unregistration itself; one never registered, its load undone first, is let go
 * of here.
 */
static void unregister_services(weivel_c_library *library) {
    uint32_t at;
    for (at = 0; at < library->service_count; at++) {
        library_service *service = &library->services[at];
        if (service->registered) {
            service->registered = 0;
            weivel_c_host_report_call(library->host,
                                      weivel_c_host_unregister_service(library->host, service->registration, NULL),
                                      "the host did not unregister a service of a C library it unloaded");
        } else {
            weivel_c_host_release_definition(service);
        }
    }
}

/**
 * Keeps a library on the host's list before anything of it is registered, so every later ending of it finds it, the
 * destroy's among them, unless the host has begun to be destroyed, or another live library or a service of the host's
 * holds one of its ids.
 *
 * @implNote The check and the keeping are one step under the host's lock, and a host registration claims its id under
 * that lock before its core call, so two loads declaring one id, or a load and the host's own registration of it,
 * cannot both stand.
 */
static weivel_c_status keep_library(weivel_c_library *library, const weivel_standard_library *declaration,
                                    weivel_c_library_load_failure *failure) {
    weivel_c_host *host = library->host;
    const library_service *taken;
    weivel_c_status status;
    weivel_c_mutex_lock(&host->lock);
    taken = weivel_c_host_service_already_held(host, library);
    status = host->state != HOST_RUNNING ? WEIVEL_C_STATUS_DESTROYED
             : taken != NULL             ? WEIVEL_C_STATUS_MISUSE
                                         : WEIVEL_C_STATUS_OK;
    if (status == WEIVEL_C_STATUS_OK) {
        library->next = host->libraries;
        host->libraries = library;
    }
    weivel_c_mutex_unlock(&host->lock);
    if (status == WEIVEL_C_STATUS_MISUSE) {
        tell_taken_id(failure, declaration->services[taken - library->services].id);
    }
    return status;
}

/**
 * Publishes each contract to the plugins' contexts, so a provide of its capability is checked against its description
 * until the library is unloaded. A capability another live library publishes a contract for, or the declaration lists
 * twice, is the caller's mistake, named as the taken id.
 */
static weivel_c_status publish_contracts(weivel_c_library *library, const weivel_standard_library *declaration,
                                         weivel_c_library_load_failure *failure) {
    uint32_t at;
    for (at = 0; at < library->contract_count; at++) {
        const library_contract *contract = &library->contracts[at];
        weivel_c_status status = weivel_c_contexts_publish_contract(library->host->contexts, library,
                                                                    contract->capability, contract->description);
        if (status != WEIVEL_C_STATUS_OK) {
            if (status == WEIVEL_C_STATUS_MISUSE) {
                tell_taken_id(failure, declaration->contracts[at].capability);
            }
            return status;
        }
    }
    return WEIVEL_C_STATUS_OK;
}

/** Undoes a load that kept and registered nothing: frees what it built and closes the binary it opened. */
static void discard(weivel_c_host *host, weivel_c_library *made, void *binary) {
    int closed;
    if (made == NULL) {
        closed = weivel_c_binary_close(binary);
    } else {
        closed = weivel_c_host_close_service_library(made);
        free_library(made);
    }
    if (!closed) {
        weivel_c_host_report_unclosed(host, "a C library whose load the host undid could not be closed");
    }
}

static weivel_c_status open_and_build(weivel_c_host *host, const char *path,
                                      const weivel_standard_library *declaration, weivel_c_library **made,
                                      weivel_c_library_load_failure *failure, void **binary) {
    weivel_c_status status = weivel_c_binary_open(path, binary);
    if (status != WEIVEL_C_STATUS_OK) {
        return status;
    }
    *made = calloc(1, sizeof **made);
    if (*made == NULL) {
        return WEIVEL_C_STATUS_OUT_OF_MEMORY;
    }
    (*made)->host = host;
    (*made)->binary = *binary;
    weivel_c_references_start(&(*made)->references);
    return build_library(*made, declaration, failure);
}

static void clear_failure(weivel_c_library_load_failure *failure) {
    if (is_writable(failure)) {
        failure->missing_symbol = NULL;
        failure->wrong_kind = NULL;
        failure->missing_table = NULL;
        failure->refused_text = NULL;
        tell_taken_id(failure, NULL);
    }
}

/** Drops the host's own reference, closing the binary now when nothing else holds the library. */
static weivel_c_status close_once_unheld(weivel_c_library *library) {
    if (!weivel_c_references_drop(&library->references)) {
        return WEIVEL_C_STATUS_OK;
    }
    return weivel_c_host_close_service_library(library) ? WEIVEL_C_STATUS_OK : WEIVEL_C_STATUS_NOT_UNLOADED;
}

static int take_for_unloading(weivel_c_library *library) {
    weivel_c_host *host = library->host;
    int taken;
    weivel_c_mutex_lock(&host->lock);
    taken = !library->unloaded;
    library->unloaded = 1;
    weivel_c_mutex_unlock(&host->lock);
    return taken;
}

/**
 * Closes a library to calls, withdraws its contracts, unregisters what it registered, and closes its binary once
 * nothing holds it.
 */
static weivel_c_status unload_taken(weivel_c_library *library) {
    weivel_c_references_close(&library->references);
    weivel_c_contexts_withdraw_contracts(library->host->contexts, library);
    unregister_services(library);
    return close_once_unheld(library);
}

/**
 * Undoes a load the host kept, through the unload path, unless the destroy took the library first and unloads it
 * itself. Its record stays until weivel_c_host_free, since a consumer told of one of its objects may still hold it.
 */
static void undo_kept(weivel_c_library *library) {
    if (take_for_unloading(library) && unload_taken(library) != WEIVEL_C_STATUS_OK) {
        weivel_c_host_report_unclosed(library->host, "a C library whose load the host undid could not be closed");
    }
}

/**
 * Publishes a kept library's contracts and registers its services, holding the library meanwhile, so a destroy on
 * another thread frees no description published here. That destroy may have withdrawn the library's contracts before
 * they were published, so one that finds the host ended withdraws them itself.
 */
static weivel_c_status announce(weivel_c_library *library, const weivel_standard_library *declaration,
                                weivel_c_library_load_failure *failure, weivel_c_refusal *refusal) {
    weivel_c_status status;
    if (weivel_c_references_take(&library->references) != WEIVEL_C_REFERENCE_TAKEN) {
        return WEIVEL_C_STATUS_DESTROYED;
    }
    status = publish_contracts(library, declaration, failure);
    if (status == WEIVEL_C_STATUS_OK) {
        status = register_services(library, refusal);
    }
    if (status == WEIVEL_C_STATUS_OK && !weivel_c_host_is_running(library->host)) {
        status = WEIVEL_C_STATUS_DESTROYED;
    }
    if (status != WEIVEL_C_STATUS_OK) {
        weivel_c_contexts_withdraw_contracts(library->host->contexts, library);
    }
    weivel_c_host_drop_library_reference(library);
    return status;
}

/** The library's services stand in its declaration's order. */
static void mark_withheld(weivel_c_library *library, const weivel_standard_library *declaration,
                          const library_withholding *withholding) {
    uint32_t at;
    for (at = 0; at < library->service_count; at++) {
        library->services[at].withheld =
            declaration->services[at].host_only != 0 ||
            weivel_c_host_is_withheld(withholding, library->services[at].id);
    }
}

static weivel_c_status load_checked(weivel_c_host *host, const char *path, const weivel_standard_library *declaration,
                                    const library_withholding *withholding, weivel_c_library **library,
                                    weivel_c_library_load_failure *failure, weivel_c_refusal *refusal) {
    weivel_c_library *made = NULL;
    void *binary = NULL;
    weivel_c_status status = open_and_build(host, path, declaration, &made, failure, &binary);
    if (status == WEIVEL_C_STATUS_OK) {
        mark_withheld(made, declaration, withholding);
        status = keep_library(made, declaration, failure);
    }
    if (status != WEIVEL_C_STATUS_OK) {
        if (binary != NULL) {
            discard(host, made, binary);
        }
        return status;
    }
    tell_kept_for_testing(host);
    status = announce(made, declaration, failure, refusal);
    if (status != WEIVEL_C_STATUS_OK) {
        undo_kept(made);
        return status;
    }
    *library = made;
    return WEIVEL_C_STATUS_OK;
}

static weivel_c_status load(weivel_c_host *host, const char *path, const weivel_standard_library *declaration,
                            const library_withholding *withholding, weivel_c_library **library,
                            weivel_c_library_load_failure *failure, weivel_c_refusal *refusal) {
    weivel_standard_library whole;
    weivel_c_status status;
    if (library == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *library = NULL;
    clear_failure(failure);
    if (host == NULL || !is_text(path) || declaration == NULL || (failure != NULL && !is_writable(failure)) ||
        (failure != NULL && failure->refusal != NULL && failure->refusal->size < FIRST_REFUSAL_SIZE)) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    if (declaration->size < FIRST_DECLARATION_SIZE) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    whole = whole_of(declaration);
    status = check_before_opening(host, &whole, withholding, failure);
    if (status != WEIVEL_C_STATUS_OK) {
        return status;
    }
    return load_checked(host, path, &whole, withholding, library, failure, refusal);
}

weivel_c_status weivel_c_host_load_library(weivel_c_host *host, const char *path,
                                           const weivel_standard_library *declaration, weivel_c_library **library,
                                           weivel_c_library_load_failure *failure, weivel_c_refusal *refusal) {
    return load(host, path, declaration, NULL, library, failure, refusal);
}

weivel_c_status weivel_c_host_load_library_withholding(weivel_c_host *host, const char *path,
                                                       const weivel_standard_library *declaration,
                                                       const char *const *withheld, uint32_t withheld_count,
                                                       weivel_c_library **library,
                                                       weivel_c_library_load_failure *failure,
                                                       weivel_c_refusal *refusal) {
    library_withholding withholding;
    if (withheld == NULL && withheld_count > 0) {
        if (library != NULL) {
            *library = NULL;
        }
        return WEIVEL_C_STATUS_MISUSE;
    }
    withholding.ids = withheld;
    withholding.count = withheld_count;
    return load(host, path, declaration, &withholding, library, failure, refusal);
}

weivel_c_status weivel_c_library_definition(weivel_c_library *library, const char *id, const void **definition) {
    uint32_t at;
    int unloaded;
    if (definition == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *definition = NULL;
    if (library == NULL || id == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    weivel_c_mutex_lock(&library->host->lock);
    unloaded = (int)library->unloaded;
    weivel_c_mutex_unlock(&library->host->lock);
    if (unloaded) {
        return WEIVEL_C_STATUS_UNLOADED;
    }
    for (at = 0; at < library->service_count; at++) {
        if (library->services[at].definition != NULL && strcmp(library->services[at].id, id) == 0) {
            *definition = library->services[at].definition;
            return WEIVEL_C_STATUS_OK;
        }
    }
    return WEIVEL_C_STATUS_NONE;
}

weivel_c_status weivel_c_library_description(weivel_c_library *library, const char *id,
                                             const struct weivel_standard_description **description) {
    const void *definition;
    uint32_t at;
    weivel_c_status status;
    if (description == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *description = NULL;
    status = weivel_c_library_definition(library, id, &definition);
    for (at = 0; status == WEIVEL_C_STATUS_OK && at < library->service_count; at++) {
        if (strcmp(library->services[at].id, id) == 0) {
            *description = library->services[at].description;
        }
    }
    return status == WEIVEL_C_STATUS_OK && *description == NULL ? WEIVEL_C_STATUS_NONE : status;
}

weivel_c_status weivel_c_library_contract(weivel_c_library *library, const char *capability,
                                         const struct weivel_standard_description **description) {
    uint32_t at;
    int unloaded;
    if (description == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    *description = NULL;
    if (library == NULL || capability == NULL) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    weivel_c_mutex_lock(&library->host->lock);
    unloaded = (int)library->unloaded;
    weivel_c_mutex_unlock(&library->host->lock);
    if (unloaded) {
        return WEIVEL_C_STATUS_UNLOADED;
    }
    for (at = 0; at < library->contract_count; at++) {
        if (strcmp(library->contracts[at].capability, capability) == 0) {
            *description = library->contracts[at].description;
            return WEIVEL_C_STATUS_OK;
        }
    }
    return WEIVEL_C_STATUS_NONE;
}

weivel_c_status weivel_c_host_unload_library(weivel_c_host *host, weivel_c_library *library) {
    if (host == NULL || library == NULL || library->host != host) {
        return WEIVEL_C_STATUS_MISUSE;
    }
    if (!weivel_c_host_is_running(host)) {
        return WEIVEL_C_STATUS_DESTROYED;
    }
    if (!take_for_unloading(library)) {
        return WEIVEL_C_STATUS_NONE;
    }
    return unload_taken(library);
}

static weivel_c_library *next_to_unload(weivel_c_host *host) {
    weivel_c_library *library;
    weivel_c_mutex_lock(&host->lock);
    library = host->libraries;
    while (library != NULL && library->unloaded) {
        library = library->next;
    }
    if (library != NULL) {
        library->unloaded = 1;
    }
    weivel_c_mutex_unlock(&host->lock);
    return library;
}

void weivel_c_host_unload_every_library(weivel_c_host *host) {
    weivel_c_library *library;
    while ((library = next_to_unload(host)) != NULL) {
        weivel_c_references_close(&library->references);
        weivel_c_contexts_withdraw_contracts(host->contexts, library);
        if (close_once_unheld(library) != WEIVEL_C_STATUS_OK) {
            weivel_c_host_report(host, WEIVEL_C_FAILURE_UNLOAD, WEIVEL_C_STATUS_NOT_UNLOADED,
                                 "a C library loaded as host services could not be closed as the host was destroyed");
        }
    }
}

int weivel_c_host_libraries_are_held(weivel_c_host *host) {
    weivel_c_library *library;
    for (library = host->libraries; library != NULL; library = library->next) {
        if (weivel_c_references_held_beyond(&library->references, library->definitions_holding)) {
            return 1;
        }
    }
    return 0;
}

/** Under the host's lock: the definition service registered as `registration` that still holds its library. */
static library_service *definition_registered_as(weivel_c_host *host, weivel_handle registration) {
    weivel_c_library *library;
    uint32_t at;
    for (library = host->libraries; library != NULL; library = library->next) {
        for (at = 0; at < library->service_count; at++) {
            library_service *service = &library->services[at];
            if (service->holds_reference && service->registration == registration) {
                return service;
            }
        }
    }
    return NULL;
}

/** Takes a definition's reference from it under the host's lock, so exactly one caller is answered 1. */
static int take_definition_reference(library_service *service) {
    weivel_c_host *host = service->library->host;
    int held;
    weivel_c_mutex_lock(&host->lock);
    held = service->holds_reference != 0;
    if (held) {
        service->holds_reference = 0;
        service->library->definitions_holding--;
    }
    weivel_c_mutex_unlock(&host->lock);
    return held;
}

int weivel_c_host_release_definition(library_service *service) {
    if (!take_definition_reference(service)) {
        return 0;
    }
    weivel_c_host_drop_library_reference(service->library);
    return 1;
}

weivel_c_status weivel_c_host_hear_own_events(void *data, const weivel_c_plugin_event *event) {
    weivel_c_host *host = data;
    library_service *service;
    if (event->kind != WEIVEL_C_PLUGIN_EVENT_HOLDINGS_RELEASED) {
        return WEIVEL_C_STATUS_OK;
    }
    weivel_c_mutex_lock(&host->lock);
    service = definition_registered_as(host, event->handle);
    weivel_c_mutex_unlock(&host->lock);
    if (service != NULL) {
        weivel_c_host_release_definition(service);
    }
    return WEIVEL_C_STATUS_OK;
}

static void release_every_definition(weivel_c_library *library) {
    uint32_t at;
    for (at = 0; at < library->service_count; at++) {
        weivel_c_host_release_definition(&library->services[at]);
    }
}

void weivel_c_host_free_libraries(weivel_c_host *host) {
    weivel_c_library *library;
    for (library = host->libraries; library != NULL; library = library->next) {
        release_every_definition(library);
    }
    while (host->libraries != NULL) {
        library = host->libraries;
        host->libraries = library->next;
        free_library(library);
    }
}
