/**
 * @file
 * The end of the `weivel-host` process, whatever a plugin of it does: run as a child with a bound of its own, asked to
 * end by its platform's terminate signal or by its host library, with the plugin ending_plugin.c.
 *
 * @implNote MSVC calls the standard `fopen` unsafe unless told not to before any header is read, and strict C11 declares
 * `kill` and `setenv` only with _POSIX_C_SOURCE.
 */

#define _CRT_SECURE_NO_WARNINGS
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

#include "check.h"

#if defined(_WIN32)
#define popen _popen
#define pclose _pclose
/** What the platform's shell needs around a command that begins with a quote. */
#define COMMAND_QUOTE "\""
#else
#define COMMAND_QUOTE ""
#endif

#define PATH 1024
#define BOUND_MILLIS 1500
/** Longer than the plugin that leaves slowly takes. */
#define LONGER_BOUND_MILLIS 30000
/** What a machine under load may add to a run's start or end. */
#define ALLOWANCE_MILLIS 15000
/** Longer than a program that keeps its process waits for the host's destroy to finish. */
#define BOUND_PAST_THE_DESTROY_MILLIS 32000
#define STILL_RUNNING (-1000)
#define MOST_TRIES 8
/** How long before the process ends a run's `stop` has to be called for its answer to be known by then. */
#define WELL_BEFORE_MILLIS 200

#define SERVES_UNTIL_ASKED "{\"mode\":\"serve\",\"exit\":7,\"plugins\":[" PLUGIN "]}"
#define ENDS_AT_ITS_FIRST_TICK "{\"mode\":\"serve\",\"exit\":7,\"refuse\":{\"tick\":1},\"plugins\":[" PLUGIN "]}"
#define RUNS_ITS_ACTION                                                                                                \
    "{\"mode\":\"action\",\"exit\":7,\"action\":{\"plugin\":\"alpha\",\"name\":\"wave\"},\"plugins\":[" PLUGIN "]}"
#define SERVES_WITH_ITS_PLUGIN_AS_A_LIBRARY                                                                            \
    "{\"mode\":\"serve\",\"exit\":7,\"plugins\":[" PLUGIN "],"                                                         \
    "\"libraries\":[{\"binary\":\"%s\",\"declaration\":\"%s/library.json\"}]}"
#define PLUGIN "{\"name\":\"alpha\",\"directory\":\"alpha\",\"manifest\":\"alpha/manifest.json\",\"entry\":\"%s\"}"

static const char MANIFEST[] = "{\"contracts\":{\"weivel.c\":1},\"importName\":\"alpha\",\"language\":\"c\","
                               "\"entry\":\"entry\",\"services\":{}}";

static const char CONSUMES_THE_ANSWERS[] =
    "{\"contracts\":{\"weivel.c\":1,\"ending-answers\":1},\"importName\":\"alpha\",\"language\":\"c\","
    "\"entry\":\"entry\",\"services\":{\"consumes\":[\"ending-answers\"]}}";
static const char ANSWERS[] =
    "{\"importName\":\"ending\",\"version\":\"1.0.0\",\"release\":\"ending_release\","
    "\"services\":[{\"id\":\"ending-answers\",\"revision\":1,"
    "\"functions\":[{\"name\":\"answer\",\"symbol\":\"ending_answer\",\"kind\":\"bytes\"}]}]}";

static const char *program_path;
static const char *core_path;
static const char *stub_host_path;
static const char *plugin_path;
static const char *runs_path;

/** One child: its process, its run directory, its bound, and when it was started. */
typedef struct program_child {
#if defined(_WIN32)
    HANDLE process;
    DWORD id;
#else
    pid_t id;
#endif
    char run[PATH];
    unsigned bound;
    double since;
} program_child;

#if defined(_WIN32)
static double uptime_millis(void) {
    return (double)GetTickCount64();
}

static void pause_millis(unsigned millis) {
    Sleep(millis);
}

static void make_directory(const char *path) {
    CreateDirectoryA(path, NULL);
}

static HANDLE open_output(const char *run, const char *name) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
    char path[PATH * 2];
    snprintf(path, sizeof path, "%s/%s", run, name);
    return CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherited, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
}

