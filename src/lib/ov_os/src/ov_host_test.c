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
        @file           ov_host_test.c
        @author         Markus Töpfer

        @date           2026-11-04


        ------------------------------------------------------------------------
*/
#include <ov_test/testrun.h>

#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#include <time.h>

/* The seams of ov_host.c, see OV_HOST_TEST_SEAMS: pointers of the test */
#define OV_HOST_TEST_SEAMS
static int (*host_kill)(pid_t pid, int sig) = kill;
static pid_t (*host_waitpid)(pid_t pid, int *status, int options) = waitpid;
static int (*host_nap)(const struct timespec *nap,
                       struct timespec *left) = nanosleep;

#include "ov_host.c"

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CASES                                                      #CASES
 *
 *      ------------------------------------------------------------------------
 */

int test_ov_host_is_safe_name(void){

        testrun(!ov_host_is_safe_name(NULL));
        testrun(!ov_host_is_safe_name(""));
        testrun(!ov_host_is_safe_name("."));
        testrun(!ov_host_is_safe_name(".."));
        testrun(!ov_host_is_safe_name("../etc/passwd"));
        testrun(!ov_host_is_safe_name("a/b"));
        testrun(!ov_host_is_safe_name("-rf"));
        testrun(!ov_host_is_safe_name("x.deb\"; rm -rf / #"));
        testrun(!ov_host_is_safe_name("$(id).deb"));
        testrun(!ov_host_is_safe_name("a b"));
        testrun(!ov_host_is_safe_name("a\nb"));

        char long_name[300] = {0};
        memset(long_name, 'a', 299);
        testrun(!ov_host_is_safe_name(long_name));

        testrun(ov_host_is_safe_name("openvocs_enterprise_0.0.1-461_amd64.deb"));
        testrun(ov_host_is_safe_name("ov_vocs.service"));
        testrun(ov_host_is_safe_name("pkg_1.0+dfsg~1.rpm"));
        testrun(ov_host_is_safe_name("openvocs"));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_host_is_safe_host(void){

        testrun(!ov_host_is_safe_host(NULL));
        testrun(!ov_host_is_safe_host(""));
        testrun(!ov_host_is_safe_host("-oProxyCommand=x"));
        testrun(!ov_host_is_safe_host("evil.com/x?"));
        testrun(!ov_host_is_safe_host("a@b"));
        testrun(!ov_host_is_safe_host("a;b"));

        testrun(ov_host_is_safe_host("localhost"));
        testrun(ov_host_is_safe_host("cc.spacecomms.com"));
        testrun(ov_host_is_safe_host("127.0.0.1:12345"));
        testrun(ov_host_is_safe_host("[::1]:443"));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_host_is_safe_path(void){

        testrun(!ov_host_is_safe_path(NULL));
        testrun(!ov_host_is_safe_path(""));
        testrun(!ov_host_is_safe_path(".."));
        testrun(!ov_host_is_safe_path("../x"));
        testrun(!ov_host_is_safe_path("/a/../b"));
        testrun(!ov_host_is_safe_path("/a/.."));
        testrun(!ov_host_is_safe_path("-x"));
        testrun(!ov_host_is_safe_path("/a b"));
        testrun(!ov_host_is_safe_path("/a;b"));
        testrun(!ov_host_is_safe_path("/a/$(id)"));

        testrun(ov_host_is_safe_path("/srv/openvocs/dist"));
        testrun(ov_host_is_safe_path("/a/..b/c"));
        testrun(ov_host_is_safe_path("relative/path_1.0"));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_host_run(void){

        testrun(!ov_host_run(NULL, NULL));

        const char *empty[] = {NULL};
        testrun(!ov_host_run(empty, NULL));

        const char *ok[] = {"true", NULL};
        testrun(ov_host_run(ok, NULL));

        const char *fail[] = {"false", NULL};
        testrun(!ov_host_run(fail, NULL));

        const char *missing[] = {"ov_this_program_does_not_exist", NULL};
        testrun(!ov_host_run(missing, NULL));

        /* arguments are not interpreted by a shell */
        char marker[] = "/tmp/ov_host_test_XXXXXX";
        int fd = mkstemp(marker);
        testrun(fd >= 0);
        close(fd);
        unlink(marker);

        char injection[PATH_MAX] = {0};
        snprintf(injection, sizeof(injection), "x; touch %s", marker);
        const char *echo[] = {"echo", injection, NULL};
        testrun(ov_host_run(echo, NULL));
        testrun(0 != access(marker, F_OK));

        /* stdin is passed to the child */
        const char *grep[] = {"grep", "-q", "^user:secret$", NULL};
        testrun(ov_host_run(grep, "user:secret\n"));
        testrun(!ov_host_run(grep, "other:secret\n"));

        /* the command gets the default action of each signal and none of
         * them blocked, whatever the caller ignores or blocks: a shell
         * sending itself the signal is ended by it */
        struct sigaction ign = {0}, old_usr1 = {0};
        ign.sa_handler = SIG_IGN;
        sigemptyset(&ign.sa_mask);
        testrun(0 == sigaction(SIGUSR1, &ign, &old_usr1));

        sigset_t usr2, old_mask;
        sigemptyset(&usr2);
        sigaddset(&usr2, SIGUSR2);
        testrun(0 == pthread_sigmask(SIG_BLOCK, &usr2, &old_mask));

        const char *kill_usr1[] = {"sh", "-c", "kill -USR1 $$; exit 0", NULL};
        const char *kill_usr2[] = {"sh", "-c", "kill -USR2 $$; exit 0", NULL};
        bool usr1_survived = ov_host_run(kill_usr1, NULL);
        bool usr2_survived = ov_host_run(kill_usr2, NULL);

        testrun(0 == pthread_sigmask(SIG_SETMASK, &old_mask, NULL));
        testrun(0 == sigaction(SIGUSR1, &old_usr1, NULL));

        testrun(!usr1_survived);
        testrun(!usr2_survived);

        const char *no_kill[] = {"sh", "-c", "exit 0", NULL};
        testrun(ov_host_run(no_kill, NULL));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_get_hostname(void){

        char expect[OV_HOST_NAME_MAX] = {0};
        testrun(0 == gethostname(expect, sizeof(expect)));

        char *name = ov_get_hostname();
        testrun(name);
        testrun(0 < strlen(name));
        testrun(0 == strcmp(name, expect));
        free(name);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool check_interface(const char *key, ov_value *val, void *data){

        (void)data;
        if (!key || !ov_value_is_object(val)) return false;

        const char *host = ov_value_get_string(ov_value_pointer_get(val, "/host"));
        const char *type = ov_value_get_string(ov_value_pointer_get(val, "/type"));
        const char *ifaddr = ov_value_get_string(ov_value_pointer_get(val, "/ifaddr"));

        if (!host || !type || !ifaddr) return false;
        if (0 != strcmp(host, key)) return false;

        if (0 == strcmp(type, "IPv4")) {
                if (!strchr(host, '.')) return false;
        } else if (0 == strcmp(type, "IPv6")) {
                if (!strchr(host, ':')) return false;
        } else {
                return false;
        }

        ov_value const *mac = ov_value_pointer_get(val, "/mac");
        if (mac) {
                const char *m = ov_value_get_string(mac);
                if (!m || 17 != strlen(m)) return false;
        }

        return true;
}

/*----------------------------------------------------------------------------*/

int test_ov_get_interfaces(void){

        ov_value *out = ov_get_interfaces();
        testrun(out);
        testrun(ov_value_is_object(out));
        testrun(ov_value_object_for_each(out, NULL, check_interface));

        /* loopback is expected on any linux test host */
        ov_value const *lo = ov_value_pointer_get(out, "/127.0.0.1");
        if (lo) {
                testrun(0 == strcmp("IPv4",
                        ov_value_get_string(ov_value_pointer_get(lo, "/type"))));
                testrun(0 == strcmp("127.0.0.1",
                        ov_value_get_string(ov_value_pointer_get(lo, "/host"))));
        }

        out = ov_value_free(out);
        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_get_mac_for_interface(void){

        char buf[OV_HOST_NAME_MAX] = {0};

        uint8_t mac[6] = {0x00, 0x1a, 0x2b, 0x3c, 0x4d, 0xff};

#if defined(__linux__)
        struct sockaddr_ll ll0 = {0};
        ll0.sll_family = AF_PACKET;
        ll0.sll_halen = 6;
        memcpy(ll0.sll_addr, mac, 6);

        struct sockaddr_ll ll_short = ll0;
        ll_short.sll_halen = 4;
#else
        /* (no interface name: the address is at the start of sdl_data) */
        struct sockaddr_dl ll0 = {0};
        ll0.sdl_family = AF_LINK;
        ll0.sdl_alen = 6;
        memcpy(ll0.sdl_data, mac, 6);

        struct sockaddr_dl ll_short = ll0;
        ll_short.sdl_alen = 4;
#endif

        struct sockaddr_in in4 = {0};
        in4.sin_family = AF_INET;

        struct ifaddrs e3 = {0};
        e3.ifa_name = "eth0";
        e3.ifa_addr = (struct sockaddr *)&ll0;

        struct ifaddrs e2 = {0};
        e2.ifa_next = &e3;
        e2.ifa_name = "eth0";
        e2.ifa_addr = (struct sockaddr *)&in4;

        struct ifaddrs e1 = {0};
        e1.ifa_next = &e2;
        e1.ifa_name = "tun0";
        e1.ifa_addr = (struct sockaddr *)&ll_short;

        struct ifaddrs e0 = {0};
        e0.ifa_next = &e1;
        e0.ifa_name = "eth0";
        e0.ifa_addr = NULL;

        testrun(!get_mac_for_interface(NULL, "eth0", buf, sizeof(buf)));
        testrun(!get_mac_for_interface(&e0, "wlan0", buf, sizeof(buf)));
        /* AF_PACKET with a non ethernet address length */
        testrun(!get_mac_for_interface(&e0, "tun0", buf, sizeof(buf)));
        testrun(0 == buf[0]);

        testrun(get_mac_for_interface(&e0, "eth0", buf, sizeof(buf)));
        testrun(0 == strcmp(buf, "00:1a:2b:3c:4d:ff"));

        /* output is truncated to the buffer */
        char small[6] = {0};
        testrun(get_mac_for_interface(&e0, "eth0", small, sizeof(small)));
        testrun(0 == strcmp(small, "00:1a"));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_get_service_status(void){

        char buf[64] = {0};

        testrun(get_service_status(NULL, "x.service", NULL, 10) < 0);
        testrun(get_service_status(NULL, "x.service", buf, 0) < 0);

        /* read only query of a not existing unit */
        int r = get_service_status(
                NULL, "ov_test_not_existing_unit_4711.service", buf,
                sizeof(buf));
#if defined(__linux__)
        testrun(r < 0);
        testrun(0 == strcmp(buf, "inactive") || 0 == strcmp(buf, "unknown"));
#else
        testrun(0 == r);
        testrun(0 == strcmp(buf, "unsupported"));
#endif

        /* a short buffer is always terminated */
        char tiny[2] = {'x', 'x'};
        get_service_status(NULL, "ov_test_not_existing_unit_4711.service",
                           tiny, sizeof(tiny));
        testrun(1 >= strlen(tiny));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool check_service(const char *key, ov_value *val, void *data){

        (void)data;
        if (!key || !ov_string_startswith(key, "ov_")) return false;
        return NULL != ov_value_get_string(val);
}

/*----------------------------------------------------------------------------*/

int test_ov_get_services(void){

        ov_value *out = ov_get_services();

        if ((0 != access("/etc/systemd/system", F_OK)) &&
            (0 != access("/usr/lib/systemd/system", F_OK))) {
                testrun(NULL == out);
        } else {
                testrun(out);
                testrun(ov_value_is_object(out));
                testrun(ov_value_object_for_each(out, NULL, check_service));
        }

        out = ov_value_free(out);
        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static bool host_test_touch(const char *dir, const char *name);

/*----------------------------------------------------------------------------*/

int test_services_of(void){

        char dir[] = "/tmp/ov_host_services_XXXXXX";
        testrun(0 != mkdtemp(dir));

        const char *names[] = {"ov_a.service", "ov_t@.service",
                               "other.service", "ov_b.timer"};
        for (size_t i = 0; i < 4; i++) {
                testrun(host_test_touch(dir, names[i]));
        }

        const char *const dirs[] = {dir};
        ov_value *out = services_of(dirs, 1);
        testrun(out);
        testrun(ov_value_get_string(ov_value_object_get(out, "ov_a.service")));
        testrun(!ov_value_object_get(out, "other.service"));
        testrun(!ov_value_object_get(out, "ov_b.timer"));

#if defined(__linux__)
        /* a template itself is no unit systemd runs, an instance of
         * ov_t@.service none loaded */
        testrun(!ov_value_object_get(out, "ov_t@.service"));
        testrun(1 == ov_value_object_count(out));

        testrun(is_template("ov_cc_mixer@.service"));
        testrun(!is_template("ov_cc_mixer@1.service"));
        testrun(!is_template("ov_cc.service"));
        testrun(!is_template(NULL));

        /* without an answer of systemd nothing is listed */
        testrun(add_instances(NULL, "ov_t@.service", out));
        testrun(1 == ov_value_object_count(out));
#else
        testrun(0 == strcmp("unsupported",
                            ov_value_get_string(
                                ov_value_object_get(out, "ov_t@.service"))));
        testrun(2 == ov_value_object_count(out));
#endif

        out = ov_value_free(out);

        char path[PATH_MAX] = {0};
        for (size_t i = 0; i < 4; i++) {
                snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
                testrun(0 == unlink(path));
        }
        testrun(0 == rmdir(dir));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_is_safe_char_set(void){

        testrun(!is_safe_char_set(NULL, ""));
        testrun(!is_safe_char_set("", ""));
        testrun(is_safe_char_set("abcXYZ019", ""));
        testrun(!is_safe_char_set("a.b", ""));
        testrun(is_safe_char_set("a.b", "."));
        testrun(is_safe_char_set("...", "."));
        testrun(!is_safe_char_set("a_b", ".-"));
        testrun(is_safe_char_set("a_b-c", "_-"));
        testrun(!is_safe_char_set("\xc3\xa4", "._-"));
        testrun(!is_safe_char_set("a\tb", "._-"));
        testrun(!is_safe_char_set("a*", "._-"));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_host_is_safe_name_limits(void){

        char name[300] = {0};

        memset(name, 'a', 255);
        testrun(ov_host_is_safe_name(name));
        name[255] = 'a';
        testrun(!ov_host_is_safe_name(name));

        testrun(ov_host_is_safe_name("a"));
        testrun(ov_host_is_safe_name("a."));
        testrun(ov_host_is_safe_name("a.."));
        testrun(ov_host_is_safe_name("~a"));
        testrun(ov_host_is_safe_name("+a"));
        testrun(ov_host_is_safe_name("_a"));
        testrun(ov_host_is_safe_name("0"));
        testrun(!ov_host_is_safe_name(".hidden"));
        testrun(!ov_host_is_safe_name("a:b"));
        testrun(!ov_host_is_safe_name("a\\b"));
        testrun(!ov_host_is_safe_name("a*"));
        testrun(!ov_host_is_safe_name("a|b"));
        testrun(!ov_host_is_safe_name("a`id`"));
        testrun(!ov_host_is_safe_name("a'b"));
        testrun(!ov_host_is_safe_name("a&b"));
        testrun(!ov_host_is_safe_name("a>b"));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_host_is_safe_host_limits(void){

        char host[300] = {0};

        memset(host, 'a', 255);
        testrun(ov_host_is_safe_host(host));
        host[255] = 'a';
        testrun(!ov_host_is_safe_host(host));

        testrun(ov_host_is_safe_host("::1"));
        testrun(ov_host_is_safe_host("fe80::1"));
        testrun(ov_host_is_safe_host("a-b.example.org"));
        testrun(ov_host_is_safe_host(".leading.dot"));
        testrun(!ov_host_is_safe_host("a_b"));
        testrun(!ov_host_is_safe_host("a b"));
        testrun(!ov_host_is_safe_host("a\n"));
        testrun(!ov_host_is_safe_host("a%b"));
        testrun(!ov_host_is_safe_host("a+b"));
        testrun(!ov_host_is_safe_host("a~b"));
        testrun(!ov_host_is_safe_host("a$b"));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_host_is_safe_path_limits(void){

        char *path = calloc(PATH_MAX + 10, 1);
        testrun(path);

        memset(path, 'a', PATH_MAX - 1);
        testrun(ov_host_is_safe_path(path));
        path[PATH_MAX - 1] = 'a';
        testrun(!ov_host_is_safe_path(path));
        free(path);

        testrun(ov_host_is_safe_path("/"));
        testrun(ov_host_is_safe_path("."));
        testrun(ov_host_is_safe_path("./a"));
        testrun(!ov_host_is_safe_path("~"));
        testrun(!ov_host_is_safe_path("~/a"));
        testrun(!ov_host_is_safe_path("~root/a"));
        testrun(ov_host_is_safe_path("/srv/pkg~1"));
        testrun(ov_host_is_safe_path("/a/b.."));
        testrun(ov_host_is_safe_path("/a/..."));
        testrun(ov_host_is_safe_path("/a/.../b"));
        testrun(ov_host_is_safe_path("a..b"));
        testrun(ov_host_is_safe_path("/a/b/"));
        testrun(ov_host_is_safe_path("//a"));

        testrun(!ov_host_is_safe_path("../"));
        testrun(!ov_host_is_safe_path("/.."));
        testrun(!ov_host_is_safe_path("/../"));
        testrun(!ov_host_is_safe_path("a/../../b"));
        testrun(!ov_host_is_safe_path("/a/b..c/../d"));
        testrun(!ov_host_is_safe_path("/a:b"));
        testrun(!ov_host_is_safe_path("/a\\b"));
        testrun(!ov_host_is_safe_path("/a*"));
        testrun(!ov_host_is_safe_path("/a?"));
        testrun(!ov_host_is_safe_path("/a\n"));
        testrun(!ov_host_is_safe_path("/a'b"));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_host_run_extended(void){

        /* exit codes */
        const char *exit3[] = {"sh", "-c", "exit 3", NULL};
        testrun(!ov_host_run(exit3, NULL));

        const char *exit0[] = {"sh", "-c", "exit 0", NULL};
        testrun(ov_host_run(exit0, NULL));

        /* terminated by a signal is a failure */
        const char *killed[] = {"sh", "-c", "kill -TERM $$", NULL};
        testrun(!ov_host_run(killed, NULL));

        /* arguments are passed verbatim */
        const char *test_eq[] = {"test", "a b", "=", "a b", NULL};
        testrun(ov_host_run(test_eq, NULL));
        const char *test_ne[] = {"test", "a b", "=", "a", NULL};
        testrun(!ov_host_run(test_ne, NULL));

        /* empty stdin */
        const char *grep[] = {"grep", "-q", "x", NULL};
        testrun(!ov_host_run(grep, ""));

        /* stdin larger than a pipe buffer is fully written */
        size_t size = 2 * 1024 * 1024;
        char *big = calloc(size + 1, 1);
        testrun(big);
        memset(big, 'a', size);
        big[size - 2] = '\n';
        big[size - 1] = 'z';

        char expect[64] = {0};
        snprintf(expect, sizeof(expect), "test \"$(wc -c)\" -eq %zu", size);
        const char *count[] = {"sh", "-c", expect, NULL};
        testrun(ov_host_run(count, big));

        /* child which does not read stdin: the write fails with EPIPE,
         * SIGPIPE must neither kill us nor stay pending */
        struct sigaction dfl = {0}, old = {0};
        dfl.sa_handler = SIG_DFL;
        sigemptyset(&dfl.sa_mask);
        testrun(0 == sigaction(SIGPIPE, &dfl, &old));
        const char *ok[] = {"true", NULL};
        testrun(ov_host_run(ok, big));
        sigset_t pend;
        sigemptyset(&pend);
        testrun(0 == sigpending(&pend));
        testrun(!sigismember(&pend, SIGPIPE));
        testrun(0 == sigaction(SIGPIPE, &old, NULL));

        free(big);

        /* SIGCHLD mask is restored after the run */
        sigset_t before, after;
        testrun(0 == pthread_sigmask(SIG_SETMASK, NULL, &before));
        testrun(ov_host_run(ok, NULL));
        testrun(0 == pthread_sigmask(SIG_SETMASK, NULL, &after));
        testrun(sigismember(&before, SIGCHLD) == sigismember(&after, SIGCHLD));

        /* Directories are not executable files */
        const char *dir_cmd[] = {"/tmp", NULL};
        testrun(!ov_host_run(dir_cmd, NULL));

        /* Untrusted environment variables are stripped and PATH is fixed */
        testrun(0 == setenv("OV_HOST_TEST_SECRET", "topsecret", 1));
        const char *check_env[] = {
            "sh", "-c",
            "test -z \"$OV_HOST_TEST_SECRET\" && test \"$PATH\" = \"/usr/sbin:/usr/bin:/sbin:/bin\"",
            NULL};
        testrun(ov_host_run(check_env, NULL));
        unsetenv("OV_HOST_TEST_SECRET");

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_host_run_as_root(void){

        testrun(!ov_host_run_as_root(NULL, NULL));

        const char *empty[] = {NULL};
        testrun(!ov_host_run_as_root(empty, NULL));

        /* Relative paths, non-executable paths, and missing commands must be
         * rejected before invoking sudo, identically whether root or not. */
        const char *missing[] = {"ov_this_program_does_not_exist", NULL};
        testrun(!ov_host_run_as_root(missing, NULL));

        const char *dir_cmd[] = {"/tmp", NULL};
        testrun(!ov_host_run_as_root(dir_cmd, NULL));

        char cwd[PATH_MAX] = {0};
        testrun(getcwd(cwd, sizeof(cwd)));
        testrun(0 == chdir("/"));

        const char *rel_dot[] = {"./bin/sh", "-c", "exit 0", NULL};
        const char *rel_plain[] = {"bin/sh", "-c", "exit 0", NULL};
        bool ran_dot = ov_host_run_as_root(rel_dot, NULL);
        bool ran_plain = ov_host_run_as_root(rel_plain, NULL);

        testrun(0 == chdir(cwd));
        testrun(!ran_dot);
        testrun(!ran_plain);

        /* NOTE as non root this would execute sudo (possibly prompting for
         * a password), so the command is only run if we are root already */
        if (0 == geteuid()) {
                const char *ok[] = {"true", NULL};
                testrun(ov_host_run_as_root(ok, NULL));
                const char *fail[] = {"false", NULL};
                testrun(!ov_host_run_as_root(fail, NULL));
        }

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_host_environment(void){

        /* forwarded */
        testrun(host_env_allowed("HOME=/root"));
        testrun(host_env_allowed("USER=x"));
        testrun(host_env_allowed("LOGNAME=x"));
        testrun(host_env_allowed("LANG=C"));
        testrun(host_env_allowed("TZ="));
        testrun(host_env_allowed("TMPDIR=/tmp"));
        testrun(host_env_allowed("LC_ALL=C"));
        testrun(host_env_allowed("LC_=x"));

        /* not forwarded */
        testrun(!host_env_allowed("PATH=/tmp/evil"));
        testrun(!host_env_allowed("HOME"));
        testrun(!host_env_allowed(""));
        testrun(!host_env_allowed("=x"));
        testrun(!host_env_allowed("HOMES=x"));
        testrun(!host_env_allowed("HOM=x"));
        testrun(!host_env_allowed("LC=x"));
        testrun(!host_env_allowed("LD_PRELOAD=/tmp/evil.so"));
        testrun(!host_env_allowed("DYLD_INSERT_LIBRARIES=/tmp/evil.dylib"));
        testrun(!host_env_allowed("SECRET=HOME=x"));

        /* the environment of a command: the entries allowed, as they are,
         * and the PATH of the system as the last one */
        testrun(0 == setenv("OV_HOST_TEST_SECRET", "topsecret", 1));
        testrun(0 == setenv("PATH", "/tmp/evil:/usr/bin:/bin", 1));
        testrun(0 == setenv("LC_OV_HOST_TEST", "1", 1));

        char **env = host_clean_env();
        testrun(env);

        size_t count = 0;
        size_t paths = 0;
        bool lc = false;

        for (; env[count]; count++) {

                if (0 == strncmp(env[count], "PATH=", 5)) {
                        paths++;
                        continue;
                }

                testrun(host_env_allowed(env[count]));
                testrun(0 != strncmp(env[count], "OV_HOST_TEST_SECRET=", 20));
                if (0 == strcmp(env[count], "LC_OV_HOST_TEST=1")) lc = true;
        }

        testrun(lc);
        testrun(1 == paths);
        testrun(0 < count);
        testrun(0 == strcmp(env[count - 1],
                            "PATH=/usr/sbin:/usr/bin:/sbin:/bin"));
        free(env);

        unsetenv("OV_HOST_TEST_SECRET");
        unsetenv("LC_OV_HOST_TEST");

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_host_resolve_binary(void){

        char out[PATH_MAX] = {0};

        testrun(!host_resolve_binary(NULL, out, sizeof(out)));
        testrun(!host_resolve_binary("", out, sizeof(out)));
        testrun(!host_resolve_binary("true", NULL, sizeof(out)));
        testrun(!host_resolve_binary("true", out, 0));

        /* a name is looked up within the directories of the system only */
        testrun(host_resolve_binary("true", out, sizeof(out)));
        testrun((0 == strcmp(out, "/usr/bin/true")) ||
                (0 == strcmp(out, "/bin/true")));
        testrun(host_is_executable_file(out));

        testrun(host_resolve_binary("sh", out, sizeof(out)));
        testrun((0 == strcmp(out, "/bin/sh")) ||
                (0 == strcmp(out, "/usr/bin/sh")));

        testrun(!host_resolve_binary("ov_this_program_does_not_exist", out,
                                     sizeof(out)));

        /* a path is taken as it is */
        testrun(host_resolve_binary("/bin/sh", out, sizeof(out)));
        testrun(0 == strcmp(out, "/bin/sh"));
        testrun(host_resolve_binary("/bin/../bin/sh", out, sizeof(out)));
        testrun(0 == strcmp(out, "/bin/../bin/sh"));
        testrun(!host_resolve_binary("/bin", out, sizeof(out)));
        testrun(!host_resolve_binary("/etc/hosts", out, sizeof(out)));
        testrun(!host_resolve_binary("./ov_this_program_does_not_exist", out,
                                     sizeof(out)));

        /* a relative path is not taken: it was run from whatever the
         * working directory is */
        char cwd[PATH_MAX] = {0};
        testrun(getcwd(cwd, sizeof(cwd)));
        testrun(0 == chdir("/"));
        bool relative = host_resolve_binary("bin/sh", out, sizeof(out));
        bool dot = host_resolve_binary("./bin/sh", out, sizeof(out));
        bool absolute = host_resolve_binary("/bin/sh", out, sizeof(out));
        testrun(0 == chdir(cwd));
        testrun(!relative);
        testrun(!dot);
        testrun(absolute);

        /* which does not fit is not cut to something else */
        char small[8] = {0};
        testrun(host_resolve_binary("/bin/sh", small, sizeof(small)));
        testrun(0 == strcmp(small, "/bin/sh"));
        testrun(!host_resolve_binary("/bin/sh", small, 7));
        testrun(!host_resolve_binary("sh", small, 7));
        testrun(host_resolve_binary("sh", small, 8));
        testrun(0 == strcmp(small, "/bin/sh"));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static volatile sig_atomic_t host_test_signals = 0;

static void host_test_on_signal(int sig){

        (void)sig;
        host_test_signals++;
}

struct host_test_interrupter {

        pthread_t target;
        int count;
};

static void *host_test_interrupt(void *arg){

        struct host_test_interrupter *in = arg;

        for (int i = 0; i < in->count; i++) {
                usleep(10 * 1000);
                pthread_kill(in->target, SIGUSR1);
        }

        return NULL;
}

/* Runs the command while signals arrive. The thread which sends them has ended
 * when this returns: a check which fails later leaves the test, and the thread
 * signalled whatever was in its place on the stack then. */
static bool host_test_run_interrupted(const char *const argv[],
                                      const char *input, bool *result){

        struct host_test_interrupter in = {
                .target = pthread_self(), .count = 15};
        pthread_t thread;

        host_test_signals = 0;
        if (0 != pthread_create(&thread, NULL, host_test_interrupt, &in))
                return false;

        *result = ov_host_run(argv, input);

        return (0 == pthread_join(thread, NULL)) && (0 < host_test_signals);
}

int test_ov_host_run_interrupted(void){

        /* Signals which interrupt the calls waiting for the command (no
         * SA_RESTART): the command is waited for nevertheless, its input is
         * written completely and its result is the one returned. */

        struct sigaction old = {0};
        struct sigaction act = {0};
        act.sa_handler = host_test_on_signal;
        sigemptyset(&act.sa_mask);
        testrun(0 == sigaction(SIGUSR1, &act, &old));

        /* 1. waiting for the command to end */
        bool result = false;

        const char *slow_ok[] = {"sh", "-c", "sleep 0.3; exit 0", NULL};
        testrun(host_test_run_interrupted(slow_ok, NULL, &result));
        testrun(result);

        const char *slow_fail[] = {"sh", "-c", "sleep 0.3; exit 4", NULL};
        testrun(host_test_run_interrupted(slow_fail, NULL, &result));
        testrun(!result);

        /* 2. writing input the command does not read yet */
        size_t size = 1024 * 1024;
        char *big = calloc(size + 1, 1);
        testrun(big);
        memset(big, 'a', size);

        char script[128] = {0};
        snprintf(script, sizeof(script),
                 "sleep 0.3; test \"$(wc -c)\" -eq %zu", size);
        const char *slow_reader[] = {"sh", "-c", script, NULL};

        testrun(host_test_run_interrupted(slow_reader, big, &result));
        testrun(result);

        free(big);

        testrun(0 == sigaction(SIGUSR1, &old, NULL));

        /* nothing is left of the commands */
        testrun(-1 == waitpid(-1, NULL, WNOHANG));
        testrun(ECHILD == errno);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_host_run_sigchld_ignored(void){

        /* With SIGCHLD ignored the kernel keeps no state of a process which
         * ended: the result of the command is unknown, which is a failure
         * and not a success. */

        struct sigaction old = {0};
        struct sigaction ign = {0};
        ign.sa_handler = SIG_IGN;
        sigemptyset(&ign.sa_mask);
        testrun(0 == sigaction(SIGCHLD, &ign, &old));

        const char *ok[] = {"true", NULL};
        bool result = ov_host_run(ok, NULL);
        bool with_input = ov_host_run(ok, "input\n");

        testrun(0 == sigaction(SIGCHLD, &old, NULL));

        testrun(!result);
        testrun(!with_input);

        /* the state of the signals is as it was */
        sigset_t mask;
        sigemptyset(&mask);
        testrun(0 == pthread_sigmask(SIG_SETMASK, NULL, &mask));
        testrun(!sigismember(&mask, SIGPIPE));

        testrun(ov_host_run(ok, NULL));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* Runs `check` within a process of its own, returns its result (0: fine).
 * It ends with exit(): a coverage build writes its counters then. */
static int host_test_in_child(int (*check)(void)){

        fflush(stdout);
        fflush(stderr);

        pid_t pid = fork();
        if (0 > pid) return -1;

        if (0 == pid) exit(check());

        int status = 0;
        pid_t r = -1;
        do {
                r = waitpid(pid, &status, 0);
        } while ((-1 == r) && (EINTR == errno));

        if ((r != pid) || !WIFEXITED(status)) return -1;
        return WEXITSTATUS(status);
}

/*----------------------------------------------------------------------------*/

static int host_check_without_stdin(void){

        /* our stdin is closed: the pipe to the command gets its number */
        close(STDIN_FILENO);

        const char *grep[] = {"grep", "-q", "^user:secret$", NULL};

        if (!ov_host_run(grep, "user:secret\n")) return 1;
        if (-1 != fcntl(STDIN_FILENO, F_GETFD)) return 2;
        if (ov_host_run(grep, "other:secret\n")) return 3;
        if (-1 != fcntl(STDIN_FILENO, F_GETFD)) return 4;

        const char *ok[] = {"true", NULL};
        if (!ov_host_run(ok, NULL)) return 6;

        return 0;
}

/*----------------------------------------------------------------------------*/

/* No further process is allowed to the user of this process (RLIMIT_NPROC of
 * 1). The limit does not hold for root: as root the real and effective user
 * become nobody for the time of the limit, the saved one stays root to return
 * to. Where that is not possible, host_limit_processes() returns 1. */
typedef struct {

        rlim_t soft;
        bool was_root;

} host_process_limit;

#define HOST_NOBODY_UID 65534

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* declared by unistd.h with _GNU_SOURCE only, which the build does not set */
int setresuid(uid_t ruid, uid_t euid, uid_t suid);
#endif

static int host_limit_processes(host_process_limit *limit){

        struct rlimit nproc = {0};
        if (0 != getrlimit(RLIMIT_NPROC, &nproc)) return -1;

        limit->soft = nproc.rlim_cur;
        limit->was_root = (0 == geteuid());

        if (limit->was_root) {
#if defined(__linux__)
                if (0 != setresuid(HOST_NOBODY_UID, HOST_NOBODY_UID, 0))
                        return -1;
#else
                return 1;
#endif
        }

        nproc.rlim_cur = 1;
        if (0 != setrlimit(RLIMIT_NPROC, &nproc)) return -1;

        return 0;
}

static bool host_unlimit_processes(host_process_limit *limit){

        struct rlimit nproc = {0};
        if (0 != getrlimit(RLIMIT_NPROC, &nproc)) return false;

        nproc.rlim_cur = limit->soft;
        if (0 != setrlimit(RLIMIT_NPROC, &nproc)) return false;

#if defined(__linux__)
        if (limit->was_root && (0 != setresuid(0, 0, 0))) return false;

        /* A process which changed its user is not dumpable any more, a leak
         * check at the exit (LeakSanitizer) cannot look into it without
         * CAP_SYS_PTRACE, which a container does not have */
        if (limit->was_root && (0 != prctl(PR_SET_DUMPABLE, 1, 0, 0, 0)))
                return false;
#endif

        return true;
}

/*----------------------------------------------------------------------------*/

static int host_check_without_process(void);

static int host_check_no_process_allowed(void){

        host_process_limit limit = {0};

        int r = host_limit_processes(&limit);

        if (1 == r) {
                fprintf(stderr, "no process allowed: no process limit as "
                                "root here, check skipped\n");
                return 0;
        }

        if (0 != r) return 2;

        r = host_check_without_process();

        /* (allowed again before the exit: a leak check at the exit, as of
         * LeakSanitizer, starts a thread) */
        if (!host_unlimit_processes(&limit)) return 17;

        return r;
}

static int host_check_without_process(void){

        int before[2] = {-1, -1};
        if (0 != pipe(before)) return 3;
        close(before[0]);
        close(before[1]);

        sigset_t mask_before;
        sigemptyset(&mask_before);
        pthread_sigmask(SIG_SETMASK, NULL, &mask_before);

        const char *ok[] = {"true", NULL};
        if (ov_host_run(ok, NULL)) return 4;
        if (ov_host_run(ok, "input\n")) return 5;

        /* no file is left open, no signal blocked */
        int after[2] = {-1, -1};
        if (0 != pipe(after)) return 6;
        if ((before[0] != after[0]) || (before[1] != after[1])) return 7;

        sigset_t mask_after;
        sigemptyset(&mask_after);
        pthread_sigmask(SIG_SETMASK, NULL, &mask_after);
        if (sigismember(&mask_before, SIGCHLD) !=
            sigismember(&mask_after, SIGCHLD)) return 8;
        if (sigismember(&mask_before, SIGPIPE) !=
            sigismember(&mask_after, SIGPIPE)) return 9;

        if ((-1 != waitpid(-1, NULL, WNOHANG)) || (ECHILD != errno)) return 10;

        /* the same as root: no process (so no sudo either) is started, which
         * is a failure, with and without arguments and input */
        const char *with_args[] = {"true", "one", "two", NULL};
        if (ov_host_run_as_root(ok, NULL)) return 11;
        if (ov_host_run_as_root(with_args, NULL)) return 12;
        if (ov_host_run_as_root(with_args, "input\n")) return 13;

        if (0 != pipe(before)) return 14;
        if ((before[0] != after[0] + 2) && (before[0] != after[1] + 1))
                return 15;

        if ((-1 != waitpid(-1, NULL, WNOHANG)) || (ECHILD != errno)) return 16;

        return 0;
}

/*----------------------------------------------------------------------------*/

static int host_check_no_file_allowed(void){

        struct rlimit limit = {0};
        if (0 != getrlimit(RLIMIT_NOFILE, &limit)) return 1;

        const rlim_t soft = limit.rlim_cur;
        limit.rlim_cur = 0;
        if (0 != setrlimit(RLIMIT_NOFILE, &limit)) return 2;

        /* no pipe for the input: the command is not run at all */
        const char *grep[] = {"grep", "-q", "x", NULL};
        bool with_input = ov_host_run(grep, "x\n");

        limit.rlim_cur = soft;
        if (0 != setrlimit(RLIMIT_NOFILE, &limit)) return 3;

        if (with_input) return 4;
        if ((-1 != waitpid(-1, NULL, WNOHANG)) || (ECHILD != errno)) return 6;

        if (!ov_host_run(grep, "x\n")) return 7;

        return 0;
}

/*----------------------------------------------------------------------------*/

int test_ov_host_run_limits(void){

        int r = host_test_in_child(host_check_without_stdin);
        if (0 != r) fprintf(stderr, "without stdin: check %i failed\n", r);
        testrun(0 == r);

        r = host_test_in_child(host_check_no_process_allowed);
        if (0 != r) fprintf(stderr, "no process allowed: check %i failed\n", r);
        testrun(0 == r);

        r = host_test_in_child(host_check_no_file_allowed);
        if (0 != r) fprintf(stderr, "no file allowed: check %i failed\n", r);
        testrun(0 == r);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* host_restart_services_dirs with one dir */
static bool host_restart_services_in(const char *path, const char *own,
                                     bool (*run)(const char *const argv[],
                                                 const char *input)) {

        const char *const paths[] = {path};
        return host_restart_services_dirs(paths, 1, own, run);
}

/* The commands of host_restart_services_in */
static char host_test_restarted[8][64];
static size_t host_test_restarts = 0;

static bool host_test_run_recorded(const char *const argv[],
                                   const char *input){

        (void)input;

        if ((8 <= host_test_restarts) || !argv[1] || !argv[2] || !argv[3])
                return false;

        /* Only try-restart: a stopped unit must stay stopped */
        if ((0 != strcmp("/usr/bin/systemctl", argv[0])) ||
            (0 != strcmp("try-restart", argv[1])) ||
            (0 != strcmp("--", argv[2])) || (0 != argv[4]))
                return false;

        snprintf(host_test_restarted[host_test_restarts++], 64, "%s",
                 argv[3]);
        return true;
}

static bool host_test_touch(const char *dir, const char *name){

        char path[PATH_MAX] = {0};
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        int fd = open(path, O_CREAT | O_WRONLY, 0600);
        if (0 > fd) return false;
        close(fd);
        return true;
}

static bool host_test_was_restarted(const char *unit){

        for (size_t i = 0; i < host_test_restarts; i++) {
                if (0 == strcmp(unit, host_test_restarted[i])) return true;
        }
        return false;
}

int test_host_restart_services_in(void){

        char dir[] = "/tmp/ov_host_units_XXXXXX";
        testrun(0 != mkdtemp(dir));

        const char *names[] = {"ov_cc.service", "ov_cc_vocs.service",
                               "ov_cc_mixer@.service", "ov_cc_mixer.target",
                               "openvocs.target", "other.service",
                               "other@.service", "ov_bad;x@.service",
                               "ov_@.service.d"};
        const size_t count = sizeof(names) / sizeof(names[0]);

        for (size_t i = 0; i < count; i++) {
                testrun(host_test_touch(dir, names[i]));
        }

        /* the services, the instances of the template; no target */
        host_test_restarts = 0;
        testrun(host_restart_services_in(dir, NULL, host_test_run_recorded));
        testrun(3 == host_test_restarts);
        testrun(host_test_was_restarted("ov_cc.service"));
        testrun(host_test_was_restarted("ov_cc_vocs.service"));
        testrun(host_test_was_restarted("ov_cc_mixer@*.service"));

        /* the unit of the process last */
        host_test_restarts = 0;
        testrun(host_restart_services_in(dir, "ov_cc.service",
                                         host_test_run_recorded));
        testrun(3 == host_test_restarts);
        testrun(0 == strcmp("ov_cc.service", host_test_restarted[2]));

        host_test_restarts = 0;
        testrun(host_restart_services_in(dir, "ov_cc_mixer@3.service",
                                         host_test_run_recorded));
        testrun(3 == host_test_restarts);
        testrun(0 == strcmp("ov_cc_mixer@*.service",
                            host_test_restarted[2]));

        testrun(!host_restart_services_in("/does/not/exist", NULL,
                                          host_test_run_recorded));

        /* a unit of both dirs once, the own one last, a missing dir is
         * skipped */
        char dir2[] = "/tmp/ov_host_units_XXXXXX";
        testrun(0 != mkdtemp(dir2));
        testrun(host_test_touch(dir2, "ov_cc.service"));
        testrun(host_test_touch(dir2, "ov_turn_server.service"));

        const char *const dirs[] = {dir, "/does/not/exist", dir2};
        host_test_restarts = 0;
        testrun(host_restart_services_dirs(dirs, 3, "ov_cc.service",
                                           host_test_run_recorded));
        testrun(4 == host_test_restarts);
        testrun(host_test_was_restarted("ov_turn_server.service"));
        testrun(0 == strcmp("ov_cc.service", host_test_restarted[3]));

        const char *const none[] = {"/does/not/exist"};
        testrun(!host_restart_services_dirs(none, 1, NULL,
                                            host_test_run_recorded));

        char path2[PATH_MAX] = {0};
        snprintf(path2, sizeof(path2), "%s/ov_cc.service", dir2);
        testrun(0 == unlink(path2));
        snprintf(path2, sizeof(path2), "%s/ov_turn_server.service", dir2);
        testrun(0 == unlink(path2));
        testrun(0 == rmdir(dir2));

        char path[PATH_MAX] = {0};
        for (size_t i = 0; i < count; i++) {
                snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
                unlink(path);
        }
        testrun(0 == rmdir(dir));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int test_ov_host_services_without_systemd(void){

        /* (a host with systemd is covered by test_ov_get_services) */
        if ((0 == access("/etc/systemd/system", F_OK)) ||
            (0 == access("/usr/lib/systemd/system", F_OK)))
                return testrun_log_success();

        testrun(NULL == ov_get_services());
        testrun(!ov_host_restart_services());

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int host_check_huge_file_limit(void){

        /* more files allowed than an int counts */
        struct rlimit limit = {0};
        if (0 != getrlimit(RLIMIT_NOFILE, &limit)) return 1;

        limit.rlim_cur = (rlim_t)INT_MAX + 16;

        /* (not allowed everywhere: nothing to be tested then) */
        if (0 != setrlimit(RLIMIT_NOFILE, &limit)) return 0;

        /* a file of ours, which the command must not get */
        int fds[2] = {-1, -1};
        if (0 != pipe(fds)) return 2;

        /* the commands are run as ever, with their result and their input */
        const char *ok[] = {"true", NULL};
        const char *fail[] = {"false", NULL};
        const char *grep[] = {"grep", "-q", "^user:secret$", NULL};

        if (!ov_host_run(ok, NULL)) return 3;
        if (ov_host_run(fail, NULL)) return 4;
        if (!ov_host_run(grep, "user:secret\n")) return 5;
        if (ov_host_run(grep, "other:secret\n")) return 6;

        /* nothing but stdin, stdout and stderr is open within the command:
         * the first file it opens is 3 */
        char script[64] = {0};
        snprintf(script, sizeof(script), "test ! -e /dev/fd/%i", fds[1]);
        const char *closed[] = {"sh", "-c", script, NULL};
        if (!ov_host_run(closed, NULL)) return 7;

        /* ours are open still */
        if (-1 == fcntl(fds[0], F_GETFD)) return 8;
        if (-1 == fcntl(fds[1], F_GETFD)) return 9;

        if ((-1 != waitpid(-1, NULL, WNOHANG)) || (ECHILD != errno)) return 10;

        return 0;
}

/*----------------------------------------------------------------------------*/

int test_ov_host_run_huge_file_limit(void){

        int r = host_test_in_child(host_check_huge_file_limit);
        if (0 != r) fprintf(stderr, "huge file limit: check %i failed\n", r);
        testrun(0 == r);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------*/

int check_run_resets_sigpipe(void){

        /* A daemon ignores SIGPIPE, and an ignored signal stays ignored
         * behind exec: the command was run with SIGPIPE ignored (a shell
         * is not able to change that). The command gets the default. */

        struct sigaction old = {0};
        struct sigaction ign = {0};
        ign.sa_handler = SIG_IGN;
        sigemptyset(&ign.sa_mask);
        testrun(0 == sigaction(SIGPIPE, &ign, &old));

        // ends by the signal if it is not ignored, with 0 otherwise
        const char *pipe_self[] = {"sh", "-c", "kill -PIPE $$; exit 0", NULL};
        bool result = ov_host_run(pipe_self, NULL);

        // ours is as it was
        struct sigaction now = {0};
        testrun(0 == sigaction(SIGPIPE, &old, &now));
        testrun(SIG_IGN == now.sa_handler);

        testrun(!result);

        /* If the caller blocked SIGPIPE, the child must still run with
         * SIGPIPE unblocked and default action, while the parent keeps its
         * signal mask intact. */
        sigset_t block_pipe, old_mask, after_mask;
        sigemptyset(&block_pipe);
        sigaddset(&block_pipe, SIGPIPE);
        testrun(0 == pthread_sigmask(SIG_BLOCK, &block_pipe, &old_mask));

        bool blocked_result = ov_host_run(pipe_self, NULL);

        testrun(0 == pthread_sigmask(SIG_SETMASK, NULL, &after_mask));
        testrun(sigismember(&after_mask, SIGPIPE));
        testrun(0 == pthread_sigmask(SIG_SETMASK, &old_mask, NULL));

        testrun(!blocked_result);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

/* The commands of the tests below hang for 20 s and more, and are to be
 * ended after some 100 ms. What is checked is that they were not waited
 * for until they ended on their own: a bound which holds on a machine
 * under load too (it was 2 s and 5 s, close to what a busy machine takes
 * to start and to end a process a few times). */
static const uint64_t host_test_much_less_than_20s = 15 * 1000;

/*----------------------------------------------------------------------------*/

int check_run_timeout(void){

        /* A command which hangs was waited for without end */

        const uint64_t timeout = host_run_timeout_msec;
        const uint64_t grace = host_run_term_grace_msec;
        testrun(30 * 1000 == timeout);

        host_run_timeout_msec = 200;
        host_run_term_grace_msec = 200;

        // ends in time
        const char *quick[] = {"sh", "-c", "sleep 0.05; exit 0", NULL};
        testrun(ov_host_run(quick, NULL));

        // does not: ended by SIGTERM
        uint64_t start = host_now_msec();
        const char *hangs[] = {"sleep", "20", NULL};
        testrun(!ov_host_run(hangs, NULL));
        testrun(host_now_msec() - start >= 200);
        testrun(host_now_msec() - start < host_test_much_less_than_20s);

        // ignores SIGTERM: killed. Its exit status 0 is no success.
        start = host_now_msec();
        const char *stubborn[] = {
                "sh", "-c", "trap '' TERM; sleep 20; exit 0", NULL};
        testrun(!ov_host_run(stubborn, NULL));
        testrun(host_now_msec() - start >= 400);
        testrun(host_now_msec() - start < host_test_much_less_than_20s);

        // does not read its input, which is more than a pipe holds
        size_t size = 4 * 1024 * 1024;
        char *big = calloc(size + 1, 1);
        testrun(big);
        memset(big, 'a', size);

        start = host_now_msec();
        testrun(!ov_host_run(hangs, big));
        testrun(host_now_msec() - start < host_test_much_less_than_20s);
        free(big);

        // no child is left behind
        errno = 0;
        testrun(-1 == waitpid(-1, NULL, WNOHANG));
        testrun(ECHILD == errno);

        host_run_timeout_msec = timeout;
        host_run_term_grace_msec = grace;

        const char *ok[] = {"true", NULL};
        testrun(ov_host_run(ok, NULL));

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static pid_t host_test_kill_pid = 0;
static int host_test_kill_calls = 0;

/* As for a command which runs as another user (sudo as root) */
static int host_test_kill_refused(pid_t pid, int sig){

        (void)sig;

        host_test_kill_pid = pid;
        host_test_kill_calls++;
        errno = EPERM;
        return -1;
}

/*----------------------------------------------------------------------------*/

int check_run_timeout_without_permission(void){

        /* A command which hangs and is not ended by our signals (sudo runs
         * as root, the caller does not: EPERM) was waited for without a
         * limit behind the SIGKILL. */

        const uint64_t timeout = host_run_timeout_msec;
        const uint64_t grace = host_run_term_grace_msec;

        host_run_timeout_msec = 100;
        host_run_term_grace_msec = 100;
        host_kill = host_test_kill_refused;
        host_test_kill_pid = 0;
        host_test_kill_calls = 0;

        uint64_t start = host_now_msec();
        const char *hangs[] = {"sleep", "20", NULL};
        bool result = ov_host_run(hangs, NULL);
        uint64_t took = host_now_msec() - start;

        host_kill = kill;
        host_run_timeout_msec = timeout;
        host_run_term_grace_msec = grace;

        // the command is still there
        pid_t pid = host_test_kill_pid;
        if (pid < 0)
                pid = -pid;

        testrun(pid > 0);
        testrun(0 == kill(pid, 0));

        testrun(!result);
        testrun(2 == host_test_kill_calls);
        testrun(took >= 300);
        testrun(took < host_test_much_less_than_20s);

        /* It was never collected: a zombie from its end until the end of
         * this process, one with each command which was given up on. It
         * is collected by a call which follows its end. */

        const char *ok[] = {"true", NULL};

        // (running still: not collected, and not forgotten)
        testrun(ov_host_run(ok, NULL));
        testrun(0 == kill(pid, 0));
        testrun(1 == host_reap_abandoned());

        testrun(0 == kill(pid, SIGKILL));

        bool collected = false;

        for (size_t i = 0; (i < 500) && !collected; i++) {

                testrun(ov_host_run(ok, NULL));

                // (a zombie is there for kill, a process collected is not)
                errno = 0;
                collected = (-1 == kill(pid, 0)) && (ESRCH == errno);

                if (!collected) {
                        struct timespec nap = {.tv_nsec = 10 * 1000 * 1000};
                        nanosleep(&nap, NULL);
                }
        }

        if (!collected)
                waitpid(pid, NULL, 0);

        testrun(collected);
        testrun(0 == host_reap_abandoned());

        errno = 0;
        testrun(-1 == waitpid(-1, NULL, WNOHANG));
        testrun(ECHILD == errno);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_abandoned_commands_are_bounded(void){

        /* The list of the commands which were given up on: full, the next
         * one is not kept (and nothing is written behind the list) */

        testrun(0 == host_reap_abandoned());
        testrun(!host_abandon(0));
        testrun(!host_abandon(-1));

        pid_t pids[HOST_ABANDONED_MAX + 1] = {0};

        for (size_t i = 0; i < HOST_ABANDONED_MAX + 1; i++) {

                pids[i] = fork();
                testrun(pids[i] >= 0);

                if (0 == pids[i]) {
                        pause();
                        _exit(0);
                }
        }

        // limit - 1, limit, limit + 1
        for (size_t i = 0; i < HOST_ABANDONED_MAX - 1; i++)
                testrun(host_abandon(pids[i]));

        testrun(HOST_ABANDONED_MAX - 1 == host_reap_abandoned());
        testrun(host_abandon(pids[HOST_ABANDONED_MAX - 1]));
        testrun(HOST_ABANDONED_MAX == host_reap_abandoned());
        testrun(!host_abandon(pids[HOST_ABANDONED_MAX]));
        testrun(HOST_ABANDONED_MAX == host_reap_abandoned());

        // the one which was not kept is ours to collect
        testrun(0 == kill(pids[HOST_ABANDONED_MAX], SIGKILL));
        testrun(pids[HOST_ABANDONED_MAX] ==
                waitpid(pids[HOST_ABANDONED_MAX], NULL, 0));

        for (size_t i = 0; i < HOST_ABANDONED_MAX; i++)
                testrun(0 == kill(pids[i], SIGKILL));

        size_t left = HOST_ABANDONED_MAX;

        for (size_t i = 0; (i < 500) && (left > 0); i++) {

                left = host_reap_abandoned();

                if (left > 0) {
                        struct timespec nap = {.tv_nsec = 10 * 1000 * 1000};
                        nanosleep(&nap, NULL);
                }
        }

        testrun(0 == left);

        // a place is free again
        errno = 0;
        testrun(-1 == waitpid(-1, NULL, WNOHANG));
        testrun(ECHILD == errno);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_full_abandoned_list_makes_room(void){

        /* A full list of the commands which were given up on: the next one
         * was not kept, a zombie until the end of the process, even if
         * one of the list had ended. Those which ended make room now, then
         * the oldest one is waited for, briefly. */

        testrun(0 == host_reap_abandoned());

        int go[2] = {-1, -1};
        testrun(0 == pipe(go));

        pid_t pids[HOST_ABANDONED_MAX] = {0};

        for (size_t i = 0; i < HOST_ABANDONED_MAX; i++) {

                pids[i] = fork();
                testrun(pids[i] >= 0);

                if (0 == pids[i]) {

                        // the first one ends a little after it is told
                        if (0 == i) {
                                char c = 0;
                                close(go[1]);
                                if (1 == read(go[0], &c, 1)) {
                                        struct timespec t = {
                                            .tv_nsec = 30 * 1000 * 1000};
                                        nanosleep(&t, NULL);
                                }
                                _exit(0);
                        }

                        pause();
                        _exit(0);
                }
        }

        close(go[0]);

        /* The wait for the oldest one ends as it ends (or as nothing is left
         * to wait for): a deadline it surely meets, whatever the load */
        const uint64_t wait_msec = host_abandoned_wait_msec;
        host_abandoned_wait_msec = 60 * 1000;

        for (size_t i = 0; i < HOST_ABANDONED_MAX; i++)
                testrun(host_abandon(pids[i]));

        /* (1) one of them ended */

        testrun(0 == kill(pids[5], SIGKILL));

        siginfo_t info;
        memset(&info, 0, sizeof(info));
        testrun(0 == waitid(P_PID, (id_t)pids[5], &info, WEXITED | WNOWAIT));

        pid_t extra = fork();
        testrun(extra >= 0);
        if (0 == extra) {
                pause();
                _exit(0);
        }

        testrun(host_abandon(extra));
        testrun(HOST_ABANDONED_MAX == host_reap_abandoned());

        /* (2) the oldest one ends within the wait */

        testrun(1 == write(go[1], "x", 1));
        close(go[1]);

        pid_t another = fork();
        testrun(another >= 0);
        if (0 == another) {
                pause();
                _exit(0);
        }

        testrun(host_abandon(another));
        host_abandoned_wait_msec = wait_msec;

        // (it was collected by the wait, or before it, as it ended)
        errno = 0;
        testrun(-1 == waitpid(pids[0], NULL, WNOHANG));
        testrun(ECHILD == errno);

        /* the rest */

        for (size_t i = 1; i < HOST_ABANDONED_MAX; i++)
                if (5 != i)
                        testrun(0 == kill(pids[i], SIGKILL));

        testrun(0 == kill(extra, SIGKILL));
        testrun(0 == kill(another, SIGKILL));

        size_t left = HOST_ABANDONED_MAX;

        for (size_t i = 0; (i < 500) && (left > 0); i++) {

                left = host_reap_abandoned();

                if (left > 0) {
                        struct timespec nap = {.tv_nsec = 10 * 1000 * 1000};
                        nanosleep(&nap, NULL);
                }
        }

        testrun(0 == left);

        errno = 0;
        testrun(-1 == waitpid(-1, NULL, WNOHANG));
        testrun(ECHILD == errno);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static pid_t host_test_reused_pid = 0;
static size_t host_test_reused_slot = 0;
static pid_t host_test_freed_pid = 0;
static pid_t host_test_ending_pid = 0;

/* The wait for the oldest command of a full list: it ends, to be collected
 * by the next try. Meanwhile another thread made room (a command which
 * ended) and gave up on a new command with the pid of the oldest one (as
 * it gets once that is collected; here before, to tell the places of them
 * apart). */
static int host_test_nap_reuse(const struct timespec *nap,
                               struct timespec *left){

        pid_t pid = host_test_ending_pid;

        if ((0 == pid) || (0 != kill(pid, SIGKILL)))
                return nanosleep(nap, left);

        host_test_ending_pid = 0;

        // ended, not collected
        siginfo_t info = {0};
        if (0 != waitid(P_PID, (id_t)pid, &info, WEXITED | WNOWAIT))
                return -1;

        // (the other thread collects it, as host_reap_abandoned does)
        if ((0 != kill(host_test_freed_pid, SIGKILL)) ||
            (host_test_freed_pid != waitpid(host_test_freed_pid, NULL, 0)))
                return -1;

        pthread_mutex_lock(&host_abandoned_lock);

        for (size_t i = 0; i < HOST_ABANDONED_MAX; i++) {

                if (host_abandoned[i] == host_test_freed_pid) {
                        host_abandoned[i] = 0;
                        host_test_reused_slot = i;
                }
        }

        pthread_mutex_unlock(&host_abandoned_lock);

        host_test_reused_pid = pid;

        if (!host_abandon_in_list(pid))
                return -1;

        return 0;
}

/*----------------------------------------------------------------------------*/

int check_full_abandoned_list_forgets_collected_only(void){

        /* The oldest command of a full list was collected: each place of
         * the list with its pid was cleared, also the one of a command
         * another thread gave up on in the meantime, which got the same pid
         * (the pid is free once it is collected). That one was a zombie
         * until the end of the process. */

        testrun(0 == host_reap_abandoned());

        pid_t pids[HOST_ABANDONED_MAX] = {0};

        for (size_t i = 0; i < HOST_ABANDONED_MAX; i++) {

                pids[i] = fork();
                testrun(pids[i] >= 0);

                if (0 == pids[i]) {
                        pause();
                        _exit(0);
                }
        }

        for (size_t i = 0; i < HOST_ABANDONED_MAX; i++)
                testrun(host_abandon(pids[i]));

        // the one which ends meanwhile, behind the oldest one in the list
        const size_t freed = 7;
        host_test_freed_pid = pids[freed];

        pid_t next = fork();
        testrun(next >= 0);
        if (0 == next) {
                pause();
                _exit(0);
        }

        host_test_reused_pid = 0;
        host_test_ending_pid = pids[0];

        const uint64_t wait_msec = host_abandoned_wait_msec;
        host_abandoned_wait_msec = 60 * 1000;

        host_nap = host_test_nap_reuse;
        bool kept = host_abandon(next);
        host_nap = nanosleep;

        host_abandoned_wait_msec = wait_msec;

        testrun(kept);
        testrun(pids[0] == host_test_reused_pid);
        testrun(freed == host_test_reused_slot);

        // the oldest place took the next one, the other is kept
        testrun(next == host_abandoned[0]);
        testrun(pids[0] == host_abandoned[freed]);

        // (not a child of ours: forgotten by the next reap)
        testrun(HOST_ABANDONED_MAX - 1 == host_reap_abandoned());
        testrun(0 == host_abandoned[freed]);

        /* the rest */

        for (size_t i = 1; i < HOST_ABANDONED_MAX; i++)
                if (freed != i)
                        testrun(0 == kill(pids[i], SIGKILL));

        testrun(0 == kill(next, SIGKILL));

        size_t left = HOST_ABANDONED_MAX;

        for (size_t i = 0; (i < 500) && (left > 0); i++) {

                left = host_reap_abandoned();

                if (left > 0) {
                        struct timespec nap = {.tv_nsec = 10 * 1000 * 1000};
                        nanosleep(&nap, NULL);
                }
        }

        testrun(0 == left);

        errno = 0;
        testrun(-1 == waitpid(-1, NULL, WNOHANG));
        testrun(ECHILD == errno);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static pid_t host_test_oldest = 0;
static bool host_test_collected = false;
static size_t host_test_stolen = 0;

/* Another thread, while the oldest command of a full list is waited for:
 * the command ended, the thread collected it (host_reap_abandoned) and gave
 * up on a new command of its own, which got the pid of the collected one. */
static int host_test_nap_collect(const struct timespec *nap,
                                 struct timespec *left){

        if (host_test_collected || (0 != kill(host_test_oldest, SIGKILL)))
                return nanosleep(nap, left);

        for (size_t i = 0; i < 1000; i++) {

                (void)host_reap_abandoned();

                bool listed = false;

                pthread_mutex_lock(&host_abandoned_lock);
                for (size_t k = 0; k < HOST_ABANDONED_MAX; k++)
                        listed = listed ||
                                 (host_abandoned[k] == host_test_oldest);
                pthread_mutex_unlock(&host_abandoned_lock);

                if (!listed)
                        break;

                struct timespec t = {.tv_nsec = 1000 * 1000};
                nanosleep(&t, NULL);
        }

        // (the new command: a later serial)
        host_test_collected = host_abandon_in_list(host_test_oldest);
        return 0;
}

/* A collection of the pid after it was handed to the other thread took its
 * command: its status was lost for it, waitpid failed with ECHILD. */
static pid_t host_test_waitpid(pid_t pid, int *status, int options){

        if (host_test_collected && (pid == host_test_oldest)) {
                host_test_stolen++;
                errno = ECHILD;
                return -1;
        }

        return waitpid(pid, status, options);
}

/*----------------------------------------------------------------------------*/

int check_full_abandoned_list_waits_for_listed_only(void){

        /* The oldest command of a full list was waited for without the
         * lock: collected meanwhile by another thread, its pid was free,
         * and the wait collected the child of somebody else which got it
         * (here: a new command the other thread gave up on). Waited for
         * only while it is in the list still. */

        testrun(0 == host_reap_abandoned());

        pid_t pids[HOST_ABANDONED_MAX] = {0};

        for (size_t i = 0; i < HOST_ABANDONED_MAX; i++) {

                pids[i] = fork();
                testrun(pids[i] >= 0);

                if (0 == pids[i]) {
                        pause();
                        _exit(0);
                }
        }

        for (size_t i = 0; i < HOST_ABANDONED_MAX; i++)
                testrun(host_abandon(pids[i]));

        pid_t next = fork();
        testrun(next >= 0);
        if (0 == next) {
                pause();
                _exit(0);
        }

        host_test_oldest = pids[0];
        host_test_collected = false;
        host_test_stolen = 0;

        const uint64_t wait_msec = host_abandoned_wait_msec;
        host_abandoned_wait_msec = 60 * 1000;

        host_nap = host_test_nap_collect;
        host_waitpid = host_test_waitpid;

        // (the list is full again with the new command of the other thread)
        bool kept = host_abandon(next);

        host_nap = nanosleep;
        host_waitpid = waitpid;
        host_abandoned_wait_msec = wait_msec;

        testrun(host_test_collected);
        testrun(0 == host_test_stolen);
        testrun(!kept);

        // the new command of the other thread is listed still
        testrun(pids[0] == host_abandoned[0]);

        /* the rest */

        for (size_t i = 1; i < HOST_ABANDONED_MAX; i++)
                testrun(0 == kill(pids[i], SIGKILL));

        testrun(0 == kill(next, SIGKILL));
        testrun(next == waitpid(next, NULL, 0));

        size_t left = HOST_ABANDONED_MAX;

        for (size_t i = 0; (i < 500) && (left > 0); i++) {

                left = host_reap_abandoned();

                if (left > 0) {
                        struct timespec nap = {.tv_nsec = 10 * 1000 * 1000};
                        nanosleep(&nap, NULL);
                }
        }

        testrun(0 == left);

        errno = 0;
        testrun(-1 == waitpid(-1, NULL, WNOHANG));
        testrun(ECHILD == errno);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static size_t host_test_naps = 0;
static uint64_t host_test_napped_msec = 0;

// the pauses asked for, which are taken
static int host_test_nap_counted(const struct timespec *nap,
                                 struct timespec *left){

        host_test_naps++;
        host_test_napped_msec += (uint64_t)nap->tv_sec * 1000 +
                                 (uint64_t)nap->tv_nsec / (1000 * 1000);

        return nanosleep(nap, left);
}

/*----------------------------------------------------------------------------*/

int check_waits_end_at_deadline(void){

        /* The waits for a command (host_wait_until) and for the oldest one
         * of a full list (host_wait_listed) looked at the deadline before
         * their pause only, which grew up to 16 ms: they went on up to
         * 16 ms behind it. The pauses asked for end at the deadline (each
         * one is taken in full, so their sum is the time they took at
         * least). */

        const uint64_t wait_msec = 20;

        pid_t pid = fork();
        testrun(pid >= 0);
        if (0 == pid) {
                pause();
                _exit(0);
        }

        host_nap = host_test_nap_counted;

        /* (1) a command */

        host_test_naps = 0;
        host_test_napped_msec = 0;

        int status = 0;
        testrun(0 == host_wait_until(pid, host_now_msec() + wait_msec,
                                     &status));

        testrun(host_test_naps > 0);
        testrun(host_test_napped_msec <= wait_msec);

        /* (2) the oldest one of the list */

        testrun(0 == host_reap_abandoned());
        testrun(host_abandon_in_list(pid));

        uint64_t serial = 0;
        pthread_mutex_lock(&host_abandoned_lock);
        for (size_t i = 0; i < HOST_ABANDONED_MAX; i++)
                if (host_abandoned[i] == pid)
                        serial = host_abandoned_serial[i];
        pthread_mutex_unlock(&host_abandoned_lock);
        testrun(serial > 0);

        host_test_naps = 0;
        host_test_napped_msec = 0;

        testrun(0 == host_wait_listed(pid, serial,
                                      host_now_msec() + wait_msec));

        testrun(host_test_naps > 0);
        testrun(host_test_napped_msec <= wait_msec);

        /* (3) a deadline which has passed: one look, no pause */

        host_test_naps = 0;
        testrun(0 == host_wait_until(pid, host_now_msec(), &status));
        testrun(0 == host_wait_listed(pid, serial, host_now_msec()));
        testrun(0 == host_test_naps);

        host_nap = nanosleep;

        /* (4) one which ends: collected by the wait */

        testrun(0 == kill(pid, SIGKILL));
        testrun(1 == host_wait_listed(pid, serial, host_now_msec() + 60000));
        testrun(0 == host_reap_abandoned());

        errno = 0;
        testrun(-1 == waitpid(-1, NULL, WNOHANG));
        testrun(ECHILD == errno);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

static int host_test_group_calls = 0;
static int host_test_single_calls = 0;

/* As if the command had no process group of its own */
static int host_test_kill_without_group(pid_t pid, int sig){

        if (pid < 0) {
                host_test_group_calls++;
                host_test_kill_pid = -pid;
                errno = ESRCH;
                return -1;
        }

        host_test_single_calls++;
        return kill(pid, sig);
}

/*----------------------------------------------------------------------------*/

int check_run_timeout_without_group(void){

        /* Only the process group of a command which hangs was signalled:
         * without the group the command was not signalled at all, it ran
         * on and was given up on. */

        const uint64_t timeout = host_run_timeout_msec;
        const uint64_t grace = host_run_term_grace_msec;

        host_run_timeout_msec = 100;
        host_run_term_grace_msec = 100;
        host_kill = host_test_kill_without_group;
        host_test_group_calls = 0;
        host_test_single_calls = 0;

        const char *hangs[] = {"sleep", "20", NULL};
        bool result = ov_host_run(hangs, NULL);

        // (given up on, so still ours: not left behind by the test)
        size_t left = host_reap_abandoned();
        if (left > 0)
                kill(host_test_kill_pid, SIGKILL);

        // ignores SIGTERM: the same holds for the SIGKILL
        // (one process: what it started was not signalled by this kill)
        // (it ends by itself: a test which is killed here, as with the fault
        // injection, left a loop without end, which took a CPU for good)
        const char *stubborn[] = {
                "sh", "-c",
                "trap '' TERM; i=0; "
                "while [ $i -lt 10000000 ]; do i=$((i + 1)); done", NULL};
        bool result_stubborn = ov_host_run(stubborn, NULL);

        if (host_reap_abandoned() > left)
                kill(host_test_kill_pid, SIGKILL);

        host_kill = kill;
        host_run_timeout_msec = timeout;
        host_run_term_grace_msec = grace;

        testrun(!result);
        testrun(!result_stubborn);
        testrun(3 == host_test_group_calls);
        testrun(3 == host_test_single_calls);

        // ended and collected: nothing is left
        testrun(0 == left);
        testrun(0 == host_reap_abandoned());

        errno = 0;
        testrun(-1 == waitpid(-1, NULL, WNOHANG));
        testrun(ECHILD == errno);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_run_timeout_ends_process_group(void){

        /* Only the first process of a command which hangs was signalled:
         * what it had started stayed. */

        const uint64_t timeout = host_run_timeout_msec;
        const uint64_t grace = host_run_term_grace_msec;

        char path[] = "/tmp/ov_host_test_XXXXXX";
        int fd = mkstemp(path);
        testrun(fd >= 0);
        close(fd);

        char script[256] = {0};
        snprintf(script, sizeof(script), "sleep 30 & echo $! > %s; wait",
                 path);

        host_run_timeout_msec = 300;
        host_run_term_grace_msec = 300;

        const char *cmd[] = {"sh", "-c", script, NULL};
        bool result = ov_host_run(cmd, NULL);

        host_run_timeout_msec = timeout;
        host_run_term_grace_msec = grace;

        long child = 0;
        FILE *file = fopen(path, "r");
        testrun(file);
        int items = fscanf(file, "%ld", &child);
        fclose(file);
        unlink(path);

        testrun(1 == items);
        testrun(child > 1);

        // gone (collected by init, which MAY take a moment)
        bool gone = false;

        for (size_t i = 0; (i < 200) && !gone; i++) {

                errno = 0;
                gone = (-1 == kill((pid_t)child, 0)) && (ESRCH == errno);

                if (!gone) {
                        struct timespec nap = {.tv_nsec = 10 * 1000 * 1000};
                        nanosleep(&nap, NULL);
                }
        }

        if (!gone)
                kill((pid_t)child, SIGKILL);

        testrun(!result);
        testrun(gone);

        return testrun_log_success();
}

/*----------------------------------------------------------------------------*/

int check_sudo_does_not_prompt(void){

        const char *cmd[] = {"systemctl", "restart", "--", "x.service", NULL};

        const char **argv = host_sudo_argv(cmd);
        testrun(argv);
        testrun(0 == strcmp("/usr/bin/sudo", argv[0]));
        testrun(0 == strcmp("-n", argv[1]));
        testrun(0 == strcmp("--", argv[2]));

        for (size_t i = 0; i < 4; i++)
                testrun(argv[3 + i] == cmd[i]);

        testrun(NULL == argv[7]);
        free(argv);

        return testrun_log_success();
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST CLUSTER                                                    #CLUSTER
 *
 *      ------------------------------------------------------------------------
 */

int all_tests(void) {

        testrun_init();
        testrun_test(test_ov_host_is_safe_name);
        testrun_test(test_ov_host_is_safe_host);
        testrun_test(test_ov_host_is_safe_path);
        testrun_test(test_ov_host_run);
        testrun_test(test_ov_get_hostname);
        testrun_test(test_ov_get_interfaces);
        testrun_test(test_get_mac_for_interface);
        testrun_test(test_get_service_status);
        testrun_test(test_ov_get_services);
        testrun_test(test_services_of);
        testrun_test(test_is_safe_char_set);
        testrun_test(test_ov_host_is_safe_name_limits);
        testrun_test(test_ov_host_is_safe_host_limits);
        testrun_test(test_ov_host_is_safe_path_limits);
        testrun_test(test_ov_host_run_extended);
        testrun_test(test_ov_host_run_as_root);
        testrun_test(test_host_environment);
        testrun_test(test_host_resolve_binary);
        testrun_test(test_ov_host_run_interrupted);
        testrun_test(test_ov_host_run_sigchld_ignored);
        testrun_test(test_ov_host_run_limits);
        testrun_test(test_ov_host_services_without_systemd);
        testrun_test(test_ov_host_run_huge_file_limit);
        testrun_test(check_run_resets_sigpipe);
        testrun_test(check_run_timeout);
        testrun_test(check_run_timeout_without_permission);
        testrun_test(check_abandoned_commands_are_bounded);
        testrun_test(check_full_abandoned_list_makes_room);
        testrun_test(check_full_abandoned_list_forgets_collected_only);
        testrun_test(check_full_abandoned_list_waits_for_listed_only);
        testrun_test(check_waits_end_at_deadline);
        testrun_test(check_run_timeout_without_group);
        testrun_test(check_run_timeout_ends_process_group);
        testrun_test(check_sudo_does_not_prompt);
        testrun_test(test_host_restart_services_in);

        return testrun_counter;
}

/*
 *      ------------------------------------------------------------------------
 *
 *      TEST EXECUTION                                                  #EXEC
 *
 *      ------------------------------------------------------------------------
 */

testrun_run(all_tests);
