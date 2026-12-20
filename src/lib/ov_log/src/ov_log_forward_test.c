/***
        ------------------------------------------------------------------------

        Copyright (c) 2026 Spacecomms GmbH

        Licensed under the Apache License, Version 2.0 (the "License");
        you may not use this file except in compliance with the License.
        You may obtain a copy of the License at

                http://www.apache.org/licenses/LICENSE-2.0

        Unless required by applicable law or agreed to in writing, software
        distributed under the License is distributed on an "AS IS" BASIS,
        WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
        See the License for the specific language governing permissions and
        limitations under the License.

        This file is part of the openvocs project. https://openvocs.org

        ------------------------------------------------------------------------
*//**
        @file           ov_log_forward_test.c
        @author         Markus Töpfer

        @date           2026-12-13

        ------------------------------------------------------------------------
*/
#include "ov_log_forward.c"
#include <ov_arch/testrun.h>

#include <fcntl.h>
#include <sys/wait.h>

#define THREADS 8
#define PER_THREAD 500

/*----------------------------------------------------------------------------*/

/* Nothing is written: only what is forwarded counts here */
static int init(void) {

    ov_log_set_output(0, 0, OV_LOG_ERR, (ov_log_output){.filehandle = -1});
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t count(ov_log_entry const *list) {

    size_t out = 0;
    for (; 0 != list; list = list->next)
        ++out;
    return out;
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_forward_start(void) {

    testrun(!ov_log_forward_is_started());
    testrun(!ov_log_forward_start(0));
    testrun(!ov_log_forward_start(""));
    testrun(!ov_log_forward_is_started());

    ov_log_error("before the start");

    testrun(ov_log_forward_start("/usr/bin/some_app"));
    testrun(ov_log_forward_is_started());
    testrun(0 == ov_log_forward_take(10, 10000));

    ov_log_error("number %i\n", 1);

    ov_log_entry *entry = ov_log_forward_take(10, 100000);
    testrun(entry);
    testrun(0 == entry->next);
    testrun(0 == strcmp("some_app", entry->application));
    testrun(getpid() == entry->pid);
    testrun(OV_LOG_ERR == entry->level);
    testrun(0 == strcmp("number 1", entry->message));
    testrun(0 == strcmp(__FILE__, entry->file));
    testrun(0 == strcmp(__func__, entry->function));
    testrun(0 < entry->line);

    char host[256] = {0};
    testrun(0 == gethostname(host, sizeof(host) - 1));
    testrun(0 == strcmp(host, entry->host));

    // xxxxxxxx-xxxx-4xxx-[89ab]xxx-xxxxxxxxxxxx
    testrun(36 == strlen(entry->uuid));
    testrun('-' == entry->uuid[8]);
    testrun('-' == entry->uuid[13]);
    testrun('4' == entry->uuid[14]);
    testrun('-' == entry->uuid[18]);
    testrun(0 != strchr("89ab", entry->uuid[19]));
    testrun('-' == entry->uuid[23]);

    // 2026-12-13T10:11:12.123456Z
    testrun(27 == strlen(entry->time));
    testrun('T' == entry->time[10]);
    testrun('.' == entry->time[19]);
    testrun('Z' == entry->time[26]);

    testrun(0 == ov_log_entry_free(entry));
    testrun(0 == ov_log_entry_free(0));

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_forward_add(void) {

    ov_log_entry other = {.uuid = "0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11",
                          .time = "2026-12-13T10:11:12.123Z",
                          .pid = 4711,
                          .application = "client",
                          .host = "some.where",
                          .level = OV_LOG_INFO,
                          .line = 3,
                          .message = "text \xff",
                          .origin = "user1"};

    testrun(!ov_log_forward_add(&other));
    testrun(ov_log_forward_start("app"));
    testrun(!ov_log_forward_add(0));
    testrun(ov_log_forward_add(&other));
    ov_log_error("own");

    ov_log_entry *list = ov_log_forward_take(10, 100000);
    testrun(2 == count(list));
    testrun(0 == strcmp(other.uuid, list->uuid));
    testrun(0 == strcmp(other.time, list->time));
    testrun(4711 == list->pid);
    testrun(0 == strcmp("client", list->application));
    testrun(0 == strcmp("some.where", list->host));
    testrun(OV_LOG_INFO == list->level);
    testrun(0 == strcmp("", list->file));
    testrun(3 == list->line);
    testrun(0 == strcmp("text " REPLACEMENT, list->message));
    testrun(0 == strcmp("user1", list->origin));
    testrun(0 == strcmp("", list->next->origin));
    ov_log_entry_free(list);

    other.uuid[0] = 0;
    testrun(!ov_log_forward_add(&other));
    other.uuid[0] = '0';
    other.time[0] = 0;
    testrun(!ov_log_forward_add(&other));
    other.time[0] = '2';

    // without an origin it took the share of this process
    other.origin = 0;
    testrun(!ov_log_forward_add(&other));
    other.origin = "";
    testrun(!ov_log_forward_add(&other));
    testrun(0 == ov_log_forward_waiting());

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_forward_stop(void) {

    testrun(ov_log_forward_start("app"));
    ov_log_error("not taken");
    testrun(1 == g_queue.entries);

    ov_log_forward_stop();
    testrun(!ov_log_forward_is_started());
    testrun(0 == g_queue.entries);
    testrun(0 == g_queue.bytes);

    ov_log_error("stopped");
    testrun(0 == g_queue.entries);

    // stopped between the check and the queue
    ov_log_i_forward(OV_LOG_ERR, "file", "function", 1, "text");
    testrun(0 == g_queue.entries);

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The outputs decide what is written, not what is forwarded */
static int test_all_levels(void) {

    testrun(ov_log_forward_start("app"));

    ov_log_mute();

    for (int level = OV_LOG_EMERG; level < OV_LOG_INVALID; ++level)
        testrun(ov_log_ng((ov_log_level)level, "file", "function", 7, "%i",
                          level));

    ov_log_unmute();

    ov_log_entry *list = ov_log_forward_take(100, 100000);
    testrun(OV_LOG_INVALID == count(list));

    int level = OV_LOG_EMERG;

    for (ov_log_entry *entry = list; 0 != entry; entry = entry->next) {
        testrun(level == (int)entry->level);
        testrun(level == atoi(entry->message));
        ++level;
    }

    ov_log_entry_free(list);

    // no function
    testrun(ov_log_ng(OV_LOG_DEBUG, "file", 0, 7, "text"));
    list = ov_log_forward_take(100, 100000);
    testrun(1 == count(list));
    testrun(0 == strcmp("UNKNOWN", list->function));
    ov_log_entry_free(list);

    // limited, the message of another process is not
    testrun(!ov_log_forward_set_level(OV_LOG_INVALID));
    testrun(!ov_log_forward_set_level((ov_log_level)-1));
    testrun(ov_log_forward_set_level(OV_LOG_INFO));
    testrun(ov_log_ng(OV_LOG_DEBUG, "file", "function", 7, "no"));
    testrun(ov_log_ng(OV_LOG_INFO, "file", "function", 7, "yes"));
    testrun(ov_log_forward_add(&(ov_log_entry){.uuid = "1",
                                                .time = "t",
                                                .level = OV_LOG_DEBUG,
                                                .message = "other",
                                                .origin = "user1"}));
    list = ov_log_forward_take(100, 100000);
    testrun(2 == count(list));
    testrun(0 == strcmp("yes", list->message));
    ov_log_entry_free(list);
    testrun(ov_log_forward_set_level(OV_LOG_DEV));

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_utf8(void) {

    testrun(ov_log_forward_start("app"));

    ov_log_error("%s", "\xc3\xa4 \xff\xc3 \xe2\x82");

    ov_log_entry *entry = ov_log_forward_take(1, 0);
    testrun(entry);
    testrun(0 == strcmp("\xc3\xa4 " REPLACEMENT REPLACEMENT
                        " " REPLACEMENT REPLACEMENT,
                        entry->message));
    ov_log_entry_free(entry);

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_forward_pause(void) {

    testrun(ov_log_forward_start("app"));

    ov_log_forward_pause(true);
    ov_log_error("caused by the forwarding");
    testrun(0 == g_queue.entries);

    ov_log_forward_pause(false);
    ov_log_error("other");
    testrun(1 == g_queue.entries);

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_ov_log_forward_take(void) {

    testrun(ov_log_forward_start("app"));

    for (int i = 0; i < 10; ++i)
        ov_log_i_forward(OV_LOG_INFO, "file", "function", 1, "text");

    const size_t bytes = g_queue.first->bytes;
    testrun(10 == ov_log_forward_waiting());

    testrun(0 == ov_log_forward_take(0, 100000));

    // by number, in the order logged
    ov_log_entry *list = ov_log_forward_take(3, SIZE_MAX);
    testrun(3 == count(list));
    ov_log_entry_free(list);

    // by size, one at least
    list = ov_log_forward_take(100, 2 * bytes + 1);
    testrun(2 == count(list));
    ov_log_entry_free(list);

    list = ov_log_forward_take(100, 1);
    testrun(1 == count(list));
    ov_log_entry_free(list);

    list = ov_log_forward_take(100, SIZE_MAX);
    testrun(4 == count(list));
    ov_log_entry_free(list);

    testrun(0 == g_queue.entries);
    testrun(0 == g_queue.bytes);
    testrun(0 == g_queue.last);
    testrun(0 == ov_log_forward_take(100, SIZE_MAX));

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The oldest ones are dropped, which is told */
static int test_limits(void) {

    char text[32] = {0};
    testrun(ov_log_forward_start("app"));

    for (int i = 0; i < OV_LOG_FORWARD_MAX_ENTRIES + 5; ++i) {
        snprintf(text, sizeof(text), "%i", i);
        ov_log_i_forward(OV_LOG_INFO, "file", "function", 1, text);
    }

    testrun(OV_LOG_FORWARD_MAX_ENTRIES == g_queue.entries);
    testrun(5 == g_queue.lost);

    ov_log_entry *list = ov_log_forward_take(1, 0);
    testrun(2 == count(list));
    testrun(OV_LOG_WARNING == list->level);
    testrun(0 == strncmp("5 log messages lost", list->message, 19));
    testrun(36 == strlen(list->uuid));
    testrun(0 == strcmp("5", list->next->message));
    ov_log_entry_free(list);

    // told once
    list = ov_log_forward_take(1, 0);
    testrun(1 == count(list));
    testrun(0 == strcmp("6", list->message));
    ov_log_entry_free(list);

    ov_log_forward_stop();
    testrun(ov_log_forward_start("app"));

    // by memory
    const size_t size = 1024 * 1024;
    char *large = calloc(1, size + 1);
    testrun(large);
    memset(large, 'a', size);

    for (int i = 0; i < 20; ++i)
        ov_log_i_forward(OV_LOG_INFO, "file", "function", 1, large);

    free(large);

    testrun(OV_LOG_FORWARD_MAX_BYTES >= g_queue.bytes);
    testrun(15 == g_queue.entries);
    testrun(5 == g_queue.lost);

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Messages of others have a share only, the own ones are not dropped for them */
static int test_others_share(void) {

    const size_t max =
        OV_LOG_FORWARD_MAX_ENTRIES / OV_LOG_FORWARD_OTHERS_SHARE;

    ov_log_entry other = {.uuid = "0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11",
                          .time = "2026-12-13T10:11:12.123Z",
                          .message = "m",
                          .origin = "user1"};

    testrun(ov_log_forward_start("app"));
    ov_log_i_forward(OV_LOG_INFO, "file", "function", 1, "own");

    for (size_t i = 0; i < max; ++i) testrun(ov_log_forward_add(&other));
    testrun(!ov_log_forward_add(&other));
    testrun(max == g_queue.others.entries);
    testrun(max + 1 == g_queue.entries);
    testrun(0 == g_queue.lost);

    // the own ones have the rest
    ov_log_i_forward(OV_LOG_INFO, "file", "function", 1, "own");
    testrun(max + 2 == g_queue.entries);

    // room again
    ov_log_entry *list = ov_log_forward_take(2, 100000);
    testrun(2 == count(list));
    testrun(0 == strcmp("own", list->message));
    ov_log_entry_free(list);
    testrun(ov_log_forward_add(&other));
    testrun(!ov_log_forward_add(&other));

    ov_log_forward_stop();
    testrun(0 == g_queue.others.entries);
    testrun(0 == g_queue.others.bytes);
    testrun(ov_log_forward_start("app"));

    // by memory
    const size_t size = 1024 * 1024;
    char *large = calloc(1, size + 1);
    testrun(large);
    memset(large, 'a', size);
    other.message = large;

    for (int i = 0; i < 3; ++i) testrun(ov_log_forward_add(&other));
    testrun(!ov_log_forward_add(&other));
    free(large);

    other.message = "m";
    testrun(ov_log_forward_add(&other));
    testrun(4 == g_queue.entries);

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static atomic_int g_running = 0;

static void *log_some(void *arg) {

    (void)arg;

    for (int i = 0; i < PER_THREAD; ++i)
        ov_log_debug("message %i", i);

    atomic_fetch_sub(&g_running, 1);
    return 0;
}

static int compare(void const *a, void const *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* All messages of all threads arrive, each with a uuid of its own */
static int test_threads(void) {

    pthread_t thread[THREADS];
    static char uuid[THREADS * PER_THREAD][37];
    static char *sorted[THREADS * PER_THREAD];
    size_t taken = 0;

    testrun(ov_log_forward_start("app"));
    atomic_store(&g_running, THREADS);

    for (size_t i = 0; i < THREADS; ++i)
        testrun(0 == pthread_create(&thread[i], 0, log_some, 0));

    while (true) {

        bool last = (0 == atomic_load(&g_running));
        ov_log_entry *list = ov_log_forward_take(100, SIZE_MAX);

        for (ov_log_entry *entry = list; 0 != entry; entry = entry->next) {
            testrun(taken < THREADS * PER_THREAD);
            memcpy(uuid[taken], entry->uuid, 37);
            sorted[taken] = uuid[taken];
            ++taken;
        }

        if (last && (0 == list))
            break;

        ov_log_entry_free(list);
    }

    for (size_t i = 0; i < THREADS; ++i)
        testrun(0 == pthread_join(thread[i], 0));

    testrun(THREADS * PER_THREAD == taken);
    qsort(sorted, taken, sizeof(char *), compare);

    for (size_t i = 1; i < taken; ++i)
        testrun(0 != strcmp(sorted[i - 1], sorted[i]));

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The pid is the one of the process which logs */
static int test_fork(void) {

    testrun(ov_log_forward_start("app"));

    pid_t child = fork();
    testrun(-1 != child);

    if (0 == child) {

        ov_log_error("child");
        ov_log_entry *entry = ov_log_forward_take(1, 0);
        _exit((entry && (getpid() == entry->pid)) ? 0 : 1);
    }

    int status = -1;
    testrun(child == waitpid(child, &status, 0));
    testrun(WIFEXITED(status) && (0 == WEXITSTATUS(status)));
    testrun(0 == g_queue.entries);

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_hardening_validation_and_overflow(void) {

    testrun(ov_log_forward_start("app"));

    /* 1. add_size_checked overflow protection */
    size_t acc = SIZE_MAX - 10;
    testrun(!add_size_checked(&acc, 11));
    testrun(SIZE_MAX - 10 == acc);
    testrun(add_size_checked(&acc, 10));
    testrun(SIZE_MAX == acc);
    testrun(!add_size_checked(&acc, 1));

    /* 2. Invalid level rejected */
    ov_log_entry bad = {.uuid = "0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11",
                        .time = "2026-12-13T10:11:12.123Z",
                        .level = OV_LOG_INVALID,
                        .message = "bad level",
                        .origin = "remote"};
    testrun(!ov_log_forward_add(&bad));
    bad.level = (ov_log_level)-1;
    testrun(!ov_log_forward_add(&bad));
    bad.level = (ov_log_level)999;
    testrun(!ov_log_forward_add(&bad));
    bad.level = OV_LOG_INFO;

    /* 3. Control chars, DEL, C1 controls, invalid UTF-8, and missing NUL
     *    in uuid and time must be rejected */
    const char *bad_fields[] = {
        "abc\ndef",
        "abc\rdef",
        "abc\tdef",
        "abc\x1b[31m",
        "abc\x7f",
        "abc\xc2\x85",
        "abc\xff",
    };

    for (size_t i = 0; i < sizeof(bad_fields) / sizeof(bad_fields[0]); ++i) {
        ov_log_entry e = bad;
        snprintf(e.uuid, sizeof(e.uuid), "%s", bad_fields[i]);
        testrun(!ov_log_forward_add(&e));

        e = bad;
        snprintf(e.time, sizeof(e.time), "%s", bad_fields[i]);
        testrun(!ov_log_forward_add(&e));
    }

    /* Non-NUL-terminated uuid / time */
    {
        ov_log_entry e = bad;
        memset(e.uuid, 'a', sizeof(e.uuid));
        testrun(!ov_log_forward_add(&e));

        e = bad;
        memset(e.time, '1', sizeof(e.time));
        testrun(!ov_log_forward_add(&e));
    }

    testrun(0 == g_queue.entries);

    /* 4. Overflow-safe byte accounting in push() (others share) and take() */
    ov_log_entry *huge_other = entry_create(&bad);
    testrun(huge_other);
    huge_other->bytes = SIZE_MAX;
    testrun(!push(huge_other));
    testrun(0 == g_queue.entries);
    testrun(0 == g_queue.others.bytes);

    /* take() with crafted large entry->bytes must not wrap bytes + next->bytes */
    ov_log_entry *e1 = entry_create(&(ov_log_entry){
        .uuid = "1", .time = "t", .level = OV_LOG_INFO, .message = "first"});
    ov_log_entry *e2 = entry_create(&(ov_log_entry){
        .uuid = "2", .time = "t", .level = OV_LOG_INFO, .message = "second"});
    testrun(e1 && e2);
    testrun(push(e1));
    testrun(push(e2));

    lock();
    g_queue.first->bytes = SIZE_MAX - 10;
    g_queue.first->next->bytes = 20;
    g_queue.bytes = 0; /* unused by take, restored cleanly below */
    unlock();

    ov_log_entry *taken = ov_log_forward_take(2, SIZE_MAX);
    testrun(1 == count(taken));
    testrun(0 == strcmp("first", taken->message));
    ov_log_entry_free(taken);

    taken = ov_log_forward_take(2, SIZE_MAX);
    testrun(1 == count(taken));
    testrun(0 == strcmp("second", taken->message));
    ov_log_entry_free(taken);

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int test_second_pass_hardening(void) {

    /* 1. Trailing-slash-only empty application must be rejected */
    testrun(!ov_log_forward_start("/"));
    testrun(!ov_log_forward_start("/usr/bin/"));
    testrun(!ov_log_forward_is_started());

    testrun(ov_log_forward_start("app"));

    /* 2. Single local entry larger than OV_LOG_FORWARD_MAX_BYTES must be
     *    rejected BEFORE appending so previously queued entries stay intact */
    ov_log_i_forward(OV_LOG_INFO, "f.c", "fn", 1, "keep-me-1");
    ov_log_i_forward(OV_LOG_INFO, "f.c", "fn", 2, "keep-me-2");
    testrun(2 == g_queue.entries);

    ov_log_entry *oversized = entry_create(&(ov_log_entry){
        .level = OV_LOG_INFO, .message = "too-big"});
    testrun(0 != oversized);
    oversized->bytes = OV_LOG_FORWARD_MAX_BYTES + 1;
    testrun(push(oversized));

    testrun(2 == g_queue.entries);
    testrun(1 == g_queue.lost);

    ov_log_entry *taken = ov_log_forward_take(10, SIZE_MAX);
    /* Warning entry for 1 lost message + the 2 preserved entries */
    testrun(3 == count(taken));
    testrun(OV_LOG_WARNING == taken->level);
    testrun(0 == strcmp("keep-me-1", taken->next->message));
    testrun(0 == strcmp("keep-me-2", taken->next->next->message));
    ov_log_entry_free(taken);

    /* 3. Forwarded metadata fields sanitize ASCII C0/DEL and UTF-8 C1 controls */
    ov_log_entry dirty = {.uuid = "0b5e1c9e-4c1f-4d3e-9a55-0d2f6f1c9d11",
                          .time = "2026-12-13T10:11:12.123Z",
                          .application = "app\nfake",
                          .host = "h\r\t\x7f",
                          .level = OV_LOG_INFO,
                          .file = "f\x1b[31m.c",
                          .function = "fn\xc2\x9b" "ok",
                          .origin = "peer\xc2\x80" "1",
                          .message = "ok"};
    testrun(ov_log_forward_add(&dirty));

    taken = ov_log_forward_take(1, SIZE_MAX);
    testrun(0 != taken);
    testrun(0 == strcmp("app" REPLACEMENT "fake", taken->application));
    testrun(0 == strcmp("h" REPLACEMENT REPLACEMENT REPLACEMENT, taken->host));
    testrun(0 == strcmp("f" REPLACEMENT "[31m.c", taken->file));
    testrun(0 == strcmp("fn" REPLACEMENT "ok", taken->function));
    testrun(0 == strcmp("peer" REPLACEMENT "1", taken->origin));
    ov_log_entry_free(taken);

    ov_log_forward_stop();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int tear_down(void) {

    ov_log_close();
    return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

RUN_TESTS("ov_log_forward", init, test_ov_log_forward_start,
          test_ov_log_forward_add, test_ov_log_forward_stop, test_all_levels,
          test_utf8, test_ov_log_forward_pause, test_ov_log_forward_take,
          test_limits, test_others_share, test_threads, test_fork,
          test_hardening_validation_and_overflow, test_second_pass_hardening,
          tear_down);
