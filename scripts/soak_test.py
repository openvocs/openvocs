#!/usr/bin/env python3
#
#       ------------------------------------------------------------------------
#
#       Copyright 2026 German Aerospace Center DLR e.V. (GSOC)
#
#       Licensed under the Apache License, Version 2.0 (the "License");
#       you may not use this file except in compliance with the License.
#       You may obtain a copy of the License at
#
#               http://www.apache.org/licenses/LICENSE-2.0
#
#       Unless required by applicable law or agreed to in writing, software
#       distributed under the License is distributed on an "AS IS" BASIS,
#       WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#       See the License for the specific language governing permissions and
#       limitations under the License.
#
#       This file is part of the openvocs project. http://openvocs.org
#
#       ------------------------------------------------------------------------
#
#       Soak test: ov_cc, vocs, ICE proxy, voice detection, mixers, merge
#       service and two connected interconnects run for hours, while voice
#       clients come and go (login, audio, loops, talking, merging loops; some
#       of them are killed, some give a wrong password). Fails if
#
#       - a service ends, or does not end with exit code 0 by SIGTERM
#       - the memory (RSS) of a service grows by 2 % or more after the warm-up
#         (2 hours, or half of the time of a shorter run)
#       - a service has more file descriptors or threads than after the warm-up
#       - the logs or the log store get more bytes for a session than before
#       - more than 1 % of the sessions fail
#       - ov_cc_vocs refuses its directory of the sessions: they are not saved
#         then, and this is not tested
#       - no audio went through the merges or the interconnect (not checked
#         where multicast is not delivered, which is told)
#
#       A growth is the one between the median of the first and of the last
#       samples after the warm-up. A short run (30 minutes) finds a leak in what
#       each session does; for a release with long term support it runs 72 hours
#       (see SUPPORT.md).
#
#       scripts/ci.sh soak [MINUTES], or of a tree which is built:
#       scripts/soak_test.py [MINUTES]          default 30
#
#       The file descriptors of a service can be read by root only (the services
#       are not dumpable), in a container it needs the capability SYS_PTRACE (docker
#       --cap-add SYS_PTRACE): else they are not checked, which is told. With
#       OV_SOAK_FDS=1 (the jobs soak and soak-release) this is a failure, at once and
#       not after 72 hours.
#
#       ------------------------------------------------------------------------
"""See the header"""

import collections
import contextlib
import io
import os
import random
import re
import signal
import statistics
import sys
import tempfile
import threading
import time
import traceback

sys.dont_write_bytecode = True

import smoke_test  # noqa: E402
from e2e_test import (Client, Group, System, interconnected,  # noqa: E402
                      project)
from smoke_test import fail, log  # noqa: E402

smoke_test.TAG = "[SOAK   ] "

MIXERS = 8
CLIENTS = (("alice", "operator"), ("bob", "listener"), ("carol", "operator"),
           ("bob", "listener"), ("alice", "operator"))

WARM_UP_SECONDS = 2 * 3600
RSS_GROWTH = 0.02
LOG_GROWTH = 1.5
FAILED_SESSIONS = 0.01
# All clients have one address, which is locked for a while after 5 wrong
# passwords. They are forgotten 15 minutes after the last one, not one by one,
# and not by a login (ov_auth_throttle.h): one each 5 minutes locked it for
# longer each time. So more than 15 minutes
WRONG_PASSWORD_SECONDS = 1000
# a log of a service is counted and emptied then: 72 hours fill no disk
LOG_BYTES = 16 * 1024 * 1024


# what ov_cc_vocs logs if it neither saves nor loads the sessions
# (ov_event_session.c)
SESSIONS_REFUSED = re.compile(
    r"sessions: .*(neither saved nor loaded|cannot resolve|cannot open|"
    r"failed to create dir|changed after its check)")


