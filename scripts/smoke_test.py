#!/usr/bin/env python3
#
#       ------------------------------------------------------------------------
#
#       Copyright 2026 Spacecomms GmbH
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
#       The services as they are built, started as processes (the tests of
#       the libraries never start one):
#
#       - each service of SERVICES starts with its default config, runs, and
#         ends with exit code 0 on SIGTERM
#       - ov_mfa answers over TLS and websocket: a login with a wrong
#         password and an unknown event are refused, each with a response
#       - ov_cc starts with a DB and the configurations of its services, all
#         within a temporary directory (class System). ov_cc_vocs,
#         ov_cc_ice_proxy, ov_cc_mixer, ov_cc_vad and ov_cc_merge connect to it with their
#         certificate (TLS, both sides show one), log in, register, get
#         their configuration and start with it: the vocs has the users of
#         ov_cc and its web server answers, proxy, mixer and voice detection
#         are registered at the vocs. A connection without a certificate,
#         and a service with a wrong password, get nothing. All of them end
#         with exit code 0 on SIGTERM.
#
#       What the services do for a client is the matter of
#       scripts/e2e_test.py, which uses the System of this file.
#
#       Usage: scripts/smoke_test.py   (after a build, from anywhere)
#
#       ------------------------------------------------------------------------

import base64
import hashlib
import json
import os
import platform
import re
import shlex
import shutil
import signal
import socket
import ssl
import stat
import struct
import subprocess
import sys
import tempfile
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
BIN = os.path.join(ROOT, "build", "bin")
LIB = os.path.join(ROOT, "build", "lib")
INCLUDE = os.path.join(ROOT, "build", "include")
CERTIFICATES = os.path.join(ROOT, "resources", "certificate")

# Services of another release (scripts/ci.sh mixed): the ones named, e.g.
# "cc,mixer" (see System.BINARIES), run with the binaries, libraries and
# plugins of that tree. The helpers of the tests are of this one.
OTHER_TREE = os.environ.get("OV_TEST_OTHER_TREE", "")
OTHER_SERVICES = [s for s in
                  os.environ.get("OV_TEST_OTHER_SERVICES", "").split(",") if s]

# helpers of the tests (test/e2e), built by the tests themselves
HELPERS = os.path.join(ROOT, "build", "e2e")

# started with their default config. ov_cc, which they connect to, is
# not there: they wait for it
DAEMON_CONFIG = "src/service/config/default_config.yaml"
SERVICES = {
    "ov_cc_vad": DAEMON_CONFIG,
    "ov_cc_merge": DAEMON_CONFIG,
    "ov_cc_interconnect": DAEMON_CONFIG,
    "ov_cc_ice_proxy": DAEMON_CONFIG,
    "ov_cc_mixer": DAEMON_CONFIG,
    "ov_cc_vocs": DAEMON_CONFIG,
}

START_SECONDS = 10
STOP_SECONDS = 10

failures = []

# start of each line of the output, scripts/e2e_test.py has its own
TAG = "[SMOKE  ] "


def is_of_other_tree(key):
    """Whether this service is one of OV_TEST_OTHER_TREE. The interconnect
    which is the client goes with the mixers, unless it is named: so one of
    the two instances is of the other release"""
    if not OTHER_TREE:
        return False
    return (key in OTHER_SERVICES or key.split("_")[0] in OTHER_SERVICES
            or ("interconnect_client" == key and "mixer" in OTHER_SERVICES))


def log(text):
    print(TAG + text, flush=True)


def fail(text):
    failures.append(text)
    print("[FAILED ] " + text, flush=True)


def environment(tree=ROOT):
    env = dict(os.environ)
    for key in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"):
        lib = os.path.join(tree, "build", "lib")
        # (env.sh puts the libraries of this tree there)
        former = "" if tree != ROOT else env.get(key)
        env[key] = lib + (os.pathsep + former if former else "")
    env["OPENVOCS_ROOT"] = tree
    return env


def start(name, config, logfile, arguments=(), env=None, tree=ROOT):
    binary = os.path.join(tree, "build", "bin", name)
    if not os.path.exists(binary):
        fail("%s is not built" % name)
        return None
    # appended: a service which is started again keeps its log
    out = open(logfile, "a")
    process = subprocess.Popen(
        [binary, "-c", config] + list(arguments),
        cwd=tree,
        env=env or environment(tree),
        stdin=subprocess.DEVNULL,
        stdout=out,
        stderr=subprocess.STDOUT,
    )
    out.close()
    return process


def tail(logfile, lines=15):
    try:
        with open(logfile, errors="replace") as f:
            for line in f.readlines()[-lines:]:
                print("          " + line.rstrip()[:200])
    except OSError:
        pass


