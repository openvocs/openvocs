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
        @file           ov_host.c
        @author         Markus Töpfer

        @date           2026-11-04


        ------------------------------------------------------------------------
*/
#include "../include/ov_host.h"

#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include <time.h>
#include <pthread.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>

#if defined(__linux__)
#include <netpacket/packet.h>
#elif defined(__APPLE__)
#include <net/if_dl.h>
#endif

#include <limits.h>
#include <stdint.h>
#include <dirent.h>

#include <errno.h>
#include <fcntl.h>
#include <sys/resource.h>
#include <poll.h>
#include <inttypes.h>
#if defined(__linux__)
#include <ov_os_linux/ov_os_linux.h>
#elif defined(__APPLE__)
#include <ov_os_macOS/ov_os_macos.h>
#endif
#include <sys/stat.h>

extern char **environ;

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* declared by unistd.h with _GNU_SOURCE only, which the build does not set */
int pipe2(int pipefd[2], int flags);
#endif

#include <ov_base/ov_constants.h>
#include <ov_base/ov_string.h>
#include <ov_log/ov_log.h>

/*----------------------------------------------------------------------------*/

char *ov_get_hostname(void){

    char name[OV_HOST_NAME_MAX] = {0};

    int r = gethostname(name, sizeof(name) - 1);
    name[sizeof(name) - 1] = 0;

    if (r == 0)
        return ov_string_dup(name);

    return NULL;
}

/*----------------------------------------------------------------------------*/

// Address family of the link layer (MAC) entries of getifaddrs
#if defined(__linux__)
#define OV_AF_LINK_LAYER AF_PACKET
#else
#define OV_AF_LINK_LAYER AF_LINK
#endif

