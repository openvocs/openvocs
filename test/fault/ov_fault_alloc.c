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
        @file           ov_fault_alloc.c
        @author         Markus Töpfer

        @date           2026-12-10

        Fault injection for the tests: allocations which fail, and calls
        for files, sockets, threads and clocks which fail.

        A library to be preloaded into a test program (DYLD_INSERT_LIBRARIES
        on macOS, LD_PRELOAD on Linux). It lets an allocation of each run
        fail, at a site of the code under test which did not fail in any
        run before (and another one each OV_FAULT_REARM allocations later,
        if that is set). scripts/fault_inject.py runs a test again and again
        until there is no site left: each allocation the tests reach has
        failed once then, and the code which handles the failure was run.

        A test is expected to FAIL when an allocation fails (its checks do
        not hold), it is not expected to crash: a crash is reported with
        its backtrace, and is a NULL which is not handled.

        A site is the allocation with the functions calling it, up to
        OV_FAULT_DEPTH frames (default 3), as offsets within their images:
        the same site has the same key in each run. Sites within images
        whose path does not contain OV_FAULT_FILTER (default "/build/"),
        within functions of the tests (test_*, check_*) and within the
        runtime of the coverage are left alone.

        Environment:

            OV_FAULT_STATE   file of the sites which failed already, one
                             for each line (key and functions). Appended
                             BEFORE the allocation fails. Without it,
                             nothing is injected.
            OV_FAULT_LOG     file for the backtrace of a crash (default:
                             stderr)
            OV_FAULT_DEPTH   frames of a site, 1 .. 8
            OV_FAULT_FILTER  part of the path of the images to inject to
            OV_FAULT_KINDS   "alloc" (default) or "alloc,io": with io, the
                             calls for files, sockets, threads and clocks
                             fail as well, see the end of this file
            OV_FAULT_REARM   allocations after a failure until the next new
                             site fails within the same run. 0 (default):
                             one failure for each run. A test of several
                             functions goes on after one of them failed,
                             so more than one site is done by a run.
            OV_FAULT_SKIP    names of functions whose allocations are left
                             alone, separated by ',' (the functions of the
                             test itself, see scripts/fault_inject.py)

        Exit code 99: the test crashed (signal) after the injection.

        ------------------------------------------------------------------------
*/

#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* backtrace() of glibc ends with SIGILL on processors which check signed return
 * addresses (PAC): the unwinder of gcc takes the state of the signature from the
 * wrong frame. The calling convention has a chain of the frames there. */
#if defined(__linux__) && defined(__aarch64__)
#define FRAME_CHAIN 1
#include <ucontext.h>
#endif

/*----------------------------------------------------------------------------*/

#define MAX_DEPTH 8
#define MAX_DONE 65536
#define CACHE_SLOTS 65536 // power of 2

/* Frames of this file on top of a backtrace: site_is_new(), inject() and
 * the replaced function. None of them is inlined. */
#define SKIP_FRAMES 3
#define NOINLINE __attribute__((noinline))

static atomic_flag g_busy = ATOMIC_FLAG_INIT;
static atomic_bool g_off = false;

/* Threads which close a library right now (see dlclose) */
static atomic_int g_closing = 0;
static atomic_bool g_fired = false;

/* allocations to pass until a site may fail again, see OV_FAULT_REARM */
static atomic_long g_rearm_in = 0;
static long g_rearm = 0;

/* OV_FAULT_KINDS contains io */
static bool g_io = false;

static bool g_initialized = false;
static int g_state_fd = -1;
static int g_log_fd = 2;
static int g_depth = 3;
static const char *g_filter = "/build/";

/* names of OV_FAULT_SKIP, each one between two ',' */
static char g_skip[65536];

static uint64_t g_done[MAX_DONE];
static size_t g_done_count = 0;

/* Sites looked at in this run: key of the raw addresses -> verdict */
static struct {
    uint64_t raw;
    bool eligible_and_new;
} g_cache[CACHE_SLOTS];

/*----------------------------------------------------------------------------*/

static uint64_t fnv(uint64_t hash, const void *data, size_t length) {

    const uint8_t *ptr = data;

    for (size_t i = 0; i < length; i++) {
        hash ^= ptr[i];
        hash *= 0x100000001b3ULL;
    }

    return hash;
}

/*----------------------------------------------------------------------------*/