def stop(name, process, logfile):
    """SIGTERM ends a service with exit code 0"""
    if process.poll() is not None:
        fail("%s ended by itself with exit code %i" % (name, process.returncode))
        tail(logfile)
        return
    process.send_signal(signal.SIGTERM)
    try:
        code = process.wait(STOP_SECONDS)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()
        fail("%s did not end within %i s of SIGTERM" % (name, STOP_SECONDS))
        tail(logfile)
        return
    if 0 != code:
        fail("%s ended with exit code %i" % (name, code))
        tail(logfile)
    else:
        log("%s: started, ran, ended with exit code 0" % name)


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def wait_for_port(process, port):
    end = time.time() + START_SECONDS
    while time.time() < end:
        if process.poll() is not None:
            return False
        try:
            socket.create_connection(("127.0.0.1", port), 0.5).close()
            return True
        except OSError:
            time.sleep(0.1)
    return False


# ------------------------------------------------------------------------------


class Websocket:
    """What is needed of RFC 6455 for JSON events and their responses"""

    def __init__(self, port, host, path="/"):
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        # the certificate of the repository is a test certificate
        context.check_hostname = False
        context.verify_mode = ssl.CERT_NONE
        raw = socket.create_connection(("127.0.0.1", port), 5)
        self.sock = context.wrap_socket(raw, server_hostname=host)
        self.sock.settimeout(10)
        self.buffer = b""
        self.message = b""
        self.closed = False

        key = base64.b64encode(os.urandom(16)).decode()
        request = (
            "GET %s HTTP/1.1\r\n"
            "Host: %s\r\n"
            "Origin: https://%s\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Key: %s\r\n"
            "Sec-WebSocket-Version: 13\r\n"
            "\r\n" % (path, host, host, key)
        )
        self.sock.sendall(request.encode())

        while b"\r\n\r\n" not in self.buffer:
            data = self.sock.recv(4096)
            if not data:
                raise RuntimeError("closed within the websocket handshake")
            self.buffer += data

        head, self.buffer = self.buffer.split(b"\r\n\r\n", 1)
        status = head.split(b"\r\n", 1)[0]
        if b" 101 " not in status + b" ":
            raise RuntimeError("no websocket upgrade: %r" % status)

    def _send(self, opcode, payload):
        mask = os.urandom(4)
        frame = bytearray([0x80 | opcode])
        if len(payload) < 126:
            frame.append(0x80 | len(payload))
        elif len(payload) < 65536:
            frame.append(0x80 | 126)
            frame += struct.pack("!H", len(payload))
        else:
            frame.append(0x80 | 127)
            frame += struct.pack("!Q", len(payload))
        frame += mask
        frame += bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
        self.sock.sendall(bytes(frame))

    def send(self, value):
        self._send(0x1, json.dumps(value).encode())

    def _frame(self):
        """A whole frame of the buffer, or None: nothing is lost if the
        rest of it is not there yet"""
        if len(self.buffer) < 2:
            return None
        first, second = self.buffer[0], self.buffer[1]
        length = second & 0x7F
        head = 2
        if 126 == length:
            if len(self.buffer) < 4:
                return None
            (length,) = struct.unpack("!H", self.buffer[2:4])
            head = 4
        elif 127 == length:
            if len(self.buffer) < 10:
                return None
            (length,) = struct.unpack("!Q", self.buffer[2:10])
            head = 10
        if len(self.buffer) < head + length:
            return None
        payload = self.buffer[head:head + length]
        self.buffer = self.buffer[head + length:]
        return first, payload

    def receive(self, seconds=10):
        """The next event. RuntimeError if the service closed the
        connection, TimeoutError if there is none within the time"""
        end = time.time() + seconds
        while True:
            frame = self._frame()
            if frame is None:
                left = end - time.time()
                if self.closed:
                    raise RuntimeError("closed by the service")
                if left <= 0:
                    raise TimeoutError("nothing received within %.0f s"
                                       % seconds)
                self.sock.settimeout(left)
                try:
                    data = self.sock.recv(65536)
                except (socket.timeout, ssl.SSLWantReadError):
                    continue
                except OSError:
                    data = b""
                if not data:
                    self.closed = True
                self.buffer += data
                continue
            first, payload = frame
            opcode = first & 0x0F
            if opcode in (0x0, 0x1, 0x2):
                self.message += payload
                if first & 0x80:
                    message, self.message = self.message, b""
                    return json.loads(message.decode())
            elif 0x9 == opcode:
                self._send(0xA, payload)
            elif 0x8 == opcode:
                self.closed = True
                self.buffer = b""

    def wait_closed(self, seconds=10):
        """True if the service closes the connection within the time.
        Events received meanwhile are dropped"""
        end = time.time() + seconds
        while time.time() < end:
            try:
                self.receive(end - time.time())
            except TimeoutError:
                return False
            except RuntimeError:
                return True
        return False

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


# ------------------------------------------------------------------------------


