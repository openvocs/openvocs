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
#       The services as they are built, working together for voice clients:
#       ov_cc, ov_cc_vocs, ov_cc_ice_proxy, ov_cc_vad, ov_cc_merge, three
#       ov_cc_mixer and two ov_cc_interconnect at this host, within a
#       temporary directory and on free ports (class System of
#       smoke_test.py), with a DB of a project, its users, roles and loops.
#
#       The test is the clients. Each one is a websocket to /api of
#       ov_cc_vocs (TLS), and for its audio test/e2e/ov_e2e_media_client.c,
#       which does what a browser does with the offer of the ICE proxy: ICE,
#       DTLS, SRTP, Opus. Nothing of this is mocked.
#
#       1  Start: all services register at ov_cc and at the vocs
#       2  Signaling: login, roles, authorize, loops of the role, what is
#          refused (wrong password, role of another user, loop before media)
#       3  Media: offer, answer, candidates, media_ready for each client
#       4  Loops: recv and send, volume, push to talk, the broadcasts the
#          other clients get, a loop without permission, send with the
#          permission to listen only, leaving
#       5  Audio: who talks is sent to the multicast group of the loop
#          only, the voice detection tells all clients of the loop, who
#          listens hears it (the mix of its mixer), nobody hears himself,
#          who left the loop hears nothing
#       6  Merge: who may talk in two loops merges them, who may not is
#          refused. All clients are told, one hears in his loop who talks in
#          the other one. ov_cc_merge is gone, and back. A client without
#          any permission for one of the loops ends the merge
#       7  ov_cc is gone: the clients go on, a new one logs in, gets media
#          and hears the loop. ov_cc is back: all services register again,
#          the connections of the clients are kept
#       8  A mixer is gone (SIGKILL): its user is disconnected, the others
#          are told and go on. Without a free mixer media is refused. The
#          mixer is started again: the user logs in with the session, and
#          hears the loop again
#       9  The ICE proxy is gone (SIGKILL): all clients with media are
#          disconnected, media is refused. Started again: a client gets
#          media and joins a loop
#       10 Interconnect: a server and a client with the example
#          configurations. The group of loop_a at the server and the one of
#          loop_c at the client are one loop: who talks in one of them is
#          heard in the other one, in both directions, and not by himself.
#          The client is gone (SIGKILL), and back
#       11 SIGTERM ends each service with exit code 0
#
#       The checks of 5 which need multicast (and the audio of 6 to 10) are
#       skipped, each with a line [SKIPPED], where datagrams sent to a
#       multicast group do not arrive (some containers). Everything else
#       is checked there as well. With OV_E2E_MULTICAST=1 the test fails
#       there instead, and with any check which is skipped.
#       OV_E2E_MULTICAST=0 skips them anywhere.
#
#       With services of another release (scripts/ci.sh mixed) the client of
#       10 is the one of that release if the mixers are. The interconnect of
#       4.7.0 sends to the groups from its socket "internal": this has the
#       address of the network interface then, not 127.0.0.1 as in the
#       example. This is told.
#
#       OV_TEST_KEEP=1 keeps the directory with the configs and the logs.
#
#       All processes are ended and the directory is removed in any case,
#       the logs of the services are printed if something failed. The test
#       fails after TIMEOUT_SECONDS at the latest.
#
#       Usage: scripts/e2e_test.py   (after a build, from anywhere)
#              scripts/ci.sh e2e     (builds first)
#
#       ------------------------------------------------------------------------

import os
import queue
import re
import signal
import socket
import struct
import subprocess
import sys
import threading
import time

# smoke_test.py is a script as well: no __pycache__ next to it
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import smoke_test  # noqa: E402
from smoke_test import CERTIFICATES, System, Websocket, fail, log  # noqa: E402

smoke_test.TAG = "[E2E    ] "

TIMEOUT_SECONDS = 420

# of the audio of a client, in dBFS: the tone of another client is about
# -24 (level of the mixer -18, volume of the loop 50), no talker about -70
LOUD_DBFS = -45.0
QUIET_DBFS = -60.0

PROJECT = "e2e"
PASSWORDS = {"alice": "password of alice", "bob": "password of bob",
             "carol": "password of carol", "dave": "password of dave"}

skipped = []


def skip(text):
    if "1" == os.environ.get("OV_E2E_MULTICAST", ""):
        smoke_test.fail("OV_E2E_MULTICAST=1, but this is skipped: " + text)
        return
    skipped.append(text)
    print("[SKIPPED] " + text, flush=True)


def check(condition, text, detail=None):
    """One assertion of the test"""
    if condition:
        log(text)
        return True
    fail(text if detail is None else "%s: %s" % (text, detail))
    return False


def udp_port():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def project(system):
    """The DB of the test: alice and carol talk in loop_a and loop_b, bob
    listens to loop_a only, nobody of them has loop_c. dave has loop_c only"""

    def loop(name, group, roles):
        return {"id": name,
                "multicast": {"host": group, "port": udp_port()},
                "roles": roles}

    return {
        "id": PROJECT,
        "domain": "localhost",
        "loops": {
            "loop_a": loop("loop_a", "239.255.42.1",
                           {"operator": True, "listener": False}),
            "loop_b": loop("loop_b", "239.255.42.2", {"operator": True}),
            "loop_c": loop("loop_c", "239.255.42.3", {"other": True}),
        },
        "roles": {
            "operator": {"id": "operator",
                         "users": {"alice": None, "carol": None}},
            "listener": {"id": "listener", "users": {"bob": None}},
            "other": {"id": "other", "users": {"dave": None}},
        },
        "users": {user: system.user(user, password)
                  for user, password in PASSWORDS.items()},
    }


