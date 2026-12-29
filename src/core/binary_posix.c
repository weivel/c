#define _POSIX_C_SOURCE 200809L
#if defined(__APPLE__)
/** Apple hides RTLD_NODELETE under a strict _POSIX_C_SOURCE unless this is defined too. */
#define _DARWIN_C_SOURCE
#endif

#include "binary.h"
#include "mutex.h"

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

_Static_assert(sizeof(void *) == sizeof(weivel_c_binary_function), "a function's address must fit an object pointer");

/**
 * A file a plugin's library was opened from: the path it stood at, and its device and number, which no other file is
 * given while a library of it is mapped.
 */
typedef struct opened_file {
    struct opened_file *next;
    dev_t device;
    ino_t number;
    /** How many other files were opened at the path before it. */
    size_t earlier;
    char path[];
} opened_file;

static weivel_c_mutex opened_lock = {PTHREAD_MUTEX_INITIALIZER};
/** Every such file, the last opened first, kept until the process ends as their libraries are. */
static opened_file *opened;

weivel_c_status weivel_c_binary_open(const char *path, void **binary) {
    *binary = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    return *binary != NULL ? WEIVEL_C_STATUS_OK : WEIVEL_C_STATUS_NOT_A_LIBRARY;
}

static opened_file *remember(const char *path, const struct stat *file, size_t earlier) {
    size_t size = strlen(path) + 1;
    opened_file *made = malloc(sizeof *made + size);
    if (made == NULL) {
        return NULL;
    }
    made->device = file->st_dev;
    made->number = file->st_ino;
    made->earlier = earlier;
    memcpy(made->path, path, size);
    made->next = opened;
    opened = made;
    return made;
}

/** The record of `file` at `path`, made when there is none; NULL when memory runs out. The lock is held. */
static const opened_file *record_of(const char *path, const struct stat *file) {
    const opened_file *known;
    size_t earlier = 0;
    for (known = opened; known != NULL; known = known->next) {
        if (strcmp(known->path, path) != 0) {
            continue;
        }
        if (known->device == file->st_dev && known->number == file->st_ino) {
            return known;
        }
        earlier++;
    }
    return remember(path, file, earlier);
}

static int count_earlier(const char *path, const struct stat *file, size_t *earlier) {
    const opened_file *record;
    weivel_c_mutex_lock(&opened_lock);
    record = record_of(path, file);
    if (record != NULL) {
        *earlier = record->earlier;
    }
    weivel_c_mutex_unlock(&opened_lock);
    return record != NULL;
}

/** How much of `path` is its directory, the last `/` included, without what says "here" behind it: `a/` of `a/.//b`. */
static size_t directory_length_of(const char *path, const char *name) {
    size_t length = (size_t)(name - path);
    for (;;) {
        if (length >= 2 && memcmp(path + length - 2, "//", 2) == 0) {
            length -= 1;
        } else if (length >= 3 && memcmp(path + length - 3, "/./", 3) == 0) {
            length -= 2;
        } else {
            return length;
        }
    }
}

/** The file `name` of the directory, `./` between them `count` times, for the caller to free; NULL out of memory. */
static char *written_apart(const char *directory, size_t directory_length, const char *name, size_t count) {
    size_t name_size = strlen(name) + 1;
    char *written = malloc(directory_length + 2 * count + name_size);
    size_t at;
    if (written == NULL) {
        return NULL;
    }
    memcpy(written, directory, directory_length);
    for (at = 0; at < count; at++) {
        memcpy(written + directory_length + 2 * at, "./", 2);
    }
    memcpy(written + directory_length + 2 * count, name, name_size);
    return written;
}

/**
 * Answers in `*named`, for the caller to free, the name to open the file at `path` by: one no other file that stood
 * there was opened by, since the loader answers a name it knows with the library mapped under it, also once the file is
 * gone. A path without a `/` is one the loader searches for, and stays as it is.
 */
static weivel_c_status name_apart(const char *path, char **named) {
    const char *separator = strrchr(path, '/');
    const char *name = separator == NULL ? path : separator + 1;
    size_t directory_length = directory_length_of(path, name);
    size_t earlier = 0;
    struct stat file;
    char *plain;
    if (separator != NULL && stat(path, &file) != 0) {
        return WEIVEL_C_STATUS_NOT_A_LIBRARY;
    }
    plain = written_apart(path, directory_length, name, 0);
    if (plain == NULL || separator == NULL) {
        *named = plain;
        return plain == NULL ? WEIVEL_C_STATUS_OUT_OF_MEMORY : WEIVEL_C_STATUS_OK;
    }
    *named = count_earlier(plain, &file, &earlier) ? written_apart(path, directory_length, name, earlier) : NULL;
    free(plain);
    return *named == NULL ? WEIVEL_C_STATUS_OUT_OF_MEMORY : WEIVEL_C_STATUS_OK;
}

/** Has the open `binary`, opened as `named`, stay mapped after its close. */
static int keep_mapped(const char *named, void *binary) {
    void *again = dlopen(named, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE);
    if (again != NULL) {
        dlclose(again);
    }
    return again == binary;
}

/**
 * @implNote A library may give the system a function to run as a thread ends, as each one written in Rust does through
 * its copy of Rust's standard library, and glibc unmaps the library without taking that function back.
 */
weivel_c_status weivel_c_binary_open_plugin(const char *path, const char *symbol, void **binary,
                                            weivel_c_binary_function *function) {
    char *named = NULL;
    weivel_c_status status = name_apart(path, &named);
    if (status == WEIVEL_C_STATUS_OK) {
        status = weivel_c_binary_open(named, binary);
    }
    if (status == WEIVEL_C_STATUS_OK) {
        *function = weivel_c_binary_find(*binary, symbol);
        if (*function != NULL && !keep_mapped(named, *binary)) {
            dlclose(*binary);
            status = WEIVEL_C_STATUS_NOT_A_LIBRARY;
        }
    }
    free(named);
    return status;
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