def build_helper(source, libraries=(), packages=(), shared=False, tree=ROOT):
    """Builds test/e2e/<source> with the libraries of the build, to
    build/e2e, or with the ones of another tree. Returns its path, None if
    it cannot be built"""

    LIB = os.path.join(tree, "build", "lib")

    path = os.path.join(ROOT, "test", "e2e", source)
    # (one for each other tree: it is linked with the libraries there)
    other = "" if ROOT == tree else "_other_" + hashlib.sha256(
        os.path.abspath(tree).encode()).hexdigest()[:12]
    name = (os.path.splitext(source)[0] + other
            + (".so" if shared else ""))
    target = os.path.join(HELPERS, name)

    # the libraries have the edition within their name: libov_app2.so
    edition = ""
    for f in sorted(os.listdir(LIB) if os.path.isdir(LIB) else []):
        if f.startswith("libov_app") and f.endswith(".so"):
            edition = f[len("libov_app"):-len(".so")]

    newest = max(
        [os.path.getmtime(path)]
        + [
            os.path.getmtime(os.path.join(LIB, "lib%s%s.so" % (l, edition)))
            for l in libraries
            if os.path.exists(os.path.join(LIB, "lib%s%s.so" % (l, edition)))
        ]
    )
    if os.path.exists(target) and os.path.getmtime(target) >= newest:
        return target

    os.makedirs(HELPERS, exist_ok=True)

    flags = []
    links = []
    for package in packages:
        for option, out in (("--cflags", flags), ("--libs", links)):
            try:
                out += subprocess.check_output(
                    ["pkg-config", option, package], stderr=subprocess.DEVNULL
                ).decode().split()
            except (OSError, subprocess.CalledProcessError):
                pass

    command = [os.environ.get("CC") or "cc", "-std=c11", "-O1", "-g",
               "-Wall", "-Wextra", "-D_DEFAULT_SOURCE",
               "-D_POSIX_C_SOURCE=200809", "-D_XOPEN_SOURCE=500"]
    if "Darwin" == platform.system():
        command += ["-D_DARWIN_C_SOURCE=__DARWIN_C_FULL"]
    if shared:
        command += ["-shared", "-fPIC"]
    command += ["-I", INCLUDE] + flags + [path, "-o", target, "-L", LIB]
    command += ["-lov_%s%s" % (l[3:], edition) for l in libraries]
    command += links + ["-lm"]
    if "Darwin" != platform.system():
        command += ["-ldl", "-Wl,-rpath-link," + LIB]

    done = subprocess.run(command, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT)
    if 0 != done.returncode:
        fail("%s is not built:" % name)
        for line in done.stdout.decode(errors="replace").splitlines()[:20]:
            print("          " + line[:200])
        return None

    return target


def _delivered_from(source):
    """A datagram sent to a multicast group from source arrives at this
    host"""
    receiver = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sender = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sender.bind((source, 0))
        receiver.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        receiver.bind(("0.0.0.0", 0))
        port = receiver.getsockname()[1]
        group = socket.inet_aton("239.255.255.255")
        receiver.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
                            group + socket.inet_aton("0.0.0.0"))
        receiver.settimeout(0.1)
        sender.setblocking(False)
        # the first datagrams of a process may be lost: 3 seconds
        for _ in range(30):
            try:
                sender.sendto(b"ov", ("239.255.255.255", port))
            except OSError:
                pass
            try:
                if b"ov" == receiver.recv(16):
                    return True
            except OSError:
                pass
        return False
    except OSError:
        return False
    finally:
        receiver.close()
        sender.close()


_MULTICAST_SOURCE = []


def multicast_source(key="proxy"):
    """The address the internal socket of the ICE proxy (or of the
    interconnect, key) is bound to: 127.0.0.1, as in the example
    configuration. The service sends to the multicast groups of the loops
    from another socket.

    The one of a version before 4.8.0 (OV_TEST_OTHER_TREE) sends from the
    internal socket. On Linux nobody at the interface of the groups gets what
    comes from 127.0.0.1, and sendto() does not fail: it has the address of
    the interface of the route."""
    if not is_of_other_tree(key):
        return "127.0.0.1"

    if _MULTICAST_SOURCE:
        return _MULTICAST_SOURCE[0]

    source = "127.0.0.1"
    # (macOS: delivered at first, and not between the services of 4.7)
    if "Darwin" == platform.system() or not _delivered_from(source):
        probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            probe.connect(("239.255.255.255", 9))
            if "0.0.0.0" != probe.getsockname()[0]:
                source = probe.getsockname()[0]
        except OSError:
            pass
        finally:
            probe.close()

    _MULTICAST_SOURCE.append(source)
    return source


def multicast_is_delivered():
    """A datagram sent to a multicast group arrives at this host (as
    ov_test_multicast.h does it): not so in some containers"""
    return _delivered_from("0.0.0.0")


# ------------------------------------------------------------------------------


