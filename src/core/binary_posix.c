#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L
#if defined(__APPLE__)
/** Apple hides RTLD_NODELETE under a strict _POSIX_C_SOURCE unless this is defined too. */
#define _DARWIN_C_SOURCE
#endif

#include "binary.h"

#include <dlfcn.h>
#include <limits.h>
#include <string.h>
#include <sys/stat.h>

/** How often a plugin's file may be replaced while it is being opened before it is refused. */
#define MOST_TRIES 16
/** Two numbers of 64 bits, each bit at most `./`. */
#define LONGEST_SPELLING 256

_Static_assert(sizeof(void *) == sizeof(weivel_c_binary_function), "a function's address must fit an object pointer");
_Static_assert(sizeof(((struct stat *)0)->st_ino) == 8, "stat refuses a file whose number does not fit");

/** The file at a plugin's path, and the name it is opened by. */
typedef struct plugin_file {
    const char *path;
    /** `spelled`, or the path itself when the loader has to search for it. */
    const char *name;
    dev_t device;
    ino_t number;
    char spelled[PATH_MAX];
} plugin_file;

#if defined(WEIVEL_C_TESTING)
/** Called, when set, before each of the two opens of a plugin's library, with how many were made. */
void (*weivel_c_testing_plugin_opens)(int opens_made);

static void tell_open_for_testing(int opens_made) {
    if (weivel_c_testing_plugin_opens != NULL) {
        weivel_c_testing_plugin_opens(opens_made);
    }
}
#else
static void tell_open_for_testing(int opens_made) {
    (void)opens_made;
}
#endif

weivel_c_status weivel_c_binary_open(const char *path, void **binary) {
    *binary = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    return *binary != NULL ? WEIVEL_C_STATUS_OK : WEIVEL_C_STATUS_NOT_A_LIBRARY;
}

static char *spell_number(char *at, uint64_t number) {
    uint64_t bit;
    for (bit = UINT64_C(1) << 63; bit != 0; bit >>= 1) {
        if ((number & bit) != 0) {
            *at++ = '.';
        }
        *at++ = '/';
    }
    return at;
}

int weivel_c_binary_spell_plugin(const char *path, uint64_t device, uint64_t number, char *spelled, size_t capacity) {
    const char *file_name = strrchr(path, '/') + 1;
    size_t directory_length = (size_t)(file_name - path);
    size_t file_name_size = strlen(file_name) + 1;
    char identity[LONGEST_SPELLING];
    size_t identity_length = (size_t)(spell_number(spell_number(identity, device), number) - identity);
    if (directory_length + identity_length + file_name_size > capacity) {
        return 0;
    }
    memcpy(spelled, path, directory_length);
    memcpy(spelled + directory_length, identity, identity_length);
    memcpy(spelled + directory_length + identity_length, file_name, file_name_size);
    return 1;
}

static weivel_c_status find_file(const char *path, plugin_file *file, const char **reason) {
    struct stat found;
    file->path = path;
    file->name = path;
    if (strchr(path, '/') == NULL) {
        return WEIVEL_C_STATUS_OK;
    }
    if (stat(path, &found) != 0) {
        return WEIVEL_C_STATUS_NOT_A_LIBRARY;
    }
    file->device = found.st_dev;
    file->number = found.st_ino;
    file->name = file->spelled;
    if (!weivel_c_binary_spell_plugin(path, (uint64_t)found.st_dev, (uint64_t)found.st_ino, file->spelled,
                                      sizeof file->spelled)) {
        *reason = "its path is too long: a plugin is opened by a name up to 256 characters longer than its path, and "
                  "the system takes no such name";
        return WEIVEL_C_STATUS_NOT_A_LIBRARY;
    }
    return WEIVEL_C_STATUS_OK;
}

static int is_replaced(const plugin_file *file) {
    struct stat found;
    if (file->name == file->path) {
        return 0;
    }
    return stat(file->path, &found) != 0 || found.st_dev != file->device || found.st_ino != file->number;
}

/** Has the open `binary`, opened as `name`, stay mapped after its close; 0 when the name now opens another library. */
static int keep_mapped(const char *name, void *binary) {
    void *again;
    tell_open_for_testing(1);
    again = dlopen(name, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    if (again != NULL) {
        dlclose(again);
    }
    return again == binary;
}

/** Answers 1 with `*status` the answer, or 0 with nothing open when the file was replaced meanwhile. */
static int open_file(const char *path, const char *symbol, weivel_c_plugin_binary *opened, weivel_c_status *status) {
    plugin_file file;
    memset(opened, 0, sizeof *opened);
    *status = find_file(path, &file, &opened->reason);
    if (*status != WEIVEL_C_STATUS_OK) {
        return 1;
    }
    tell_open_for_testing(0);
    *status = weivel_c_binary_open(file.name, &opened->binary);
    if (*status != WEIVEL_C_STATUS_OK) {
        return 1;
    }
    opened->function = weivel_c_binary_find(opened->binary, symbol);
    if (!is_replaced(&file) && (opened->function == NULL || keep_mapped(file.name, opened->binary))) {
        return 1;
    }
    dlclose(opened->binary);
    opened->binary = NULL;
    return 0;
}

/**
 * @implNote A library may give the system a function to run as a thread ends, as each one written in Rust does through
 * its copy of Rust's standard library, and glibc unmaps the library without taking that function back.
 */
weivel_c_status weivel_c_binary_open_plugin(const char *path, const char *symbol, weivel_c_plugin_binary *opened) {
    weivel_c_status status;
    int tries;
    for (tries = 0; tries < MOST_TRIES; tries++) {
        if (open_file(path, symbol, opened, &status)) {
            return status;
        }
    }
    opened->reason = "its file was replaced again and again while it was being opened";
    return WEIVEL_C_STATUS_NOT_A_LIBRARY;
}

/** @implNote Copied, not cast: ISO C defines no conversion from the object pointer dlsym answers to a function. */
weivel_c_binary_function weivel_c_binary_find(void *binary, const char *name) {
    void *address = dlsym(binary, name);
    weivel_c_binary_function function;
    memcpy(&function, &address, sizeof function);
    return function;
}

int weivel_c_binary_close(void *binary) {
    return dlclose(binary) == 0;
}