class Load:
    """The clients, and what became of them"""

    def __init__(self, system, media_client, end):
        self.system = system
        self.media_client = media_client
        self.end = end
        self.lock = threading.Lock()
        self.count = collections.Counter()
        self.errors = collections.Counter()
        self.wrong_at = time.time() + 30

    def wrong_password_is_due(self):
        with self.lock:
            if time.time() < self.wrong_at:
                return False
            self.wrong_at = time.time() + WRONG_PASSWORD_SECONDS
            return True

    def add(self, what, error=None):
        with self.lock:
            self.count[what] += 1
            if error:
                self.errors[re.sub(r"[0-9a-f-]{8,}|\d+", "N", error)[:150]] += 1

    def wrong_password(self):
        # (a user of its own: one is locked after some of them as well)
        client = Client(self.system, "mallory", self.media_client)
        try:
            self.add("wrong password")
            if client.login("wrong"):
                fail("a login with a wrong password was accepted")
        finally:
            self.close(client)

    def close(self, client):
        client.close()
        with self.lock:
            Client.all.remove(client)
        try:
            os.unlink(self.system.path("media_%s_%i.log"
                                       % (client.user, client.number)))
        except OSError:
            pass

    def merge(self, client):
        """Every third one merges the loops, if they are not. Returns the id
        of the merge, None if there is none of this client"""
        if random.random() > 0.33:
            return None
        merge = (client.response("merge_loops", {
            "loops": ["loop_a", "loop_b"]}) or {}).get("id")
        if merge:
            self.add("merges")
            return merge
        # (one of a client which was gone before it ended it, or of another)
        for left in (client.response("loop_merges") or {}).get("merges", []):
            client.response("unmerge_loops", {"id": left["id"]})
        return None

    def session(self, user, role):
        client = Client(self.system, user, self.media_client)
        try:
            if not client.login(role=role):
                return "login refused"
            error = client.connect_media()
            if error:
                return error
            for loop in ("loop_a",) if "bob" == user else ("loop_a", "loop_b"):
                if client.response("client_switch_loop_state",
                                   {"loop": loop, "state": "recv"}) is None:
                    return "loop refused"
            if "bob" != user:
                client.response("client_switch_loop_state",
                                {"loop": "loop_a", "state": "send"})
                merge = self.merge(client)
                client.response("client_talking",
                                {"loop": "loop_a", "state": True})
                client.talk(1500)
                self.add("talks")
                time.sleep(1.5)
                client.response("client_talking",
                                {"loop": "loop_a", "state": False})
                if merge:
                    client.response("unmerge_loops", {"id": merge})
            time.sleep(random.uniform(0.2, 3))
            client.forget_events()
            if random.random() < 0.3:
                self.add("killed clients")
                client.media.process.kill()
            return None
        finally:
            self.close(client)

    def run(self, user, role):
        while time.time() < self.end:
            try:
                if self.wrong_password_is_due():
                    self.wrong_password()
                error = self.session(user, role)
            except Exception as problem:  # whatever it is: a failed session
                error = "%s: %s" % (type(problem).__name__, problem)
            self.add("sessions")
            if error:
                self.add("failed", error)
                time.sleep(1)
            time.sleep(random.uniform(0, 0.5))


class Logs:
    """What the services wrote, their files emptied now and then"""

    def __init__(self, system):
        self.system = system
        self.emptied = 0
        self.errors = collections.Counter()
        self.refused = 0  # see refused_sessions, in what was emptied

    def count(self, empty_all=False):
        total = 0
        for name in os.listdir(self.system.work):
            path = self.system.path(name)
            if not name.endswith(".log") or name.startswith("media_"):
                continue
            size = os.path.getsize(path)
            if empty_all or size > LOG_BYTES:
                with open(path, errors="replace") as f:
                    for line in f:
                        if "vocs.log" == name and SESSIONS_REFUSED.search(line):
                            self.refused += 1
                        if "[error]" in line or "[critical]" in line:
                            text = re.sub(r"[0-9a-f-]{8,}|\d+", "N",
                                          line.split("] - ")[-1].strip())
                            self.errors[name[:-4] + ": " + text[:150]] += 1
                # (each service appends: it goes on at the start)
                os.truncate(path, 0)
                self.emptied += size
                size = 0
            total += size
        return total + self.emptied


    def refused_sessions(self):
        """How often ov_cc_vocs refused its directory of the sessions, in the
        log as it is now and in what was emptied"""
        return self.refused + len(
            SESSIONS_REFUSED.findall(self.system.log("vocs")))