static void write_all(int fd, const char *text) {

    size_t length = strlen(text);

    while (0 < length) {

        ssize_t bytes = write(fd, text, length);

        if (0 >= bytes)
            return;

        text += bytes;
        length -= (size_t)bytes;
    }
}

/*----------------------------------------------------------------------------*/

/*
 *      ------------------------------------------------------------------------
 *
 *      Names of functions
 *
 *      dladdr knows the functions an image exports. On Linux, the static
 *      functions of the test program (the tests themselves, and the code
 *      under test they include) are not among them: their names are read
 *      from the symbol table of the program.
 *
 *      ------------------------------------------------------------------------
 */

#if defined(__linux__)

#include <elf.h>
#include <link.h>

typedef struct {
    uintptr_t start;
    uintptr_t size;
    const char *name;
} exe_symbol;

static exe_symbol *g_symbols = NULL;
static size_t g_symbols_count = 0;
static uintptr_t g_exe_bias = 0;

static int first_image(struct dl_phdr_info *info, size_t size, void *data) {

    (void)size;
    (void)data;

    /* the first one is the program */
    g_exe_bias = (uintptr_t)info->dlpi_addr;
    return 1;
}

static void read_symbols(void) {

    dl_iterate_phdr(first_image, NULL);

    int fd = open("/proc/self/exe", O_RDONLY);

    if (0 > fd)
        return;

    ElfW(Ehdr) header;
    ElfW(Shdr) *sections = NULL;
    ElfW(Sym) *symbols = NULL;
    char *strings = NULL;

    if (sizeof(header) != pread(fd, &header, sizeof(header), 0))
        goto done;

    if ((0 == header.e_shnum) || (sizeof(ElfW(Shdr)) != header.e_shentsize))
        goto done;

    size_t bytes = (size_t)header.e_shnum * sizeof(ElfW(Shdr));
    sections = malloc(bytes);

    if (!sections ||
        ((ssize_t)bytes != pread(fd, sections, bytes, (off_t)header.e_shoff)))
        goto done;

    for (size_t i = 0; i < header.e_shnum; i++) {

        if (SHT_SYMTAB != sections[i].sh_type)
            continue;

        if (sections[i].sh_link >= header.e_shnum)
            goto done;

        ElfW(Shdr) *table = &sections[i];
        ElfW(Shdr) *names = &sections[table->sh_link];

        symbols = malloc(table->sh_size);
        strings = malloc(names->sh_size + 1);

        if (!symbols || !strings)
            goto done;

        if (((ssize_t)table->sh_size !=
             pread(fd, symbols, table->sh_size, (off_t)table->sh_offset)) ||
            ((ssize_t)names->sh_size !=
             pread(fd, strings, names->sh_size, (off_t)names->sh_offset)))
            goto done;

        strings[names->sh_size] = 0;

        size_t count = table->sh_size / sizeof(ElfW(Sym));

        g_symbols = malloc(count * sizeof(exe_symbol));

        if (!g_symbols)
            goto done;

        for (size_t k = 0; k < count; k++) {

            if ((STT_FUNC != ELF64_ST_TYPE(symbols[k].st_info)) ||
                (0 == symbols[k].st_value) ||
                (symbols[k].st_name >= names->sh_size))
                continue;

            g_symbols[g_symbols_count++] = (exe_symbol){
                .start = (uintptr_t)symbols[k].st_value,
                .size = (uintptr_t)symbols[k].st_size,
                .name = strings + symbols[k].st_name,
            };
        }

        /* the names stay in use */
        strings = NULL;
        break;
    }

done:
    free(sections);
    free(symbols);
    free(strings);
    close(fd);
}

static const char *exe_symbol_name(const void *address) {

    uintptr_t offset = (uintptr_t)address - g_exe_bias;

    for (size_t i = 0; i < g_symbols_count; i++) {

        if ((offset >= g_symbols[i].start) &&
            (offset < g_symbols[i].start + g_symbols[i].size))
            return g_symbols[i].name;
    }

    return NULL;
}

#else

static void read_symbols(void) {}

static const char *exe_symbol_name(const void *address) {
    (void)address;
    return NULL;
}

#endif

/*----------------------------------------------------------------------------*/

/* The name of the function at address, NULL if it is not known */
static const char *name_of(const void *address, const Dl_info *info) {

    if (info->dli_sname)
        return info->dli_sname;

    return exe_symbol_name(address);
}