/** Starts the program on a console of its own, so a control event reaches nobody else. */
static int start_program(program_child *child, const char *leaves) {
    char line[PATH * 6];
    STARTUPINFOA startup = {0};
    PROCESS_INFORMATION started = {0};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = open_output(child->run, "output.txt");
    startup.hStdError = open_output(child->run, "error.txt");
    SetEnvironmentVariableA("ENDING_PLUGIN_LEAVES", leaves);
    SetEnvironmentVariableA("ENDING_STUB_HOST", stub_host_path);
    snprintf(line, sizeof line, "\"%s\" --core \"%s\" --end-within %u \"%s\" \"%s\"", program_path, core_path,
             child->bound, stub_host_path, child->run);
    int is_started = CreateProcessA(NULL, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &startup, &started);
    CloseHandle(startup.hStdOutput);
    CloseHandle(startup.hStdError);
    if (is_started) {
        CloseHandle(started.hThread);
        child->process = started.hProcess;
        child->id = started.dwProcessId;
    }
    return is_started;
}

static BOOL WINAPI swallow_control(DWORD control) {
    return control == CTRL_BREAK_EVENT;
}

/** @implNote A control event reaches the processes of the sender's console alone, so the test joins the child's. */
static int send_the_terminate_signal(const program_child *child) {
    FreeConsole();
    int is_sent = AttachConsole(child->id) && SetConsoleCtrlHandler(swallow_control, TRUE) &&
                  GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, 0);
    pause_millis(200);
    FreeConsole();
    return is_sent;
}

/** The child's exit code, or STILL_RUNNING once millis passed. */
static int exit_code_within(program_child *child, unsigned millis) {
    DWORD code = 0;
    if (WaitForSingleObject(child->process, millis) != WAIT_OBJECT_0) {
        return STILL_RUNNING;
    }
    GetExitCodeProcess(child->process, &code);
    return (int)code;
}

static void stop_child(program_child *child) {
    TerminateProcess(child->process, 1);
    CloseHandle(child->process);
}
#else
static double uptime_millis(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1000000.0;
}

static void pause_millis(unsigned millis) {
    struct timespec wait;
    wait.tv_sec = (time_t)(millis / 1000);
    wait.tv_nsec = (long)(millis % 1000) * 1000000L;
    nanosleep(&wait, NULL);
}

static void make_directory(const char *path) {
    mkdir(path, 0777);
}

static void point_output(const char *run, const char *name, int to) {
    char path[PATH * 2];
    snprintf(path, sizeof path, "%s/%s", run, name);
    dup2(open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666), to);
}

static int start_program(program_child *child, const char *leaves) {
    char bound[32];
    snprintf(bound, sizeof bound, "%u", child->bound);
    child->id = fork();
    if (child->id == 0) {
        setenv("ENDING_PLUGIN_LEAVES", leaves, 1);
        setenv("ENDING_STUB_HOST", stub_host_path, 1);
        point_output(child->run, "output.txt", STDOUT_FILENO);
        point_output(child->run, "error.txt", STDERR_FILENO);
        execl(program_path, program_path, "--core", core_path, "--end-within", bound, stub_host_path, child->run,
              (char *)NULL);
        _exit(127);
    }
    return child->id > 0;
}

static int send_the_terminate_signal(const program_child *child) {
    return kill(child->id, SIGTERM) == 0;
}

/** The child's exit code, or STILL_RUNNING once millis passed. */
static int exit_code_within(program_child *child, unsigned millis) {
    double since = uptime_millis();
    int status = 0;
    pid_t ended = 0;
    while ((ended = waitpid(child->id, &status, WNOHANG)) == 0 && uptime_millis() - since < millis) {
        pause_millis(5);
    }
    if (ended != child->id) {
        return STILL_RUNNING;
    }
    child->id = 0;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
}

static void stop_child(program_child *child) {
    if (child->id > 0) {
        kill(child->id, SIGKILL);
        waitpid(child->id, NULL, 0);
    }
}
#endif

static void write_file(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    CHECK(file != NULL);
    if (file != NULL) {
        fwrite(text, 1, strlen(text), file);
        fclose(file);
    }
}

/** What the run left in the file name, cut short when long, and empty for none. */
static const char *left_in(const program_child *child, const char *name) {
    static char text[8192];
    char path[PATH * 2];
    snprintf(path, sizeof path, "%s/%s", child->run, name);
    FILE *file = fopen(path, "rb");
    size_t length = file == NULL ? 0 : fread(text, 1, sizeof text - 1, file);
    text[length] = '\0';
    if (file != NULL) {
        fclose(file);
    }
    return text;
}

/** Copies a path as the plan names it, whose JSON takes a forward slash on every platform. */
static void name_in_the_plan(char *named, size_t capacity, const char *path) {
    snprintf(named, capacity, "%s", path);
    for (char *at = named; *at != '\0'; at++) {
        *at = *at == '\\' ? '/' : *at;
    }
}

