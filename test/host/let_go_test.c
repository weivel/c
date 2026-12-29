/**
 * @file
 * A plugin's library once the host let go of it, where the system runs a library's code as a thread ends: a thread that
 * ran its code ends, another file takes its place, however the path is written, or none does; and a library without the
 * entry asked for does not stay.
 */

#include <dlfcn.h>
#include <stdio.h>

#include "plugins.h"

#define PATH_SIZE 4096

static const char *thread_end_path;
static const char *entry_path;
static const char *scratch;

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

/** The second new file's own name would be the one the first library was opened by, were the paths told apart. */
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
    CHECK(dlopen(path, RTLD_NOW | RTLD_NOLOAD) != NULL);
    CHECK(remove(path) == 0);
}

int main(int argument_count, char **arguments) {
    if (argument_count != 5 || !load_tables(arguments[1])) {
        fprintf(stderr, "usage: host_let_go_test <core-library> <thread-end-library> <plugin-library> <directory>\n");
        return 2;
    }
    thread_end_path = arguments[2];
    entry_path = arguments[3];
    scratch = arguments[4];
    a_thread_that_ran_a_plugins_code_ends_after_the_host_let_go_of_its_library();
    a_library_put_in_the_place_of_a_plugins_is_the_one_loaded_next("/replaced");
    a_library_put_in_the_place_of_a_plugins_is_the_one_loaded_next("/./dotted");
    a_library_opened_by_one_spelling_of_its_path_is_replaced_under_another();
    a_library_without_the_entry_asked_for_does_not_stay();
    CHECK(weivel_c_core_unload(&real_table) == WEIVEL_C_STATUS_OK);
    return check_summary("host let go");
}