# ------------------------------------------------------------------------------


class Media:
    """test/e2e/ov_e2e_media_client.c as a process: commands to its stdin,
    its answers (lines which start with "@ ") from its stdout"""

    def __init__(self, binary, logfile):
        self.lines = queue.Queue()
        self.kept = []
        self.err = open(logfile, "a")
        self.process = subprocess.Popen(
            [binary, os.path.join(CERTIFICATES, "openvocs.test.crt"),
             os.path.join(CERTIFICATES, "openvocs.test.key")],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.err,
            env=smoke_test.environment())
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for line in self.process.stdout:
            line = line.decode(errors="replace").rstrip("\r\n")
            if line.startswith("@ "):
                self.lines.put(line[2:])

    def command(self, text):
        try:
            self.process.stdin.write((text + "\n").encode())
            self.process.stdin.flush()
        except OSError:
            pass

    def next(self, seconds=0.0):
        """The next answer, None if there is none within the time"""
        if self.kept:
            return self.kept.pop(0)
        try:
            return self.lines.get(timeout=seconds) if seconds > 0 \
                else self.lines.get_nowait()
        except queue.Empty:
            return None

    def expect(self, start, seconds=5.0):
        """The next answer which starts with start, the others are kept"""
        other = []
        end = time.time() + seconds
        found = None
        while found is None:
            line = self.next(max(0.01, end - time.time()))
            if line is None:
                if time.time() >= end:
                    break
            elif line.startswith(start):
                found = line
            else:
                other.append(line)
        self.kept = other + self.kept
        return found

    def heard(self, seconds):
        """(packets, dBFS) of what is received within the next seconds"""
        self.command("report")
        self.expect("heard ")
        time.sleep(seconds)
        self.command("report")
        line = self.expect("heard ")
        if not line:
            return 0, -100.0
        _, packets, dbfs = line.split()
        return int(packets), float(dbfs)

    def close(self):
        if self.process.poll() is None:
            self.command("quit")
            try:
                self.process.stdin.close()
            except OSError:
                pass
            try:
                self.process.wait(5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        self.err.close()


class Client:
    """A voice client: the websocket of the API, and its audio"""

    count = 0
    all = []

    def __init__(self, system, user, media_client, client=None):
        Client.count += 1
        Client.all.append(self)
        self.system = system
        self.user = user
        # the id of the client ("client" of each event): a session belongs
        # to it
        self.id = client or "%s-%i" % (user, Client.count)
        self.number = Client.count
        self.media_client = media_client
        self.media = None
        self.session = None
        self.requests = 0
        self.events = []
        self.candidates = []
        self.ws = Websocket(system.ports["web"], "localhost", "/api")

    # --- signaling

    def _event(self, message):
        """A message of the server which is no answer"""
        name = message.get("event")
        if "candidate" == name:
            self.candidates.append(
                "candidate " + message["parameter"]["candidate"])
        elif "end_of_candidates" == name:
            self.candidates.append("end_of_candidates")
        self.events.append(message)

    def request(self, event, parameter=None, seconds=10):
        """Sends the event, returns its answer"""
        self.requests += 1
        uuid = "%s-%i-request-%i" % (self.id, self.number, self.requests)
        self.ws.send({"event": event, "uuid": uuid, "client": self.id,
                      "parameter": parameter or {}})
        end = time.time() + seconds
        while True:
            message = self.ws.receive(max(0.01, end - time.time()))
            if uuid == message.get("uuid"):
                return message
            self._event(message)

    def error(self, event, parameter=None):
        """The error code of the answer, 0 if there is none"""
        answer = self.request(event, parameter)
        return answer.get("error", {}).get("code", 0)

    def response(self, event, parameter=None):
        """The response, None if the event was refused"""
        answer = self.request(event, parameter)
        return None if "error" in answer else answer.get("response", {})

    def event(self, name, seconds=5, kind=None, **parameter):
        """The first event of the server with this name, type (kind) and
        these parameters, None if there is none within the time. It is
        taken out of the events received."""
        end = time.time() + seconds
        while True:
            for message in self.events:
                has = message.get("parameter", {})
                if name == message.get("event") and \
                        (kind is None or kind == message.get("type")) and \
                        all(has.get(k) == v for k, v in parameter.items()):
                    self.events.remove(message)
                    return message
            left = end - time.time()
            if left <= 0:
                return None
            try:
                self._event(self.ws.receive(left))
            except TimeoutError:
                return None
            except RuntimeError:
                return None

    def forget_events(self):
        """Drops what was received up to now"""
        try:
            while True:
                self._event(self.ws.receive(0.05))
        except (TimeoutError, RuntimeError):
            pass
        self.events = []

    def login(self, password=None, role=None):
        answer = self.request("login", {
            "user": self.user,
            "password": password or PASSWORDS[self.user]})
        self.session = answer.get("response", {}).get("session")
        if "error" in answer or not self.session:
            return False
        if role:
            return 0 == self.error("authorize", {"role": role})
        return True

    # --- audio

    def connect_media(self, seconds=15):
        """media up to media_ready. Returns None, or what failed"""

        if self.media:
            self.media.close()
        self.candidates = []
        self.media = Media(self.media_client,
                           self.system.path("media_%s_%i.log"
                                            % (self.user, self.number)))

        answer = self.request("media", {"type": "request"})
        if "error" in answer:
            return "media (request): %r" % answer["error"]
        if "offer" != answer["response"].get("type"):
            return "no offer: %r" % answer["response"]

        self.media.command("offer " + answer["response"]["sdp"].encode().hex())
        line = self.media.expect("answer ")
        if not line:
            return "no answer of the media client: %r" % self.media.next()

        code = self.error("media", {
            "type": "answer", "sdp": bytes.fromhex(line.split()[1]).decode()})
        if code:
            return "media (answer): error %i" % code

        end = time.time() + seconds
        completed = False
        ready = False

        while not (completed and ready):

            if time.time() >= end:
                return "ICE and DTLS completed: %s, media_ready: %s" \
                       % (completed, ready)

            # candidates of the proxy
            while self.candidates:
                self.media.command(self.candidates.pop(0))

            # candidates and state of the client
            line = self.media.next()
            while line:
                if line.startswith("candidate "):
                    _, ufrag, candidate = line.split(" ", 2)
                    code = self.error("candidate", {
                        "candidate": candidate, "sdpMLineIndex": 0,
                        "sdpMid": "0", "ufrag": ufrag})
                    if code:
                        return "candidate: error %i" % code
                elif "end_of_candidates" == line:
                    code = self.error("end_of_candidates")
                    if code:
                        return "end_of_candidates: error %i" % code
                elif "state completed" == line:
                    completed = True
                elif line.startswith(("state ", "error ")):
                    return "media client: " + line
                line = self.media.next()

            if self.event("media_ready", 0.05, kind="unicast"):
                ready = True

        return None

    def talk(self, milliseconds):
        self.media.command("talk %i" % milliseconds)

    def close(self):
        if self.media:
            self.media.close()
            self.media = None
        self.ws.close()


# ------------------------------------------------------------------------------


class Group:
    """Listens to the multicast group of a loop, as a recorder does"""

    def __init__(self, loop):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        if hasattr(socket, "SO_REUSEPORT"):
            self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
        self.sock.bind(("", loop["multicast"]["port"]))
        self.sock.setsockopt(
            socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
            socket.inet_aton(loop["multicast"]["host"])
            + socket.inet_aton("0.0.0.0"))
        self.sock.setblocking(False)

    def packets(self):
        """(RTP packets received since the last call, their SSRCs)"""
        count = 0
        sources = set()
        while True:
            try:
                data = self.sock.recv(2048)
            except OSError:
                break
            if len(data) >= 12 and 2 == data[0] >> 6:
                count += 1
                sources.add(struct.unpack("!I", data[8:12])[0])
        return count, sources

    def close(self):
        self.sock.close()


def mixer_of(system, user):
    """The process ("mixer", "mixer_2" ..) which is the mixer of the last
    media session of the user, None if it is not found"""
    log_vocs = system.log("vocs")
    sessions = re.findall(
        r"client %s at \d+ uses ICE proxy \S+ with session (\S+)" % user,
        log_vocs)
    if not sessions:
        return None
    mixers = re.findall(
        r"mixer (\S+) at socket \d+ acquired for session %s"
        % re.escape(sessions[-1]), log_vocs)
    if not mixers:
        return None
    for key in system.processes:
        if key.startswith("mixer") and \
                ("Mixer %s connected" % mixers[-1]) in system.log(key):
            return key
    return None


def hears(listener, talker, text, loud=True):
    """talker sends its tone: listener hears it (or not, with loud False)"""
    talker.talk(1500)
    time.sleep(0.4)
    packets, dbfs = listener.media.heard(0.8)
    talker.media.expect("talked ", 5)
    if loud:
        return check(packets > 0 and dbfs > LOUD_DBFS, text,
                     "%i packets, %.1f dBFS" % (packets, dbfs))
    return check(packets > 0 and dbfs < QUIET_DBFS, text,
                 "%i packets, %.1f dBFS" % (packets, dbfs))


# ------------------------------------------------------------------------------


def start(system):
    """1: all services, registered at ov_cc and at the vocs"""

    for key in ("cc", "vocs", "proxy", "mixer", "mixer_2", "mixer_3", "vad",
                "merge"):
        if not system.start(key):
            return False

    ok = True
    for kind, count in (("vocs", 1), ("ice_proxy", 1), ("vad", 1),
                        ("merge", 1), ("mixer", 3)):
        ok &= system.expect_log(
            "cc", "Daemon type %s name %s registered" % (kind, system.name),
            "ov_cc: %i %s registered" % (count, kind), count=count,
            seconds=20)

    ok &= system.expect_log(
        "vocs", "users, roles and loops of the control in use",
        "ov_cc_vocs: has the users, roles and loops of ov_cc")
    ok &= system.expect_log(
        "vocs", re.compile(r"ICE proxy \S+ registered at socket"),
        "ov_cc_vocs: the ICE proxy is registered")
    ok &= system.expect_log(
        "vocs", re.compile(r"mixer \S+ ready at socket"),
        "ov_cc_vocs: 3 mixers are ready", count=3)
    ok &= system.expect_log(
        "vocs", "voice detection registered",
        "ov_cc_vocs: the voice detection is registered")
    ok &= system.expect_log(
        "vocs", "merge service registered",
        "ov_cc_vocs: the merge service is registered")

    return ok


def signaling(system, media_client):
    """2: login, roles, authorize, loops of the role"""

    stranger = Client(system, "alice", media_client)
    check(not stranger.login("not the password"),
          "login with a wrong password is refused")
    check(5000 == stranger.error("db_get_user_roles"),
          "before the login an event is answered with error 5000")
    stranger.close()

    alice = Client(system, "alice", media_client)
    check(alice.login() and alice.session,
          "alice logs in and gets a session")

    roles = (alice.response("db_get_user_roles") or {}).get("roles", {})
    check(["operator"] == sorted(roles), "alice has the role operator only",
          roles)

    check(5000 == alice.error("authorize", {"role": "listener"}),
          "the role of another user is refused (5000)")
    check(5000 == alice.error("db_get_role_loops"),
          "no loops without a role (5000)")
    check({"id": "operator"} == alice.response(
        "authorize", {"role": "operator"}), "alice is authorized as operator")

    loops = (alice.response("db_get_role_loops") or {}).get("loops", {})
    check(["loop_a", "loop_b"] == sorted(loops)
          and all("send" == l.get("permission") for l in loops.values()),
          "the operator may talk in loop_a and loop_b, and does not see "
          "loop_c", loops)

    check(2002 == alice.error("client_switch_loop_state",
                              {"loop": "loop_a", "state": "recv"}),
          "no loop is joined before media is ready (2002)")

    bob = Client(system, "bob", media_client)
    check(bob.login(role="listener"), "bob logs in as listener")

    bob_loops = (bob.response("db_get_role_loops") or {}).get("loops", {})
    check(["loop_a"] == sorted(bob_loops)
          and "recv" == bob_loops.get("loop_a", {}).get("permission"),
          "the listener may listen to loop_a, and sees no other loop",
          bob_loops)

    return alice, bob, loops


def connect(client):
    """media of one client, what failed is part of the failure"""
    failed = client.connect_media()
    return check(not failed, "%s: ICE, DTLS and SRTP with the ICE proxy, "
                 "a mixer is acquired, media_ready" % client.user, failed)


def loops(alice, bob):
    """4: recv, send, volume, push to talk, broadcasts, permissions"""

    answer = bob.response("client_switch_loop_state",
                          {"loop": "loop_a", "state": "recv"}) or {}
    check("recv" == answer.get("state")
          and ["bob"] == [p.get("user") for p in answer.get("participants",
                                                            [])],
          "bob listens to loop_a, and is its only participant", answer)

    answer = alice.response("client_switch_loop_state",
                            {"loop": "loop_a", "state": "recv"}) or {}
    check("recv" == answer.get("state")
          and ["alice", "bob"] == sorted(
              p.get("user") for p in answer.get("participants", [])),
          "alice listens to loop_a, participants are alice and bob", answer)

    told = bob.event("client_switch_loop_state", kind="loop_broadcast",
                     loop="loop_a", user="alice", state="recv")
    check(told and "operator" == told["parameter"].get("role")
          and alice.id == told["parameter"].get("client"),
          "bob is told that alice joined loop_a (loop_broadcast)", told)

    answer = alice.response("client_switch_loop_state",
                            {"loop": "loop_a", "state": "send"}) or {}
    check("send" == answer.get("state"), "alice talks in loop_a", answer)
    check(alice.event("client_switch_loop_state", kind="user_broadcast",
                      loop="loop_a", user="alice", state="send"),
          "the connections of alice are told the new state "
          "(user_broadcast)")

    state = ((alice.response("db_get_role_loops") or {}).get("loops", {})
             .get("loop_a", {}).get("state"))
    check("send" == state, "the state of the loop is kept for the user",
          state)

    check(5004 == bob.error("client_switch_loop_state",
                            {"loop": "loop_a", "state": "send"}),
          "bob may listen only: talking in loop_a is refused (5004)")
    check(5004 == bob.error("client_switch_loop_state",
                            {"loop": "loop_b", "state": "recv"}),
          "bob has no permission for loop_b: refused (5004)")
    check(5004 == alice.error("client_switch_loop_state",
                              {"loop": "loop_c", "state": "recv"}),
          "alice has no permission for loop_c: refused (5004)")
    check(1008 == alice.error("client_switch_loop_state",
                              {"loop": "loop_a", "state": "shout"}),
          "an unknown state is refused (1008)")

    check(alice.response("client_switch_loop_volume",
                         {"loop": "loop_a", "volume": 50}) is not None,
          "alice sets the volume of loop_a")
    check(1008 == alice.error("client_switch_loop_volume",
                              {"loop": "loop_a", "volume": 101}),
          "a volume above 100 is refused (1008)")

    check(alice.response("client_talking",
                         {"loop": "loop_a", "state": True}) is not None,
          "alice presses the button to talk")
    check(bob.event("client_talking", kind="loop_broadcast", loop="loop_a",
                    user="alice", state=True),
          "bob is told that alice talks (client_talking)")
    alice.request("client_talking", {"loop": "loop_a", "state": False})
    check(bob.event("client_talking", kind="loop_broadcast", loop="loop_a",
                    user="alice", state=False),
          "bob is told that alice stopped to")
    check(5004 == bob.error("client_talking",
                            {"loop": "loop_a", "state": True}),
          "push to talk of who only listens is refused (5004)")


def audio(alice, bob, all_loops, multicast):
    """5: multicast group, voice detection, the mix"""

    if not multicast:
        skip("the RTP of who talks arrives at the multicast group of the "
             "loop: no multicast at this host")
        skip("the voice detection tells the clients of the loop: no "
             "multicast at this host")
        skip("who listens hears who talks, nobody hears himself: no "
             "multicast at this host")
        skip("who left a loop does not hear it any more: no multicast at "
             "this host")

        # the mixer sends the mix with or without talkers
        packets, _ = bob.media.heard(0.5)
        check(packets > 10, "bob gets RTP of its mixer through the proxy",
              "%i packets" % packets)
        return

    group_a = Group(all_loops["loop_a"])
    group_b = Group(all_loops["loop_b"])

    try:
        alice.forget_events()
        bob.forget_events()

        packets, dbfs = bob.media.heard(0.5)
        check(packets > 10 and dbfs < QUIET_DBFS,
              "nobody talks: bob gets the mix of its mixer, and it is "
              "silent", "%i packets, %.1f dBFS" % (packets, dbfs))
        group_a.packets()
        group_b.packets()

        alice.talk(3000)

        check(bob.event("vad", kind="loop_broadcast", loop="loop_a",
                        on=True),
              "alice talks: the voice detection tells bob (vad on)")
        check(alice.event("vad", kind="loop_broadcast", loop="loop_a",
                          on=True),
              "and alice")

        packets, dbfs = bob.media.heard(1.0)
        check(packets > 10 and dbfs > LOUD_DBFS,
              "bob hears alice: proxy, multicast group, mixer of bob, "
              "proxy", "%i packets, %.1f dBFS" % (packets, dbfs))

        packets, dbfs = alice.media.heard(0.5)
        check(packets > 10 and dbfs < QUIET_DBFS,
              "alice does not hear herself",
              "%i packets, %.1f dBFS" % (packets, dbfs))

        sent = alice.media.expect("talked ", 5)
        check(sent and 150 == int(sent.split()[1]),
              "alice sent 3 seconds of Opus as SRTP", sent)

        packets, sources = group_a.packets()
        check(packets >= 140 and 1 == len(sources),
              "the ICE proxy sent it as RTP to the group of loop_a, with "
              "one SSRC", "%i packets, SSRC %s" % (packets, sorted(sources)))
        packets, _ = group_b.packets()
        check(0 == packets, "and nothing to the group of loop_b",
              "%i packets" % packets)

        check(bob.event("vad", kind="loop_broadcast", loop="loop_a",
                        on=False),
              "alice is silent: the voice detection tells bob (vad off)")

        # --- leaving

        alice.forget_events()
        answer = bob.response("client_switch_loop_state",
                              {"loop": "loop_a", "state": "none"}) or {}
        check("none" == answer.get("state"), "bob leaves loop_a", answer)
        check(alice.event("client_switch_loop_state", kind="loop_broadcast",
                          loop="loop_a", user="bob", state="none"),
              "alice is told that bob left loop_a")
        hears(bob, alice, "bob does not hear loop_a any more", loud=False)

        bob.request("client_switch_loop_state",
                    {"loop": "loop_a", "state": "recv"})
        hears(bob, alice, "bob joined again, and hears alice")

    finally:
        group_a.close()
        group_b.close()


def told_merges(client, seconds=10, **expected):
    """The next message about the merges with: count (merges), active (the
    first one), available. None if there is none within the time."""
    end = time.time() + seconds
    while time.time() < end:
        message = client.event("loop_merges", kind="system_broadcast",
                               seconds=max(0.1, end - time.time()))
        if not message:
            return None
        told = message["parameter"]
        merges = told["merges"]
        has = {"count": len(merges), "available": told["available"],
               "active": bool(merges) and merges[0]["active"]}
        if all(has[key] == value for key, value in expected.items()):
            return told
    return None


def merges(system, alice, bob, multicast):
    """6: two loops are merged, seen and ended by each client"""

    def state(client, loop, wanted):
        answer = client.response("client_switch_loop_state",
                                 {"loop": loop, "state": wanted}) or {}
        return wanted == answer.get("state")

    for client in (alice, bob):
        answer = client.response("loop_merges") or {}
        check(answer.get("enabled") and answer.get("available")
              and [] == answer.get("merges"),
              "%s asks for the merges: there are none" % client.user, answer)

    # a vocs before 4.8.0 (step mixed) does not know the event: no answer
    if "vocs" not in os.environ.get("OV_TEST_OTHER_SERVICES", "").split(","):
        answer = alice.response("is_module_enabled",
                                {"name": "ov_recorder_plugin"}) or {}
        check(answer.get("enabled") is False
              and "ov_recorder_plugin" == answer.get("name"),
              "the recorder is no module of this vocs", answer)
        check(1008 == alice.error("is_module_enabled", {}),
              "is_module_enabled without a name is refused (1008)")

    both = {"loops": ["loop_a", "loop_b"]}
    check(5004 == bob.error("merge_loops", both),
          "bob may not talk in the loops: a merge is refused (5004)")
    check(5004 == alice.error("merge_loops", {"loops": ["loop_a", "loop_c"]}),
          "alice may talk in one of the loops only: refused (5004)")
    check(1011 == bob.error("unmerge_loops", {"id": "unknown"}),
          "an unknown merge cannot be ended (1011)")

    # alice is in loop_b, bob in loop_a
    check(state(alice, "loop_a", "none") and state(alice, "loop_b", "send"),
          "alice talks in loop_b only")
    if multicast:
        hears(bob, alice, "bob in loop_a does not hear loop_b", loud=False)

    merge = (alice.response("merge_loops", both) or {}).get("id")
    check(merge, "alice merges loop_a and loop_b", merge)
    check(1009 == alice.error("merge_loops", both),
          "a loop is part of one merge only (1009)")

    for client in (alice, bob):
        told = told_merges(client, count=1, available=True)
        check(told and merge == told["merges"][0]["id"]
              and "alice" == told["merges"][0]["user"]
              and ["loop_a", "loop_b"] == [
                  loop["id"] for loop in told["merges"][0]["loops"]],
              "%s is told the merge, who made it, and both loops"
              % client.user, told)

    if multicast:
        answer = {}
        end = time.time() + 10
        while time.time() < end and not answer.get("active"):
            answer = (bob.response("loop_merges") or {}).get("merges")[0]
            time.sleep(0.1)
        check(answer.get("active"), "the merge is active", answer)
        hears(bob, alice, "bob in loop_a hears alice, who talks in loop_b")

        check(state(alice, "loop_a", "recv"), "alice listens to loop_a, too")
        alice.talk(1500)
        time.sleep(0.4)
        packets, dbfs = alice.media.heard(0.8)
        alice.media.expect("talked ", 5)
        check(packets > 0 and dbfs < QUIET_DBFS,
              "and does not hear herself out of it",
              "%i packets, %.1f dBFS" % (packets, dbfs))
        state(alice, "loop_a", "none")
    else:
        skip("the audio of a merge: no multicast at this host")

    # --- the service is gone, and back

    bob.forget_events()
    since = system.log_size("vocs")
    system.kill("merge")
    check(told_merges(bob, count=1, available=False, active=False),
          "ov_cc_merge is gone: bob is told that no audio is exchanged")
    if multicast:
        hears(bob, alice, "and bob does not hear loop_b", loud=False)
    system.start("merge")
    system.expect_log("vocs", "merge service registered",
                      "ov_cc_merge is back", since=since, seconds=20)
    if multicast:
        check(told_merges(bob, count=1, available=True, active=True),
              "the merge is active again")
        hears(bob, alice, "bob hears loop_b again")

    # --- ended by somebody without any permission for loop_b

    alice.forget_events()
    bob.forget_events()
    check(bob.response("unmerge_loops", {"id": merge}) is not None,
          "bob ends the merge")
    for client in (alice, bob):
        check(told_merges(client, count=0),
              "%s is told that it ended" % client.user)
    if multicast:
        time.sleep(0.5)
        hears(bob, alice, "bob does not hear loop_b any more", loud=False)

    check(state(alice, "loop_b", "none") and state(alice, "loop_a", "send"),
          "alice talks in loop_a again")


def without_control(system, alice, bob, media_client, multicast):
    """7: ov_cc is gone, and back"""

    since_vocs = system.log_size("vocs")
    system.stop("cc")

    system.expect_log("vocs", "connection to the control closed",
                      "ov_cc is gone, ov_cc_vocs notices it",
                      since=since_vocs)

    answer = alice.response("client_switch_loop_state",
                            {"loop": "loop_b", "state": "recv"}) or {}
    check("recv" == answer.get("state"),
          "without ov_cc: alice joins another loop", answer)

    carol = Client(system, "carol", media_client)
    check(carol.login(role="operator"),
          "without ov_cc: carol logs in and is authorized (the vocs has "
          "its own copy of the users)")
    connect(carol)
    answer = carol.response("client_switch_loop_state",
                            {"loop": "loop_a", "state": "recv"}) or {}
    check("recv" == answer.get("state")
          and ["alice", "bob", "carol"] == sorted(
              p.get("user") for p in answer.get("participants", [])),
          "without ov_cc: carol gets media and joins loop_a", answer)
    check(bob.event("client_switch_loop_state", kind="loop_broadcast",
                    loop="loop_a", user="carol", state="recv"),
          "without ov_cc: bob is told that carol joined")

    if multicast:
        hears(carol, alice, "without ov_cc: carol hears alice")
    else:
        skip("without ov_cc: carol hears alice: no multicast at this host")

    # --- back again

    since = system.log_size("cc")
    since_vocs = system.log_size("vocs")
    system.start("cc")

    for kind, count in (("vocs", 1), ("ice_proxy", 1), ("vad", 1),
                        ("merge", 1), ("mixer", 3)):
        system.expect_log(
            "cc", "Daemon type %s name %s registered" % (kind, system.name),
            "ov_cc is back: %i %s registered again" % (count, kind),
            count=count, since=since, seconds=30)

    # (the vocs logs them only if they changed)
    system.expect_log(
        "cc", "users, roles and loops sent to the vocs",
        "ov_cc is back: it sends the users, roles and loops to the vocs",
        since=since, seconds=30)

    # the same configuration as before: nothing is started again
    time.sleep(1)
    check(all(not c.ws.closed and c.response("db_get_role_loops") is not None
              for c in (alice, bob, carol)),
          "ov_cc is back: the connections of the clients are kept")
    state = ((alice.response("db_get_role_loops") or {}).get("loops", {})
             .get("loop_a", {}).get("state"))
    check("send" == state, "ov_cc is back: alice still talks in loop_a",
          state)

    return carol


def mixer_gone(system, alice, bob, carol, media_client, multicast):
    """8: the mixer of bob is killed, and started again"""

    key = mixer_of(system, "bob")
    if not check(key, "the mixer of bob is one of the three processes"):
        return bob

    alice.forget_events()
    since = system.log_size("vocs")
    session, client = bob.session, bob.id
    system.kill(key)

    check(bob.ws.wait_closed(10),
          "the mixer of bob is killed: bob is disconnected")
    system.expect_log("vocs", "mixer of bob at", "ov_cc_vocs: logs the "
                      "loss of the mixer of bob", since=since)
    check(alice.event("client_switch_loop_state", kind="loop_broadcast",
                      loop="loop_a", user="bob", state="none"),
          "alice is told that bob left loop_a")
    bob.close()

    check(all(c.response("db_get_role_loops") is not None
              for c in (alice, carol)),
          "alice and carol go on")
    if multicast:
        hears(carol, alice, "carol still hears alice")
    else:
        skip("carol still hears alice: no multicast at this host")

    # --- no mixer left: alice and carol have the other two

    bob = Client(system, "bob", media_client, client)
    check(bob.login(session, role="listener"),
          "bob connects again and logs in with its session, without "
          "password")
    stranger = Client(system, "bob", media_client)
    check(not stranger.login(session),
          "the session of bob is refused for another client")
    stranger.close()
    answer = bob.request("media", {"type": "request"})
    check("error" in answer, "without a free mixer media is refused",
          answer)

    # --- the mixer is started again

    since = system.log_size("vocs")
    system.start(key)
    system.expect_log("vocs", re.compile(r"mixer \S+ ready at socket"),
                      "the mixer is started again and ready at the vocs",
                      since=since, seconds=20)

    connect(bob)
    answer = bob.response("client_switch_loop_state",
                          {"loop": "loop_a", "state": "recv"}) or {}
    check("recv" == answer.get("state"),
          "bob listens to loop_a again, with the new mixer", answer)

    if multicast:
        hears(bob, alice, "bob hears alice again")
    else:
        skip("bob hears alice again: no multicast at this host")

    return bob


def proxy_gone(system, alice, bob, carol, media_client):
    """9: the ICE proxy is killed, and started again"""

    since = system.log_size("vocs")
    system.kill("proxy")

    check(all(c.ws.wait_closed(10) for c in (alice, bob, carol)),
          "the ICE proxy is killed: alice, bob and carol are disconnected")
    system.expect_log("vocs", "lost: proxy lost", "ov_cc_vocs: logs the "
                      "loss of the 3 media sessions", since=since, count=3)
    for client in (alice, bob, carol):
        client.close()

    alice = Client(system, "alice", media_client)
    check(alice.login(role="operator"),
          "alice connects again, logs in and is authorized")
    answer = alice.request("media", {"type": "request"})
    check("error" in answer, "without an ICE proxy media is refused", answer)

    since = system.log_size("vocs")
    system.start("proxy")
    system.expect_log("vocs", re.compile(r"ICE proxy \S+ registered at "
                                         r"socket"),
                      "the ICE proxy is started again and registered at "
                      "the vocs", since=since, seconds=20)

    connect(alice)
    answer = alice.response("client_switch_loop_state",
                            {"loop": "loop_a", "state": "send"}) or {}
    check("send" == answer.get("state")
          and ["alice"] == [p.get("user") for p in answer.get("participants",
                                                              [])],
          "alice talks in loop_a again, as its only participant", answer)

    return alice


def interconnected(system, since=None):
    """The server and the client are connected, with their three loops.
    since: the sizes of their logs before"""
    since = since or {}
    ok = True
    for role, count in (("server", 3), ("client", 3)):
        key = "interconnect_" + role
        ok &= system.expect_log(
            key, re.compile(r"added loop loop\d\|\d+"),
            "ov_cc_interconnect (%s): connected, with its %i loops"
            % (role, count), since=since.get(key, 0), count=count,
            seconds=60)
    return ok


def interconnect(system, alice, media_client, multicast):
    """10: two ov_cc_interconnect. alice talks in loop_a, the one of the
    server"""

    for role in ("server", "client"):
        key = "interconnect_" + role
        if smoke_test.is_of_other_tree(key):
            log("ov_cc_interconnect (%s) is of the other release: its socket "
                "\"internal\" has the address %s, as it may send to the "
                "groups from there" % (role, smoke_test.multicast_source(key)))
        if not system.start(key):
            return
        system.expect_log(
            "cc", "Daemon type interconnect name %s_%s registered"
            % (system.name, role),
            "ov_cc: the interconnect which is the %s is registered" % role,
            seconds=20)

    if not interconnected(system):
        return

    dave = Client(system, "dave", media_client)
    check(dave.login(role="other"), "dave logs in, for loop_c")
    if not connect(dave):
        return
    answer = dave.response("client_switch_loop_state",
                           {"loop": "loop_c", "state": "send"}) or {}
    check("send" == answer.get("state"), "dave talks in loop_c", answer)

    if multicast:
        both_directions(alice, dave)
    else:
        skip("the audio of the interconnect, in both directions: no "
             "multicast at this host")

    # --- the client is gone, and back

    since = {key: system.log_size(key)
             for key in ("interconnect_server", "interconnect_client")}
    system.kill("interconnect_client")
    if multicast:
        hears(dave, alice, "the interconnect of loop_c is gone: dave does "
              "not hear alice", loud=False)
    system.start("interconnect_client")
    if interconnected(system, since) and multicast:
        both_directions(alice, dave)

    dave.close()


def both_directions(alice, dave):

    def alone(client):
        client.talk(1500)
        time.sleep(0.4)
        packets, dbfs = client.media.heard(0.8)
        client.media.expect("talked ", 5)
        check(packets > 0 and dbfs < QUIET_DBFS,
              "%s does not hear an echo of the interconnect" % client.user,
              "%i packets, %.1f dBFS" % (packets, dbfs))

    # (its mixers may join the loops a moment after they are connected)
    end = time.time() + 20
    heard = -100.0
    while time.time() < end and heard < LOUD_DBFS:
        alice.talk(1000)
        time.sleep(0.4)
        _, heard = dave.media.heard(0.4)
        alice.media.expect("talked ", 5)
    time.sleep(0.5)

    hears(dave, alice, "alice talks in loop_a, dave hears it in loop_c: "
          "from the server to the client of the interconnect")
    hears(alice, dave, "dave talks in loop_c, alice hears it in loop_a: "
          "from the client to the server")
    alone(alice)
    alone(dave)


# ------------------------------------------------------------------------------


class Timeout(Exception):
    pass


def main():

    if not getattr(smoke_test.ssl, "HAS_TLSv1_3", False):
        print(smoke_test.TAG + "this python has no TLS 1.3 (%s), which the "
              "services require" % smoke_test.ssl.OPENSSL_VERSION)
        return 1

    def timeout(signum, frame):
        raise Timeout()

    def ended(signum, frame):
        raise KeyboardInterrupt()

    signal.signal(signal.SIGALRM, timeout)
    signal.signal(signal.SIGTERM, ended)
    signal.alarm(TIMEOUT_SECONDS)

    smoke_test.files_of_the_user_only()

    media_client = smoke_test.build_helper(
        "ov_e2e_media_client.c",
        ["ov_ice", "ov_sdp", "ov_net", "ov_base", "ov_log"],
        ["opus", "openssl", "libsrtp2"])

    system = System("e2e")
    data = project(system)
    system.add_project(data)
    system.add_interconnects("loop1", data["loops"]["loop_a"],
                             data["loops"]["loop_c"])

    try:
        if not media_client or not system.preload:
            return 1

        multicast = smoke_test.multicast_is_delivered()
        log("multicast is %s at this host"
            % ("delivered" if multicast else "NOT delivered"))

        wanted = os.environ.get("OV_E2E_MULTICAST", "")
        if "1" == wanted and not multicast:
            fail("OV_E2E_MULTICAST=1, and multicast is not delivered")
            return 1
        if "0" == wanted:
            log("OV_E2E_MULTICAST=0: what needs multicast is skipped")
            multicast = False

        if start(system):
            alice, bob, all_loops = signaling(system, media_client)
            if connect(alice) and connect(bob):
                loops(alice, bob)
                audio(alice, bob, all_loops, multicast)
                merges(system, alice, bob, multicast)
                carol = without_control(system, alice, bob, media_client,
                                        multicast)
                bob = mixer_gone(system, alice, bob, carol, media_client,
                                 multicast)
                alice = proxy_gone(system, alice, bob, carol, media_client)
                interconnect(system, alice, media_client, multicast)
                alice.close()

            # --- 11: none of them ended by itself, SIGTERM ends each one

            for key in sorted(system.processes, reverse=True):
                system.stop(key)

    except Timeout:
        fail("not done within %i s" % TIMEOUT_SECONDS)

    except KeyboardInterrupt:
        fail("interrupted")

    except Exception as error:  # whatever went wrong is a failure
        import traceback
        fail("%s: %s" % (type(error).__name__, error))
        traceback.print_exc()

    finally:
        signal.alarm(0)
        for client in Client.all:
            client.close()
        if smoke_test.failures:
            system.print_logs()
        system.close()

    if smoke_test.failures:
        print(smoke_test.TAG + "%i failed:" % len(smoke_test.failures))
        for text in smoke_test.failures:
            print("          " + text[:300])
        return 1

    print(smoke_test.TAG + "all passed%s"
          % (", %i skipped" % len(skipped) if skipped else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