/*----------------------------------------------------------------------------*/

#ifdef FRAME_CHAIN

/* Up to max return addresses, from the frame record on */
static int frames_from(const uintptr_t *record, void **frames, int max) {

    int count = 0;

    while ((count < max) && record && (0 == ((uintptr_t)record % 16))) {

        // without the signature (xpaclri, no operation where there is none)
        register uintptr_t address __asm__("x30") = record[1];
        __asm__("hint #7" : "+r"(address));

        if (0 == address)
            break;

        frames[count++] = (void *)address;

        // the callers are above, within a stack
        const uintptr_t next = record[0];
        if ((next <= (uintptr_t)record) ||
            (next - (uintptr_t)record > 64 * 1024 * 1024))
            break;

        record = (const uintptr_t *)next;
    }

    return count;
}

/*----------------------------------------------------------------------------*/

/* As backtrace(): the first is the address within the caller */
static NOINLINE int stack_frames(void **frames, int max) {

    return frames_from(__builtin_frame_address(0), frames, max);
}

#else

#define stack_frames backtrace

#endif

/*----------------------------------------------------------------------------*/

#ifdef FRAME_CHAIN

/* strcmp and its like have no frame: their caller is in the link register
 * only. @returns its address, or NULL if the register is a former one of the
 * function itself, or the chain has it. */
static void *caller_without_frame(const ucontext_t *at_crash,
                                  const void *next) {

    register uintptr_t address __asm__("x30") = at_crash->uc_mcontext.regs[30];
    __asm__("hint #7" : "+r"(address));

    const char *caller = (const char *)address;
    const void *crashed = (const void *)(uintptr_t)at_crash->uc_mcontext.pc;

    Dl_info of_crash = {0};
    Dl_info of_caller = {0};

    if ((caller == next) || (0 == dladdr(caller - 1, &of_caller)))
        return NULL;

    // nowhere: a function pointer which is NULL, or none, was called
    if (0 == dladdr(crashed, &of_crash))
        return (void *)address;

    if (of_crash.dli_fbase == of_caller.dli_fbase) {

        const char *a = name_of(crashed, &of_crash);
        const char *b = name_of(caller - 1, &of_caller);
        if (!a || !b || (0 == strcmp(a, b)))
            return NULL;
    }

    return (void *)address;
}

#endif

/*----------------------------------------------------------------------------*/

/* One line for each frame, as backtrace_symbols_fd of macOS writes them:
 * "<index> <image> <address> <function> + <offset>" */
static void write_backtrace(void *context) {

    void *frames[32];
#ifdef FRAME_CHAIN
    /* From the instruction which crashed on: the frames of the handler are
     * of no interest */
    const ucontext_t *at_crash = context;
    frames[0] = (void *)(uintptr_t)at_crash->uc_mcontext.pc;
    int count = 1 + frames_from((const uintptr_t *)(uintptr_t)
                                    at_crash->uc_mcontext.regs[29],
                                frames + 1, 30);

    void *caller = caller_without_frame(at_crash, (1 < count) ? frames[1] : NULL);
    if (caller) {
        memmove(frames + 2, frames + 1, (size_t)(count - 1) * sizeof(void *));
        frames[1] = caller;
        ++count;
    }
#else
    (void)context;
    int count = stack_frames(frames, 32);
#endif

    /* The frames are return addresses, but the one below the frame the signal
     * was delivered with: the instruction which crashed. A return address may
     * be behind the end of its function, if the call does not return (abort),
     * the name is the one of the byte before. */
#ifdef FRAME_CHAIN
    int crashed = 0;
#else
    int crashed = -1;
#endif

    for (int i = 0; i < count; i++) {

        Dl_info info = {0};
        const char *image = "?";
        const char *name = NULL;

        if ((0 != dladdr(frames[i], &info)) && info.dli_fname) {
            const char *base = strrchr(info.dli_fname, '/');
            image = base ? base + 1 : info.dli_fname;

            if ((0 > crashed) && !strstr(image, "ov_fault_alloc"))
                crashed = i + 1;

            const char *at = frames[i];
            if (i != crashed)
                at--;

            Dl_info named = {0};
            if (0 != dladdr(at, &named))
                name = name_of(at, &named);
        }

        char line[512] = {0};
        snprintf(line, sizeof(line), "%-3i %-35s %p %s + 0\n", i, image,
                 frames[i], name ? name : "?");
        write_all(g_log_fd, line);
    }
}

