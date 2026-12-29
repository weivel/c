/**
 * @file
 * A plugin's library once the host let go of it, where the system runs a library's code as a thread ends: a thread that
 * ran its code ends, another file takes its place, however the path is written, or none does; and a library without the
 * entry asked for does not stay. And the file replaced while it is being opened, or between two copies of the layer,
 * and the name it is opened by.
 *
 * @implNote A POSIX system declares `link` and PATH_MAX under C11 only when asked for POSIX, and Apple's then hides
 * RTLD_NOLOAD unless asked for its own too.
 */

#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include <dlfcn.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../../src/core/binary.h"
#include "plugins.h"

#define PATH_SIZE PATH_MAX
#define LONGEST_SPELLING 256

typedef weivel_c_status (*entry_loader)(const char *path, const char *symbol, weivel_c_entry *entry,
                                        weivel_c_entry_load_failure *failure);

extern void (*weivel_c_testing_plugin_opens)(int opens_made);

static const char *thread_end_path;
static const char *entry_path;
static const char *layer_path;
static const char *scratch;
static char replaced_path[PATH_SIZE];
static int replaces_before;

static void name_beside_the_test(char *path, const char *name) {
    CHECK(snprintf(path, PATH_SIZE, "%s%s", scratch, name) < PATH_SIZE);
}

static void copy_file(const char *from, const char *to) {
    char bytes[4096];
    size_t length;
    FILE *source = fopen(from, "rb");
    FILE *copy = fopen(to, "wb");
    CHECK(source != NULL && copy != NULL);
    while ((length = fread(bytes, 1, sizeof bytes, source)) > 0) {
        CHECK(fwrite(bytes, 1, length, copy) == length);
    }
    CHECK(fclose(source) == 0 && fclose(copy) == 0);
}

static void run_a_plugin_of(const char *path, const char *symbol) {
    host_world in;
    test_plugin plugin;
    test_plugin *only[1];
    uint32_t kind = 0;
    begin_host_world(&in);
    name_test_plugin(&plugin, &in, "library");
    CHECK(weivel_c_entry_load(path, symbol, &plugin.entry, NULL) == WEIVEL_C_STATUS_OK);
    register_test_plugin(&plugin);
    only[0] = &plugin;
    CHECK(activate_in_order(&in, only, 1, WEIVEL_EDGES_CAPABILITIES));
    CHECK(outcomes_of(&in.told, plugin.handle, &kind) == 1 && kind == WEIVEL_C_OUTCOME_ACTIVE);
    end_host_world(&in);
    CHECK(sink_count(&in) == 0);
}

static void run_the_plugin_that_hears_a_threads_end(void *unused) {
    (void)unused;
    run_a_plugin_of(thread_end_path, "thread_end_entry");
}

/** @implNote Where the library was unmapped, the thread's end is a crash of the whole test. */
static void a_thread_that_ran_a_plugins_code_ends_after_the_host_let_go_of_its_library(void) {
    test_thread thread;
    CHECK(start_test_thread(&thread, run_the_plugin_that_hears_a_threads_end, NULL));
    join_test_thread(&thread);
}

static weivel_c_status load_an_entry(const char *path, const char *symbol) {
    weivel_c_entry entry = WEIVEL_INIT(weivel_c_entry);
    weivel_c_status status = weivel_c_entry_load(path, symbol, &entry, NULL);
    CHECK(weivel_c_entry_unload(&entry) == WEIVEL_C_STATUS_OK);
    return status;
}

static void put_in_the_place_of(const char *path, const char *replacing) {
    char put[PATH_SIZE];
    name_beside_the_test(put, "/new");
    copy_file(replacing, put);
    CHECK(rename(put, path) == 0);
}

static void a_library_put_in_the_place_of_a_plugins_is_the_one_loaded_next(const char *place) {
    char path[PATH_SIZE];
    name_beside_the_test(path, place);
    copy_file(entry_path, path);
    run_a_plugin_of(path, "test_plugin_entry");
    put_in_the_place_of(path, thread_end_path);
    CHECK(load_an_entry(path, "test_plugin_entry") == WEIVEL_C_STATUS_MISSING_SYMBOL);
    CHECK(load_an_entry(path, "thread_end_entry") == WEIVEL_C_STATUS_OK);
    put_in_the_place_of(path, entry_path);
    CHECK(load_an_entry(path, "test_plugin_entry") == WEIVEL_C_STATUS_OK);
    CHECK(remove(path) == 0);
    CHECK(load_an_entry(path, "test_plugin_entry") == WEIVEL_C_STATUS_NOT_A_LIBRARY);
}