// Helper function to find the MAC address for a given interface name
static bool get_mac_for_interface(struct ifaddrs *ifap, const char *ifname, char *buf, size_t len) {
    if (!ifname || !buf || 0 == len) return false;
    for (struct ifaddrs *p = ifap; p != NULL; p = p->ifa_next) {
        if (p->ifa_addr != NULL &&
            p->ifa_name != NULL &&
            p->ifa_addr->sa_family == OV_AF_LINK_LAYER &&
            strcmp(p->ifa_name, ifname) == 0) {

#if defined(__linux__)
            struct sockaddr_ll *so = (struct sockaddr_ll *)p->ifa_addr;
            const uint8_t *mac = so->sll_addr;
            size_t mac_len = so->sll_halen;
#else
            struct sockaddr_dl *so = (struct sockaddr_dl *)(void *)p->ifa_addr;
            const uint8_t *mac = (const uint8_t *)LLADDR(so);
            size_t mac_len = so->sdl_alen;
#endif
            if (mac_len == 6) {
                snprintf(buf, len, "%02x:%02x:%02x:%02x:%02x:%02x",
                         mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
                return true;
            }
        }
    }
    return false;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_get_interfaces(void){

    ov_value *out = NULL;

    struct ifaddrs *ifap, *ifa;
    char host[NI_MAXHOST];

    if (getifaddrs(&ifap) == -1) {
        goto error;
    }

    out = ov_value_object();
    if (!out) {
        freeifaddrs(ifap);
        goto error;
    }

    for (ifa = ifap; ifa != NULL; ifa = ifa->ifa_next) {

        if (ifa->ifa_addr == NULL || ifa->ifa_name == NULL)
            continue;

        int family = ifa->ifa_addr->sa_family;

        // Check for IPv4 (AF_INET) or IPv6 (AF_INET6) addresses
        if (family == AF_INET || family == AF_INET6) {

            int s = getnameinfo(ifa->ifa_addr,
                    (family == AF_INET) ? sizeof(struct sockaddr_in) :
                                          sizeof(struct sockaddr_in6),
                    host, NI_MAXHOST,
                    NULL, 0, NI_NUMERICHOST);
            
            if (s != 0) {
                ov_log_error("getnameinfo() failed: %s", gai_strerror(s));
                continue;
            }

            ov_value *val = ov_value_object();
            if (!val)
                goto error_ifaddrs;

            ov_value *v_if = ov_value_string(ifa->ifa_name);
            ov_value *v_host = ov_value_string(host);
            ov_value *v_type =
                ov_value_string((family == AF_INET) ? "IPv4" : "IPv6");
            if (!v_if || !ov_value_object_set(val, "ifaddr", v_if)) {
                ov_value_free(v_if);
                ov_value_free(v_host);
                ov_value_free(v_type);
                ov_value_free(val);
                goto error_ifaddrs;
            }
            if (!v_host || !ov_value_object_set(val, "host", v_host)) {
                ov_value_free(v_host);
                ov_value_free(v_type);
                ov_value_free(val);
                goto error_ifaddrs;
            }
            if (!v_type || !ov_value_object_set(val, "type", v_type)) {
                ov_value_free(v_type);
                ov_value_free(val);
                goto error_ifaddrs;
            }

            // Look up the matching link layer entry in the list by interface name
            char macaddress[OV_HOST_NAME_MAX] = {0};
            if (get_mac_for_interface(ifap, ifa->ifa_name, macaddress, sizeof(macaddress))) {
                ov_value *v_mac = ov_value_string(macaddress);
                if (!v_mac || !ov_value_object_set(val, "mac", v_mac)) {
                    ov_value_free(v_mac);
                    ov_value_free(val);
                    goto error_ifaddrs;
                }
            }

            if (!ov_value_object_set(out, host, val)) {
                ov_value_free(val);
                goto error_ifaddrs;
            }
        }
    }

    // Free the allocated memory
    freeifaddrs(ifap);
    return out;
error_ifaddrs:
    freeifaddrs(ifap);
error:
    ov_value_free(out);
    return NULL;
}

#if defined(__linux__)
#include <systemd/sd-bus.h>

static int get_service_status(sd_bus *bus, const char *unit_name,
                              char *out_buf, size_t buf_len) {
    sd_bus *owned_bus = NULL;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    char *object_path = NULL;
    char *state = NULL;
    int r;

    if (!unit_name || !out_buf || buf_len == 0) {
        return -EINVAL;
    }
    out_buf[0] = '\0';

    if (!bus) {
        r = sd_bus_open_system(&owned_bus);
        if (r < 0) {
            snprintf(out_buf, buf_len, "unknown");
            return r;
        }
        bus = owned_bus;
    }

    r = sd_bus_call_method(
        bus,
        "org.freedesktop.systemd1",
        "/org/freedesktop/systemd1",
        "org.freedesktop.systemd1.Manager",
        "GetUnit",
        &error,
        &reply,
        "s",
        unit_name
    );
    if (r < 0) {

        /* A unit which is not loaded is inactive. Whatever else failed (no
         * answer, no access) tells nothing about it. */
        snprintf(out_buf, buf_len, "%s",
                 sd_bus_error_has_name(&error,
                                       "org.freedesktop.systemd1.NoSuchUnit")
                     ? "inactive"
                     : "unknown");

        sd_bus_error_free(&error);
        if (owned_bus) sd_bus_unref(owned_bus);
        return r;
    }

    r = sd_bus_message_read(reply, "o", &object_path);
    if (r < 0) {
        sd_bus_message_unref(reply);
        if (owned_bus) sd_bus_unref(owned_bus);
        snprintf(out_buf, buf_len, "unknown");
        return r;
    }

    object_path = strdup(object_path);
    sd_bus_message_unref(reply);
    reply = NULL;

    if (!object_path) {
        if (owned_bus) sd_bus_unref(owned_bus);
        snprintf(out_buf, buf_len, "unknown");
        return -ENOMEM;
    }

    r = sd_bus_get_property_string(
        bus,
        "org.freedesktop.systemd1",
        object_path,
        "org.freedesktop.systemd1.Unit",
        "ActiveState",
        &error,
        &state
    );
    free(object_path);

    if (r < 0) {
        sd_bus_error_free(&error);
        if (owned_bus) sd_bus_unref(owned_bus);
        snprintf(out_buf, buf_len, "unknown");
        return r;
    }

    snprintf(out_buf, buf_len, "%s", state);
    free((void *)state);
    if (owned_bus) sd_bus_unref(owned_bus);
    return 0;
}

/*----------------------------------------------------------------------------*/

static bool is_template(const char *name) {

    const char *at = name ? strchr(name, '@') : NULL;
    return at && ('.' == at[1]);
}

/*----------------------------------------------------------------------------*/

/* A template (name@.service) is no unit systemd runs: its loaded instances
 * (name@1.service, ...) are added with their state. Instances which are not
 * loaded are not listed. Returns false only if out could not take one. */
static bool add_instances(sd_bus *bus, const char *template_name,
                          ov_value *out) {

    sd_bus_error error = SD_BUS_ERROR_NULL;
    sd_bus_message *call = NULL;
    sd_bus_message *reply = NULL;
    bool ok = true;

    const char *at = strchr(template_name, '@');
    if (!bus || !at) return true;

    char pattern[PATH_MAX] = {0};
    int len = snprintf(pattern, sizeof(pattern), "%.*s@*%s",
                       (int)(at - template_name), template_name, at + 1);
    if ((len < 0) || ((size_t)len >= sizeof(pattern))) return true;

    char *states[] = {NULL};
    char *patterns[] = {pattern, NULL};

    if ((0 > sd_bus_message_new_method_call(
                 bus, &call, "org.freedesktop.systemd1",
                 "/org/freedesktop/systemd1",
                 "org.freedesktop.systemd1.Manager", "ListUnitsByPatterns")) ||
        (0 > sd_bus_message_append_strv(call, states)) ||
        (0 > sd_bus_message_append_strv(call, patterns)) ||
        (0 > sd_bus_call(bus, call, 0, &error, &reply)) ||
        (0 > sd_bus_message_enter_container(reply, SD_BUS_TYPE_ARRAY,
                                            "(ssssssouso)")))
        goto done;

    const char *id = NULL;
    const char *active = NULL;

    while (0 < sd_bus_message_read(reply, "(ssssssouso)", &id, NULL, NULL,
                                   &active, NULL, NULL, NULL, NULL, NULL,
                                   NULL)) {

        if (!id || !active || !ov_string_startswith(id, "ov_")) continue;

        /* (an instance with a file of its own is already there) */
        if (ov_value_object_get(out, id)) continue;

        ov_value *v = ov_value_string(active);
        if (!v || !ov_value_object_set(out, id, v)) {
            ov_value_free(v);
            ok = false;
            goto done;
        }
    }

done:
    sd_bus_error_free(&error);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(call);
    return ok;
}

#else /* Non-Linux platforms (e.g., __APPLE__, _WIN32, *BSD) */

static int get_service_status(void *bus, const char *unit_name,
                              char *out_buf, size_t buf_len) {
    (void)bus;
    (void)unit_name;

    if (!out_buf || buf_len == 0) {
        return -1;
    }

    /* Fallback when systemd is not available */
    snprintf(out_buf, buf_len, "unsupported");
    return 0;
}

#endif /* defined(__linux__) */

/*----------------------------------------------------------------------------*/

/* Units of the packages are in /usr/lib/systemd/system, the ones of the
 * admin (and of older packages) in /etc/systemd/system, which wins for a
 * unit in both, as with systemd. */
static const char *const host_unit_dirs[] = {"/etc/systemd/system",
                                             "/usr/lib/systemd/system"};

#define HOST_UNIT_DIRS (sizeof(host_unit_dirs) / sizeof(host_unit_dirs[0]))

/*----------------------------------------------------------------------------*/

static ov_value *services_of(const char *const *dirs, size_t count) {

    ov_value *out = ov_value_object();
    if (!out)
        return NULL;

    const char *prefix = "ov_";
    const size_t suffix_len = sizeof(".service") - 1;
    char status[64] = {0};
    bool opened = false;

#if defined(__linux__)
    sd_bus *bus = NULL;
    bool bus_tried = false;
#endif

    for (size_t i = 0; i < count; i++) {

        DIR *dir = opendir(dirs[i]);
        if (dir == NULL) continue;

        opened = true;
        struct dirent *entry;

        while ((entry = readdir(dir)) != NULL) {

            if (!ov_string_startswith(entry->d_name, prefix))
                continue;

            size_t dlen = strlen(entry->d_name);
            if ((dlen <= suffix_len) ||
                (0 != strcmp(entry->d_name + dlen - suffix_len, ".service")))
                continue;

            /* the one of /etc is already there */
            if (ov_value_object_get(out, entry->d_name))
                continue;

#if defined(__linux__)
            if (!bus_tried) {
                bus_tried = true;
                if (sd_bus_open_system(&bus) < 0)
                    bus = NULL;
            }
            if (is_template(entry->d_name)) {
                if (!add_instances(bus, entry->d_name, out)) {
                    closedir(dir);
                    goto error;
                }
                continue;
            }
            if (bus) {
                get_service_status(bus, entry->d_name, status, sizeof(status));
            } else {
                snprintf(status, sizeof(status), "unknown");
            }
#else
            get_service_status(NULL, entry->d_name, status, sizeof(status));
#endif
            ov_value *v = ov_value_string(status);
            if (!v || !ov_value_object_set(out, entry->d_name, v)) {
                ov_value_free(v);
                closedir(dir);
                goto error;
            }
        }

        closedir(dir);
    }

    if (!opened) goto error;

#if defined(__linux__)
    if (bus) sd_bus_unref(bus);
#endif
    return out;
error:
#if defined(__linux__)
    if (bus) sd_bus_unref(bus);
#endif
    ov_value_free(out);
    return NULL;
}

/*----------------------------------------------------------------------------*/

ov_value *ov_get_services(void) {

    return services_of(host_unit_dirs, HOST_UNIT_DIRS);
}

/*----------------------------------------------------------------------------*/

static bool is_safe_char_set(const char *s, const char *extra) {

    if (!s || !s[0]) return false;

    for (const char *c = s; *c; ++c) {

        if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') ||
            (*c >= '0' && *c <= '9'))
            continue;

        if (strchr(extra, *c)) continue;

        return false;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

bool ov_host_is_safe_name(const char *name) {

    if (!name) return false;

    size_t len = strnlen(name, 256);
    if (0 == len || len > 255) return false;
    if ('.' == name[0] || '-' == name[0]) return false;

    return is_safe_char_set(name, "._+~-");
}

/*----------------------------------------------------------------------------*/

bool ov_host_is_safe_host(const char *host) {

    if (!host) return false;

    size_t len = strnlen(host, 256);
    if (0 == len || len > 255) return false;
    if ('-' == host[0]) return false;

    return is_safe_char_set(host, ".-:[]");
}

/*----------------------------------------------------------------------------*/

bool ov_host_is_safe_path(const char *path) {

    if (!path) return false;

    size_t len = strnlen(path, PATH_MAX);
    if (0 == len || len >= PATH_MAX) return false;
    if ('-' == path[0] || '~' == path[0]) return false;

    if (!is_safe_char_set(path, "._+~/-")) return false;

    /* reject any ".." path component */
    const char *p = path;
    while ((p = strstr(p, "..")) != NULL) {

        bool start = (p == path) || ('/' == p[-1]);
        bool stop = ('/' == p[2]) || (0 == p[2]);
        if (start && stop) return false;
        p += 2;
    }

    return true;
}

/*----------------------------------------------------------------------------*/

static bool host_is_executable_file(const char *path) {

    struct stat sb = {0};
    if (0 != stat(path, &sb) || !S_ISREG(sb.st_mode))
        return false;
    return 0 == access(path, X_OK);
}

static bool host_resolve_binary(const char *cmd, char *out, size_t out_size) {

    if (!cmd || !cmd[0] || !out || 0 == out_size)
        return false;

    /* A path is an absolute one: a relative one ("bin/sh", "./x") was run
     * from whatever the working directory of the process is. */
    if (strchr(cmd, '/')) {
        if ('/' != cmd[0])
            return false;
        int n = snprintf(out, out_size, "%s", cmd);
        if (n <= 0 || (size_t)n >= out_size)
            return false;
        return host_is_executable_file(out);
    }

    /* Resolve bare command names strictly against trusted system directories
     * rather than honoring an untrusted caller PATH. */
    static const char *const dirs[] = {"/usr/bin", "/bin", "/usr/sbin",
                                       "/sbin", NULL};
    for (size_t i = 0; dirs[i]; ++i) {
        int n = snprintf(out, out_size, "%s/%s", dirs[i], cmd);
        if (n > 0 && (size_t)n < out_size && host_is_executable_file(out))
            return true;
    }

    return false;
}

static bool host_env_allowed(const char *entry) {

    /* Never forward caller PATH; host_clean_env() always injects a fixed
     * system PATH so untrusted PATH entries cannot hijack helper binaries. */
    static const char *const names[] = {"HOME", "USER", "LOGNAME",
                                        "LANG", "TZ",   "TMPDIR", NULL};

    const char *eq = strchr(entry, '=');
    if (!eq)
        return false;

    size_t len = (size_t)(eq - entry);
    for (size_t i = 0; names[i]; ++i) {
        if (strlen(names[i]) == len && 0 == strncmp(names[i], entry, len))
            return true;
    }
    return (len >= 3 && 0 == strncmp(entry, "LC_", 3));
}

static char **host_clean_env(void) {

    size_t count = 0;
    while (environ && environ[count])
        count++;

    char **env = calloc(count + 2, sizeof(char *));
    if (!env)
        return NULL;

    size_t out = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!host_env_allowed(environ[i]))
            continue;
        env[out++] = environ[i];
    }
    env[out++] = "PATH=/usr/sbin:/usr/bin:/sbin:/bin";
    env[out] = NULL;
    return env;
}

/* A command is given this time to take its input and to end, then it is
 * ended: the caller waits for it in its thread (the event loop of a
 * service), and waited forever for a command which hangs. Variables for
 * the test only. */
static uint64_t host_run_timeout_msec = 30 * 1000;
static uint64_t host_run_term_grace_msec = 2 * 1000;

/* How the command is signalled (see host_signal), the collection of the
 * oldest command of a full list and the pause between two looks at a
 * command (see host_poll_until): replaced by the test only, which defines
 * them and OV_HOST_TEST_SEAMS before it includes this file. Pointers here
 * were writable in the library as well. */
#ifndef OV_HOST_TEST_SEAMS
#define host_kill kill
#define host_waitpid waitpid
#define host_nap nanosleep
#endif

/* Signal the command and all it started (its process group, see setpgid
 * in ov_host_run). Without the group (both setpgid failed, or the system
 * has none for a process which ended) the signal went nowhere and the
 * command itself was never signalled: it gets the signal alone then. */
static void host_signal(pid_t pid, int sig) {

    if (pid <= 0)
        return;

    errno = 0;

    if ((0 != host_kill(-pid, sig)) && (ESRCH == errno))
        (void)host_kill(pid, sig);
}

/* Commands which were given up on, see ov_host_run: still our children,
 * so each of them stayed a zombie from its end until the end of this
 * process, one more with each command which hangs. They are collected
 * with the next ov_host_run. (Not handed to the reaper of ov_os_spawn: it
 * installs a handler for SIGCHLD, which a process that only runs commands
 * never asked for.) */
#define HOST_ABANDONED_MAX 32

static pthread_mutex_t host_abandoned_lock = PTHREAD_MUTEX_INITIALIZER;
static pid_t host_abandoned[HOST_ABANDONED_MAX];

// the order in which they were given up on, see host_abandon
static uint64_t host_abandoned_serial[HOST_ABANDONED_MAX];
static uint64_t host_abandoned_last_serial = 0;

// how long a full list waits for its oldest command to end
static uint64_t host_abandoned_wait_msec = 100;

/* @returns the number of commands which are still not collected */
static size_t host_reap_abandoned(void) {

    size_t left = 0;

    pthread_mutex_lock(&host_abandoned_lock);

    for (size_t i = 0; i < HOST_ABANDONED_MAX; i++) {

        pid_t pid = host_abandoned[i];
        if (pid <= 0)
            continue;

        pid_t r = -1;
        do {
            r = waitpid(pid, NULL, WNOHANG);
        } while ((r < 0) && (EINTR == errno));

        // ended, or not ours any more (collected by somebody else)
        if ((r == pid) || ((r < 0) && (ECHILD == errno)))
            host_abandoned[i] = 0;
        else
            left++;
    }

    pthread_mutex_unlock(&host_abandoned_lock);
    return left;
}

static uint64_t host_now_msec(void) {

    struct timespec ts = {0};
    if (0 != clock_gettime(CLOCK_MONOTONIC, &ts)) {
        if (0 != clock_gettime(CLOCK_REALTIME, &ts))
            return 0;
    }
    if (ts.tv_sec < 0)
        return 0;

    uint64_t sec = (uint64_t)ts.tv_sec;
    if (sec > (UINT64_MAX - 999ULL) / 1000ULL)
        return UINT64_MAX;

    return (sec * 1000ULL) + ((uint64_t)ts.tv_nsec / 1000000ULL);
}

static uint64_t host_deadline_after(uint64_t now_msec, uint64_t delta_msec) {

    if (delta_msec > UINT64_MAX - now_msec)
        return UINT64_MAX;
    return now_msec + delta_msec;
}

/* Look (look(data)) until it tells a result (not 0) or until deadline:
 * SIGCHLD is blocked and nothing wakes us, a command is polled. The pause
 * between two looks grows from 1 ms to 16 ms, and ends at the deadline:
 * it was checked before the pause only, and the wait went on up to 16 ms
 * behind it. The last look is at the deadline or behind it.
 *
 * @returns the result of the last look, 0 at the deadline */
static int host_poll_until(uint64_t deadline_msec, int (*look)(void *data),
                           void *data) {

    uint64_t step_msec = 1;

    while (true) {

        int result = look(data);

        if (0 != result)
            return result;

        uint64_t now = host_now_msec();

        if (now >= deadline_msec)
            return 0;

        // (no wrap: now is before the deadline)
        uint64_t left = deadline_msec - now;
        uint64_t nap_msec = (left < step_msec) ? left : step_msec;

        struct timespec nap = {.tv_sec = 0,
                               .tv_nsec = (long)(nap_msec * 1000 * 1000)};
        host_nap(&nap, NULL);

        if (step_msec < 16)
            step_msec *= 2;
    }
}

static bool host_abandon_in_list(pid_t pid) {

    bool kept = false;

    pthread_mutex_lock(&host_abandoned_lock);

    for (size_t i = 0; (i < HOST_ABANDONED_MAX) && !kept; i++) {

        if (host_abandoned[i] > 0)
            continue;

        host_abandoned[i] = pid;
        host_abandoned_serial[i] = ++host_abandoned_last_serial;
        kept = true;
    }

    pthread_mutex_unlock(&host_abandoned_lock);
    return kept;
}

struct host_listed {
    pid_t pid;
    uint64_t serial;
};

/* One look at the command of the list at (pid, serial), see
 * host_wait_listed */
static int host_look_listed(void *data) {

    const struct host_listed *listed = data;
    int result = -1;

    pthread_mutex_lock(&host_abandoned_lock);

    for (size_t i = 0; i < HOST_ABANDONED_MAX; i++) {

        if ((host_abandoned[i] != listed->pid) ||
            (host_abandoned_serial[i] != listed->serial))
            continue;

        pid_t r = -1;
        do {
            r = host_waitpid(listed->pid, NULL, WNOHANG);
        } while ((r < 0) && (EINTR == errno));

        if (0 == r) {
            result = 0;
        } else {
            host_abandoned[i] = 0;
            result = (r == listed->pid) ? 1 : -1;
        }

        break;
    }

    pthread_mutex_unlock(&host_abandoned_lock);
    return result;
}

/* Wait for the command of the list at (pid, serial) until deadline, its
 * state is polled. Each try is done with the lock, and only while the
 * command is in the list still: waited for without it, the command was
 * collected meanwhile by another thread (host_reap_abandoned), its pid was
 * free, and the wait collected the child of somebody else which got it
 * (a command another thread runs or gave up on). The place of the one
 * collected only is cleared: another thread MAY have given up on a new
 * command with the same pid (in another place, with a later serial).
 *
 * @returns 1 if it was collected, 0 at the deadline, -1 if it is not in
 * the list any more or is not ours any more (forgotten as well) */
static int host_wait_listed(pid_t pid, uint64_t serial,
                            uint64_t deadline_msec) {

    struct host_listed listed = {.pid = pid, .serial = serial};
    return host_poll_until(deadline_msec, host_look_listed, &listed);
}

/* @returns true if pid is kept, to be collected later. A full list made the
 * 33rd command a zombie until the end of this process: those which ended
 * make room first, then the oldest one is waited for, briefly. */
static bool host_abandon(pid_t pid) {

    if (pid <= 0)
        return false;

    if (host_abandon_in_list(pid))
        return true;

    // what ended since the start of this run
    (void)host_reap_abandoned();

    if (host_abandon_in_list(pid))
        return true;

    pid_t oldest = 0;
    uint64_t serial = UINT64_MAX;

    pthread_mutex_lock(&host_abandoned_lock);

    for (size_t i = 0; i < HOST_ABANDONED_MAX; i++) {

        if ((host_abandoned[i] > 0) && (host_abandoned_serial[i] < serial)) {
            oldest = host_abandoned[i];
            serial = host_abandoned_serial[i];
        }
    }

    pthread_mutex_unlock(&host_abandoned_lock);

    if (oldest > 0)
        (void)host_wait_listed(
            oldest, serial,
            host_deadline_after(host_now_msec(), host_abandoned_wait_msec));

    return host_abandon_in_list(pid);
}

struct host_child {
    pid_t pid;
    int *status;
};

/* One look at the child, see host_wait_until */
static int host_look_child(void *data) {

    struct host_child *child = data;

    while (true) {

        pid_t r = waitpid(child->pid, child->status, WNOHANG);

        if (r == child->pid)
            return 1;

        if (r < 0) {
            if (EINTR == errno)
                continue;
            return -1;
        }

        return 0;
    }
}

/* Wait for the child until deadline, see host_poll_until.
 *
 * @returns 1 if it ended (status is set), 0 at the deadline, -1 if there
 * is nothing to wait for */
static int host_wait_until(pid_t pid, uint64_t deadline_msec, int *status) {

    struct host_child child = {.pid = pid, .status = status};
    return host_poll_until(deadline_msec, host_look_child, &child);
}

bool ov_host_run(const char *const argv[], const char *input) {

    if (!argv || !argv[0]) return false;

    char bin_path[PATH_MAX] = {0};
    if (!host_resolve_binary(argv[0], bin_path, sizeof(bin_path))) {
        ov_log_info("running command: %s | failure", argv[0]);
        return false;
    }

    char **clean_env = host_clean_env();
    if (!clean_env)
        return false;

    // what ended of the commands which were given up on
    (void)host_reap_abandoned();

    /* Determine FD upper bound pre-fork (sysconf/getrlimit are not strictly
     * async-signal-safe in multithreaded parents). */
    long max_fd = 1024;
    struct rlimit rl = {0};
    if (0 == getrlimit(RLIMIT_NOFILE, &rl) && rl.rlim_cur != RLIM_INFINITY &&
        rl.rlim_cur > 0) {
        max_fd = (rl.rlim_cur > (rlim_t)INT_MAX) ? (long)INT_MAX
                                                 : (long)rl.rlim_cur;
    }

    int pipefd[2] = {-1, -1};
    int status = -1;
    pid_t pid = -1;
    bool ok = false;

    /* Block SIGPIPE as well: if the child exits without reading its
     * input, write() must fail with EPIPE instead of killing us. */
    sigset_t block_set, old_set, pending;
    sigemptyset(&block_set);
    sigaddset(&block_set, SIGCHLD);
    sigaddset(&block_set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &block_set, &old_set);

    sigemptyset(&pending);
    sigpending(&pending);
    bool sigpipe_was_pending = sigismember(&pending, SIGPIPE);
    bool got_epipe = false;
    bool write_ok = true;
    bool timed_out = false;

    const uint64_t deadline =
        host_deadline_after(host_now_msec(), host_run_timeout_msec);

    if (input) {
#if defined(__linux__)
        if (0 != pipe2(pipefd, O_CLOEXEC)) goto done;
#elif defined(__APPLE__)
        if (!ov_os_macos_pipe_cloexec(pipefd)) goto done;
#if defined(F_SETNOSIGPIPE)
        (void)fcntl(pipefd[1], F_SETNOSIGPIPE, 1);
#endif
#else
        if (0 != pipe(pipefd)) goto done;
        if ((0 > fcntl(pipefd[0], F_SETFD, FD_CLOEXEC)) ||
            (0 > fcntl(pipefd[1], F_SETFD, FD_CLOEXEC))) {
            goto done;
        }
#endif
    }

#if defined(__APPLE__)
    ov_os_macos_fork_lock(); // see ov_os_macos_pipe_cloexec
#endif
    pid = fork();
#if defined(__APPLE__)
    if (0 != pid) ov_os_macos_fork_unlock();
#endif
    if (pid < 0) goto done;

    if (0 == pid) {

        /* child */

        /* An ignored signal stays ignored behind exec and the mask is
         * inherited: the command gets the default action of each signal
         * (not only of SIGPIPE, which the daemons ignore) and none blocked,
         * as ov_os_spawn does (child_run). Async-signal-safe calls only. */
        struct sigaction dfl;
        memset(&dfl, 0, sizeof(dfl));
        dfl.sa_handler = SIG_DFL;
        sigemptyset(&dfl.sa_mask);
        for (int sig = 1; sig < NSIG; sig++)
            (void)sigaction(sig, &dfl, NULL);

        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);

        /* A process group of its own: a command which hangs is ended with
         * all it started (see below), not its first process only. */
        (void)setpgid(0, 0);

        if (input) {
            if (pipefd[0] != STDIN_FILENO) {
                int drc = -1;
                do {
                    drc = dup2(pipefd[0], STDIN_FILENO);
                } while ((0 > drc) && (EINTR == errno));
                if (0 > drc)
                    _exit(127);
                close(pipefd[0]);
            } else {
                if (0 > fcntl(STDIN_FILENO, F_SETFD, 0))
                    _exit(127);
            }
            if (pipefd[1] != STDIN_FILENO) {
                close(pipefd[1]);
            }
        }

        /* Close any inherited FDs > 2 using the platform helper (close_range
         * on Linux, PROC_PIDLISTFDS on macOS) without a 65536 FD cap. */
#if defined(__linux__)
        ov_os_linux_child_close_fds(3, -1, max_fd);
#elif defined(__APPLE__)
        ov_os_macos_child_close_fds(3, -1, max_fd);
#else
        for (long fd = 3; fd < max_fd; ++fd) {
            close((int)fd);
        }
#endif

        execve(bin_path, (char *const *)argv, clean_env);
        _exit(127);
    }

    /* parent */

    /* The same as the child does, whoever is first: the group is there
     * when it is signalled. (Fails once the child did its exec, which is
     * fine: it called setpgid before.) */
    (void)setpgid(pid, pid);

    if (input) {

        close(pipefd[0]);
        pipefd[0] = -1;

        size_t len = strlen(input);
        size_t written = 0;

        /* Not blocking: a command which does not read its input is not
         * waited for longer than the deadline. */
        int fl = fcntl(pipefd[1], F_GETFL, 0);
        if (fl >= 0)
            (void)fcntl(pipefd[1], F_SETFL, fl | O_NONBLOCK);

        while (written < len) {

            ssize_t w = write(pipefd[1], input + written, len - written);
            if (w <= 0) {
                if (w < 0 && EINTR == errno) continue;
                if (w < 0 && ((EAGAIN == errno) || (EWOULDBLOCK == errno))) {

                    uint64_t now = host_now_msec();
                    if (now >= deadline) {
                        timed_out = true;
                        write_ok = false;
                        break;
                    }

                    uint64_t left = deadline - now;
                    struct pollfd pfd = {.fd = pipefd[1], .events = POLLOUT};
                    (void)poll(&pfd, 1, (left > 100) ? 100 : (int)left);
                    continue;
                }
                if (w < 0 && EPIPE == errno) {
                    got_epipe = true;
                    break;
                }
                write_ok = false;
                break;
            }
            written += (size_t)w;
        }

        close(pipefd[1]);
        pipefd[1] = -1;
    }

    int waited = timed_out ? 0 : host_wait_until(pid, deadline, &status);

    if (0 == waited) {

        /* It hangs: asked to end (sudo passes the signal on to its
         * command), and killed if it does not. Its result is a failure. */

        timed_out = true;
        ov_log_error("command %s did not end within %" PRIu64
                     " ms - terminating it",
                     argv[0], host_run_timeout_msec);

        /* The group, see setpgid above: the command MAY have started
         * others (a shell its children), which were left behind. */
        host_signal(pid, SIGTERM);

        waited = host_wait_until(
            pid,
            host_deadline_after(host_now_msec(), host_run_term_grace_msec),
            &status);

        if (0 == waited) {

            host_signal(pid, SIGKILL);

            /* Not waited for without end: a command we are not allowed to
             * signal (sudo runs as root, we do not: EPERM) is not ended
             * by the above, and the caller waited for as long as it
             * hangs. It is given up then, and collected with a later
             * call once it ended, see host_reap_abandoned. */
            waited = host_wait_until(
                pid,
                host_deadline_after(host_now_msec(), host_run_term_grace_msec),
                &status);

            if (0 == waited) {
                ov_log_error("command %s could not be ended - giving up%s",
                             argv[0],
                             host_abandon(pid)
                                 ? ""
                                 : " (and it is not collected when it ends)");
                goto done;
            }
        }
    }

    if (waited < 0) {

        /* Not ours any more: collected by somebody else (SIGCHLD ignored,
         * or a wait for any child elsewhere). It MAY have succeeded, its
         * result is unknown, which is no success. */
        ov_log_error("command %s: result unknown - ended without us "
                     "(SIGCHLD ignored, or collected elsewhere)",
                     argv[0]);
        goto done;
    }

    ok = !timed_out && write_ok && WIFEXITED(status) &&
         (0 == WEXITSTATUS(status));

done:

    if (pipefd[0] >= 0) close(pipefd[0]);
    if (pipefd[1] >= 0) close(pipefd[1]);

    if (got_epipe && !sigpipe_was_pending) {

        /* consume the SIGPIPE raised by our write before unblocking */
        sigset_t pipe_set;
        sigemptyset(&pipe_set);
        sigaddset(&pipe_set, SIGPIPE);
#if defined(__APPLE__) && defined(F_SETNOSIGPIPE)
        /* F_SETNOSIGPIPE prevented SIGPIPE on pipefd[1]; do not call blocking
         * sigwait() which can hang in multithreaded processes. */
        (void)pipe_set;
#elif defined(__APPLE__)
        int sig = 0;
        sigemptyset(&pending);
        sigpending(&pending);
        if (sigismember(&pending, SIGPIPE)) sigwait(&pipe_set, &sig);
#else
        struct timespec zero = {0};
        while (sigtimedwait(&pipe_set, NULL, &zero) < 0 && EINTR == errno);
#endif
    }

    pthread_sigmask(SIG_SETMASK, &old_set, NULL);
    free(clean_env);

    /* log the program only, arguments may contain secrets */
    ov_log_info("running command: %s | %s", argv[0], ok ? "success" : "failure");
    return ok;
}