/** Fills the plan with the plugin's library, then with that library and the run directory where it names them too. */
static void write_the_plan(const char *run, const char *plan) {
    char entry[PATH];
    char directory[PATH];
    char path[PATH * 2];
    char text[PATH * 4];
    name_in_the_plan(entry, sizeof entry, plugin_path);
    name_in_the_plan(directory, sizeof directory, run);
    snprintf(text, sizeof text, plan, entry, entry, directory);
    snprintf(path, sizeof path, "%s/stub-host.json", run);
    write_file(path, text);
}

/** Removes what an earlier run of the same name wrote, which this one would be asked to end by before it listens. */
static void forget_the_run_before(const char *run) {
    static const char *const written[] = {"record.txt", "output.txt", "error.txt"};
    char path[PATH * 2];
    for (size_t at = 0; at < sizeof written / sizeof *written; at++) {
        snprintf(path, sizeof path, "%s/%s", run, written[at]);
        remove(path);
    }
}

/** Starts the run `name` of `plan` with `bound`, whose plugin leaves as `leaves` says. */
static int start_bounded(program_child *child, const char *name, const char *leaves, const char *plan, unsigned bound) {
    char path[PATH * 2];
    child->bound = bound;
    snprintf(child->run, sizeof child->run, "%s/ending-%s", runs_path, name);
    make_directory(child->run);
    forget_the_run_before(child->run);
    snprintf(path, sizeof path, "%s/alpha", child->run);
    make_directory(path);
    snprintf(path, sizeof path, "%s/alpha/manifest.json", child->run);
    write_file(path, strcmp(leaves, "keeping") == 0 ? CONSUMES_THE_ANSWERS : MANIFEST);
    snprintf(path, sizeof path, "%s/library.json", child->run);
    write_file(path, ANSWERS);
    write_the_plan(child->run, plan);
    child->since = uptime_millis();
    return start_program(child, leaves);
}

static int start_leaving(program_child *child, const char *name, const char *leaves, const char *plan) {
    return start_bounded(child, name, leaves, plan, BOUND_MILLIS);
}

/** Waits until the run wrote line into the file name. */
static int has_written(const program_child *child, const char *name, const char *line) {
    double since = uptime_millis();
    while (strstr(left_in(child, name), line) == NULL) {
        if (uptime_millis() - since > ALLOWANCE_MILLIS) {
            return 0;
        }
        pause_millis(5);
    }
    return 1;
}

/** Asks a run that `is_started` to end once it wrote line into the file name. */
static int ask_once_written(program_child *child, int is_started, const char *name, const char *line) {
    int is_asked = is_started && has_written(child, name, line);
    child->since = uptime_millis();
    is_asked = is_asked && send_the_terminate_signal(child);
    CHECK(is_asked);
    if (!is_asked) {
        fprintf(stderr, "%s: could not be asked, having recorded \"%s\"\n", child->run, left_in(child, "record.txt"));
        stop_child(child);
    }
    return is_asked;
}

/** Starts a serving run that ends by itself well before `LONGER_BOUND_MILLIS`, and asks it to once it ticked. */
static int start_and_ask_one_that_ends(program_child *child, const char *leaves) {
    return ask_once_written(child, start_bounded(child, leaves, leaves, SERVES_UNTIL_ASKED, LONGER_BOUND_MILLIS),
                            "record.txt", "tick 1 first");
}

/** Starts a serving run whose plugin leaves as `leaves` says, and asks it to end once it ticked. */
static int start_and_ask(program_child *child, const char *leaves) {
    return ask_once_written(child, start_leaving(child, leaves, leaves, SERVES_UNTIL_ASKED), "record.txt",
                            "tick 1 first");
}

/** The child ends with code, no sooner than its bound when it is `held`, saying each text on standard error. */
static void expect_the_end(program_child *child, int code, int held, const char *said) {
    int ended = exit_code_within(child, child->bound + ALLOWANCE_MILLIS);
    double after = uptime_millis() - child->since;
    if (ended != code) {
        fprintf(stderr, "%s: ended with %d and not %d after %.0f ms, saying \"%s\"\n", child->run, ended, code, after,
                left_in(child, "error.txt"));
    }
    CHECK(ended == code);
    CHECK((after >= child->bound) == held);
    CHECK(said == NULL ? strstr(left_in(child, "error.txt"), "did not end within") == NULL
                       : strstr(left_in(child, "error.txt"), said) != NULL);
    stop_child(child);
}