static void a_library_opened_by_one_spelling_of_its_path_is_replaced_under_another(void) {
    char path[PATH_SIZE];
    char dotted[PATH_SIZE];
    name_beside_the_test(path, "/spelled");
    name_beside_the_test(dotted, "/./spelled");
    copy_file(entry_path, path);
    CHECK(load_an_entry(dotted, "test_plugin_entry") == WEIVEL_C_STATUS_OK);
    put_in_the_place_of(path, thread_end_path);
    CHECK(load_an_entry(path, "thread_end_entry") == WEIVEL_C_STATUS_OK);
    put_in_the_place_of(path, thread_end_path);
    CHECK(load_an_entry(path, "thread_end_entry") == WEIVEL_C_STATUS_OK);
    CHECK(remove(path) == 0);
}

static void a_library_without_the_entry_asked_for_does_not_stay(void) {
    char path[PATH_SIZE];
    name_beside_the_test(path, "/refused");
    copy_file(entry_path, path);
    CHECK(load_an_entry(path, "no_such_entry") == WEIVEL_C_STATUS_MISSING_SYMBOL);
    CHECK(dlopen(path, RTLD_NOW | RTLD_NOLOAD) == NULL);
    CHECK(load_an_entry(path, "test_plugin_entry") == WEIVEL_C_STATUS_OK);
    CHECK(remove(path) == 0);
}

static void a_second_copy_of_the_layer_loads_the_file_that_stands_there_now(void) {
    char path[PATH_SIZE];
    weivel_c_entry entry = WEIVEL_INIT(weivel_c_entry);
    void *layer = dlopen(layer_path, RTLD_NOW | RTLD_LOCAL);
    entry_loader load = NULL;
    weivel_c_binary_function found = layer == NULL ? NULL : weivel_c_binary_find(layer, "weivel_c_entry_load");
    CHECK(found != NULL && found != (weivel_c_binary_function)weivel_c_entry_load);
    load = (entry_loader)found;
    name_beside_the_test(path, "/shared");
    copy_file(entry_path, path);
    CHECK(load_an_entry(path, "test_plugin_entry") == WEIVEL_C_STATUS_OK);
    put_in_the_place_of(path, thread_end_path);
    CHECK(load != NULL && load(path, "thread_end_entry", &entry, NULL) == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_entry_unload(&entry) == WEIVEL_C_STATUS_OK);
    CHECK(remove(path) == 0);
}

static void replace_once(int opens_made) {
    if (opens_made == replaces_before) {
        weivel_c_testing_plugin_opens = NULL;
        put_in_the_place_of(replaced_path, thread_end_path);
    }
}

static void replace_each_time(int opens_made) {
    if (opens_made == 0) {
        put_in_the_place_of(replaced_path, thread_end_path);
    }
}

/** @implNote glibc answers the second open by the name alone, so there it is the first file that is loaded. */
static void a_library_replaced_between_its_two_opens_is_loaded(void) {
    name_beside_the_test(replaced_path, "/between");
    copy_file(thread_end_path, replaced_path);
    replaces_before = 1;
    weivel_c_testing_plugin_opens = replace_once;
    CHECK(load_an_entry(replaced_path, "thread_end_entry") == WEIVEL_C_STATUS_OK);
    CHECK(weivel_c_testing_plugin_opens == NULL);
    CHECK(remove(replaced_path) == 0);
}

static void a_library_replaced_before_it_is_opened_takes_no_name_of_the_one_before(void) {
    char earlier[PATH_SIZE];
    name_beside_the_test(earlier, "/earlier");
    name_beside_the_test(replaced_path, "/before");
    copy_file(entry_path, earlier);
    CHECK(link(earlier, replaced_path) == 0);
    replaces_before = 0;
    weivel_c_testing_plugin_opens = replace_once;
    CHECK(load_an_entry(replaced_path, "thread_end_entry") == WEIVEL_C_STATUS_OK);
    CHECK(rename(earlier, replaced_path) == 0);
    CHECK(load_an_entry(replaced_path, "test_plugin_entry") == WEIVEL_C_STATUS_OK);
    CHECK(remove(replaced_path) == 0);
}