/*----------------------------------------------------------------------------*/

/* argv behind sudo, to be freed by the caller (the vector, not the
 * strings). -n: sudo fails if it needs a password, there is nobody to
 * enter one and it waited for it forever. */
static const char **host_sudo_argv(const char *const argv[]) {

    size_t n = 0;
    while (argv[n]) ++n;

    const char **sudo_argv = calloc(n + 4, sizeof(char *));
    if (!sudo_argv) return NULL;

    sudo_argv[0] = "/usr/bin/sudo";
    sudo_argv[1] = "-n";
    sudo_argv[2] = "--";
    for (size_t i = 0; i < n; ++i) {
        sudo_argv[i + 3] = argv[i];
    }

    return sudo_argv;
}

/*----------------------------------------------------------------------------*/

bool ov_host_run_as_root(const char *const argv[], const char *input) {

    if (!argv || !argv[0]) return false;

    if (0 == geteuid()) return ov_host_run(argv, input);

    /* Validate argv[0] identically to ov_host_run() before wrapping behind
     * sudo so relative paths (e.g. "./x") and non-executable targets are
     * rejected whether running as root or non-root. */
    char bin_path[PATH_MAX] = {0};
    if (!host_resolve_binary(argv[0], bin_path, sizeof(bin_path))) {
        ov_log_info("running command: %s | failure", argv[0]);
        return false;
    }

    const char **sudo_argv = host_sudo_argv(argv);
    if (!sudo_argv) return false;

    sudo_argv[3] = bin_path;

    bool ok = ov_host_run(sudo_argv, input);
    free(sudo_argv);
    return ok;
}