/*----------------------------------------------------------------------------*/

static void on_crash(int sig, siginfo_t *info, void *context) {

    (void)info;

    static atomic_bool crashed = false;

    if (atomic_exchange(&crashed, true))
        _exit(99);

    atomic_store(&g_off, true);

    char line[128] = {0};
    snprintf(line, sizeof(line), "\n[ov_fault] CRASH signal %i\n", sig);
    write_all(g_log_fd, line);

    write_backtrace(context);

    /* exit, not _exit: the counters of the coverage are written by
     * handlers of exit. Whatever happens there, the second signal ends
     * the process. */

    exit(99);
}

/*----------------------------------------------------------------------------*/

static void off_at_exit(void) { atomic_store(&g_off, true); }

/*----------------------------------------------------------------------------*/

#ifdef __linux__

/* The first allocation, and with it init(), may be one of a constructor: glibc
 * runs a handler registered there after the one which writes the counters of
 * the coverage. Their files were damaged by the failures. One registered by
 * main runs before. */

typedef int (*main_function)(int, char **, char **);

static main_function g_main = NULL;

static int main_with_off_at_exit(int argc, char **argv, char **envp) {

    atexit(off_at_exit);
    return g_main(argc, argv, envp);
}

int __libc_start_main(main_function program, int argc, char **argv,
                      void (*start)(void), void (*finish)(void),
                      void (*loader_finish)(void), void *stack_end);

int __libc_start_main(main_function program, int argc, char **argv,
                      void (*start)(void), void (*finish)(void),
                      void (*loader_finish)(void), void *stack_end) {

    int (*next)(main_function, int, char **, void (*)(void), void (*)(void),
                void (*)(void), void *) = NULL;

    *(void **)&next = dlsym(RTLD_NEXT, "__libc_start_main");

    if (!next)
        _exit(98);

    g_main = program;

    return next(main_with_off_at_exit, argc, argv, start, finish,
                loader_finish, stack_end);
}

#endif

/*----------------------------------------------------------------------------*/

