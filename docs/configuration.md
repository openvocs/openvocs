# Configuration of the openvocs services

This document explains how the services of this repository are configured:
which files exist, who reads them, which keys they contain, and what the
defaults are. It describes the code of this repository. Where the code and an
example or README differ, the code is documented and a "Note:" tells the
difference.

Other repositories (SIP gateway, PBX, recorder, pro plugins) have their own
`docs/configuration.md`. They use the shared parts described here.

Contents

1. [Overview](#1-overview)
2. [Minimal examples](#2-minimal-examples)
3. [Common rules](#3-common-rules)
4. [Shared sections: log, io, webserver, domain files](#4-shared-sections)
5. [The config file of ov_cc](#5-the-config-file-of-ov_cc)
6. [The shared daemon config /etc/openvocs/config.yaml](#6-the-shared-daemon-config)
7. [Configurations stored at ov_cc (config_store.json)](#7-configurations-stored-at-ov_cc)
8. [Type vocs (ov_cc_vocs)](#8-type-vocs-ov_cc_vocs)
9. [Type ice_proxy (ov_cc_ice_proxy)](#9-type-ice_proxy-ov_cc_ice_proxy)
10. [Type mixer (ov_cc_mixer)](#10-type-mixer-ov_cc_mixer)
11. [Type vad (ov_cc_vad)](#11-type-vad-ov_cc_vad)
12. [Type interconnect (ov_cc_interconnect)](#12-type-interconnect-ov_cc_interconnect)
13. [ov_mfa](#13-ov_mfa)
14. [The user DB (users, roles, loops)](#14-the-user-db)
15. [Web client config config_vocs.js](#15-web-client-config-config_vocsjs)
16. [Files referenced by the configuration](#16-files-referenced-by-the-configuration)
17. [Security notes and production settings](#17-security-notes-and-production-settings)
18. [Common mistakes and troubleshooting](#18-common-mistakes-and-troubleshooting)

---

## 1. Overview

### Programs

| Program | What it does | Where its configuration comes from |
|---|---|---|
| `ov_cc` | Control: users, roles, loops, configurations of all services, log store, admin web page (port 1445) | Its own file, `/etc/openvocs/ov_cc/config.json` |
| `ov_cc_vocs` | Web server and API of the voice clients; manager of ICE proxies, mixers and VAD | `/etc/openvocs/config.yaml` (how to reach ov_cc), plus configuration of type `vocs` from ov_cc |
| `ov_cc_ice_proxy` | WebRTC (ICE, DTLS-SRTP) connections of the browsers | `/etc/openvocs/config.yaml`, plus type `ice_proxy` from ov_cc |
| `ov_cc_mixer` | Mixes the loops of one user; one process per user at the same time | `/etc/openvocs/config.yaml`, plus type `mixer` from ov_cc |
| `ov_cc_vad` | Voice activity detection: tells which loops have a talker | `/etc/openvocs/config.yaml`, plus type `vad` from ov_cc |
| `ov_cc_interconnect` | Connects loops with another openvocs instance | `/etc/openvocs/config.yaml`, plus type `interconnect` from ov_cc |
| `ov_mfa` | Stand-alone second-factor (WebAuthn) login service, not packaged | Its own file |

All services except `ov_cc` and `ov_mfa` are *daemons of ov_cc*. They connect
to ov_cc, log in, register with a type and a name, and then get their
configuration from ov_cc. They start working once they have one. They keep
running with the last configuration if ov_cc goes away.

### File formats

`ov_config_load` (`src/lib/ov_net/src/ov_config.c`) picks the format by the
file name ending (not case-sensitive):

| Ending | Format |
|---|---|
| `.json` | JSON |
| `.toml` | TOML |
| anything else, or none | YAML |

JSON is valid YAML too. The configurations that ov_cc stores and sends are
JSON (`config_store.json`). The top level of every config file must be an
object.

YAML is read as YAML 1.2: only `true` and `false` are booleans. `yes`, `no`,
`on`, `off`, `y` and `n` are strings, so a bool setting written that way is
not set. The parser logs a warning for each of these words when it is not
quoted (`YAML: yes is a string, not a boolean ...`). When openvocs writes
YAML, it quotes these words, so YAML 1.1 readers see strings too.

### Default file locations after installation

These are created by `ov_config.sh` (`resources/debian/scripts/ov_config.sh`,
installed as `/etc/openvocs/ov_config.sh`), see [section 16](#16-files-referenced-by-the-configuration).

| File | Used by |
|---|---|
| `/etc/openvocs/ov_cc/config.json` | ov_cc |
| `/etc/openvocs/ov_cc/domains/domain.json` | ov_cc (web page certificate) |
| `/etc/openvocs/config.yaml` | ov_cc_vocs, ov_cc_ice_proxy, ov_cc_mixer, ov_cc_vad, ov_cc_interconnect (also SIP gateway and PBX of other repositories) |
| `/var/lib/openvocs/ov_cc/config_store.json` | ov_cc: the configurations of all daemons |
| `/etc/openvocs/ov_cc_vocs/domains/domain.json` | ov_cc_vocs (web client certificate) |
| `/etc/openvocs/ov_cc_interconnect/mixer_config.json` | mixers of `ov_cc_interconnect_mixer@.service`; not created by ov_config.sh |
| `/srv/openvocs/HTML/config_vocs.js` | the web client in the browser |

### Packages and the default configuration

Since 4.5.0 each service is a package of its own (deb and rpm):

| Package | Content | Its configuration, created if missing |
|---|---|---|
| `openvocs-common` | libraries, tools (`ov_password` ...), `ov_config.sh`, the user `openvocs`, `openvocs.target` | none |
| `openvocs-cc` | ov_cc, its unit, its web page, the example users (`/usr/share/openvocs/ov_cc/auth`) | `ov_cc/config.json`, `ov_cc/domains/domain.json`, `config_store.json` |
| `openvocs-vocs` | ov_cc_vocs, its unit, the web client with `config_vocs.js` | `config.yaml`, `ov_cc_vocs/domains/domain.json`, `certificate/<name>.crt` |
| `openvocs-ice-proxy` | ov_cc_ice_proxy, its unit | `config.yaml`, `certificate/<name>.crt` |
| `openvocs-mixer` | ov_cc_mixer, `ov_cc_mixer.target` and `ov_cc_mixer@.service` | `config.yaml` |
| `openvocs-vad` | ov_cc_vad, its unit | `config.yaml` |
| `openvocs-interconnect` | ov_cc_interconnect, its targets and the units of its mixers (needs `openvocs-mixer`) | `config.yaml` |
| `openvocs` | nothing: installs all of the above | |

`openvocs-services` and `openvocs-config` (the layout up to 4.4.2) are empty
transitional packages (deb) or obsoleted (rpm).

When a service package is installed or updated it runs
`/usr/lib/openvocs/ov_config_service.sh <service>`. If the files of the last
column exist, nothing is created or changed. Otherwise it runs
`ov_config.sh --service <service>`, which creates only the files that are
missing, never replaces one, and takes the name of the last run of
ov_config.sh (`/var/lib/openvocs-config/parameters`) or else the host name
(`hostname -f`, or `uname -n`). Every service also gets what it needs to log in
at ov_cc (`services/`, the users `ov_services` and `ov_vocs`); ov_cc_vocs and
the ICE proxy also get the certificate of the host. If it fails, the package is
installed anyway and tells to run `ov_config.sh <name of the server>` by hand.
The services are neither enabled nor started, and an update does not restart
the ones which run (`systemctl restart openvocs.target`).

Ownership: the configuration in `/etc/openvocs` belongs to `root:openvocs`,
directories 0750, files 0640: the services read it, none of them can change
it (all of them run as the one user `openvocs`, a service which was taken
over could replace what another one reads otherwise). `/etc/openvocs` itself
is `root:openvocs` 1775. Run by a package, `ov_config.sh --service` sets this
for what it created; the full run `ov_config.sh <name>` for all of
`/etc/openvocs` (links are not followed). What the services write is theirs:
`/var/lib/openvocs` and `/var/log/openvocs` belong to `openvocs`, also the DB
of ov_cc in `/var/lib/openvocs/ov_cc/db` (0700). `/var/lib/openvocs-config`
(what ov_config.sh created, its backups, copies of secrets) is root, 0700;
`/var/lib/openvocs/ov_config` of 4.5.7 and before is moved there if it is a
directory of root, else it is left as it is.

ov_cc gets `control/admins: ["admin"]` from ov_config.sh, and
`daemon_identities` which bind `ov_vocs` to the type `vocs`: whoever got its
password registers as no other daemon. The services of other hosts log in as
`ov_services` with the name of their host: bind that user to the names of
your hosts (see "Who may connect a daemon" in 5.1) once they are known, else whoever got
its password registers as any of them and gets its configuration. Without `admins` each admin of a domain is one of the control, sees
the configurations of all daemons and creates domains (ov_cc logs a warning):
set it with several tenants.

The password of the user `admin`: the full run shows it once. A package
(`--service cc`) does not, its output ends up in the logs of apt and zypper:
it writes it to `/var/lib/openvocs-config/admin_password` (root, 0600).
Read it and remove the file.

`OV_CONFIG_SKIP=1` in the environment of the installation: no configuration
is created (`ov_config_service.sh` does nothing), e.g. for an image which is
installed on several hosts. Run `ov_config.sh` on each host then.

Modules: `ov_config_service.sh daemon` is for the package of any daemon of
ov_cc which reads `config.yaml` (as `mixer`): it creates `config.yaml` and the
login of the services if they are missing, and never replaces anything. Its
postinst (`%post`) runs

```
[ -x /usr/lib/openvocs/ov_config_service.sh ] &&
    /usr/lib/openvocs/ov_config_service.sh daemon || true
```

and the package depends on `openvocs-common (>= 4.5.0)` (rpm:
`Requires: openvocs-common >= 4.5.0`).

### How a service finds its file

Each service takes the config file with `-c`:

```
<service> [-c <config file>]
<service> -v          # print the version
```

Anything else (an unknown option, an extra argument) prints
`usage: <name> [-c <config file>] [-v]` and the program exits. It does not fall
back to the default file in that case.

Without `-c` the built-in default is used. Builds of the packages
(`OV_BUILD_MODE=STRIP`, or `make OV_SERVICE_CONFIG_DIR=<dir>`) load
`/etc/openvocs/ov_cc/config.json` (ov_cc) and `/etc/openvocs/config.yaml` (the
daemons). Other builds use the ones of the source tree:

* ov_cc: `$OPENVOCS_ROOT/src/service/ov_cc/config/default_config.yaml`
* the daemons: `$OPENVOCS_ROOT/src/service/config/default_config.yaml`

These defaults use relative paths and test certificates. They are for
development only (start the services in the root of the repository).

`ov_cc_mixer` has more options: `-h HOST -p PORT [-l PASSWORD_FILE]`, see
[section 10](#10-type-mixer-ov_cc_mixer).

The systemd units (`resources/systemd/global`, installed in
`/usr/lib/systemd/system`; up to 4.5.4 in `/etc/systemd/system`) start:

| Unit | Command |
|---|---|
| `ov_cc.service` | `/usr/bin/ov_cc -c /etc/openvocs/ov_cc/config.json` |
| `ov_cc_vocs.service` | `/usr/bin/ov_cc_vocs -c /etc/openvocs/config.yaml` |
| `ov_cc_ice_proxy.service` | `/usr/bin/ov_cc_ice_proxy -c /etc/openvocs/config.yaml` |
| `ov_cc_mixer@N.service` (N = 1..10 in `ov_cc_mixer.target`) | `/usr/bin/ov_cc_mixer -c /etc/openvocs/config.yaml` |
| `ov_cc_vad.service` | `/usr/bin/ov_cc_vad -c /etc/openvocs/config.yaml` |
| `ov_cc_interconnect.service` | `/usr/bin/ov_cc_interconnect -c /etc/openvocs/config.yaml` |
| `ov_cc_interconnect_mixer@N.service` | `/usr/bin/ov_cc_mixer -c /etc/openvocs/ov_cc_interconnect/mixer_config.json` (only if that file exists) |

`openvocs.target` starts ov_cc, ov_cc_vocs, ov_cc_ice_proxy,
`ov_cc_mixer.target` and ov_cc_vad, those which are installed (`Wants=`).
`ov_cc_interconnect.target` is separate.
A unit of the same name in `/etc/systemd/system` overrides the one of the
package; changes are made with `systemctl edit <unit>`. An update from 4.5.4
or before enables each unit again which was enabled, so that its links point
to the new path (`/usr/lib/openvocs/ov_relink_units.sh`).
All units run as user and group `openvocs`. They are sandboxed with
`ProtectSystem=strict`; the writable paths are:

| Unit | ReadWritePaths | InaccessiblePaths |
|---|---|---|
| ov_cc | `/var/lib/openvocs /var/log/openvocs` (its configuration in `/etc/openvocs/ov_cc` is read only) | `/var/lib/openvocs/ov_cc_vocs`, `/var/lib/openvocs/sessions`, `/var/lib/openvocs-config` |
| ov_cc_vocs | `/var/lib/openvocs /var/log/openvocs` (and `/etc/openvocs/ov_mc_vocs` if it still exists) | `/etc/openvocs/ov_cc`, `services/control.key`, `/var/lib/openvocs/ov_cc`, `/var/lib/openvocs/license`, `/var/lib/openvocs-config` |
| all others | `/var/log/openvocs` (`fail2ban.log` read only) | `/etc/openvocs/ov_cc`, `/etc/openvocs/ov_cc_vocs`, `services/control.key`, `services/password_vocs`, `/var/lib/openvocs`, `/var/lib/openvocs-config`; the mixers and the VAD also `/etc/openvocs/certificate` |

Each mixer handles one user at a time. For more users at the same time, add
more `ov_cc_mixer@N` instances.

### When changes take effect

| What changed | Effect |
|---|---|
| A local config file (`ov_cc/config.json`, `config.yaml`, `mixer_config.json`, ov_mfa) | Restart of the service. There is no SIGHUP reload. SIGINT and SIGTERM stop the service. |
| A configuration stored at ov_cc (web page, or event `set_configuration`) | Live. ov_cc saves it to `config_store.json` and sends `configuration_changed` to the daemon, which fetches it and restarts its work with it. An identical configuration changes nothing. |
| Users, roles, loops (at ov_cc) | Live. ov_cc sends them to every connected ov_cc_vocs. |
| Plugins (`plugins/load`) | Loaded at the start of a service (for the vocs: at each start with a new configuration). |
| Domain files, certificates | Read when the service (or the vocs with a new configuration) starts. |
| Password files (frontend, backend, VAD) | Read again at every login of a proxy, mixer or VAD. |
| TURN secret file | Read again for every set of credentials. |

---

## 2. Minimal examples

### /etc/openvocs/ov_cc/config.json

```json
{
  "log": { "systemd": true, "file": "stdout", "level": "info" },
  "io": { "domain": { "path": "/etc/openvocs/ov_cc/domains" } },
  "control": {
    "domain": "voice.example.org",
    "path": "/var/lib/openvocs/ov_cc",
    "messages": {
      "path": "/var/log/openvocs/messages",
      "key": "/var/lib/openvocs/ov_cc/log.key",
      "days": 10,
      "max_mb": 10240
    },
    "daemon_users": ["ov_services"],
    "vocs_users": ["ov_vocs"],
    "daemon_identities": [
      { "user": "ov_services", "name": "host1" },
      { "user": "ov_vocs", "type": "vocs", "name": "host1" }
    ],
    "socket": { "host": "127.0.0.1", "port": 11600, "type": "TLS" },
    "certificate": {
      "certificate": "/etc/openvocs/services/control.crt",
      "key": "/etc/openvocs/services/control.key",
      "ca": { "client_ca": "/etc/openvocs/services/services.crt" }
    },
    "ldap": { "enabled": false }
  },
  "db": {
    "path": "/var/lib/openvocs/ov_cc/db",
    "timeout": { "state snapshot (sec)": 60, "auth snapshot (sec)": 300 },
    "password": { "length": 32 }
  },
  "webserver": {
    "socket": { "host": "voice.example.org", "port": 1445, "type": "TLS" }
  }
}
```

### /etc/openvocs/config.yaml (all daemons of one host)

```yaml
log:
  systemd: true
  file: stdout
  level: info

control:
  name: "host1"
  socket:
    host: "127.0.0.1"
    port: 11600
    type: TLS
  certificate:
    certificate: "/etc/openvocs/services/services.crt"
    key: "/etc/openvocs/services/services.key"
    ca:
      file: "/etc/openvocs/services/control.crt"
  login:
    user: "ov_services"
    path: "/etc/openvocs/services/password"
  login_vocs:
    user: "ov_vocs"
    path: "/etc/openvocs/services/password_vocs"
```

### config_store.json (shortened, one host "host1")

```json
{
  "vocs": {
    "host1": {
      "domain": "voice.example.org",
      "io": { "domain": { "path": "/etc/openvocs/ov_cc_vocs/domains" } },
      "webserver": { "socket": { "host": "voice.example.org", "port": 443, "type": "TLS" } },
      "db": { "path": "/var/lib/openvocs/ov_cc_vocs",
              "timeout": { "state snapshot (sec)": 60, "auth snapshot (sec)": 300 } },
      "session": { "path": "/var/lib/openvocs/sessions" },
      "frontend": { "socket": { "host": "127.0.0.1", "port": 11601, "type": "TCP" },
                    "password": { "path": "/etc/openvocs/services/password_media" } },
      "backend":  { "socket": { "host": "127.0.0.1", "port": 11602, "type": "TCP" },
                    "password": { "path": "/etc/openvocs/services/password_media" } },
      "vad":      { "socket": { "host": "127.0.0.1", "port": 11603, "type": "TCP" },
                    "password": { "path": "/etc/openvocs/services/password_media" } }
    }
  },
  "ice_proxy": {
    "host1": { "proxy": {
      "multiplexing": true,
      "manager":  { "host": "127.0.0.1", "port": 11601, "type": "TCP" },
      "login":    { "path": "/etc/openvocs/services/password_media" },
      "external": { "host": "192.0.2.10", "port": 30001, "type": "UDP" },
      "internal": { "host": "192.0.2.10", "port": 0, "type": "UDP" },
      "ssl": { "certificate": "/etc/openvocs/certificate/voice.example.org.crt",
               "key": "/etc/openvocs/certificate/voice.example.org.key" }
    } }
  },
  "mixer": {
    "host1": { "mixer": {
      "manager": { "host": "127.0.0.1", "port": 11602, "type": "TCP" },
      "login":   { "path": "/etc/openvocs/services/password_media" },
      "agc": { "enabled": true },
      "vad": { "enabled": true },
      "rtp_keepalive": true
    } }
  },
  "vad": {
    "host1": { "vad": {
      "socket": { "host": "127.0.0.1", "port": 11603, "type": "TCP" },
      "login":  { "path": "/etc/openvocs/services/password_media" }
    } }
  }
}
```

---

## 3. Common rules

### Config file checks

`ov_config_load` refuses or warns about a config file:

| Situation | Effect | Log message |
|---|---|---|
| Not a regular file | refused | `config %s is not a regular file` |
| Writable by anybody | refused | `config %s is writable by anybody - not used` |
| Larger than 64 MiB | refused | `config %s exceeds %zu bytes` |
| Parse error | refused | `config %s is no valid %s: %s (line %zu, column %zu)` |
| Top level not an object | refused | `config %s has no keys and values (read as %s)` |
| Owner is neither root nor the user of the service | warning | `config %s is owned by another user (%u), who may change it` |
| Writable by its group | warning | `config %s is writable by its group` |
| Readable by anybody | warning | `config %s is readable by anybody, secrets in it are not (chmod o-r)` |

### Socket objects

A socket is an object `{ "host": ..., "port": ..., "type": ... }`.

* `type` is one of `TCP`, `UDP`, `TLS`, `DTLS`, `LOCAL` (not case-sensitive).
* `port` is 0..65535. `LOCAL` needs no port.
* `"host": null` counts as no host.
* If one field is invalid, the whole socket silently becomes empty. No error is
  logged at that point; the service later complains about a missing socket.

Sockets that use TLS (the control socket and the I/O sockets of frontend,
backend, VAD) may also have these keys next to `socket`:

| Key | Meaning |
|---|---|
| `domain` | Server name expected in the certificate of the peer (client side) |
| `certificate/certificate`, `certificate/key` | Own certificate and key |
| `certificate/ca/file`, `certificate/ca/path` | CA to verify the peer (client side) |
| `certificate/ca/client_ca` | CA of client certificates (server side) |
| `pqc` | `hybrid` (default), `strict` or `classical`: key exchange groups. An invalid value logs an error and `strict` is used. |
| `allow_tls12` | Allow TLS 1.2 in addition to TLS 1.3 |
| `no_client_cert` | Do not require a client certificate (server side) |
| `verify_depth` | 0..255 |
| `auto_reconnect` | Client side |

### Plaintext logins (`plaintext`)

Every connection that carries a login (control socket, frontend, backend, VAD,
manager of proxy/mixer/VAD, interconnect mixer socket) follows one rule:

* TLS and `LOCAL` sockets are always allowed.
* TCP is allowed only on a loopback address (127.0.0.0/8, ::1).
* TCP on another address is refused:
  `... refused: a login over TCP is sent in the clear, it is allowed at a
  loopback address only. Use TLS, or set "plaintext" : true ...`
* With `"plaintext": true` next to the socket it is allowed, with a warning.

The default installation puts ov_cc_vocs, ICE proxy, mixers and VAD on one host
and uses TCP on 127.0.0.1. If you split them across hosts, use TLS.

### Password files of the media services

The ICE proxy, the mixers, the VAD and the interconnect read password files
whose path comes from ov_cc. Such a path must:

* be absolute and below `/etc/openvocs/services/` (build option
  `make OV_SERVICE_PASSWORD_DIR=<dir>` changes the directory),
* contain no `..` and no symbolic link,
* be a readable regular file,
* not be named `password_vocs`, and not end in `.key`, `.pem` or `.crt`.

The password is the first line of the file. A file with rights for group or
others logs `password file %s is accessible by others (chmod 600)`. A file that
holds the password of the examples is warned about too.

The reason: whoever controls the configuration at ov_cc must not be able to
make a service read (and send) an arbitrary file of its host.

The examples (`src/service/config/config_store.example.json`, the
interconnect examples) name `/etc/openvocs/services/password_media`, as
ov_config.sh does. For development without the packages, copy
`src/service/config/proxy_password` there (mode 0600), or build with
`make OV_SERVICE_PASSWORD_DIR=$OPENVOCS_ROOT/src/service/config/` and use the
full path of the file.

ov_cc_vocs itself (frontend/backend/VAD password) has no such directory rule.

### Debug socket `cc`

The configurations of ice_proxy, vad and interconnect accept an optional `cc`
socket. The service sends a copy of every event to it, without passwords. It is
for debugging only and follows the plaintext rule.

---

## 4. Shared sections

### 4.1 `log` (all services)

Read by `ov_config_log_from_value` (`src/lib/ov_value/src/ov_config_log.c`).
If there is no `log` key, the top level of the file is read instead.

| Key | Type | Default | Values | Meaning |
|---|---|---|---|---|
| `log/level` | string | `info` | `emergency`, `alert`, `critical`, `error`, `warning`, `notice`, `info`, `debug`, `dev` | Level of the local output. Unknown values log `Unknown log level "%s" - level "info" is used`. |
| `log/systemd` | bool | false | | Write to the systemd journal. Another type (for example `yes`) logs an error and logs to stdout. |
| `log/file` | string or object | stdout | `"stdout"`, `"stderr"`, or a path | A path is opened in append mode, mode 0640, links are not followed. On failure: `Could not open log file %s: %s - logging to stderr`. Another type logs an error and logs to stdout. |
| `log/file/file` | string | | | The path when `file` is an object. |
| `log/format` (or `log/file/format`) | string | `text` | `text`, `json` | Other values fall back to `text`. |
| `log/messages_per_file` | integer | 10000 when rotation is on | 0 = default | Rotation of a log file. Only for a real path, and only if this key or `num_files` is set. |
| `log/num_files` | integer | 5 | 0 = default | Number of rotated files to keep. |
| `log/forward` | string | all levels | a level name | Last level that is sent to ov_cc. For example `info` does not send `debug`. Independent of `level`. |
| `log/custom/<module>` | object | | `level`, `systemd`, `file`, `format`, `functions/<function>/{...}` | Other settings for one module (source file) or one function. |

Every daemon sends all its log messages to ov_cc, whatever `log/level` is
(`level` is only for the local output). Limit this with `log/forward`. ov_cc
stores them, see [5.3](#53-controlmessages-the-log-store).

`ov_cc_mixer` started with `-h`/`-p` and without `-c` uses a fixed log config:
stdout, level `error`.

### 4.2 `io` (ov_cc, ov_cc_vocs, and the daemons)

Read by `ov_io_config_from_value` (`src/lib/ov_io/src/ov_io.c`). For
ov_cc_vocs this section is part of the vocs configuration at ov_cc. All limits
are optional; 0, a negative value or a wrong type means "default".

| Key | Default | Meaning |
|---|---|---|
| `io/domain/path` | none | Directory of domain files ([4.4](#44-domain-files)). Required for an HTTPS server: `Cannot open HTTPs port without domains.` |
| `io/limits/reconnect (usec)` | 3 s | Reconnect interval of outgoing connections. |
| `io/limits/connect_timeout_usec` | 5 s | Timeout of an outgoing connect. |
| `io/limits/timeout (usec)` | 3 s | Interval of the timeout checks. |
| `io/limits/threadlock_timeout_usec` | 300 ms | |
| `io/limits/max_send_queue_bytes` | 16 MiB | Per connection. |
| `io/limits/max_recv_buffer_bytes` | 4 MiB | |
| `io/limits/max_websocket_message_bytes` | 4 MiB | |
| `io/limits/incomplete_timeout_usec` | 60 s | An incomplete message is dropped after this time. |
| `io/limits/max_connections` | 4096 | |
| `io/limits/max_connections_per_ip` | 0 (no limit) | Per IP address, or per IPv6 /64. |
| `io/limits/max_total_buffer_bytes` | 256 MiB | Of all send queues; what is received is limited per connection. |
| `io/limits/max_unauthenticated_bytes` | 64 KiB | What an accepted WebSocket connection which is not logged in (and has no client certificate) may hold of a message or JSON value, twice this of a frame. Larger messages close it with 1009. At most `max_websocket_message_bytes`. |
| `io/limits/idle_timeout_usec` | 300 s | Idle: only for connections that are not logged in. Also the time output queued for any accepted connection, logged in or not, may stay unsent (none of it sent) before the connection is closed; a file sent waits `timeout_usec`, 30 s at least. |
| `io/limits/auth_timeout_usec` | 0 (never) | Time a connection has to log in. |
| `io/http message/...` | ov_http defaults (body max 1 MB) | HTTP parser limits: `buffer/{size,max_cache}`, `header/{capacity,method,lines,max}`, `transfer/max`, `chunk/max`, `body/max`. |

### 4.3 `webserver` (ov_cc, ov_cc_vocs)

Read by `ov_io_https_config_from_value`.

| Key | Type | Default | Meaning |
|---|---|---|---|
| `webserver/socket/host` | string | none | Listen address. |
| `webserver/socket/port` | int | none | ov_cc: 1445. ov_cc_vocs: 443 (needs `CAP_NET_BIND_SERVICE`, which the unit grants). |
| `webserver/socket/type` | string | | Ignored: the web server is always HTTPS (TLS). The examples write `TLS`. |
| `webserver/require_origin` | bool | false | Refuse WebSocket upgrades without an `Origin` header. An `Origin` that is present is always checked (https, same host and port). |

### 4.4 Domain files

A directory (`io/domain/path`) with one JSON file per web domain. Read by
`ov_domain_config_from_value` (`src/lib/ov_io/src/ov_domain.c`). Files whose
name starts with a dot are skipped. A file that is not JSON is ignored
(`DOMAIN LOAD, file %s is no JSON, ignored.`). Do not keep backups in this
directory: every file is read.

```json
{
  "name": "voice.example.org",
  "path": "/srv/openvocs/HTML",
  "certificate": {
    "file": "/etc/openvocs/certificate/voice.example.org.crt",
    "key": "/etc/openvocs/certificate/voice.example.org.key"
  }
}
```

| Key | Type | Required | Meaning |
|---|---|---|---|
| `name` | string | yes | Host name (SNI) of the domain. 1..253 bytes, no spaces, control characters, `/`, `\` or `..`. Must be unique (case-insensitive). |
| `path` | string | yes | Document root. A readable directory, not `/`. |
| `certificate/file` | string | yes | PEM certificate (chain). |
| `certificate/key` | string | yes | Private key. Group or other rights log `Private key %s has overly permissive mode %04o`. |
| `certificate/authority/file`, `certificate/authority/path` | string | no | CA. |
| `default` | bool | no (false) | Default domain for clients without SNI. Only one may be the default. |
| `pqc` | string | no (`hybrid`) | `hybrid`, `strict` or `classical`. An invalid value makes the domain invalid. |
| `csp/origins` | array of strings | no | At most 8 other servers the pages use, e.g. the backup signaling server of `config_vocs.js`: `"wss://host[:port]"` or `"https://host[:port]"`, nothing else (no path, no wildcard). They are added to `connect-src` and `media-src` of the Content-Security-Policy; one of `https://` is accepted as `Origin` of a WebSocket (the page of that server connecting here). An invalid one makes the domain invalid. |

The keys may also be inside a `domain` object. The web servers use TLS 1.3
only. If any domain file is invalid, the service does not start (or the vocs
does not start with that configuration).

The ov_cc `control/domain` and the vocs `domain` must match the `name` of one
domain file.

---

## 5. The config file of ov_cc

`/etc/openvocs/ov_cc/config.json`. Sections: `log` ([4.1](#41-log-all-services)),
`io` ([4.2](#42-io-ov_cc-ov_cc_vocs-and-the-daemons)),
`webserver` ([4.3](#43-webserver-ov_cc-ov_cc_vocs)), `control`, `db`.

### 5.1 `control`

Read by `ov_core_config_from_value` (`src/lib/ov_core/src/ov_core.c`). The old
name `central` is still accepted; `control` wins if both exist.

| Key | Type | Default | Limits | Meaning |
|---|---|---|---|---|
| `control/domain` | string | none | required | Domain of the admin web page; must match a domain file. It is also the TLS server name of the daemon socket. Missing: `No domain input to enable control module`. |
| `control/path` | string | `/var/lib/openvocs/ov_cc` | < PATH_MAX | State directory of ov_cc: `config_store.json`, `accepted.json`, `reset_mfa`, sessions (`cc_web/`, `cc_daemon/`), and by default the log store. Installed: `/var/lib/openvocs/ov_cc`. |
| `control/socket/{host,port,type}` | socket | none | required | Listener for the daemons. Port 11600, type TLS in the installation. |
| `control/certificate/certificate`, `control/certificate/key` | path | none | required with TLS | Certificate of ov_cc for the daemons. |
| `control/certificate/ca/client_ca` | path | none | required with TLS | CA (or the certificate itself) of the daemon client certificates. `ca/file` and `ca/path` are not used here. |
| `control/plaintext` | bool | false | | Allow TCP on a non-loopback address ([3](#plaintext-logins-plaintext)). |
| `control/webauthn/require_user_verification` (or `webauthn/require_user_verification` at the top level) | bool | false | | The WebAuthn login of the web page needs user verification (PIN, biometrics), not only presence. The key of `control` wins. |
| `control/pqc`, `control/allow_tls12`, `control/no_client_cert`, `control/verify_depth` | | `pqc` hybrid | | TLS options of the daemon socket. |
| `control/admins` | array of strings | not set: every domain admin | at most 16 names, each < 256 bytes | Admins of the control. They see and change all configurations, with the passwords inside. |
| `control/daemon_users` | array of strings | `["ov_services"]` | 16 / 256 | Users (besides admins) that may connect a daemon. |
| `control/vocs_users` | array of strings | `["ov_vocs"]` | 16 / 256 | Users (besides admins) that may register as `vocs`. Only they get the password hashes of all users. |
| `control/daemon_identities` | array of objects | none | at most 64 | Binds users to the type and name they may register with, see below. |
| `control/limits/threads` | int | number of CPUs | max 10 | Worker threads. |
| `control/limits/threadlock_timeout_usec` | int | 500000 | | |
| `control/limits/response_usec` | int | 5000000 | | Timeout of a response. |
| `control/limits/message_queue_capacity` | int | 10000 | | |
| `control/limits/max_lifetime_usec` | int | 3600000000 (1 h) | | Sliding lifetime of web and daemon login sessions. |
| `control/messages/...` | object | see [5.3](#53-controlmessages-the-log-store) | | Encrypted log store. |
| `control/ldap/...` | object | disabled | | LDAP login and import, see [5.4](#54-controlldap). |
| `control/plugins/path` | string | `/usr/lib/openvocs/plugins` | | Directory of plugins. |
| `control/plugins/load/<name>` | object | none | name `[A-Za-z0-9_-]` | Loads `<path>/<name>.so` with this object as its configuration. The file must be a regular file, not writable by anybody. |
| `control/license` | bool or object | not configured | | See [5.5](#55-controllicense). |

Checks of the daemon socket at start:

* Certificates set but type not TLS: refused
  (`control with certificates, but the type of the socket is not TLS ...`).
* TLS without certificate, key or `client_ca`: refused
  (`control with TLS needs certificate, key and the CA of the daemons (client_ca)`).
* TCP not on loopback without `plaintext`: refused.

#### Who may connect a daemon

1. The user must be an admin of the control, or listed in `daemon_users`.
   For type `vocs` the user must be an admin or listed in `vocs_users`.
   A user of `daemon_users` is not a vocs.
2. With `daemon_identities`, a user that has entries may only register with the
   type and name of one of its entries. An entry without `type` or `name`
   allows any. Users without entries (admins too) are not bound.

```json
"daemon_identities": [
  { "user": "ov_mixer1",  "type": "mixer", "name": "host1" },
  { "user": "ov_services", "type": "vad" },
  { "user": "ov_vocs",     "type": "vocs" }
]
```

* Type: printable ASCII without spaces, at most 63 characters. Name: at most
  255 characters.
* An entry that is not usable, or more than 64 entries: ov_cc does not start
  (`control config: daemon_identities is not usable`).
* Without `daemon_identities`, ov_cc logs a warning at start. In that case any
  daemon user may register with any type and name, and so receive the
  configuration (with passwords) of any other service.

A daemon cannot change admins of a domain or project, nor users of `admins`,
`daemon_users` or `vocs_users`, through its DB (`db_changed`); ov_cc refuses
this. Change them at ov_cc.

#### Admins of the control

Admins see and change the configurations of all services at the ov_cc web page
(`https://<host>:1445`). Without `control/admins` every admin of any domain is
an admin of the control. Set `admins` if there are domains whose admins must not
see the others. An admin of a project only has access to the users, roles and
loops of that project.

The ov_cc web page always requires a second factor (WebAuthn). It is
registered at the first login, if an admin allowed it: the user has the key
`"mfa_enrol": true` in the DB (set by an admin with `db_update_key`, by
`reset_mfa`, and for the user `admin` of a new installation). Only an admin
who may set the password of the user sets it: the admin of a project not for
the admin of its domain. The key is removed with the registration. Without
it, a stolen password would be enough to register the authenticator of the
thief. Further authenticators are registered within 5 minutes after a login
with one (a connection somebody else took over later gets none). The voice
clients ask for the second factor as well when the vocs has `mfa`. Browsers
refuse WebAuthn on an IP address: use a host name.

`db_check_id_exists` (whether an id is free in any domain) answers an admin
30 times at once, then twice a second (error 5008 beyond).

### 5.2 `db` (ov_cc)

The DB of users, roles and loops. ov_cc is the source of this data; ov_cc_vocs
gets a copy. Read by `ov_vocs_db_config_from_value` and
`ov_vocs_db_persistance_config_from_value` (`src/lib/ov_vocs_db`).

| Key | Type | Default | Limits | Meaning |
|---|---|---|---|---|
| `db/path` | string | `/var/lib/openvocs/db` | < PATH_MAX | Directory with `auth/` and `state.json`. Installed: `/var/lib/openvocs/ov_cc/db` (up to 4.5.7 `/etc/openvocs/ov_cc`: ov_config.sh, run by the package, moves it). |
| `db/timeout/threadlock timeout (usec)` | number | 100000 | at most 1 h | Lock timeout of the persistence. |
| `db/timeout/state snapshot (sec)` | number | 0 (no periodic save) | at most 366 days | Periodic save of `state.json`. |
| `db/timeout/auth snapshot (sec)` | number | 0 (no own timer) | at most 366 days | Periodic save of `auth/`. With 0 an auth change is saved with the state snapshot. |
| `db/timeout/ldap_request_usec` | number (usec) | 5000000 | at most 1 h | Timeout of the LDAP requests of the user import. The old key `db/timeout/ldap` is still read if `ldap_request_usec` is not set. |
| `db/password/length` | int | 32 | at most 1024 | Bytes of hash and salt for new hashes. |
| `db/password/min_length` | int | 12 | at most 1024 | Minimum length (UTF-8 characters) of a new password. |
| `db/password/workfactor` | int | PBKDF2 with 600000 iterations | values below 1024 are raised to 1024 | PBKDF2-HMAC-SHA3-512 iterations, or scrypt N (a power of two, at most 2^20). |
| `db/password/blocksize` | int | 0 | at most 1024 | Setting this or `parallel` selects scrypt (r). |
| `db/password/parallel` | int | 0 | at most 32 | scrypt p. |
| `db/password/upgrade` | bool | true | | Re-hash old password records at login. |

Values out of range log `DB persistance config %s out of range - ignored` and the
default is used.

If the DB exists but cannot be loaded, or `state.json` is missing, ov_cc does
not start: `Failed to load the DB - not started.` (`state.json` holds the
authenticators of the users.) A missing DB is only a warning:
`No DB at %s - started without users`.

### 5.3 `control/messages`: the log store

ov_cc stores all log messages of itself and of all daemons (and of the voice
clients) in encrypted, append-only stores (ov_worm), one per host and process:

```
<messages/path>/<host>/<pid>/audit_YYYY-MM-DD.log
<messages/path>/<host>/<pid>.client/...           (voice clients)
<messages/path>/<service name>/0.client/...       (overflow store)
```

| Key | Default | Meaning |
|---|---|---|
| `control/messages/path` | `/var/log/openvocs/messages` if `control/path` is below `/etc`, else `<control/path>/log` | Directory of the stores. |
| `control/messages/key` | `<control/path>/log.key` | Key file. Created (mode 0600) if missing. The messages cannot be read without it. |
| `control/messages/days` | 10 | A file is removed this many days after its last message. |
| `control/messages/max_mb` | 10240 | Size of all files in MB. Above it, the files not written for the longest time are removed. Client stores get a quarter. Each file counts 64 kB extra. |

The encryption key is derived from the key file (PBKDF2) with a random salt per
start. Only the key file is secret. Read the stores with the `ov_cc_log` tool of
the same version:

```
ov_cc_log -k <messages/key> <messages/path>/<host>/<pid>
```

Fixed limits (not configurable): one batch of a service is written to at most
16 process stores, 5 minutes to at most 64. Further messages go to the overflow
store `<service name>/0.client`. A daemon keeps up to 10000 messages while ov_cc
is not reachable.

### 5.4 `control/ldap`

LDAP is used in two places:

* `control/ldap` in the ov_cc config: login at the ov_cc page by LDAP, and
  the import of users (and roles) into the DB.
* `ldap` in the vocs configuration ([8.8](#88-ldap)): login of voice clients
  by LDAP. Users are imported by ov_cc only.

With LDAP on, the users of an import (`"ldap": true`) log in with the password
of the directory, as users of the domain `ldap/domain`. All other users, local
ones of that domain (e.g. `admin`) too, log in with the password of the DB: a uid
of the directory is never taken for a local user of the same name.

Read by `ov_ldap_config_from_value` (`src/lib/ov_ldap/src/ov_ldap.c`).

```yaml
control:
  ldap:
    enabled: true
    host: ldap.example.org
    tls:
      mode: starttls          # or ldaps, none
      ca:
        file: /etc/openvocs/certificate/ldap.crt
    domain: localhost         # openvocs domain the users are imported to
    user_dn_tree: ou=people,dc=example,dc=org
    user: cn=import,dc=example,dc=org
    password: <bind password>
    update_time: "03:00:00"   # daily import, local time
    roles: true
    role_dn_tree: ou=groups,dc=example,dc=org
```

| Key | Default | Meaning |
|---|---|---|
| `ldap/enabled` | false | Turn LDAP on. |
| `ldap/host` | none, required | `host` or `host:port`. Missing: `LDAP host missing or invalid`. |
| `ldap/tls/mode` | `starttls` | `starttls`, `ldaps` or `none`. Unknown values discard the whole LDAP config. `none` logs `... without TLS, passwords are sent in cleartext`. |
| `ldap/tls/ca/file`, `ldap/tls/ca/path` | system CAs | CA of the LDAP server. The certificate and its name are always verified, TLS 1.2 or newer. |
| `ldap/user_dn_tree` | | Base DN of the users. The bind DN of a login is `uid=<user>,<user_dn_tree>` (escaped). |
| `ldap/domain` | | openvocs domain the users are imported to. |
| `ldap/user`, `ldap/password` | | Bind DN and password of the import (< 1024 characters). |
| `ldap/update_time` | none (never) | Daily import at `HH:MM:SS` local time. Other formats: ov_cc does not start (`ldap/update_time is not HH:MM:SS`). |
| `ldap/roles` | false | Import roles too. |
| `ldap/role_dn_tree` | | Base DN of the roles. |
| `ldap/filter` | | Optional search filter. |
| `ldap/timeout/network` | 3000000 usec | 1 usec to 1 h. |
| `ldap/threads/num_threads` | 4 | at most 64 |
| `ldap/threads/message_queue_capacity` | 100 | 2..65536 |
| `ldap/threads/lock_timeout_usecs` | 1000000 | |

An admin can also start the import from the ov_cc web page. The bind password
is in clear text in the config file: keep the file mode 0600.

### 5.5 `control/license`

The services of this repository never need a license. Plugins, and other
services that register at ov_cc, need one if licensing is on. Licensing is on if
`control/license` is configured, or if a public key was compiled in
(`make OV_LICENSE_PUBLIC_KEY_FILE=<public.pem>`).

`false`, `null` or missing: not configured. `true`: configured with defaults.
An object (`ov_license_store_config_from_value`, `src/lib/ov_license`):

| Key | Default | Meaning |
|---|---|---|
| `license/path` | `/var/lib/openvocs/license` | Directory with `license.json`, `revocations.json`, `rejected.json`, `state.json`. |
| `license/public_key` | `/etc/openvocs/license/public.pem` | Public key; a compiled-in key takes precedence. |
| `license/file` | `<path>/license.json` | |
| `license/crl` | `<path>/revocations.json` | Signed revocation list; never replaced by an older one. |
| `license/reload_interval_sec` | 60 | ov_cc only. 0 or less: never reload. |

Plugins of ov_cc_vocs are checked by the vocs itself, with `control/license` of
its local file ([6](#6-the-shared-daemon-config)). Each host with such plugins
needs the license file. A `license` key in the vocs configuration at ov_cc is
ignored with an error.

### 5.6 Files in `control/path`

| File | Meaning |
|---|---|
| `config_store.json` | Configurations of all daemons ([7](#7-configurations-stored-at-ov_cc)). Written atomically with mode 0600. If it cannot be read, it is renamed and ov_cc starts without it (`configs of the daemons not readable, starting without...`). |
| `accepted.json` | Remembered messages of vocs instances (at most 64). |
| `reset_mfa` | Written by an operator. One user name per line, at most 64 KiB. Read at the start of ov_cc and removed. These users register a new authenticator at their next login (they get `"mfa_enrol": true`). |
| `cc_web/`, `cc_daemon/` | Login sessions. |
| `log/`, `log.key` | Default location of the log store. |

If no admin can sign in any more:

```
echo admin > /var/lib/openvocs/ov_cc/reset_mfa
systemctl restart ov_cc
```

---

## 6. The shared daemon config

`/etc/openvocs/config.yaml` is read by ov_cc_vocs, ov_cc_ice_proxy,
ov_cc_mixer, ov_cc_vad and ov_cc_interconnect on one host. It only says how to
reach ov_cc. Everything else comes from ov_cc. Sections: `log`
([4.1](#41-log-all-services)), optionally `io` ([4.2](#42-io-ov_cc-ov_cc_vocs-and-the-daemons)),
and `control`.

`control` is read by `ov_core_client_config_from_value`
(`src/lib/ov_app/src/ov_core_client.c`). If there is no `control`, the top level
is read.

| Key | Type | Default | Read by | Meaning |
|---|---|---|---|---|
| `control/name` | string | host name | all | Name the service registers with at ov_cc. Printable ASCII without spaces, at most 255 characters; ov_cc refuses others. Several services of one type on one host need different names, and so different config files. |
| `control/socket/{host,port,type}` | socket | none, required | all | Socket of ov_cc. Missing: `control client config without socket of the control`. |
| `control/domain` | string | none | all | Name expected in the certificate of ov_cc. Without it, the socket host is checked (an IP address must be an IP SAN). |
| `control/certificate/certificate`, `control/certificate/key` | path | none | all | Own client certificate. Required with TLS. |
| `control/certificate/ca/file` or `ca/path` | path | none | all | CA (or the certificate itself) of ov_cc. Required with TLS. |
| `control/pqc`, `allow_tls12`, `verify_depth`, `auto_reconnect` | | | all | TLS options ([3](#socket-objects)). |
| `control/plaintext` | bool | false | all | Allow TCP to a non-loopback ov_cc. |
| `control/login/user` | string | none | all | User in the DB of ov_cc. |
| `control/login/path` | path | none | all | Password file. First line, CR/LF removed, at most 1023 bytes. Unreadable: `cannot read a password of the user %s from "%s"`, the service does not start. |
| `control/login_vocs/user`, `control/login_vocs/path` | | none | ov_cc_vocs | Replaces `login` for ov_cc_vocs only. |
| `control/limits/retry_usec` | int | 60000000 | all | Login, register and get_configuration are repeated after a random 0.5 to 1.5 times this value (30 to 90 s by default). Also the resend interval of unconfirmed log messages. |
| `control/limits/threads` | int | 1 | all | |
| `control/plugins/path` | path | `/usr/lib/openvocs/plugins` | ov_cc_vocs | Plugin directory. `plugins/load` comes from ov_cc, the directory only from this file. |
| `control/license` | bool or object | not configured | ov_cc_vocs | License of vocs plugins ([5.5](#55-controllicense)), no reload. |
| `control/mixer_process/binary` | path | `/usr/bin/ov_cc_mixer` | ov_cc_interconnect | Program started as mixer ([12](#12-type-interconnect-ov_cc_interconnect)). |
| `multicast/interface` | IPv4 address | none: the interface of the routing table | ov_cc_mixer, ov_cc_vad, ov_cc_interconnect | Address of the interface of the network of the loops: the groups are joined there, and multicast is sent from it. Set it on a host with several networks. Not an IPv4 unicast address: `multicast/interface is no IPv4 address of an interface`, the service does not start. Top level of the file, not within `control`. |

With TLS, certificate, key and CA are all required
(`control client config with TLS needs certificate, key and the CA of the
control`). If certificates are set but the type is not TLS, the config is
refused.

Two users are created by ov_config.sh, each in a domain of its own in the DB of
ov_cc:

* `ov_services` (`/etc/openvocs/services/password`): ICE proxy, mixers, VAD,
  interconnect, and services of other repositories.
* `ov_vocs` (`/etc/openvocs/services/password_vocs`): ov_cc_vocs. This user
  receives the password hashes of all users. Keep this password as safe as an
  admin password, and only on hosts with a vocs.

The TCP connection to ov_cc is tried again every few seconds. A refused or
unanswered login is tried again after `retry_usec` (30 to 90 s by default).
A lost host is noticed after about 40 seconds.


---

## 7. Configurations stored at ov_cc

ov_cc keeps one configuration per type and name in
`<control/path>/config_store.json`:

```json
{
  "<type>": {
    "<name>": { ...configuration... }
  }
}
```

Types of this repository: `vocs`, `ice_proxy`, `mixer`, `vad`, `interconnect`.
Other repositories add more (for example `sip_gateway`, `pbx`).

Ways to change them:

* The web page of ov_cc (`https://<host>:1445`), page "Services". Sign in as an
  admin of the control. All connected services are listed. Forms of modules of
  other repositories appear there too (see `src/service/ov_cc/MODULES.md`).
  Fields that have no form field can be set in the JSON view.
* The websocket event `set_configuration` of ov_cc. It replaces one
  configuration and takes effect at once:

  ```json
  { "event": "set_configuration",
    "parameter": {
      "type": "ice_proxy",
      "name": "host1",
      "configuration": { "proxy": { } } } }
  ```

  `get_configurations` returns all of them.
* Edit `config_store.json` while ov_cc is stopped. ov_cc writes this file
  itself.

A new configuration in the web page is prefilled with the paths ov_config.sh
writes: `/etc/openvocs/services/password_media`,
`/etc/openvocs/certificate/<host>.crt` and `.key`, the DB
`/var/lib/openvocs/ov_cc_vocs`, the domains `/etc/openvocs/ov_cc_vocs/domains`
and the sessions `/var/lib/openvocs/sessions`.

Paths in a configuration are paths on the host of the service, not of ov_cc.

How a daemon applies a configuration:

* Same as the current one: nothing happens.
* Different: the service stops its work and starts again with it (ov_cc_vocs
  saves its DB first; all clients have to connect again).
* Invalid: an error is logged; a running instance keeps its old configuration.
* Empty: `no configuration assigned by the control`, nothing starts.

For development, copy `src/service/config/config_store.example.json` to
`<control/path>/config_store.json` and replace `<hostname>`.

---

## 8. Type vocs (ov_cc_vocs)

Read by `ov_vocs_config_from_value` and the functions it calls
(`src/lib/ov_vocs/src`).

Required keys: `domain`, `io`, `webserver`, `db`, `frontend`, `backend`. A
missing one logs `configuration of the control without <key>` and the
configuration is ignored.

Start order: DB, io with domains, API (frontend, backend, VAD, TURN, plugins),
users from ov_cc, websocket API at `wss://<domain>/api`, then the web server
(`vocs started, web server at %s:%i`). Any failure logs
`failed to start with the configuration of the control`.

### 8.1 Top level

| Key | Type | Default | Required | Meaning |
|---|---|---|---|---|
| `domain` | string | | yes | Domain of the API; clients connect to `wss://<domain>/api`. Must match a domain file. |
| `mfa` | bool | false | no | Require a second factor (WebAuthn) at the login of voice clients. With `mfa`, a `state.json` that cannot be loaded stops the start. A user registers its first authenticator only if an admin allowed it (`"mfa_enrol": true` at the user, see 5.1). |

### 8.2 `io` and `webserver`

As in [4.2](#42-io-ov_cc-ov_cc_vocs-and-the-daemons) and [4.3](#43-webserver-ov_cc-ov_cc_vocs).
`io/domain/path` is required in practice. Installed:
`/etc/openvocs/ov_cc_vocs/domains`, web server on `<name>:443`. The domain file
names `/srv/openvocs/HTML` as `path`.

### 8.3 `db`

The same keys as [5.2](#52-db-ov_cc). Installed: `db/path` is
`/var/lib/openvocs/ov_cc_vocs`.

Differences for the vocs:

* `db/password/upgrade` is always off: the hashes come from ov_cc.
* `db/timeout/ldap_request_usec` has no effect (no import in a vocs).
* The DB is a copy of the one of ov_cc. It is replaced each time ov_cc sends the
  users. It allows logins while ov_cc is not reachable.
* `state.json` holds what users set (volumes, loop states).

At start: a DB that cannot be loaded stops the start
(`failed to load the DB at %s`). A missing DB is a warning
(`no DB at %s: started without users`).

### 8.4 `session`

| Key | Default | Meaning |
|---|---|---|
| `session/path` | `/var/lib/openvocs/sessions` | Directory of the login sessions of the clients: `<path>/vocs/sessions.json`, directories 0700, files 0600. |

A session lasts 60 minutes after its last use, at most 24 hours; at most 16 per
user. These limits are fixed.

### 8.5 `frontend` (ICE proxies) and `backend` (mixers)

Both have the same structure.

| Key | Type | Default | Required | Meaning |
|---|---|---|---|---|
| `frontend/socket` | socket | | yes | Listener the ICE proxies connect to (installed: 127.0.0.1:11601 TCP). |
| `frontend/password/path` | path | | yes | First line is the password of the ICE proxies. Read again at each login (at most 2045 bytes). |
| `frontend/plaintext` | bool | false | no | Allow TCP on a non-loopback address. |
| `frontend/domain`, `frontend/certificate/...`, `frontend/pqc`, `frontend/allow_tls12`, `frontend/no_client_cert`, `frontend/verify_depth` | | | no | TLS of the listener ([3](#socket-objects)). |
| `frontend/limits/request_usec` | int | 5000000 | no | Timeout of a request to a proxy. |
| `frontend/limits/threads` | int | number of CPUs (max 10) | no | |

`backend/...` has the same keys (installed: 127.0.0.1:11602 TCP), plus:

| Key | Type | Meaning |
|---|---|---|
| `backend/mixer` | object | If set, it is sent to every mixer that registers (`configure`), with the keys of [10.2](#102-audio-settings). It replaces the audio settings the mixer got from ov_cc. |

Errors: `frontend config without socket for the ICE proxies`,
`frontend config without password of the ICE proxies` (and the same for the
mixers).

### 8.6 `vad`

Optional. Without it, the clients are not told in which loops somebody talks.

| Key | Type | Default | Meaning |
|---|---|---|---|
| `vad/socket` | socket | | Listener ov_cc_vad connects to (installed: 127.0.0.1:11603 TCP). Without a host, no VAD is used. |
| `vad/password/path` | path | | Required with a socket (`vad config without password of the voice detection`). |
| `vad/plaintext` | bool | false | |
| `vad/vad/zero_crossings_rate_hertz` | number | | If `vad/vad` exists, these values replace the thresholds of ov_cc_vad. |
| `vad/vad/powerlevel_density_dbfs` | number | | |
| TLS keys | | | As for frontend. |

### 8.7 `limits`

| Key | Type | Default | Limits | Meaning |
|---|---|---|---|---|
| `limits/threads` | int | number of CPUs | at most 10 | Worker threads of the client API. |
| `limits/media_per_user` | int | 10 (also for 0) | | Audio connections (event `media`) of one user at the same time, over all its clients. Each takes a mixer. A further one is refused with error 5004 and logged. Raise it if many consoles share one user. |

There is no web form field for `limits`; use the JSON view:
`"limits": { "media_per_user": 20 }`.

### 8.8 `ldap`

Login of voice clients by LDAP. The keys are those of
[5.4](#54-controlldap); the vocs uses `enabled`, `host`, `tls/mode`,
`tls/ca/file`, `tls/ca/path`, `user_dn_tree`, `domain`, `timeout/network` and
`threads`. The import keys (`user`, `password`, `update_time`, `roles`,
`role_dn_tree`, `filter`) are read but not used: the import is done by ov_cc.

Only users of the configured `domain` may log in by LDAP. `domain` may be left
out if there is only one domain. With several domains and no `domain`, an LDAP
login is refused with a warning.

### 8.9 `turn`

TURN servers for the web clients, with time-limited credentials made from a
secret shared with the TURN server (REST credentials: HMAC-SHA1, user name
`<expiry>:<user>`).

```json
"turn": {
  "secret": { "path": "/etc/openvocs/ov_turn_server/secret" },
  "ttl": 86400,
  "urls": [ "turn:turn.example.org:3478",
            "turns:turn.example.org:5349?transport=tcp" ]
}
```

| Key | Type | Default | Limits | Meaning |
|---|---|---|---|---|
| `turn/secret/path` | path | | | First line is the shared secret. Without it: `TURN config: no secret/path (or too long), no TURN credentials are handed out`. |
| `turn/ttl` | int (s) | 86400 | 60 s to 30 days (clamped with a warning) | Lifetime of the credentials. |
| `turn/urls` | string or array | | at most 8, each < 256 characters | `turn:` or `turns:` URLs. |

A client asks for the servers after its login (`get_ice_servers`). The secret
file must be readable by the user `openvocs`. With rights for group or others it
logs `TURN: secret %s is accessible by others (chmod 600)`.

Without `turn`, the web client waits 3 s and then uses `ICE_SERVERS` of its
page ([15](#15-web-client-config-config_vocsjs)), with a password anybody can
read.

### 8.10 `plugins`

| Key | Meaning |
|---|---|
| `plugins/load/<name>` | Loads `<plugins path>/<name>.so` with this object as its configuration. |

The plugin directory is `control/plugins/path` of the local config file
(default `/usr/lib/openvocs/plugins`). `plugins/path` in the vocs configuration
is ignored with an error. A plugin that is not a safe regular file, has the
wrong version, has no license, or fails, is left out with an error; the vocs
starts without it.

ov_config.sh with `SETUP_RECORDER=yes` adds the recorder plugin:

```json
"plugins": { "load": { "ov_recorder_plugin": {
  "socket":   { "manager": { "host": "127.0.0.1", "port": 11604, "type": "TCP" } },
  "password": { "path": "/etc/openvocs/services/password_media" },
  "db":       { "type": "sqlite", "db": "/var/lib/openvocs/recordings.sqlite" }
} } }
```

The keys of a plugin are documented in the repository of the plugin.

---

## 9. Type ice_proxy (ov_cc_ice_proxy)

The configuration is `{ "proxy": { ... } }`. Read by
`ov_ice_proxy_vocs_app_config_from_value`, `ov_ice_proxy_vocs_config_from_value`
and `ov_ice_proxy_generic_config_from_value` (`src/lib/ov_ice_proxy/src`). A new
configuration restarts the proxy (`another config of the ICE proxy assigned:
restarted`); an invalid one logs `invalid ICE proxy config assigned by the
control`.

| Key | Type | Default | Required | Meaning |
|---|---|---|---|---|
| `proxy/manager` | socket | | yes | `frontend/socket` of ov_cc_vocs. Missing: `ICE proxy app: no manager configured`. |
| `proxy/login/path` | path | | yes | `frontend/password/path` of ov_cc_vocs. Password-file rule of [3](#password-files-of-the-media-services). |
| `proxy/plaintext` | bool | false | no | |
| `proxy/cc` | socket | | no | Debug socket. |
| `proxy/multiplexing` | bool | **true** | no | true: one external UDP port for all sessions. false: one port per session (dynamic). |
| `proxy/external` | socket (UDP) | | yes | Address the browsers reach. Not 127.0.0.1. Multiplexing uses host and port; dynamic uses only the host. |
| `proxy/internal` | socket (UDP) | | yes | Local side, RTP to and from the mixers. Port 0 means any. `0.0.0.0` and `::` are refused. A public address logs a warning (internal RTP is not authenticated). |
| `proxy/dynamic/port/min`, `proxy/dynamic/port/max` | int | 0 / 0 (any) | no | Port range in dynamic mode. min ≤ max ≤ 65535. |
| `proxy/dynamic/stun/server` | socket | | no | STUN server, needed behind NAT (dynamic mode). |
| `proxy/dynamic/turn/server`, `.../user`, `.../password` | socket, strings | | no | TURN server of the proxy (dynamic mode). User and password at most 254 bytes, stored in clear text. |
| `proxy/ssl/certificate`, `proxy/ssl/key` | path | | yes | DTLS certificate and key. Errors: `SSL JSON config without cert or key`, `SSL config cannot read certificate/key at %s`. |
| `proxy/ssl/CA file` | path | | no | |
| `proxy/ssl/CA path` | directory | | no | |
| `proxy/ssl/srtp` | string | `SRTP_AEAD_AES_256_GCM:SRTP_AEAD_AES_128_GCM:SRTP_AES128_CM_SHA1_80` | no | DTLS-SRTP profiles. |
| `proxy/ssl/dtls/quantity`, `.../length`, `.../lifetime usec` | numbers | 10 / 20 / 300000000 | no | DTLS cookie keys. |
| `proxy/limits/transaction lifetime (usec)` | int | 300 s (multiplexing), 30 s (dynamic) | no | Lifetime of a STUN transaction. |
| `proxy/limits/deny_private_candidates` | bool | false | no | Refuse private, loopback and link-local remote candidates: of the SDP, and sources of checks (peer reflexive ones), which get no answer then. IPv6 addresses which carry an IPv4 one (IPv4-mapped and -compatible, NAT64, 6to4, Teredo) are checked as that one; the NAT64 local-use prefix `64:ff9b:1::/48` is refused. |
| `proxy/limits/allow_plain_stun` | bool | false | no | Multiplexing only: accept unauthenticated non-ICE STUN binding responses. |
| `proxy/timeouts/connectivity pace (usec)` | int | 50000 | no | |
| `proxy/timeouts/keepalive pace (usec)` | int | 15000000 | no | Dynamic mode. |
| `proxy/timeouts/session` | int (usec) | 60000000 | no | ICE session timeout. |

Installed (ov_config.sh): multiplexing on, external `<name>:30001/UDP`,
internal `<name>:0/UDP`, certificate `/etc/openvocs/certificate/<name>.crt/.key`.
Open UDP port 30001 (or the dynamic range) in the firewall. With
`OV_STUN_HOST`/`OV_STUN_PORT` ov_config.sh adds `dynamic/stun/server`.

A missing `multiplexing` means `true`; only `"multiplexing": false` selects
dynamic mode. ov_config.sh writes `limits/transaction lifetime (usec)`:
15000000.

---

## 10. Type mixer (ov_cc_mixer)

The configuration is `{ "mixer": { ... } }`. Read by
`ov_mixer_app_config_from_value` (`src/lib/ov_mixer`) and
`ov_mixer_config_from_value` (`src/lib/ov_loop/src/ov_mixer_msg.c`).

### 10.1 Connection

| Key | Type | Required | Meaning |
|---|---|---|---|
| `mixer/manager` | socket (TCP) | yes | `backend/socket` of ov_cc_vocs. Missing: `Mixer without manager: nobody would ever use it`. |
| `mixer/login/path` | path | yes | `backend/password/path` of ov_cc_vocs. Password-file rule of [3](#password-files-of-the-media-services) in daemon mode. |
| `mixer/plaintext` | bool | no | |

### 10.2 Audio settings

These keys are the same in `mixer`, in `backend/mixer` of the vocs, and in
`interconnect/mixer`. A number that is not an integer or is out of range counts
as not set.

| Key | Unit | Default | Range | Meaning |
|---|---|---|---|---|
| `agc/enabled` | bool | false | | Automatic gain control per speaker. |
| `agc/target_level_dbfs` | dBFS | −18 (also for 0) | −60 ≤ x < 0 | Target level of each speaker, before the loop volume. |
| `agc/min_gain_db`, `agc/max_gain_db` | dB | −12 / 24 (if both 0) | −60 ≤ min ≤ max ≤ 60 | Gain limits. |
| `agc/noise_gate_dbfs` | dBFS | −55 | −120 ≤ x < 0 | Quieter frames do not change the gain. |
| `agc/attack_ms`, `agc/release_ms` | ms | 10 / 250 | 0 < x ≤ 60000 | |
| `vad/enabled` | bool | false | | Frames without voice do not move the AGC. |
| `vad/drop` | bool | false | | Frames without voice are not mixed. |
| `vad/zero_crossings_rate_hertz` | Hz | 10000 | | VAD threshold. |
| `vad/powerlevel_density_dbfs` | dB | −50 | | VAD threshold. |
| `sample_rate_hz` | Hz | 48000 | only 48000 | Other values log `Mixer runs at 48000 Hz, samplerate %u ignored`. |
| `noise` | dB | −50 | ≤ 0 | Comfort noise level, used with `rtp_keepalive`. |
| `max_num_frames` | count | 0 (mix all) | | Mix only the N loudest streams. |
| `frame_buffer` | frames | 10 | at most 100 | Buffered frames per stream. |
| `streams_per_sender` | count | 0 (all 256) | above 256 is 256 | Streams (SSRCs) one sender address holds at most. With the table of 256 full and all in use, the sender holding most streams gives up the one it used least recently for a new sender, if it holds more than that one would. A share keeps a flood of SSRCs from one address from taking more than it. The ICE proxy sends the streams of all its clients from one address: a share below the speakers it carries silences some of them. |
| `rtp_keepalive` | bool | false | | Send comfort noise when nothing is mixed. |
| `normalize_mixed_by_root` | bool | false | | Divide the mix by the square root of the number of streams. |

If `agc/enabled` is true and an AGC value is invalid, the whole configuration is
invalid.

`normalize_input` and `agc/soft_limiter` are accepted but ignored: the level of
the speakers is set by `agc`, and the mix is always limited softly.

The examples, ov_config.sh and the web page of ov_cc use the code defaults for
the VAD thresholds: 10000 Hz and −50 dB.

### 10.3 Modes of ov_cc_mixer

| Command line | Mode |
|---|---|
| `-c FILE`, file without top-level `mixer` | Daemon of ov_cc: gets type `mixer` from ov_cc (normal case). |
| `-c FILE`, file with top-level `mixer` | Stand-alone: the `mixer` object of the file is used, no ov_cc. The password path is not restricted. |
| `-h HOST -p PORT [-l PASSWORD_FILE]` without `-c` | Stand-alone with that manager, log to stdout at level `error`. |
| `-c FILE -h HOST -p PORT -l PASSWORD_FILE` | Daemon of ov_cc, manager and login from the command line. ov_cc_interconnect starts its mixers like this. If ov_cc does not answer within 3 s, default audio settings are used. |

The manager may replace all settings except `manager` and `login` with the
`configure` event (this is how `backend/mixer` works).

---

## 11. Type vad (ov_cc_vad)

The configuration is `{ "vad": { ... } }`. Read by `ov_vad_app_config_from_value`,
`ov_vad_core_config_from_value` and `ov_vad_config_from_value`.

| Key | Type | Default | Required | Meaning |
|---|---|---|---|---|
| `vad/socket` | socket (TCP) | | yes | `vad/socket` of ov_cc_vocs. |
| `vad/login/path` | path | | yes | `vad/password/path` of ov_cc_vocs. Password-file rule of [3](#password-files-of-the-media-services). |
| `vad/plaintext` | bool | false | no | |
| `vad/cc` | socket | | no | Debug socket. |
| `vad/vad/zero_crossings_rate_hertz` | Hz | 10000 | no | Threshold. ov_cc_vocs may replace it (`vad/vad` of the vocs). |
| `vad/vad/powerlevel_density_dbfs` | dB | −50 | no | Threshold. |
| `vad/limits/activate` | frames | 3 | no | Frames with voice before a talker is on. Values < 1 mean the default. |
| `vad/limits/deactivate` | frames | 25 | no | Frames without voice before a talker is off. |
| `vad/limits/talkers_per_sender` | count | 0 (all 32) | no | Talkers (SSRCs) one sender address holds in a loop at most; above 32 is 32. With 32 talkers all on, the sender holding most gives up the one heard least recently for a new sender, if it holds more than that one would. A share keeps a flood of SSRCs from one address from taking more than it. The ICE proxy sends for all its clients from one address: a share below the talkers it carries leaves some of them unheard. |

A talker also goes off after 200 ms without frames (loops are checked every
500 ms). At most 1024 loops.

---

## 12. Type interconnect (ov_cc_interconnect)

The configuration is `{ "interconnect": { ... }, "io": { ... } }` (`io`
optional). Read by `ov_interconnect_config_from_value` and
`ov_interconnect_daemon_config_from_value` (`src/lib/ov_interconnect/src`). See
also `src/service/ov_cc_interconnect/README` and the examples
`config/server.example.json` and `config/client.example.json`.

One instance is the server, the other the client. Each pair of instances shares
a password.

| Key | Type | Default | Limits | Required | Meaning |
|---|---|---|---|---|---|
| `name` | string | | < 255 | yes | Own name, sent to the remote. |
| `socket/client` | bool | false | | no | true: this instance is the client. |
| `socket/signaling` | socket | TLS localhost:11606 | non-TLS needs loopback or `plaintext` | yes | Signaling listener (server) or target (client). |
| `socket/media` | socket | UDP localhost:11607 | always UDP | yes | External media address. |
| `socket/internal` | socket | UDP localhost:11608 | | yes | Internal side towards the multicast loops and the mixers. Use a loopback address: the socket of a loop takes RTP from any port of the host of its mixer or of this address, as the media port of a mixer is not known. Another one is warned about: `interconnect socket/internal ... is no loopback address`. |
| `socket/mixer` | socket | TCP localhost:11609 | non-TLS needs loopback or `plaintext` | yes | Listener the mixers connect to, with TCP. Use a local address. |
| `socket/cc` | socket | | needs `command/password/path` | no | Command socket for `ov_interconnect_command`. |
| `cc` | socket | | | no | Debug socket (not the same as `socket/cc`). |
| `tls/domains` | directory | | | server | Domain files; the signaling listener uses their certificate. Used as `io/domain/path` if there is no `io`. |
| `tls/client/domain` | string | | | client | Name of the server. |
| `tls/client/CA file` or `tls/client/CA path` | path | | one required for a TLS client | client | |
| `tls/dtls/certificate`, `tls/dtls/key` | path | | | yes | DTLS-SRTP of the media (always on). |
| `tls/dtls/CA file`, `CA path`, `srtp`, `keys/{quantity,length,lifetime usec}` | | | | no | |
| `peers` | object | | at most 64 | yes | One entry per remote instance. |
| `peers/<name>/password/path` | path | | first line, 1..254 characters | yes | Password of this pair. Below `/etc/openvocs/services/` when set by ov_cc. Unique per peer, not the command password. |
| `peers/<name>/loops` | array of strings | | may be empty | yes | Loops shared with this peer. |
| `peers/<name>/sessions` | int | 1 | 1..64 | no | Media sessions at the same time. |
| `peers/<name>/media` | IP or IP/prefix | address of the signaling peer | not multicast, broadcast or unspecified | no | Allowed source address or network of the media. |
| `command/password/path` | path | | password rule | with `socket/cc` | |
| `mixer_process/password/path` | path | | password rule | yes | Password the mixers log in with. |
| `mixer_process/disabled` | bool | false | | no | true: the mixers are started by someone else (systemd `ov_cc_interconnect_mixer@`). |
| `mixer_process/binary` | path | | | no | Ignored when it comes from ov_cc (see below): ov_cc must not choose a program the host runs. |
| `mixer` | object | | as [10.2](#102-audio-settings) | no | Audio settings of all its mixers. |
| `limits/keepalive (sec)` | int | 300 | 1..1000000 | no | Signed STUN keepalive of the media; 5 misses set the session up again. |
| `require_signed_keepalive` | bool | true | | no | true: a peer which sends no part of the keepalive key (an instance before 4.5.7) gets no session (`connect_media` is refused, as server with `keepalive key missing.`). false: its session runs with unsigned keepalives and the warning `remote \|%s\| does not sign its keepalives`; set it while peers of former versions are updated. |
| `volume` | int (%) | 100 | 0..100 | no | Level of the loops sent to the remote. |
| `loops/<name>` | `{host, port}` | | host and port required, UDP | yes | Local multicast address of each loop. |
| `plaintext` | bool | false | | no | |
| `password` | string | | < 255 | deprecated | The password itself (not a path), for all peers, all loops and the command socket. Logs a DEPRECATED warning. Use `peers`. |

The interconnect starts its mixers itself:
`<binary> -c <its own config file> -h/-p <socket/mixer> -l <mixer password>`.
They register at ov_cc as type `mixer` with the `control/name` of the
interconnect, and get their audio settings from the configuration of type
`mixer` with that name.

The program is `control/mixer_process/binary` of the local config file
(default `/usr/bin/ov_cc_mixer`). A value from ov_cc is ignored with
`remote mixer_process/binary %s is ignored, using local setting %s`.

With `mixer_process/disabled: true`, use `ov_cc_interconnect_mixer.target`. Its
units need `/etc/openvocs/ov_cc_interconnect/mixer_config.json`, which you
write yourself: a `log` section and a top-level `mixer` with `manager` set to
`socket/mixer` (TCP) of the interconnect and `login/path` set to the mixer
password file (stand-alone mode of [10.3](#103-modes-of-ov_cc_mixer)).

Errors end with `interconnect config invalid.`, after a line such as
`interconnect config %s is not a number of %u ... %u.`,
`... is longer than %zu characters.`, or
`loop %s without valid name, host or port.`.

The examples set no `mixer_process/binary` and use
`/etc/openvocs/services/password_media` for `mixer_process/password/path`.

---

## 13. ov_mfa

A stand-alone service for a WebAuthn login. It is not a daemon of ov_cc and not
part of the packages. Default config:
`src/service/ov_mfa/config/default_config.json`. Options: `-c`, `-v`.

| Key | Type | Default | Required | Meaning |
|---|---|---|---|---|
| `log` | object | | no | [4.1](#41-log-all-services) |
| `io/domain/path` | directory | | yes | Domain files ([4.4](#44-domain-files)). |
| `mfa/domain` | string | | yes | Domain of the websocket. Missing: `No domain input to enable mfa module`. |
| `db/...` | | as [5.2](#52-db-ov_cc) | `db/path` yes | User DB. If it or `state.json` cannot be loaded: `Failed to load the DB - not started.` |
| `webauthn/rp_name` | string | `openvocs` | no | Relying party name. |
| `webauthn/challenge_timeout_secs` | number | 60 | 0 < x < 86400 | |
| `webauthn/max_challenges` | number | 10000 | 1..100000 | Open challenges. |
| `webauthn/require_user_verification` | bool | false | no | Require PIN or biometrics (UV flag). |
| `webserver/socket` | socket | | yes | HTTPS and websocket (example: 127.0.0.1:1444). |

Fixed values: sessions 5 minutes, at most 10000 (5 per user); after 5 failed
logins a block of 5 s that doubles up to 5 minutes, forgotten after 1 hour; a
connection is closed after 10 failed logins.

ov_cc reads `webauthn/require_user_verification` as well, below `control` or
at the top level of its file (see [5.1](#51-control)), for the login of
its web page.

---

## 14. The user DB

ov_cc keeps the DB below its `db/path` (installed: `/var/lib/openvocs/ov_cc/db`).
ov_cc_vocs keeps a copy below its `db/path` (installed:
`/var/lib/openvocs/ov_cc_vocs`). Change users, roles and loops at ov_cc only
(web page "Users and loops", or the events of
`src/lib/ov_vocs_db/include/ov_vocs_db_api.h`). ov_cc sends them to each
ov_cc_vocs when it connects and after each change. A change made only in the DB
of a vocs is replaced (`... were changed here, but nobody told so (db_changed):
replaced by the control`).

Layout:

```
<db/path>/auth/<domain>/config.json             domain: users, roles, loops, layout
<db/path>/auth/<domain>/<project>/config.json   project of the domain
<db/path>/state.json                             volumes, loop states, user data,
                                                 and (ov_cc) the authenticators
```

Example of a domain file:

```json
{
  "id": "localhost",
  "users": {
    "admin": { "id": "admin",
               "password": { "hash": "<base64>", "salt": "<base64>", "workfactor": 600000 } }
  },
  "roles": {
    "admin": { "id": "admin", "users": { "admin": null } }
  },
  "loops": {
    "loop1": { "id": "loop1", "name": "Loop 1",
               "multicast": { "host": "224.0.0.1", "port": 12345 },
               "roles": { "admin": true } }
  }
}
```

* Users: `password` has `hash` and `salt` (base64), optionally `workfactor`;
  with `blocksize` or `parallel` it is scrypt, otherwise PBKDF2. A record
  without `workfactor` is a legacy one with 1024 iterations.
* Roles: `users` maps user ids to `null`. Every domain and project has a role
  `admin`: its users are the admins. A role named `data` is refused.
* Loops: `roles` maps the ids of the roles that may use the loop to a boolean.
* IDs: 1..255 bytes, no `/`, `\` or control characters, not starting with `.`.

Storage:

* Saved atomically (`auth.new.*`, then swapped; the old tree is `auth.old.*`).
* Directories 0700, files 0600. Links are not followed.
* The directory is locked: a second process gets
  `DB %s is used by another process`.
* After a failed load, saving is refused (nothing is overwritten).

The package openvocs-cc has example users in `/usr/share/openvocs/ov_cc/auth`
(`admin` in the domain `localhost`, `user1` ... `user10` in
`project@localhost`; the password of each is its name). ov_config.sh copies
them to `/var/lib/openvocs/ov_cc/db/auth/` if ov_cc has neither a configuration nor
a DB (but the users of the services). The DB is no file of a package: an
update never brings back what was removed at ov_cc.
ov_config.sh gives `admin` a random password and prints it once. Change the
other passwords before production use.

The service users `ov_services` and `ov_vocs` are created by ov_config.sh in
their own domains (`auth/ov_services/`, `auth/ov_vocs/`) with random passwords
(`ov_password` creates the hash).

For development: `mkdir -p -m 700 /tmp/ov_cc_vocs/db && cp -R
src/service/ov_cc_vocs/config/auth /tmp/ov_cc_vocs/db/`.

---

## 15. Web client config config_vocs.js

`/srv/openvocs/HTML/config_vocs.js` (source `src/HTML/config_vocs.js`) is a
JavaScript file loaded by the voice client after the `default_config.js` of the
views. Its global variables override those defaults. It is a conffile of the
package `openvocs-vocs` (kept on update).

| Variable | Meaning |
|---|---|
| `SIGNALING_SERVERS` | `[{ NAME, WEBSOCKET_URL, PRIME, RECORD }]`: the vocs API(s) to connect to. |
| `SHARED_MULTICAST_ADDRESSES` | |
| `SIP`, `RECORDER` | Features of other repositories shown in the client. |
| `ACTIVITY_CONTENT` | `display_name` or `username`. |
| `SECURE_VOICE_PTT`, `PTT`, `MULTI_TALK` | Talk behaviour. |
| `MUTE_ON_MOUSE_MIDDLE_CLICK`, `MUTE_KEY`, `MUTE_KEY_DEF`, `MUTE_KEY_NAME`, `MUTE_FULLSCREEN_BUTTON` | Mute controls. |
| `SCREEN_KEYBOARD` | |

`ICE_SERVERS` is not in this file by default. Its default in
`app/vocs/views/loops/js/default_config.js` is none (`[]`): a STUN server of a
third party would learn the address of each console. Set it here if the clients
need a STUN or TURN server and the vocs gives no TURN credentials
([8.9](#89-turn)); anything in it, a password too, can be read by everybody who
can open the page.

The session id of a login is kept in the storage of the tab (`sessionStorage`):
a reload logs in again with it, a new tab or browser needs the password.

A web page cannot read the name of its host. Start the client as
`/app/vocs/?host=console1` to name it in the log messages of that page;
otherwise it is a random name, kept in the browser.

---

## 16. Files referenced by the configuration

As created by ov_config.sh (`sudo /etc/openvocs/ov_config.sh <server name>`).
Owner is `openvocs:openvocs` unless noted. `/etc/openvocs` itself is
`root:openvocs` mode 1775, and `ov_config.sh` is `root:root` 0755.

| Path | Mode | Created by | Content / used by |
|---|---|---|---|
| `/etc/openvocs/ov_cc/config.json` | 0600 | ov_config.sh | Config of ov_cc |
| `/etc/openvocs/ov_cc/domains/domain.json` | 0600 | ov_config.sh | Web domain of ov_cc, path `/srv/openvocs/ov_cc` |
| `/var/lib/openvocs/ov_cc/db/auth/...`, `/var/lib/openvocs/ov_cc/db/state.json` | 0600 (dirs 0700) | ov_config.sh (examples, service users), ov_cc | DB of ov_cc |
| `/etc/openvocs/config.yaml` | 0600 | ov_config.sh | Shared daemon config |
| `/etc/openvocs/ov_cc_vocs/domains/domain.json` | 0600 | ov_config.sh | Web domain of ov_cc_vocs, path `/srv/openvocs/HTML` |
| `/etc/openvocs/certificate/<name>.crt` | 0644 | ov_config.sh (self-signed, 365 days, `OV_KEY_TYPE` rsa/ecdsa/mldsa65) or you | Web servers, DTLS of the ICE proxy |
| `/etc/openvocs/certificate/<name>.key` | 0600 | as above | |
| `/etc/openvocs/services/control.crt`, `control.key` | 0644 / 0600 | ov_config.sh (EC P-384, 10 years, SAN `IP:127.0.0.1`) | TLS of the ov_cc daemon socket; the daemons trust exactly this certificate |
| `/etc/openvocs/services/services.crt`, `services.key` | 0644 / 0600 | ov_config.sh (EC P-384, 10 years) | Client certificate of all daemons; `client_ca` of ov_cc |
| `/etc/openvocs/services/password` | 0600 | ov_config.sh | Password of `ov_services` at ov_cc |
| `/etc/openvocs/services/password_vocs` | 0600 | ov_config.sh | Password of `ov_vocs` at ov_cc |
| `/etc/openvocs/services/password_media` | 0600 | ov_config.sh | Password of ICE proxy, mixers, VAD, recorders at ov_cc_vocs |
| `/etc/openvocs/recorder/config.json` | 0600 | ov_config.sh with `SETUP_RECORDER=yes` | Recorder (other repository) |
| `/etc/openvocs/ov_cc_interconnect/mixer_config.json` | 0600 recommended | you | `ov_cc_interconnect_mixer@` units |
| `/etc/openvocs/license/public.pem` | 0644 | you | License public key |
| `/var/lib/openvocs/ov_cc/` | 0700 | ov_config.sh | `control/path`: `config_store.json` (+ `config_store.initial.json`), `log.key`, sessions, `reset_mfa` |
| `/var/lib/openvocs/ov_cc_vocs/` | 0700 | ov_config.sh, ov_cc_vocs | DB copy of the vocs |
| `/var/lib/openvocs/sessions/` | 0700 | ov_config.sh | Sessions of the voice clients |
| `/var/lib/openvocs/license/` | | you / ov_cc | License files |
| `/var/lib/openvocs-config/` | 0700 | ov_config.sh | What the script created last, `parameters`, and `backup/` |
| `/var/log/openvocs/messages/` | | ov_cc | Encrypted log store |
| `/srv/openvocs/HTML/config_vocs.js` | 0644 | package | Web client settings |

ov_config.sh, when run again:

* With the same parameters: every file stays as it is, with your changes. A new
  script version that would write other content keeps your file and tells you
  where the new version is.
* With other parameters: files are replaced; the former ones are kept in
  `/var/lib/openvocs-config/backup`.
* Certificates, passwords and service users are created once and kept.
* Environment: `OV_STUN_HOST`, `OV_STUN_PORT` (STUN of the ICE proxy),
  `OV_KEY_TYPE`, `SETUP_RECORDER=yes`.
* Up to version 4.0.3 the files were in `/etc/openvocs/ov_mc_vocs` and the
  daemon config was `/etc/openvocs/config.json`. The script moves them (stop the
  services first).

Default ports of the installation:

| Port | Service | Reached from |
|---|---|---|
| 443/TCP | ov_cc_vocs web server and API | users |
| 1445/TCP | ov_cc web page | admins |
| 30001/UDP | ICE proxy media (multiplexing) | users |
| 11600/TCP (TLS) | ov_cc daemon socket | local daemons (127.0.0.1) |
| 11601, 11602, 11603/TCP | frontend, backend, VAD of ov_cc_vocs | local (127.0.0.1) |
| 11604/TCP | recorder plugin | local (127.0.0.1) |
| 11606–11609 | interconnect defaults (signaling, media, internal, mixer) | see [12](#12-type-interconnect-ov_cc_interconnect) |

---

## 17. Security notes and production settings

* Replace the test certificates. `resources/certificate/*` and the default
  configs of the repository use keys that are public. Use your own certificate
  for `/etc/openvocs/certificate/<name>.crt/.key`; it is kept when ov_config.sh
  runs again.
* Use a host name, not an IP address, as the server name. WebAuthn (required at
  ov_cc) does not work on an IP address. The name must resolve to the network
  address of the server on the server itself too.
* Change the passwords of the example users (`user1` ... `user10`). Check that
  `admin` does not still have the password `admin` (ov_config.sh warns if it
  could not change it because ov_cc was running).
* Keep the control socket on TLS. The installation uses TLS with a client
  certificate (`client_ca`) plus a user login.
* Set `control/daemon_identities`. Without it, any daemon user may register as
  any type and name and get the configuration (with passwords) of any service.
* Keep `password_vocs` only on hosts with a vocs. The vocs user receives all
  password hashes.
* Set `control/admins` if domain admins must not see each other's
  configurations.
* Keep frontend, backend and VAD on 127.0.0.1 (TCP), or use TLS between hosts.
  Avoid `plaintext: true`: the password is then sent in clear text.
* Keep the ICE proxy `internal` socket on a private or local address. Internal
  RTP is not authenticated.
* Use LDAP with `starttls` or `ldaps`, never `none`.
* Use `turn` with a shared secret instead of the static `ICE_SERVERS` of the
  web client.
* File modes: config files, keys, password files and the TURN secret 0600 owned
  by `openvocs`. The services refuse world-writable config files and warn about
  others.
* Keep `control/messages/key` safe and backed up. Without it the log store
  cannot be read.
* Set `webserver/require_origin: true` if all clients are browsers.
* Consider `io/limits/max_connections_per_ip` and
  `io/limits/auth_timeout_usec` on public web servers.

---

## 18. Common mistakes and troubleshooting

| Symptom / log message | Cause and fix |
|---|---|
| `usage: <name> [-c <config file>] [-v]` | Wrong command line option. Only `-c` and `-v`. |
| `config %s is writable by anybody - not used` | `chmod o-w` the config file. |
| `config %s is no valid YAML ...` | The ending decides the format. A JSON file named `.conf` is read as YAML; that works for valid JSON, but not for JSON with comments. |
| `No domain input to enable control module` | `control/domain` missing in the ov_cc config. |
| `Cannot open HTTPs port without domains.` | `io/domain/path` missing or wrong. |
| `Invalid document root path`, `Unsufficient access to path` | `path` of a domain file is not a readable directory. |
| Service does not start after you put a backup file into a domains directory | Every file there is read as a domain. Keep backups elsewhere. |
| `Failed to load the DB - not started.` | DB or `state.json` unreadable. Check modes and owner; do not delete `state.json` of ov_cc (authenticators). |
| `DB %s is used by another process` | Two services share one `db/path`. Each needs its own. |
| `control config: daemon_identities is not usable` | An entry of `daemon_identities` is invalid or there are more than 64. |
| `control client config with TLS needs certificate, key and the CA of the control` | A key of `control/certificate` in config.yaml is missing. |
| `cannot read a password of the user %s from "%s"` | Login password file missing, empty or not readable by `openvocs`. |
| `... refused: a login over TCP is sent in the clear ...` | TCP on a non-loopback address. Use TLS, or set `plaintext: true` (not recommended). |
| `password file %s is not allowed below %s` / `... is not below %s` | Password path of proxy/mixer/VAD/interconnect not absolute or not below `/etc/openvocs/services/`. |
| A daemon is listed at ov_cc but does nothing | No configuration for its type and name. Create one at the ov_cc page. Check `control/name`. |
| `configuration of the control without <key>` | The vocs configuration lacks a required key (`domain`, `io`, `webserver`, `db`, `frontend`, `backend`). |
| `failed to start the web server at %s:%i` | Port in use, or the address is not on this host, or port < 1024 without the capability. |
| Voice clients connect but get no audio | ICE proxy `external` host is 127.0.0.1 or not reachable; UDP port blocked; behind NAT without STUN; the server name resolves to 127.0.0.1 on the server itself. |
| Login at ov_cc page fails with WebAuthn error | The page is opened by IP address. Use the host name. |
| Clients get error 5004 | `limits/media_per_user` reached, or not enough mixers running. |
| No talker indication in the clients | `vad` missing in the vocs configuration, or ov_cc_vad not connected. |
| `TURN: secret %s is accessible by others (chmod 600)` | `chmod 600` the TURN secret. |
| Old mixer thresholds keep coming back | `backend/mixer` in the vocs configuration overrides the type `mixer` configuration. |
| Interconnect mixers never connect | `socket/mixer` set to type TLS; the mixers connect with TCP, use `"type": "TCP"` (the default). |
| Log messages of a client are missing | Look in the overflow store `<messages/path>/<service>/0.client`. |
| Nobody can sign in at ov_cc (lost authenticators) | Write the user names to `<control/path>/reset_mfa` and restart ov_cc. |