/*----------------------------------------------------------------------------*/

/* try-restart: a unit which is stopped (or disabled and not running)
 * stays as it is. restart started it. */
static bool host_try_restart(const char *unit,
                             bool (*run)(const char *const argv[],
                                         const char *input)) {

    const char *argv[] = {"/usr/bin/systemctl", "try-restart", "--", unit,
                          NULL};
    return run(argv, NULL);
}

/*----------------------------------------------------------------------------*/

static bool host_ends_with(const char *name, const char *suffix) {

    size_t length = strlen(name);
    size_t suffix_length = strlen(suffix);

    return (length > suffix_length) &&
           (0 == strcmp(name + length - suffix_length, suffix));
}

/*----------------------------------------------------------------------------*/

/* The unit to restart for the file name of a unit: an ov_*.service, or the
 * instances of an ov_*@.service template (a pattern of systemctl, which
 * matches the loaded ones). Targets are left out: their units are restarted
 * on their own. */
static bool host_unit_to_restart(const char *name, char *unit,
                                 size_t size) {

    if (!ov_string_startswith(name, "ov_")) return false;

    if (host_ends_with(name, "@.service")) {

        size_t length = strlen(name) - strlen("@.service");
        char base[256] = {0};
        if (length >= sizeof(base)) return false;
        memcpy(base, name, length);
        base[length] = 0;

        if (!ov_host_is_safe_name(base)) return false;

        int n = snprintf(unit, size, "%s@*.service", base);
        return (0 < n) && ((size_t)n < size);
    }

    if (!host_ends_with(name, ".service") || !ov_host_is_safe_name(name))
        return false;

    int n = snprintf(unit, size, "%s", name);
    return (0 < n) && ((size_t)n < size);
}