static int is_refused_for(const char *path, const char *reason) {
    weivel_c_entry entry = WEIVEL_INIT(weivel_c_entry);
    weivel_c_entry_load_failure failure = WEIVEL_INIT(weivel_c_entry_load_failure);
    return weivel_c_entry_load(path, "thread_end_entry", &entry, &failure) == WEIVEL_C_STATUS_NOT_A_LIBRARY &&
           failure.reason != NULL && strstr(failure.reason, reason) != NULL;
}

static void a_library_replaced_at_every_try_is_refused(void) {
    name_beside_the_test(replaced_path, "/always");
    copy_file(thread_end_path, replaced_path);
    weivel_c_testing_plugin_opens = replace_each_time;
    CHECK(is_refused_for(replaced_path, "replaced"));
    weivel_c_testing_plugin_opens = NULL;
    CHECK(load_an_entry(replaced_path, "thread_end_entry") == WEIVEL_C_STATUS_OK);
    CHECK(remove(replaced_path) == 0);
}

/** `name` beside the test by a path of `length` characters, slashes making up the rest. */
static void name_at_length(char *path, const char *name, size_t length) {
    size_t used = strlen(scratch);
    size_t padding = length - used - strlen(name);
    CHECK(length < PATH_SIZE && used + strlen(name) < length);
    memcpy(path, scratch, used);
    memset(path + used, '/', padding);
    memcpy(path + used + padding, name, strlen(name) + 1);
}

static void a_plugin_deep_in_folders_loads_or_is_refused_as_too_long(void) {
    char path[PATH_SIZE];
    char plain[PATH_SIZE];
    name_beside_the_test(plain, "/deep");
    copy_file(thread_end_path, plain);
    name_at_length(path, "deep", PATH_SIZE - 1 - LONGEST_SPELLING);
    CHECK(load_an_entry(path, "thread_end_entry") == WEIVEL_C_STATUS_OK);
    name_at_length(path, "deep", PATH_SIZE - 1);
    CHECK(is_refused_for(path, "too long"));
    CHECK(remove(plain) == 0);
}

/** @implNote Another language's host in the process has to write the very same name, so its bytes are fixed. */
static void a_plugins_file_is_opened_by_the_name_every_host_gives_it(void) {
    char expected[PATH_SIZE] = "a/";
    char spelled[PATH_SIZE];
    size_t size;
    memset(expected + 2, '/', 125);
    memcpy(expected + 127, ".//./p.so", sizeof ".//./p.so");
    size = strlen(expected) + 1;
    CHECK(weivel_c_binary_spell_plugin("a/p.so", 0, 5, spelled, size) && strcmp(spelled, expected) == 0);
    CHECK(!weivel_c_binary_spell_plugin("a/p.so", 0, 5, spelled, size - 1));
    CHECK(weivel_c_binary_spell_plugin("/p", UINT64_MAX, UINT64_MAX, spelled, sizeof spelled) &&
          strlen(spelled) == 2 + LONGEST_SPELLING);
}

int main(int argument_count, char **arguments) {
    if (argument_count != 6 || !load_tables(arguments[1])) {
        fprintf(stderr, "usage: host_let_go_test <core-library> <thread-end-library> <plugin-library> <layer-library> "
                        "<directory>\n");
        return 2;
    }
    thread_end_path = arguments[2];
    entry_path = arguments[3];
    layer_path = arguments[4];
    scratch = arguments[5];
    a_thread_that_ran_a_plugins_code_ends_after_the_host_let_go_of_its_library();
    a_library_put_in_the_place_of_a_plugins_is_the_one_loaded_next("/replaced");
    a_library_put_in_the_place_of_a_plugins_is_the_one_loaded_next("/./dotted");
    a_library_opened_by_one_spelling_of_its_path_is_replaced_under_another();
    a_library_without_the_entry_asked_for_does_not_stay();
    a_second_copy_of_the_layer_loads_the_file_that_stands_there_now();
    a_library_replaced_between_its_two_opens_is_loaded();
    a_library_replaced_before_it_is_opened_takes_no_name_of_the_one_before();
    a_library_replaced_at_every_try_is_refused();
    a_plugin_deep_in_folders_loads_or_is_refused_as_too_long();
    a_plugins_file_is_opened_by_the_name_every_host_gives_it();
    CHECK(weivel_c_core_unload(&real_table) == WEIVEL_C_STATUS_OK);
    return check_summary("host let go");
}