class Audio:
    """What arrives at the groups of the loops nobody talks in: loop_b by the
    merges, loop_c by the interconnect. Talked is in loop_a only"""

    def __init__(self, loops):
        self.groups = {}
        self.count = collections.Counter()
        if smoke_test.multicast_is_delivered():
            self.groups = {"the merges": Group(loops["loop_b"]),
                           "the interconnect": Group(loops["loop_c"])}

    def read(self):
        for name, group in self.groups.items():
            self.count[name] += group.packets()[0]

    def judge(self):
        self.read()
        if not self.groups:
            text = ("audio of the merges and the interconnect: NOT CHECKED, "
                    "multicast is not delivered at this host")
            if "1" == os.environ.get("OV_E2E_MULTICAST", ""):
                fail("OV_E2E_MULTICAST=1, but " + text)
            else:
                log(text)
        for name, group in self.groups.items():
            text = "%i packets came through %s" % (self.count[name], name)
            log(text) if self.count[name] else fail(text)
            group.close()


def size_of(top):
    total = 0
    for root, _, files in os.walk(top):
        for name in files:
            try:
                total += os.lstat(os.path.join(root, name)).st_size
            except OSError:
                pass
    return total


def usage(pid):
    """RSS in kB, threads, file descriptors (None: not to be read)"""
    values = {}
    with open("/proc/%i/status" % pid) as f:
        for line in f:
            key, _, value = line.partition(":")
            if key in ("VmRSS", "Threads"):
                values[key] = int(value.split()[0])
    try:
        fds = len(os.listdir("/proc/%i/fd" % pid))
    except PermissionError:
        fds = None
    return values["VmRSS"], values["Threads"], fds


def fds_not_read(which):
    """The file descriptors of these services cannot be read. Returns whether
    the test goes on without them"""
    text = ("file descriptors: NOT CHECKED, only root can read them (in a "
            "container: with SYS_PTRACE): " + ", ".join(which))
    if "1" == os.environ.get("OV_SOAK_FDS", ""):
        fail("OV_SOAK_FDS=1, but " + text)
        return False
    log(text)
    return True