class System:
    """ov_cc with a DB and the configurations of its services, and the
    services as its daemons: all within one temporary directory, on free
    ports of 127.0.0.1, with the test certificates of the repository.

    The services are the ones of build/bin. ov_cc_mixer, ov_cc_ice_proxy,
    ov_cc_vad, ov_cc_merge and ov_cc_interconnect take the password of their manager from a file below
    /etc/openvocs/services/ only: test/e2e/ov_e2e_password_dir.c, loaded
    into them, makes this the directory "services" of the test."""

    BINARIES = {
        "cc": "ov_cc",
        "vocs": "ov_cc_vocs",
        "proxy": "ov_cc_ice_proxy",
        "mixer": "ov_cc_mixer",
        "vad": "ov_cc_vad",
        "merge": "ov_cc_merge",
        "interconnect": "ov_cc_interconnect",
    }

    # users of the services, the ones ov_config.sh creates
    PASSWORDS = {"admin": "admin of the test", "ov_services": "services",
                 "ov_vocs": "vocs"}
    PEER_PASSWORD = "password of the managers"

    def __init__(self, name):
        self.name = name
        self.processes = {}
        self.hashes = {}
        # (not through a link: /var of macOS is one)
        self.work = os.path.realpath(tempfile.mkdtemp(prefix="ov_%s_" % name))
        self.preload = build_helper("ov_e2e_password_dir.c", ["ov_app"],
                                    shared=True)
        # macOS replaces the function of the library the helper was linked
        # with only: services of another tree have their own
        self.preload_other = self.preload
        if OTHER_TREE and "Darwin" == platform.system():
            self.preload_other = build_helper(
                "ov_e2e_password_dir.c", ["ov_app"], shared=True,
                tree=OTHER_TREE)
        self.ports = {key: free_port() for key in
                      ("cc", "cc_web", "web", "frontend", "backend", "vad",
                       "merge")}

        certificate = {
            "file": os.path.join(CERTIFICATES, "openvocs.test.crt"),
            "key": os.path.join(CERTIFICATES, "openvocs.test.key"),
        }

        # --- passwords: of the users of the services at ov_cc, and of
        # proxies, mixers and voice detection at the vocs
        self.services = os.path.join(self.work, "services") + "/"
        os.makedirs(self.services, mode=0o700)
        self.peer_password = os.path.join(self.services, "password_media")
        self.write(self.peer_password, self.PEER_PASSWORD + "\n")
        for user in ("ov_services", "ov_vocs"):
            self.write(self.path("password_" + user),
                       self.PASSWORDS[user] + "\n")
        self.write(self.path("password_wrong"), "not the password\n")

        # --- DB of ov_cc: the domain with the users of the services, and
        # the project of the test
        domain = {
            "id": "localhost",
            "loops": {},
            "roles": {"admin": {"id": "admin", "users": {"admin": None}}},
            "users": {user: self.user(user, password)
                      for user, password in self.PASSWORDS.items()},
        }
        self.write(self.path("cc", "db", "auth", "localhost", "config.json"),
                   domain)

        # --- web pages
        for directory, pages in (("cc", "src/service/ov_cc/HTML/"),
                                 ("vocs", "src/HTML/")):
            self.write(self.path(directory, "domains", "localhost.json"),
                       {"name": "localhost",
                        "path": os.path.join(ROOT, pages),
                        "certificate": certificate})

        # --- configurations of the services, kept by ov_cc for type and
        # name: see src/service/config/README
        os.makedirs(self.path("cc", "state"), mode=0o700)
        login = {"path": self.peer_password}
        db_timeout = {"threadlock timeout (usec)": 1000000,
                      "state snapshot (sec)": 60,
                      "auth snapshot (sec)": 300}
        thresholds = {"zero_crossings_rate_hertz": 8000,
                      "powerlevel_density_dbfs": -60}
        self.write(self.path("cc", "state", "config_store.json"), {
            "vocs": {name: {
                "domain": "localhost",
                "io": {"domain": {"path": self.path("vocs", "domains")}},
                "webserver": {"socket": self.socket("web")},
                "db": {"path": self.path("vocs", "db"),
                       "timeout": db_timeout,
                       "password": {"length": 32}},
                "session": {"path": self.path("vocs", "sessions")},
                "frontend": {"socket": self.socket("frontend"),
                             "password": login},
                "backend": {"socket": self.socket("backend"),
                            "password": login},
                "vad": {"socket": self.socket("vad"), "password": login},
                "merge": {"socket": self.socket("merge"),
                          "password": login},
            }},
            "ice_proxy": {name: {"proxy": {
                "multiplexing": False,
                "ssl": {"certificate": certificate["file"],
                        "key": certificate["key"],
                        "CA file": certificate["file"]},
                "dynamic": {"port": {"min": 20000, "max": 65535}},
                "manager": self.socket("frontend"),
                "login": login,
                "external": {"host": "127.0.0.1", "port": 0, "type": "UDP"},
                # receives the mix of the mixers, see multicast_source()
                "internal": {"host": multicast_source(), "port": 0,
                             "type": "UDP"},
            }}},
            "mixer": {name: {"mixer": {
                "manager": self.socket("backend"),
                "login": login,
                "agc": {"enabled": True, "target_level_dbfs": -18},
                "vad": dict(thresholds, enabled=True, drop=False),
                "sample_rate_hz": 48000,
                "noise": -70,
                "max_num_frames": 100,
                "frame_buffer": 10,
                "rtp_keepalive": True,
                "normalize_mixed_by_root": False,
            }}},
            "vad": {name: {"vad": {
                "socket": self.socket("vad"),
                "login": login,
                "vad": thresholds,
                "limits": {"activate": 3, "deactivate": 25},
            }}},
            "merge": {name: {"merge": {
                "socket": self.socket("merge"),
                "login": login,
            }}},
        })

        # --- config file of ov_cc
        self.write(self.path("cc", "config.json"), {
            "log": {"systemd": False, "file": "stdout", "level": "debug"},
            "io": {"domain": {"path": self.path("cc", "domains")}},
            "control": {
                "domain": "localhost",
                "path": self.path("cc", "state"),
                "messages": {"path": self.path("cc", "state", "log"),
                             "key": self.path("cc", "state", "log.key"),
                             "days": 1, "max_mb": 64},
                "daemon_users": ["ov_services"],
                "vocs_users": ["ov_vocs"],
                "socket": self.socket("cc", "TLS"),
                # a service needs a certificate of client_ca
                "certificate": {
                    "certificate": certificate["file"],
                    "key": certificate["key"],
                    "ca": {"client_ca":
                           os.path.join(CERTIFICATES, "one.crt")},
                },
                "ldap": {"enabled": False},
            },
            "db": {"path": self.path("cc", "db"), "timeout": db_timeout,
                   "password": {"length": 32}},
            "webserver": {"socket": self.socket("cc_web")},
        })

        # --- config file of all the services: how to connect to ov_cc
        self.daemon_config("daemon.json", "ov_services")
        self.daemon_config("daemon_wrong_password.json", "ov_services",
                           "password_wrong", name + "_refused")

    # --------------------------------------------------------------------------

    def path(self, *parts):
        return os.path.join(self.work, *parts)

    def socket(self, key, transport="TCP"):
        return {"host": "127.0.0.1", "port": self.ports[key],
                "type": transport}

    def write(self, path, value):
        """A file only the user may read and write: the services refuse
        configs and secrets of others"""
        os.makedirs(os.path.dirname(path), mode=0o700, exist_ok=True)
        with open(path, "w") as f:
            if isinstance(value, str):
                f.write(value)
            else:
                json.dump(value, f, indent=1)
        os.chmod(path, 0o600)

    def user(self, name, password):
        """A user of the DB, the password hashed by ov_password"""
        if password not in self.hashes:
            # (few iterations: these are no secrets, and the tests log in
            # often)
            out = subprocess.run(
                [os.path.join(BIN, "ov_password"), "-w", "1024", password],
                env=environment(), stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL).stdout.decode()
            lines = [l for l in out.splitlines() if l.startswith("{")]
            if not lines:
                raise RuntimeError("ov_password did not hash a password")
            self.hashes[password] = json.loads(lines[-1])
        return {"id": name, "password": self.hashes[password]}

    def add_project(self, project):
        """A project of the domain, with its users, roles and loops: to be
        added before ov_cc is started"""
        self.write(self.path("cc", "db", "auth", "localhost", project["id"],
                             "config.json"), project)

    def add_interconnects(self, loop, server_loop, client_loop):
        """Two ov_cc_interconnect which are connected with each other,
        "interconnect_server" and "interconnect_client", with the example
        configurations of the service. Changed are the ports, the directory
        of the password files, and the groups of loop: the one of
        server_loop at the server, the one of client_loop at the client.
        To be called before ov_cc is started"""

        keys = ["ic_" + key for key in
                ("signaling", "server_media", "server_internal",
                 "server_mixer", "client_media", "client_internal",
                 "client_mixer")]
        self.ports.update({key: free_port() for key in keys})
        self.write(os.path.join(self.services, "interconnect_peer_password"),
                   "password of the interconnects\n")

        store_file = self.path("cc", "state", "config_store.json")
        with open(store_file) as f:
            store = json.load(f)
        store["interconnect"] = {}

        for role, group in (("server", server_loop), ("client", client_loop)):

            key = "interconnect_" + role
            with open(os.path.join(ROOT, "src", "service",
                                   "ov_cc_interconnect", "config",
                                   role + ".example.json")) as f:
                config = json.loads(f.read().replace(
                    "/etc/openvocs/services/", self.services))

            interconnect = config["interconnect"]
            sockets = interconnect["socket"]
            sockets["signaling"]["port"] = self.ports["ic_signaling"]
            for socket_key in ("media", "internal", "mixer"):
                sockets[socket_key]["port"] = \
                    self.ports["ic_%s_%s" % (role, socket_key)]
            sockets["internal"]["host"] = multicast_source(key)
            interconnect["loops"][loop] = group["multicast"]

            name = "%s_%s" % (self.name, role)
            store["interconnect"][name] = config
            self.daemon_config(key + ".json", "ov_services", name=name,
                               mixer=self.mixer_of_interconnect(key))

        self.write(store_file, store)

    def mixer_of_interconnect(self, key):
        """ov_cc_interconnect starts its mixers with an empty environment:
        this script sets what they need to run without being installed"""
        tree = self.tree(key)
        env = self.environment(tree)
        script = self.path(key + "_mixer")
        self.write(script, "#!/bin/sh\n" + "".join(
            "export %s=%s\n" % (name, shlex.quote(env[name]))
            for name in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH", "LD_PRELOAD",
                         "DYLD_INSERT_LIBRARIES", "OV_E2E_PASSWORD_DIR",
                         "OPENVOCS_ROOT") if name in env)
            + "exec %s \"$@\"\n" % shlex.quote(
                os.path.join(tree, "build", "bin", "ov_cc_mixer")))
        os.chmod(script, 0o700)
        return script

    def daemon_config(self, filename, user, password=None, name=None,
                      mixer=None):
        """mixer: the binary an interconnect starts for its loops"""
        self.write(self.path(filename), {
            "log": {"systemd": False, "file": "stdout", "level": "debug"},
            "control": {
                "name": name or self.name,
                "socket": self.socket("cc", "TLS"),
                "domain": "localhost",
                "certificate": {
                    "certificate": os.path.join(CERTIFICATES, "one.crt"),
                    "key": os.path.join(CERTIFICATES, "one.key"),
                    "ca": {"file": os.path.join(CERTIFICATES,
                                                "openvocs.test.crt")},
                },
                "login": {"user": user,
                          "path": self.path(password or "password_" + user)},
                # a vocs gets the password hashes of all users: it has a
                # user of its own
                "login_vocs": {"user": "ov_vocs",
                               "path": self.path(password
                                                 or "password_ov_vocs")},
                # the password of the managers (mixer, ICE proxy, VAD) is
                # taken from the local config only, never from the one
                # assigned by ov_cc: without it the default below
                # /etc/openvocs/services/ is taken, which the test has not
                "service": {"login": {"path": self.peer_password}},
                **({"mixer_process": {"binary": mixer}} if mixer else {}),
            },
        })

    # --------------------------------------------------------------------------

    def tree(self, key):
        """Where the service is from: this tree, or OV_TEST_OTHER_TREE"""
        return OTHER_TREE if is_of_other_tree(key) else ROOT

    def environment(self, tree=ROOT):
        env = environment(tree)
        env["OV_E2E_PASSWORD_DIR"] = self.services
        preload = self.preload if ROOT == tree else self.preload_other
        if preload:
            key = ("DYLD_INSERT_LIBRARIES" if "Darwin" == platform.system()
                   else "LD_PRELOAD")
            env[key] = preload
        return env

    def logfile(self, key):
        return self.path(key + ".log")

    def binary(self, key):
        """ "mixer_2" is another ov_cc_mixer"""
        return self.BINARIES[key.split("_")[0]]

    def start(self, key, config="daemon.json"):
        """Starts the service "cc", "vocs", "proxy", "vad", "merge" or "mixer", or
        another one of them as e.g. "mixer_2" (one process is the mixer of
        one user), or one of add_interconnects"""
        binary = self.binary(key)
        if "cc" == key:
            config = os.path.join("cc", "config.json")
        elif key.startswith("interconnect_"):
            config = key + ".json"
        tree = self.tree(key)
        if tree != ROOT:
            log("%s: of %s" % (binary, tree))
        process = start(binary, self.path(config), self.logfile(key),
                        env=self.environment(tree), tree=tree)
        if process:
            self.processes[key] = process
        return process

    def running(self, key):
        process = self.processes.get(key)
        return process is not None and process.poll() is None

    def stop(self, key):
        """SIGTERM, the service has to end with exit code 0"""
        process = self.processes.pop(key, None)
        if process:
            stop(self.binary(key), process, self.logfile(key))

    def kill(self, key):
        """As if the service crashed, or its host was gone"""
        process = self.processes.pop(key, None)
        if process:
            process.kill()
            process.wait()

    def log(self, key):
        try:
            with open(self.logfile(key), errors="replace") as f:
                return f.read()
        except OSError:
            return ""

    def log_size(self, key):
        return len(self.log(key))

    def wait_for_log(self, key, text, seconds=None, since=0, count=1):
        """True once the log of the service contains text (a string, or a
        compiled regular expression) count times, counted from the
        position since (see log_size)"""
        end = time.time() + (START_SECONDS if seconds is None else seconds)
        pattern = text if hasattr(text, "findall") else re.compile(
            re.escape(text))
        while True:
            if len(pattern.findall(self.log(key)[since:])) >= count:
                return True
            if time.time() >= end:
                return False
            time.sleep(0.05)

    def expect_log(self, key, text, what, seconds=None, since=0, count=1):
        if self.wait_for_log(key, text, seconds, since, count):
            log(what)
            return True
        fail("%s - not in the log of %s: \"%s\""
             % (what, key, getattr(text, "pattern", text)))
        return False

    def print_logs(self, lines=40):
        for key in sorted(os.listdir(self.work)):
            if key.endswith(".log"):
                print("[LOG    ] %s, the last %i lines:" % (key, lines))
                tail(self.path(key), lines)

    def close(self):
        """Ends whatever is left, in any case, and removes the directory"""
        for process in self.processes.values():
            if process.poll() is None:
                process.send_signal(signal.SIGTERM)
        for process in self.processes.values():
            try:
                process.wait(STOP_SECONDS)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        self.processes = {}
        if os.environ.get("OV_TEST_KEEP"):
            log("OV_TEST_KEEP is set, configs and logs are kept: "
                + self.work)
        else:
            shutil.rmtree(self.work, ignore_errors=True)