static void init(void) {

    g_initialized = true;

    const char *state = getenv("OV_FAULT_STATE");

    if (!state || !state[0]) {
        atomic_store(&g_off, true);
        return;
    }

    const char *value = getenv("OV_FAULT_DEPTH");
    if (value) {
        int depth = atoi(value);
        if ((0 < depth) && (depth <= MAX_DEPTH))
            g_depth = depth;
    }

    value = getenv("OV_FAULT_FILTER");
    if (value && value[0])
        g_filter = value;

    value = getenv("OV_FAULT_KINDS");
    g_io = value && strstr(value, "io");

    value = getenv("OV_FAULT_REARM");
    if (value) {
        long rearm = atol(value);
        if (0 < rearm)
            g_rearm = rearm;
    }

    value = getenv("OV_FAULT_SKIP");
    if (value && value[0] && (strlen(value) + 3 < sizeof(g_skip)))
        snprintf(g_skip, sizeof(g_skip), ",%s,", value);

    value = getenv("OV_FAULT_LOG");
    if (value && value[0]) {
        int fd = open(value, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (0 <= fd)
            g_log_fd = fd;
    }

    /* the sites which failed already */

    int fd = open(state, O_RDONLY);

    if (0 <= fd) {

        char buffer[4096];
        char key[17] = {0};
        size_t used = 0;
        bool line_start = true;
        ssize_t bytes = 0;

        while (0 < (bytes = read(fd, buffer, sizeof(buffer)))) {

            for (ssize_t i = 0; i < bytes; i++) {

                char c = buffer[i];

                if ('\n' == c) {
                    line_start = true;
                    used = 0;
                    continue;
                }

                if (!line_start)
                    continue;

                if (used < 16)
                    key[used++] = c;

                if (16 == used) {
                    key[16] = 0;
                    if (g_done_count < MAX_DONE)
                        g_done[g_done_count++] = strtoull(key, NULL, 16);
                    line_start = false;
                }
            }
        }

        close(fd);
    }

    g_state_fd = open(state, O_WRONLY | O_CREAT | O_APPEND, 0644);

    if (0 > g_state_fd) {
        atomic_store(&g_off, true);
        return;
    }

    read_symbols();

    /* registered after the handlers of the coverage, so run before them:
     * nothing fails while the counters are written */
    atexit(off_at_exit);

    struct sigaction action = {0};
    action.sa_sigaction = on_crash;
    sigemptyset(&action.sa_mask);
    action.sa_flags = (int)(SA_RESETHAND | SA_SIGINFO);

    sigaction(SIGSEGV, &action, NULL);
    sigaction(SIGBUS, &action, NULL);
    sigaction(SIGILL, &action, NULL);
    sigaction(SIGFPE, &action, NULL);
    sigaction(SIGABRT, &action, NULL);
}

/*----------------------------------------------------------------------------*/

static bool name_starts_with(const char *name, const char *prefix) {

    return name && (0 == strncmp(name, prefix, strlen(prefix)));
}

/*----------------------------------------------------------------------------*/

/* gcc calls its variants of a function name.constprop.0, name.isra.0,
 * name.part.0 or name.cold */
static bool is_skipped(const char *symbol) {

    if (!symbol || !symbol[0] || !g_skip[0])
        return false;

    char name[256] = {0};
    size_t length = strcspn(symbol, ".");

    if ((0 == length) || (sizeof(name) <= length))
        return false;

    memcpy(name, symbol, length);

    const char *found = g_skip;

    while (NULL != (found = strstr(found, name))) {

        if ((',' == found[-1]) && (',' == found[length]))
            return true;

        found += length;
    }

    return false;
}

/*----------------------------------------------------------------------------*/

/* True if the allocation which is going on is to fail. Called with
 * g_busy held. */
NOINLINE static bool site_is_new(void) {

    void *frames[MAX_DEPTH + SKIP_FRAMES + 1];

    int count = stack_frames(frames, g_depth + SKIP_FRAMES + 1);

    if (count <= SKIP_FRAMES)
        return false;

    void **site = frames + SKIP_FRAMES;
    int depth = count - SKIP_FRAMES;

    /* An allocation of the C library for its caller (strdup, where the
     * allocator is replaced and not the function): the site is the
     * caller */

    Dl_info first = {0};

    if ((1 < depth) && (0 != dladdr(site[0], &first)) && first.dli_fname) {

        const char *base = strrchr(first.dli_fname, '/');
        base = base ? base + 1 : first.dli_fname;

        if (0 == strncmp(base, "libc.", 5)) {
            site++;
            depth--;
        }
    }

    if (depth > g_depth)
        depth = g_depth;

    uint64_t raw = fnv(0xcbf29ce484222325ULL, site,
                       (size_t)depth * sizeof(void *));

    size_t slot = (size_t)(raw & (CACHE_SLOTS - 1));

    if (g_cache[slot].raw == raw)
        return g_cache[slot].eligible_and_new;

    g_cache[slot].raw = raw;
    g_cache[slot].eligible_and_new = false;

    /* The key of the site: for each frame its image and the offset
     * within the image, which do not change from run to run */

    uint64_t key = 0xcbf29ce484222325ULL;

    char description[512] = {0};
    size_t used = 0;

    for (int i = 0; i < depth; i++) {

        Dl_info info = {0};

        if (0 == dladdr(site[i], &info) || !info.dli_fname)
            return false;

        const char *name = name_of(site[i], &info);

        if (0 == i) {

            /* the allocating function is one of the code under test */

            if (!strstr(info.dli_fname, g_filter))
                return false;

            if (name_starts_with(name, "test_") ||
                name_starts_with(name, "check_") ||
                name_starts_with(name, "testrun") ||
                name_starts_with(name, "ov_test_") ||
                name_starts_with(name, "llvm_") ||
                name_starts_with(name, "__llvm") ||
                name_starts_with(name, "__gcov") ||
                name_starts_with(name, "gcov") ||
                name_starts_with(name, "main") ||
                name_starts_with(name, "all_tests") ||
                name_starts_with(name, "run_tests") ||
                is_skipped(name))
                return false;
        }

        // (the names within a library are not known, see dlclose)
        if (name_starts_with(name, "__gcov") || name_starts_with(name, "gcov"))
            return false;

        const char *base = strrchr(info.dli_fname, '/');
        base = base ? base + 1 : info.dli_fname;

        uint64_t offset =
            (uint64_t)((uintptr_t)site[i] - (uintptr_t)info.dli_fbase);

        key = fnv(key, base, strlen(base));
        key = fnv(key, &offset, sizeof(offset));

        if (used < sizeof(description)) {
            int n = snprintf(description + used, sizeof(description) - used,
                             "%s%s", (0 == i) ? "" : " < ",
                             name ? name : "?");
            if (0 < n)
                used += (size_t)n;
        }
    }

    for (size_t i = 0; i < g_done_count; i++) {

        if (g_done[i] == key)
            return false;
    }

    /* A new site. It is written before the allocation fails: whatever
     * happens then, the site is not tried again. */

    char line[640] = {0};
    snprintf(line, sizeof(line), "%016llx %s\n", (unsigned long long)key,
             description);

    write_all(g_state_fd, line);
    fsync(g_state_fd);

    g_cache[slot].eligible_and_new = true;

    return true;
}

/*----------------------------------------------------------------------------*/

/* True if the allocation of the caller is to fail */
NOINLINE static bool inject_kind(bool io) {

    if (atomic_load(&g_off) || (0 < atomic_load(&g_closing)))
        return false;

    if (atomic_load(&g_fired)) {

        if ((0 == g_rearm) || (0 < atomic_fetch_sub(&g_rearm_in, 1)))
            return false;

        atomic_store(&g_fired, false);
    }

    /* One at a time. An allocation of this code itself (or of another
     * thread at the same time) is none to look at. */

    if (atomic_flag_test_and_set(&g_busy))
        return false;

    bool fail = false;

    if (!g_initialized)
        init();

    if (io && !g_io) {
        atomic_flag_clear(&g_busy);
        return false;
    }

    if (!atomic_load(&g_off) && !atomic_load(&g_fired) && site_is_new()) {

        atomic_store(&g_rearm_in, g_rearm);
        atomic_store(&g_fired, true);
        fail = true;
    }

    atomic_flag_clear(&g_busy);

    if (fail)
        errno = ENOMEM;

    return fail;
}

#define inject() inject_kind(false)

/*
 *      ------------------------------------------------------------------------
 *
 *      The functions which fail
 *
 *      WRAP(result, name, value of a failure, errno, parameters, arguments)
 *
 *      macOS: a function fault_<name>, which dyld puts in place of <name>
 *      for each image but this one (interposing).
 *      Linux (glibc): a function <name>, which is found before the one of
 *      the C library as this library is preloaded, and calls that one.
 *
 *      ------------------------------------------------------------------------
 */

#include <dirent.h>
#include <netdb.h>
#include <pthread.h>
#include <stdarg.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>

#if defined(__APPLE__)

#define INTERPOSE(replacement, replaced)                                       \
    __attribute__((used)) static struct {                                      \
        const void *replacement_ptr;                                           \
        const void *replaced_ptr;                                              \
    } interpose_##replaced __attribute__((section("__DATA,__interpose"))) = {  \
        (const void *)(uintptr_t)&replacement,                                 \
        (const void *)(uintptr_t)&replaced}