static void expect_the_plugins_last_words(const program_child *child) {
    CHECK(strstr(left_in(child, "output.txt"), "the plugin's last words") != NULL);
}

static void a_plugin_that_leaves_lets_the_program_end_with_stops_code(void) {
    program_child child;
    if (start_and_ask_one_that_ends(&child, "quietly")) {
        expect_the_end(&child, 7, 0, NULL);
        expect_the_plugins_last_words(&child);
    }
}

static void a_plugin_that_needs_longer_leaves_within_a_longer_bound(void) {
    program_child child;
    if (start_and_ask_one_that_ends(&child, "slowly")) {
        expect_the_end(&child, 7, 0, NULL);
        expect_the_plugins_last_words(&child);
        CHECK(strstr(left_in(&child, "record.txt"), "stop") != NULL);
    }
}

static void an_activation_that_never_ends_is_ended_with_and_named(void) {
    program_child child;
    if (ask_once_written(&child, start_leaving(&child, "activating", "activating", SERVES_UNTIL_ASKED), "output.txt",
                         "activate runs")) {
        expect_the_end(&child, 1, 1, "alpha/manifest.json has not activated");
        CHECK(strstr(left_in(&child, "record.txt"), "started") == NULL);
    }
}

static void an_action_that_never_ends_is_ended_with_and_named(void) {
    program_child child;
    if (ask_once_written(&child, start_leaving(&child, "acting", "acting", RUNS_ITS_ACTION), "output.txt",
                         "wave runs")) {
        expect_the_end(&child, 1, 1, "the action wave of ");
        CHECK(strstr(left_in(&child, "error.txt"), "alpha/manifest.json has not ended") != NULL);
        CHECK(strstr(left_in(&child, "record.txt"), "finished") == NULL);
    }
}

static void a_plugin_that_never_leaves_after_a_terminate_signal_is_ended_with(void) {
    program_child child;
    if (start_and_ask(&child, "held")) {
        expect_the_end(&child, 1, 1, "alpha/manifest.json has not left");
        expect_the_plugins_last_words(&child);
        CHECK(strstr(left_in(&child, "error.txt"),
                     "weivel-host: the run did not end within 1500 milliseconds, so its process is ended: ") != NULL);
        CHECK(strstr(left_in(&child, "record.txt"), "stop") == NULL);
    }
}

static void a_plugin_that_never_leaves_a_run_its_host_library_ended_is_ended_with(void) {
    program_child child;
    CHECK(start_leaving(&child, "held-unasked", "held", ENDS_AT_ITS_FIRST_TICK));
    expect_the_end(&child, 1, 1, "alpha/manifest.json has not left");
}

static void what_a_plugin_left_after_stop_answered_ends_with_the_runs_code(void) {
    program_child child;
    if (start_and_ask(&child, "unloading")) {
        expect_the_end(&child, 7, 1, "the run ended, but something a plugin or a library left holds the process");
        CHECK(strstr(left_in(&child, "record.txt"), "stop") != NULL);
    }
}

/**
 * On Windows a program whose `main` returned has no thread left that could end it, so a bound longer than the program
 * would wait for its host's destroy still has to find it there.
 */
static void a_destroy_that_never_finishes_ends_at_the_bound(void) {
    program_child child;
    int is_started = start_bounded(&child, "keeping", "keeping", SERVES_WITH_ITS_PLUGIN_AS_A_LIBRARY,
                                   BOUND_PAST_THE_DESTROY_MILLIS);
    if (ask_once_written(&child, is_started, "record.txt", "tick 1 first")) {
        expect_the_end(&child, 7, 1, "the run ended, but something a plugin or a library left holds the process");
        CHECK(strstr(left_in(&child, "error.txt"), "has not activated") == NULL);
    }
}

/** Waits until `stop` was called or the child ended; its exit code, or STILL_RUNNING. */
static int await_stop_or_end(program_child *child) {
    int ended = STILL_RUNNING;
    while (ended == STILL_RUNNING && strstr(left_in(child, "record.txt"), "stop") == NULL &&
           uptime_millis() - child->since < child->bound + ALLOWANCE_MILLIS) {
        ended = exit_code_within(child, 5);
    }
    return ended;
}

/**
 * Runs until one stopped well before the second its last words have was over, which a machine under load may let the
 * plugin miss. A run that missed it still ends with its own code or, when `stop` had not answered, a failing one.
 */