def tls_without_certificate_is_refused(port):
    """A connection to the socket of the services of ov_cc, without the
    certificate of a service: no event is answered"""
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE
    try:
        raw = socket.create_connection(("127.0.0.1", port), 5)
    except OSError:
        return False
    try:
        raw.settimeout(5)
        sock = context.wrap_socket(raw, server_hostname="localhost")
        sock.sendall(json.dumps({
            "event": "login", "uuid": "smoke-3",
            "parameter": {"user": "ov_services",
                          "password": System.PASSWORDS["ov_services"]},
        }).encode())
        return b"" == sock.recv(4096)
    except socket.timeout:
        return False
    except OSError:
        # refused within the handshake, or right after it
        return True
    finally:
        raw.close()


def check_system():
    """ov_cc and its services, with what ov_cc has for them"""

    system = System("smoke")
    name = system.name
    ok = True

    try:
        if not system.preload:
            return

        if not system.start("cc"):
            return
        if not wait_for_port(system.processes["cc"], system.ports["cc"]):
            fail("ov_cc does not listen at port %i" % system.ports["cc"])
            ok = False
            return

        # --- who is no service gets nothing

        if tls_without_certificate_is_refused(system.ports["cc"]):
            log("ov_cc: a connection without a certificate is refused")
        else:
            ok = False
            fail("ov_cc: a connection without a certificate is answered")

        system.start("vad_refused", "daemon_wrong_password.json")
        ok &= system.expect_log(
            "vad_refused", "the control refused the login",
            "ov_cc: a service with a wrong password is refused")
        system.stop("vad_refused")
        if ("name %s_refused registered" % name) in system.log("cc"):
            ok = False
            fail("ov_cc: a service with a wrong password is registered")

        # --- the services: certificate, login, register, configuration

        for key in ("vocs", "proxy", "mixer", "vad", "merge"):
            if not system.start(key):
                return

        for key, kind in (("vocs", "vocs"), ("proxy", "ice_proxy"),
                          ("mixer", "mixer"), ("vad", "vad"),
                          ("merge", "merge")):
            binary = System.BINARIES[key]
            ok &= system.expect_log(
                key, "registered at the control",
                "%s: connected to ov_cc with its certificate, logged in "
                "and registered" % binary)
            ok &= system.expect_log(
                "cc", "Daemon type %s name %s registered" % (kind, name),
                "ov_cc: knows %s as %s %s" % (binary, kind, name))

        # --- each one works with the configuration of ov_cc: its ports
        # and files are named nowhere else

        ok &= system.expect_log(
            "vocs", "vocs started, web server at 127.0.0.1:%i"
            % system.ports["web"],
            "ov_cc_vocs: started with the configuration of ov_cc")
        ok &= system.expect_log(
            "vocs", "users, roles and loops of the control in use",
            "ov_cc_vocs: has the users, roles and loops of ov_cc")
        ok &= system.expect_log(
            "proxy", "ICE proxy started for the manager 127.0.0.1:%i"
            % system.ports["frontend"],
            "ov_cc_ice_proxy: started with the configuration of ov_cc")
        ok &= system.expect_log(
            "mixer", "mixer started for the manager 127.0.0.1:%i"
            % system.ports["backend"],
            "ov_cc_mixer: started with the configuration of ov_cc")
        ok &= system.expect_log(
            "vad", "VAD started for the manager 127.0.0.1:%i"
            % system.ports["vad"],
            "ov_cc_vad: started with the configuration of ov_cc")

        ok &= system.expect_log(
            "merge", "merges started for the manager 127.0.0.1:%i"
            % system.ports["merge"],
            "ov_cc_merge: started with the configuration of ov_cc")

        # --- and with it they find each other

        ok &= system.expect_log(
            "vocs", re.compile(r"ICE proxy \S+ registered at socket"),
            "ov_cc_vocs: the ICE proxy is registered")
        ok &= system.expect_log(
            "vocs", re.compile(r"mixer \S+ registered at socket"),
            "ov_cc_vocs: the mixer is registered")
        ok &= system.expect_log(
            "vocs", "voice detection registered",
            "ov_cc_vocs: the voice detection is registered")
        ok &= system.expect_log(
            "vocs", "merge service registered",
            "ov_cc_vocs: the merge service is registered")

        try:
            ws = Websocket(system.ports["web"], "localhost", "/api")
            ws.send({"event": "login", "uuid": "smoke-4", "client": "smoke",
                     "parameter": {"user": "admin",
                                   "password": "not the password"}})
            response = ws.receive()
            if "smoke-4" != response.get("uuid") or "error" not in response:
                ok = False
                fail("ov_cc_vocs: login with a wrong password: %r" % response)
            else:
                log("ov_cc_vocs: login with a wrong password is refused")
            ws.close()
            ws = Websocket(system.ports["web"], "localhost", "/api")
            ws.send({"event": "login", "uuid": "smoke-5", "client": "smoke",
                     "parameter": {"user": "admin",
                                   "password": System.PASSWORDS["admin"]}})
            response = ws.receive()
            if "smoke-5" != response.get("uuid") or "error" in response:
                ok = False
                fail("ov_cc_vocs: login of a user of ov_cc: %r" % response)
            else:
                log("ov_cc_vocs: a user of the DB of ov_cc logs in")
            ws.close()
        except Exception as error:  # whatever went wrong is a failure
            ok = False
            fail("ov_cc_vocs: %s" % error)

        # --- SIGTERM ends each of them with exit code 0

        before = len(failures)
        for key in ("merge", "vad", "mixer", "proxy", "vocs", "cc"):
            system.stop(key)
        ok &= before == len(failures)

    except Exception as error:  # whatever went wrong is a failure
        ok = False
        fail("ov_cc and its services: %s" % error)

    finally:
        if not ok:
            system.print_logs()
        system.close()