/*----------------------------------------------------------------------------*/

/* own is the unit of this process, or an instance of the template */
static bool host_unit_covers(const char *unit, const char *own) {

    if (!own || !own[0]) return false;
    if (0 == strcmp(unit, own)) return true;
    if (!host_ends_with(unit, "@*.service")) return false;

    size_t base = strlen(unit) - strlen("*.service");
    return (0 == strncmp(unit, own, base)) && host_ends_with(own, ".service");
}

/*----------------------------------------------------------------------------*/

/* The ov_ services of the dirs, and the running instances of their
 * templates, each unit once. The one of the process own (its unit) last: it
 * is stopped by its restart. False if no dir could be read or a restart
 * failed. */
static bool host_restart_services_dirs(const char *const paths[],
                                       size_t count, const char *own,
                                       bool (*run)(const char *const argv[],
                                                   const char *input)) {

    ov_value *done = ov_value_object();
    if (!done) return false;

    bool all_ok = true;
    bool opened = false;
    char last[PATH_MAX] = {0};
    char unit[PATH_MAX] = {0};

    for (size_t i = 0; i < count; i++) {

        DIR *dir = opendir(paths[i]);
        if (dir == NULL) continue;

        opened = true;
        struct dirent *entry;

        while ((entry = readdir(dir)) != NULL) {

            if (!host_unit_to_restart(entry->d_name, unit, sizeof(unit)))
                continue;

            if (ov_value_object_get(done, unit)) continue;

            ov_value *v = ov_value_null();
            if (!v || !ov_value_object_set(done, unit, v)) {
                ov_value_free(v);
                all_ok = false;
                continue;
            }

            if (host_unit_covers(unit, own)) {
                memcpy(last, unit, sizeof(last));
                continue;
            }

            if (!host_try_restart(unit, run)) all_ok = false;
        }

        closedir(dir);
    }

    ov_value_free(done);

    if (last[0] && !host_try_restart(last, run)) all_ok = false;

    return opened && all_ok;
}

/*----------------------------------------------------------------------------*/

/* The systemd unit of this process (of its cgroup), empty if none */
static void host_own_unit(char *unit, size_t size) {

    unit[0] = 0;

    FILE *file = fopen("/proc/self/cgroup", "r");
    if (!file) return;

    char line[PATH_MAX] = {0};

    while (fgets(line, sizeof(line), file)) {

        line[strcspn(line, "\r\n")] = 0;
        const char *name = strrchr(line, '/');
        if (!name) continue;

        ++name;
        if (!host_ends_with(name, ".service")) continue;

        snprintf(unit, size, "%s", name);
        break;
    }

    fclose(file);
}

/*----------------------------------------------------------------------------*/

bool ov_host_restart_services(void){

    char own[PATH_MAX] = {0};
    host_own_unit(own, sizeof(own));

    return host_restart_services_dirs(host_unit_dirs, HOST_UNIT_DIRS, own,
                                      ov_host_run_as_root);
}