static void a_run_that_stops_while_the_last_words_are_written_ends_with_its_code(void) {
    program_child child;
    int is_judged = 0;
    int is_sound = 1;
    unsigned tries;
    for (tries = 0; tries < MOST_TRIES && is_sound && !is_judged && start_and_ask(&child, "late"); tries++) {
        int ended = await_stop_or_end(&child);
        ended = ended == STILL_RUNNING ? exit_code_within(&child, WELL_BEFORE_MILLIS) : ended;
        is_judged = ended == STILL_RUNNING;
        if (is_judged) {
            CHECK(exit_code_within(&child, child.bound + ALLOWANCE_MILLIS) == 7);
            CHECK(uptime_millis() - child.since >= child.bound);
        } else {
            is_sound = ended == 7 || ended == 1;
            CHECK(is_sound);
        }
        stop_child(&child);
    }
    CHECK(is_judged);
}

static void a_second_request_while_the_plugins_leave_changes_nothing(void) {
    program_child child;
    int is_started = start_leaving(&child, "asked-twice", "held", SERVES_UNTIL_ASKED);
    if (ask_once_written(&child, is_started, "record.txt", "tick 1 first")) {
        CHECK(send_the_terminate_signal(&child));
        expect_the_end(&child, 1, 1, "alpha/manifest.json has not left");
    }
}

static void a_second_request_once_the_run_ended_ends_the_process_at_once(void) {
    program_child child;
    int is_started = start_bounded(&child, "asked-again", "exiting", SERVES_UNTIL_ASKED, LONGER_BOUND_MILLIS);
    if (ask_once_written(&child, is_started, "record.txt", "tick 1 first") &&
        has_written(&child, "record.txt", "stop")) {
        pause_millis(500);
        CHECK(send_the_terminate_signal(&child));
        expect_the_end(&child, 7, 0, "weivel-host: asked to end after its run, so its process is ended: ");
    }
}

static void a_thread_a_plugin_left_holds_nothing_up(void) {
    program_child child;
    if (start_and_ask_one_that_ends(&child, "running")) {
        expect_the_end(&child, 7, 0, NULL);
    }
}

/** Runs the program with `option` before its host library into `said`; 1 when it could be run and ended. */
static int says_to(const char *option, char *said, size_t capacity) {
    char line[PATH * 3];
    FILE *running;
    snprintf(line, sizeof line, COMMAND_QUOTE "\"%s\" %s \"%s\" 2>&1" COMMAND_QUOTE, program_path, option,
             stub_host_path);
    running = popen(line, "r");
    if (running == NULL) {
        return 0;
    }
    said[fread(said, 1, capacity - 1, running)] = '\0';
    return pclose(running) != -1;
}

static void a_bound_in_one_word_with_its_option_is_refused_with_why(void) {
    char said[PATH];
    CHECK(says_to("--end-within=1500", said, sizeof said));
    CHECK(strstr(said, "weivel-host: --end-within takes its milliseconds as an argument of its own") != NULL);
    CHECK(says_to("--unknown", said, sizeof said));
    CHECK(strstr(said, "usage: weivel-host") != NULL);
}

int main(int argument_count, char **arguments) {
    if (argument_count != 6) {
        fprintf(stderr, "usage: ending_test <weivel-host> <core-library> <stub-host-library> <ending-plugin> "
                        "<run-directory>\n");
        return 2;
    }
    program_path = arguments[1];
    core_path = arguments[2];
    stub_host_path = arguments[3];
    plugin_path = arguments[4];
    runs_path = arguments[5];
    a_plugin_that_leaves_lets_the_program_end_with_stops_code();
    a_plugin_that_needs_longer_leaves_within_a_longer_bound();
    an_activation_that_never_ends_is_ended_with_and_named();
    an_action_that_never_ends_is_ended_with_and_named();
    a_plugin_that_never_leaves_after_a_terminate_signal_is_ended_with();
    a_plugin_that_never_leaves_a_run_its_host_library_ended_is_ended_with();
    what_a_plugin_left_after_stop_answered_ends_with_the_runs_code();
    a_destroy_that_never_finishes_ends_at_the_bound();
    a_run_that_stops_while_the_last_words_are_written_ends_with_its_code();
    a_second_request_while_the_plugins_leave_changes_nothing();
    a_second_request_once_the_run_ended_ends_the_process_at_once();
    a_thread_a_plugin_left_holds_nothing_up();
    a_bound_in_one_word_with_its_option_is_refused_with_why();
    return check_summary("ending");
}