def check_mfa():
    """ov_mfa with a copy of its config (it saves its DB), over TLS"""

    name = "ov_mfa"
    work = tempfile.mkdtemp(prefix="ov_smoke_")
    logfile = os.path.join(work, name + ".log")
    process = None

    try:
        source = os.path.join(ROOT, "src", "service", name, "config")
        config_dir = os.path.join(work, "config")
        shutil.copytree(source, config_dir)
        # (copied with the modes of the checkout)
        not_writable_by_others(config_dir)

        with open(os.path.join(config_dir, "domains", "localhost.json"), "w") as f:
            json.dump(
                {
                    "name": "localhost",
                    "path": os.path.join(ROOT, "src", "service", name, "HTML"),
                    "certificate": {
                        "file": os.path.join(
                            ROOT, "resources", "certificate", "openvocs.test.crt"
                        ),
                        "key": os.path.join(
                            ROOT, "resources", "certificate", "openvocs.test.key"
                        ),
                    },
                },
                f,
            )

        port = free_port()

        with open(os.path.join(config_dir, "default_config.json")) as f:
            config = json.load(f)

        config["io"]["domain"]["path"] = os.path.join(config_dir, "domains")
        config["db"]["path"] = config_dir
        config["webserver"]["socket"]["port"] = port

        config_file = os.path.join(work, "config.json")
        with open(config_file, "w") as f:
            json.dump(config, f)
        os.chmod(config_file, 0o600)

        process = start(name, config_file, logfile)
        if not process:
            return

        if not wait_for_port(process, port):
            fail("%s does not listen at port %i" % (name, port))
            tail(logfile)
            return

        ws = Websocket(port, "localhost")

        ws.send(
            {
                "event": "login",
                "uuid": "smoke-1",
                "parameter": {"user": "admin", "password": "not the password"},
            }
        )
        response = ws.receive()
        if "smoke-1" != response.get("uuid") or "error" not in response:
            fail("%s: login with a wrong password: %r" % (name, response))
        else:
            log("%s: login with a wrong password is refused" % name)

        ws.send({"event": "no_such_event", "uuid": "smoke-2"})
        response = ws.receive()
        if "smoke-2" != response.get("uuid") or "error" not in response:
            fail("%s: unknown event: %r" % (name, response))
        else:
            log("%s: an unknown event is answered with an error" % name)

        ws.close()

    except Exception as error:  # whatever went wrong is a failure
        fail("%s: %s" % (name, error))
        tail(logfile)

    finally:
        if process:
            stop(name, process, logfile)
        shutil.rmtree(work, ignore_errors=True)


