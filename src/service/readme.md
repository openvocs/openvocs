# openvocs services

Each directory is one service: a program on top of the libraries in `src/lib`. How they
work together is told by [docs/ARCHITECTURE.md](../../docs/ARCHITECTURE.md), how to install
them by the [README of the repository](../../README.md).

| Service | Its job | More |
|---|---|---|
| `ov_cc` | control: configurations, users, roles, loops and log messages of all services, web page for admins | [config/README](config/README), [MODULES.md](ov_cc/MODULES.md) |
| `ov_cc_vocs` | web server and API of the voice clients, manager of the four below | [config/README](config/README) |
| `ov_cc_ice_proxy` | WebRTC connections of the clients | [README](ov_cc_ice_proxy/README) |
| `ov_cc_mixer` | mixes the loops of one user, one process for each user at the same time | [README](ov_cc_mixer/README) |
| `ov_cc_vad` | tells in which loops somebody talks | [README](ov_cc_vad/README) |
| `ov_cc_merge` | merges two loops, what is said in one of them is heard in the other one | [README](ov_cc_merge/README) |
| `ov_cc_interconnect` | connects loops with another instance | [README](ov_cc_interconnect/README) |
| `ov_mfa` | login with a second factor, not part of the packages | [README](ov_mfa/README) |

SIP gateway, recorder and PBX are services too, in repositories of their own.

`config` has the config file all services but `ov_cc` and `ov_mfa` use, and tells how
they get their configuration from `ov_cc`.

## Run

```
./build/bin/<service> [-c <config file>]
./build/bin/<service> -v
```

* `-c` is the config file. Without it the `default_config` of the repository is used
* `-v` prints the version

Anything else is refused. Only `ov_cc_mixer` has more options, see its README.

## Run all of them for development

Build the repository first. The default configs have paths relative to it, so start
everything in its root directory, each service in a terminal of its own, with the
environment set:

```
source env.sh
```

1. Prepare the configurations of the services, and the users of `ov_cc_vocs`. This replaces
   what is there:

   ```
   mkdir -p -m 700 /tmp/ov_cc_sessions /tmp/ov_cc_vocs/db
   sed "s/<hostname>/$(hostname)/" src/service/config/config_store.example.json \
       > /tmp/ov_cc_sessions/config_store.json
   cp -R src/service/ov_cc_vocs/config/auth /tmp/ov_cc_vocs/db/
   ```

   The services read their password from `/etc/openvocs/services/password_media`, as
   installed by the packages. Without the packages, copy the one of the example there:

   ```
   sudo install -d -m 755 /etc/openvocs/services
   sudo install -m 600 -o "$USER" src/service/config/proxy_password \
       /etc/openvocs/services/password_media
   ```

2. Start `ov_cc`, then the others:

   ```
   ./build/bin/ov_cc
   ./build/bin/ov_cc_vocs
   ./build/bin/ov_cc_ice_proxy
   ./build/bin/ov_cc_mixer
   ./build/bin/ov_cc_vad
   ./build/bin/ov_cc_merge
   ```

   Start `ov_cc_mixer` once more for each further user.

3. Open the pages. The certificate is one for tests, the browser asks to accept it:

   | Page | Address |
   |---|---|
   | voice client | https://localhost:1443/app/vocs/ |
   | web page of `ov_cc` | https://localhost:1445 |

The password of each example user is its name, e.g. `user1` or `admin`. The web page of
`ov_cc` is for admins, and asks for a second factor, which is registered at the first login.

All of this listens on 127.0.0.1 only, and its passwords are known to everybody. For an
access over the network install the packages, see the
[README of the repository](../../README.md).