#define WRAP(result, name, failure, error, parameters, arguments)              \
    NOINLINE static result fault_##name parameters {                           \
        if (inject()) {                                                        \
            errno = error;                                                     \
            return failure;                                                    \
        }                                                                      \
        return name arguments;                                                 \
    }                                                                          \
    INTERPOSE(fault_##name, name)

#define WRAP_ALLOC(result, name, parameters, arguments, libc_name)             \
    WRAP(result, name, NULL, ENOMEM, parameters, arguments)

#else

extern void *__libc_malloc(size_t size);
extern void *__libc_calloc(size_t count, size_t size);
extern void *__libc_realloc(void *ptr, size_t size);

#define WRAP(result, name, failure, error, parameters, arguments)              \
    NOINLINE result name parameters {                                          \
        static result(*next) parameters = NULL;                                \
        if (!next)                                                             \
            next = (result(*) parameters)dlsym(RTLD_NEXT, #name);              \
        if (inject()) {                                                        \
            errno = error;                                                     \
            return failure;                                                    \
        }                                                                      \
        return next arguments;                                                 \
    }

/* A library which is closed writes its counters of the coverage, by functions
 * which are hidden within it: nothing fails meanwhile */
int dlclose(void *handle) {

    static int (*next)(void *) = NULL;
    if (!next)
        *(void **)&next = dlsym(RTLD_NEXT, "dlclose");

    atomic_fetch_add(&g_closing, 1);
    int result = next(handle);
    atomic_fetch_sub(&g_closing, 1);

    return result;
}

/* dlsym allocates: the allocator calls the one of the C library by name */
#define WRAP_ALLOC(result, name, parameters, arguments, libc_name)             \
    NOINLINE result name parameters {                                          \
        if (inject())                                                          \
            return NULL;                                                       \
        return libc_name arguments;                                            \
    }

#endif

/*----------------------------------------------------------------------------*/

WRAP_ALLOC(void *, malloc, (size_t size), (size), __libc_malloc);
WRAP_ALLOC(void *, calloc, (size_t count, size_t size), (count, size),
           __libc_calloc);
WRAP_ALLOC(void *, realloc, (void *ptr, size_t size), (ptr, size),
           __libc_realloc);

#if defined(__APPLE__)

/* glibc: strdup allocates by malloc, which is replaced */

WRAP(char *, strdup, NULL, ENOMEM, (const char *string), (string));
WRAP(char *, strndup, NULL, ENOMEM, (const char *string, size_t size),
     (string, size));

#endif

/*
 *      ------------------------------------------------------------------------
 *
 *      Files, sockets, threads and clocks, if OV_FAULT_KINDS contains "io"
 *
 *      Not here: close, poll, select, kevent and epoll_wait (a loop around
 *      them does not end), fcntl and ioctl (their arguments are not known)
 *
 *      ------------------------------------------------------------------------
 */

#undef inject
#define inject() inject_kind(true)

#define WRAP_IO(result, name, failure, error, parameters, arguments)           \
    WRAP(result, name, failure, error, parameters, arguments)

WRAP_IO(FILE *, fopen, NULL, EACCES, (const char *path, const char *mode),
        (path, mode));
WRAP_IO(FILE *, fdopen, NULL, EMFILE, (int fd, const char *mode), (fd, mode));
WRAP_IO(DIR *, opendir, NULL, EACCES, (const char *path), (path));
WRAP_IO(size_t, fread, 0, EIO,
        (void *ptr, size_t size, size_t count, FILE *stream),
        (ptr, size, count, stream));
WRAP_IO(size_t, fwrite, 0, EIO,
        (const void *ptr, size_t size, size_t count, FILE *stream),
        (ptr, size, count, stream));
WRAP_IO(int, fseek, -1, EIO, (FILE * stream, long offset, int whence),
        (stream, offset, whence));
WRAP_IO(long, ftell, -1, EIO, (FILE * stream), (stream));
WRAP_IO(int, fflush, EOF, EIO, (FILE * stream), (stream));

WRAP_IO(ssize_t, read, -1, EIO, (int fd, void *buffer, size_t size),
        (fd, buffer, size));
WRAP_IO(ssize_t, write, -1, EIO, (int fd, const void *buffer, size_t size),
        (fd, buffer, size));
WRAP_IO(off_t, lseek, -1, EIO, (int fd, off_t offset, int whence),
        (fd, offset, whence));
WRAP_IO(int, fsync, -1, EIO, (int fd), (fd));
WRAP_IO(int, ftruncate, -1, EIO, (int fd, off_t length), (fd, length));
WRAP_IO(int, pipe, -1, EMFILE, (int fds[2]), (fds));
WRAP_IO(int, dup, -1, EMFILE, (int fd), (fd));
WRAP_IO(int, mkdir, -1, EACCES, (const char *path, mode_t mode), (path, mode));
WRAP_IO(int, rename, -1, EACCES, (const char *from, const char *to),
        (from, to));
WRAP_IO(int, unlink, -1, EACCES, (const char *path), (path));
WRAP_IO(int, chmod, -1, EACCES, (const char *path, mode_t mode), (path, mode));
WRAP_IO(int, access, -1, EACCES, (const char *path, int mode), (path, mode));
WRAP_IO(int, mkstemp, -1, EACCES, (char *path), (path));
WRAP_IO(char *, realpath, NULL, ENOENT, (const char *path, char *resolved),
        (path, resolved));
WRAP_IO(char *, getcwd, NULL, ERANGE, (char *buffer, size_t size),
        (buffer, size));

#if defined(__APPLE__)

/* glibc: stat and its kin are inline functions of the headers of some
 * versions, they are left alone there */

WRAP_IO(int, stat, -1, ENOENT, (const char *path, struct stat *out),
        (path, out));
WRAP_IO(int, lstat, -1, ENOENT, (const char *path, struct stat *out),
        (path, out));
WRAP_IO(int, fstat, -1, EIO, (int fd, struct stat *out), (fd, out));

#endif

WRAP_IO(int, socket, -1, EMFILE, (int domain, int type, int protocol),
        (domain, type, protocol));
WRAP_IO(int, socketpair, -1, EMFILE,
        (int domain, int type, int protocol, int fds[2]),
        (domain, type, protocol, fds));
WRAP_IO(int, bind, -1, EADDRINUSE,
        (int fd, const struct sockaddr *address, socklen_t length),
        (fd, address, length));
WRAP_IO(int, listen, -1, EADDRINUSE, (int fd, int backlog), (fd, backlog));
WRAP_IO(int, connect, -1, ECONNREFUSED,
        (int fd, const struct sockaddr *address, socklen_t length),
        (fd, address, length));
WRAP_IO(int, accept, -1, ECONNABORTED,
        (int fd, struct sockaddr *address, socklen_t *length),
        (fd, address, length));
WRAP_IO(int, getsockname, -1, ENOBUFS,
        (int fd, struct sockaddr *address, socklen_t *length),
        (fd, address, length));
WRAP_IO(int, getpeername, -1, ENOTCONN,
        (int fd, struct sockaddr *address, socklen_t *length),
        (fd, address, length));
WRAP_IO(int, setsockopt, -1, ENOPROTOOPT,
        (int fd, int level, int name, const void *value, socklen_t length),
        (fd, level, name, value, length));
WRAP_IO(int, getsockopt, -1, ENOPROTOOPT,
        (int fd, int level, int name, void *value, socklen_t *length),
        (fd, level, name, value, length));
WRAP_IO(ssize_t, send, -1, ECONNRESET,
        (int fd, const void *buffer, size_t size, int flags),
        (fd, buffer, size, flags));
WRAP_IO(ssize_t, sendto, -1, ECONNRESET,
        (int fd, const void *buffer, size_t size, int flags,
         const struct sockaddr *address, socklen_t length),
        (fd, buffer, size, flags, address, length));
WRAP_IO(ssize_t, sendmsg, -1, ECONNRESET,
        (int fd, const struct msghdr *message, int flags),
        (fd, message, flags));
WRAP_IO(ssize_t, recv, -1, ECONNRESET,
        (int fd, void *buffer, size_t size, int flags),
        (fd, buffer, size, flags));
WRAP_IO(ssize_t, recvfrom, -1, ECONNRESET,
        (int fd, void *buffer, size_t size, int flags,
         struct sockaddr *address, socklen_t *length),
        (fd, buffer, size, flags, address, length));
WRAP_IO(ssize_t, recvmsg, -1, ECONNRESET,
        (int fd, struct msghdr *message, int flags), (fd, message, flags));
WRAP_IO(int, getaddrinfo, EAI_FAIL, EIO,
        (const char *node, const char *service, const struct addrinfo *hints,
         struct addrinfo **result),
        (node, service, hints, result));
WRAP_IO(int, gethostname, -1, EFAULT, (char *name, size_t size), (name, size));

WRAP_IO(int, pthread_create, EAGAIN, EAGAIN,
        (pthread_t * thread, const pthread_attr_t *attributes,
         void *(*start)(void *), void *argument),
        (thread, attributes, start, argument));
WRAP_IO(int, pthread_mutex_init, ENOMEM, ENOMEM,
        (pthread_mutex_t * mutex, const pthread_mutexattr_t *attributes),
        (mutex, attributes));
WRAP_IO(int, pthread_cond_init, ENOMEM, ENOMEM,
        (pthread_cond_t * condition, const pthread_condattr_t *attributes),
        (condition, attributes));

WRAP_IO(int, clock_gettime, -1, EINVAL, (clockid_t id, struct timespec *out),
        (id, out));

/*----------------------------------------------------------------------------*/

/* open has a third argument if a file may be created */

#if defined(__APPLE__)

NOINLINE static int fault_open(const char *path, int flags, ...) {

    mode_t mode = 0;

    if (flags & O_CREAT) {
        va_list list;
        va_start(list, flags);
        mode = (mode_t)va_arg(list, int);
        va_end(list);
    }

    if (inject()) {
        errno = EACCES;
        return -1;
    }

    return open(path, flags, mode);
}

INTERPOSE(fault_open, open);

#endif