def growth(samples, value):
    """The median of the first and of the last tenth of the samples"""
    count = max(3, len(samples) // 10)
    return (statistics.median(value(s) for s in samples[:count]),
            statistics.median(value(s) for s in samples[-count:]))


def judge(samples, keys):
    """samples: after the warm-up"""

    if len(samples) < 6:
        fail("only %i samples after the warm-up: run it longer" % len(samples))
        return

    no_fds = []
    for key in keys:
        first, last = growth(samples, lambda s: s["usage"][key][0])
        text = "%s: RSS %i kB -> %i kB (%+.2f %%)" % (
            key, first, last, 100.0 * (last - first) / first)
        if last >= first * (1 + RSS_GROWTH):
            fail(text)
        else:
            log(text)

        first, last = growth(samples, lambda s: s["usage"][key][1])
        if last > first:
            fail("%s: %i -> %i threads" % (key, first, last))

        if any(s["usage"][key][2] is None for s in samples):
            no_fds.append(key)
            continue
        # (those of the clients there right now come and go: the least ones)
        half = len(samples) // 2
        first = min(s["usage"][key][2] for s in samples[:half])
        last = min(s["usage"][key][2] for s in samples[half:])
        text = "%s: %i -> %i file descriptors" % (key, first, last)
        if last > first + 2:
            fail(text)
        else:
            log(text)

    if no_fds:
        fds_not_read(no_fds)

    middle = samples[len(samples) // 2]
    for what in ("logs", "store"):
        rates = []
        for a, b in ((samples[0], middle), (middle, samples[-1])):
            rates.append((b[what] - a[what])
                         / max(1, b["sessions"] - a["sessions"]))
        text = "%s: %i -> %i bytes for a session" % (
            what, rates[0], rates[1])
        if rates[1] > max(1024, rates[0] * LOG_GROWTH):
            fail(text)
        else:
            log(text)


def run(system, media_client, minutes, loops):

    keys = ["cc", "vocs", "proxy", "vad", "merge", "interconnect_server",
            "interconnect_client"] + ["mixer_%i" % i for i in range(MIXERS)]
    for key in keys:
        if not system.start(key):
            return
    if not system.expect_log("vocs", re.compile(r"mixer \S+ ready at socket"),
                             "ov_cc_vocs: %i mixers are ready" % MIXERS,
                             count=MIXERS, seconds=30):
        return
    if not system.expect_log("vocs", "merge service registered",
                             "ov_cc_vocs: the merge service is registered"):
        return
    if not interconnected(system):
        return
    no_fds = [k for k in keys if usage(system.processes[k].pid)[2] is None]
    if no_fds and not fds_not_read(no_fds):
        return

    begin = time.time()
    seconds = minutes * 60
    warm_up = min(WARM_UP_SECONDS, seconds / 2)
    # at least 60 samples after the warm-up, one a minute at most
    interval = max(1.0, min(60.0, (seconds - warm_up) / 60))
    load = Load(system, media_client, begin + seconds)
    logs = Logs(system)
    audio = Audio(loops)
    store = system.path("cc", "state", "log")

    threads = [threading.Thread(target=load.run, args=client, daemon=True)
               for client in CLIENTS]
    for thread in threads:
        thread.start()

    samples = []
    told = 0
    while time.time() < begin + seconds:
        time.sleep(interval)
        for key in keys:
            if not system.running(key):
                fail("%s ended after %.1f minutes"
                     % (key, (time.time() - begin) / 60))
                load.end = 0
                return
        audio.read()
        refused = logs.refused_sessions()
        if refused:
            fail("ov_cc_vocs refuses its directory of the sessions, %i times"
                 % refused)
            load.end = 0
            return
        sample = {"time": time.time() - begin,
                  "usage": {k: usage(system.processes[k].pid) for k in keys},
                  "logs": logs.count(), "store": size_of(store),
                  "sessions": load.count["sessions"]}
        if sample["time"] >= warm_up:
            samples.append(sample)
        if sample["time"] >= told:
            told += max(60, seconds / 100)
            log("%6.1f min, %i sessions, %i failed, logs %i kB, store %i kB, "
                "RSS/threads/fds: %s" % (
                    sample["time"] / 60, sample["sessions"],
                    load.count["failed"], sample["logs"] // 1024,
                    sample["store"] // 1024, " ".join(
                        "%s=%s" % (k, "/".join(
                            "-" if v is None else str(v)
                            for v in sample["usage"][k]))
                        for k in keys[:9])))

    for thread in threads:
        thread.join(60)
        if thread.is_alive():
            fail("a client hangs")

    log("clients: %s" % ", ".join(
        "%i %s" % (n, k) for k, n in sorted(load.count.items())))
    for text, n in load.errors.most_common(10):
        log("failed session, %i times: %s" % (n, text))
    if load.count["failed"] > load.count["sessions"] * FAILED_SESSIONS:
        fail("%i of %i sessions failed"
             % (load.count["failed"], load.count["sessions"]))
    if load.count["sessions"] < minutes:
        fail("only %i sessions" % load.count["sessions"])

    judge(samples, keys)
    audio.judge()

    for key in sorted(system.processes, reverse=True):
        system.stop(key)
    refused = logs.refused_sessions()
    if refused:
        fail("ov_cc_vocs refuses its directory of the sessions, %i times"
             % refused)
    if not smoke_test.failures:
        logs.count(empty_all=True)
        for text, n in logs.errors.most_common(20):
            log("logged as error, %i times: %s" % (n, text))


def self_test():
    """What judge() lets pass, and what not (run by scripts/ci.sh lint)"""

    def judged(rss=0, threads=0, fds=0, logs=0):
        """How many findings: each value is what the service has more at the
        end of 100 samples, logs the bytes more for each session. fds None:
        they cannot be read"""
        samples = []
        total = 0
        for i in range(100):
            total += 10 * (1000 + (logs if i >= 50 else 0))
            samples.append({
                "usage": {"cc": (100000 + rss * i // 99 + 50 * (i % 3),
                                 31 + (threads if i >= 50 else 0),
                                 None if fds is None else
                                 40 + (fds if i >= 50 else 0) + i % 7)},
                "logs": total, "store": 10 * 1000 * i, "sessions": 10 * i})
        del smoke_test.failures[:]
        judge(samples, ["cc"])
        return len(smoke_test.failures)

    wrong = [text for text, found, expected in (
        ("nothing grows", judged(), 0),
        ("1 % more memory", judged(rss=1000), 0),
        ("3 % more memory", judged(rss=3000), 1),
        ("a thread more", judged(threads=1), 1),
        ("5 file descriptors more", judged(fds=5), 1),
        ("logs of twice the size", judged(logs=1000), 1),
    ) if found != expected]

    before = os.environ.pop("OV_SOAK_FDS", None)
    for value, expected in ((None, 0), ("0", 0), ("1", 1)):
        if value is not None:
            os.environ["OV_SOAK_FDS"] = value
        if expected != judged(fds=None):
            wrong.append("file descriptors not checked, OV_SOAK_FDS=%s" % value)
        if fds_not_read(["cc"]) != (0 == expected):
            wrong.append("no file descriptors at the start, OV_SOAK_FDS=%s"
                         % value)
    os.environ.pop("OV_SOAK_FDS", None)
    if before is not None:
        os.environ["OV_SOAK_FDS"] = before

    audio = Audio.__new__(Audio)
    audio.groups = {}
    before = os.environ.pop("OV_E2E_MULTICAST", None)
    for value, expected in ((None, 0), ("0", 0), ("1", 1)):
        if value is not None:
            os.environ["OV_E2E_MULTICAST"] = value
        del smoke_test.failures[:]
        with contextlib.redirect_stdout(io.StringIO()):
            audio.judge()
        if expected != len(smoke_test.failures):
            wrong.append("audio not checked, OV_E2E_MULTICAST=%s" % value)
    os.environ.pop("OV_E2E_MULTICAST", None)
    if before is not None:
        os.environ["OV_E2E_MULTICAST"] = before

    before = os.umask(0o002)
    smoke_test.files_of_the_user_only()
    with tempfile.TemporaryDirectory() as top:
        System.write(None, os.path.join(top, "a", "b", "file"), "")
        for path in ("a", os.path.join("a", "b")):
            if os.stat(os.path.join(top, path)).st_mode & 0o022:
                wrong.append("umask 002: others may write %s" % path)
    os.umask(before)

    for text, expected in (
            ("sessions: /x is not a directory of this user only (mode 700) - "
             "sessions are neither saved nor loaded", True),
            ("sessions: /tmp within the path of /x may be changed by others - "
             "sessions are neither saved nor loaded", True),
            ("sessions: cannot resolve /x", True),
            ("sessions of a user deleted, but not saved: tried again", False),
    ):
        if expected != bool(SESSIONS_REFUSED.search(text)):
            wrong.append(text)
    del smoke_test.failures[:]
    print("[TEST   ] %s" % ("FAIL: soak_test.py: " + ", ".join(wrong) if wrong
                            else "PASS: soak_test.py: what is a growth, "
                            "which directories are refused, "
                            "what has to be checked"))
    return 1 if wrong else 0


def main():

    if "--self-test" == sys.argv[-1]:
        return self_test()

    minutes = float(sys.argv[1]) if len(sys.argv) > 1 else 30.0

    if not os.path.isdir("/proc/self/fd"):
        print(smoke_test.TAG + "only on Linux: reads /proc")
        return 1

    def ended(signum, frame):
        raise KeyboardInterrupt()

    signal.signal(signal.SIGTERM, ended)
    smoke_test.files_of_the_user_only()

    media_client = smoke_test.build_helper(
        "ov_e2e_media_client.c",
        ["ov_ice", "ov_sdp", "ov_net", "ov_base", "ov_log"],
        ["opus", "openssl", "libsrtp2"])

    system = System("soak")
    try:
        if not media_client or not system.preload:
            return 1
        data = project(system)
        data["users"]["mallory"] = system.user("mallory", "of mallory")
        system.add_project(data)
        system.add_interconnects("loop1", data["loops"]["loop_a"],
                                 data["loops"]["loop_c"])
        run(system, media_client, minutes, data["loops"])
    except KeyboardInterrupt:
        fail("interrupted")
    except Exception as error:  # whatever went wrong is a failure
        fail("%s: %s" % (type(error).__name__, error))
        traceback.print_exc()
    finally:
        for client in list(Client.all):
            client.close()
        if smoke_test.failures:
            system.print_logs()
        system.close()

    if smoke_test.failures:
        print(smoke_test.TAG + "%i failed:" % len(smoke_test.failures))
        for text in smoke_test.failures:
            print("          " + text[:300])
        return 1
    print(smoke_test.TAG + "passed: %g minutes" % minutes)
    return 0


if __name__ == "__main__":
    sys.exit(main())
