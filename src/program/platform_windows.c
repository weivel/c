#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

/** The Windows FILETIME of the Unix epoch, in 100-nanosecond ticks since 1601. */
#define UNIX_EPOCH_TICKS 116444736000000000LL

struct program_signal {
    SRWLOCK lock;
    CONDITION_VARIABLE condition;
};

struct program_thread {
    HANDLE handle;
    void (*body)(void *data);
    void *data;
};

static volatile LONG terminate_signals;

program_signal *program_signal_make(void) {
    program_signal *made = calloc(1, sizeof *made);
    if (made != NULL) {
        InitializeSRWLock(&made->lock);
        InitializeConditionVariable(&made->condition);
    }
    return made;
}

void program_signal_free(program_signal *signal) {
    free(signal);
}

void program_signal_lock(program_signal *signal) {
    AcquireSRWLockExclusive(&signal->lock);
}

void program_signal_unlock(program_signal *signal) {
    ReleaseSRWLockExclusive(&signal->lock);
}

void program_signal_wait(program_signal *signal) {
    SleepConditionVariableSRW(&signal->condition, &signal->lock, INFINITE, 0);
}

void program_signal_wait_for(program_signal *signal, int64_t millis) {
    DWORD timeout = millis <= 0 ? 0 : millis >= INFINITE ? INFINITE - 1 : (DWORD)millis;
    SleepConditionVariableSRW(&signal->condition, &signal->lock, timeout, 0);
}

void program_signal_wake(program_signal *signal) {
    WakeAllConditionVariable(&signal->condition);
}

static DWORD WINAPI run_thread(LPVOID data) {
    program_thread *thread = data;
    thread->body(thread->data);
    return 0;
}

static program_thread *make_thread(void (*body)(void *data), void *data) {
    program_thread *made = calloc(1, sizeof *made);
    if (made != NULL) {
        made->body = body;
        made->data = data;
    }
    return made;
}

program_thread *program_thread_start(void (*body)(void *data), void *data) {
    program_thread *made = make_thread(body, data);
    if (made != NULL && (made->handle = CreateThread(NULL, 0, run_thread, made, 0, NULL)) == NULL) {
        free(made);
        return NULL;
    }
    return made;
}

void program_thread_join(program_thread *thread) {
    WaitForSingleObject(thread->handle, INFINITE);
    CloseHandle(thread->handle);
    free(thread);
}

static DWORD WINAPI run_detached(LPVOID data) {
    program_thread thread = *(program_thread *)data;
    free(data);
    thread.body(thread.data);
    return 0;
}

int program_thread_run_detached(void (*body)(void *data), void *data) {
    program_thread *made = make_thread(body, data);
    HANDLE handle = made == NULL ? NULL : CreateThread(NULL, 0, run_detached, made, 0, NULL);
    if (handle == NULL) {
        free(made);
        return 0;
    }
    CloseHandle(handle);
    return 1;
}

int64_t program_now_millis(void) {
    FILETIME now;
    ULARGE_INTEGER ticks;
    GetSystemTimePreciseAsFileTime(&now);
    ticks.LowPart = now.dwLowDateTime;
    ticks.HighPart = now.dwHighDateTime;
    return ((int64_t)ticks.QuadPart - UNIX_EPOCH_TICKS) / 10000;
}

int64_t program_awake_millis(void) {
    ULONGLONG hundreds_of_nanoseconds = 0;
    QueryUnbiasedInterruptTime(&hundreds_of_nanoseconds);
    return (int64_t)(hundreds_of_nanoseconds / 10000);
}

/** @implNote ExitProcess would wait for the lock of a library whose own end hangs. */
void program_end_process(int exit_code) {
    TerminateProcess(GetCurrentProcess(), (UINT)exit_code);
}

void program_sleep_millis(uint32_t millis) {
    Sleep(millis);
}

/** Writes the program's directory, with its trailing separator, into `directory`. Answers its length, or 0. */
static size_t program_directory(char *directory, size_t capacity) {
    wchar_t wide[MAX_PATH * 4];
    DWORD length = GetModuleFileNameW(NULL, wide, (DWORD)(sizeof wide / sizeof wide[0]));
    int written;
    char *separator;
    if (length == 0 || length >= sizeof wide / sizeof wide[0]) {
        return 0;
    }
    written = WideCharToMultiByte(CP_UTF8, 0, wide, -1, directory, (int)capacity, NULL, NULL);
    if (written <= 0) {
        return 0;
    }
    separator = strrchr(directory, '\\');
    if (separator == NULL) {
        return 0;
    }
    separator[1] = '\0';
    return strlen(directory);
}

int program_library_beside_the_program(const char *name, char *path, size_t capacity) {
    char directory[MAX_PATH * 4];
    size_t length = program_directory(directory, sizeof directory);
    int written = snprintf(path, capacity, "%s%s.dll", length == 0 ? "" : directory, name);
    return written > 0 && (size_t)written < capacity;
}

static BOOL WINAPI hear_control(DWORD control) {
    if (control == CTRL_C_EVENT || control == CTRL_BREAK_EVENT) {
        InterlockedIncrement(&terminate_signals);
        return TRUE;
    }
    return FALSE;
}

int program_hook_terminate_signals(void) {
    return SetConsoleCtrlHandler(hear_control, TRUE) != 0;
}

uint32_t program_terminate_signals(void) {
    return (uint32_t)InterlockedCompareExchange(&terminate_signals, 0, 0);
}