def check_starts(name, config):
    work = tempfile.mkdtemp(prefix="ov_smoke_")
    logfile = os.path.join(work, name + ".log")
    try:
        process = start(name, os.path.join(ROOT, config), logfile)
        if process:
            time.sleep(2)
            stop(name, process, logfile)
    finally:
        shutil.rmtree(work, ignore_errors=True)


def not_writable_by_others(top):
    """Take the write bits of group and others from top and all below it,
    directories as well: who may write to a directory of domains may add one
    (ov_domain_load() refuses it). Links are not followed."""
    for path, _, files in os.walk(top):
        for p in [path] + [os.path.join(path, f) for f in files]:
            if os.path.islink(p):
                continue
            mode = os.stat(p).st_mode
            if mode & 0o022:
                os.chmod(p, stat.S_IMODE(mode) & ~0o022)


def files_of_the_user_only():
    """A checkout may leave files and directories writable by anybody (the
    GitLab docker runner checks out with umask 0): the services refuse
    configs, directories of configs and secrets anybody can write, as they
    should. The same goes for the directories made from now on, whatever the
    umask of the user is (002 at some systems)"""
    os.umask(0o022)
    for top in [os.path.join(ROOT, "src", "service"),
                os.path.join(ROOT, "resources", "certificate")]:
        not_writable_by_others(top)


def main():
    if not getattr(ssl, "HAS_TLSv1_3", False):
        print("[SMOKE  ] this python has no TLS 1.3 (%s), which the "
              "services require" % ssl.OPENSSL_VERSION)
        return 1

    files_of_the_user_only()

    check_mfa()
    for name, config in SERVICES.items():
        check_starts(name, config)
    check_system()

    if failures:
        print("[SMOKE  ] %i failed" % len(failures))
        return 1

    print("[SMOKE  ] all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
