<!--
SPDX-FileCopyrightText: 2026 Spacecomms GmbH
SPDX-License-Identifier: Apache-2.0
-->

# Architecture of openvocs

Which services there are, how they work together, and what happens inside from the
login of a user to the audio of a loop. For whoever changes the code or looks for
an error. How to install openvocs is told by the [README](../README.md), the API
of the clients by [api.md](api.md), the settings by the
[README of the configuration](../src/service/config/README), each function by its
header in `src/lib/<library>/include`.

- [Overview](#overview)
- [The services](#the-services)
- [How a service gets its configuration](#how-a-service-gets-its-configuration)
- [Inside of ov_cc_vocs](#inside-of-ov_cc_vocs)
- [From the login to the first loop](#from-the-login-to-the-first-loop)
- [Audio](#audio)
- [Voice detection](#voice-detection)
- [Connecting two instances](#connecting-two-instances)
- [Users, roles and loops](#users-roles-and-loops)
- [The libraries](#the-libraries)
- [Threads](#threads)
- [Plugins and modules](#plugins-and-modules)
- [What happens if something is gone](#what-happens-if-something-is-gone)
- [Files](#files)
- [Security](#security)
- [Where to change what](#where-to-change-what)

## Overview

openvocs is a set of processes, which may run on one host or on several:

```mermaid
flowchart LR
    browser["Voice clients<br>(browser)"]
    admin["Admins<br>(browser)"]

    cc["ov_cc<br>control"]
    vocs["ov_cc_vocs<br>web server, API"]
    proxy["ov_cc_ice_proxy<br>WebRTC"]
    mixer["ov_cc_mixer<br>one for each user"]
    vad["ov_cc_vad<br>voice detection"]
    merge["ov_cc_merge<br>merges two loops"]
    inter["ov_cc_interconnect"]
    loops(["Loops<br>multicast RTP"])

    admin <-->|"HTTPS, websocket"| cc
    browser <-->|"HTTPS, websocket<br>/api"| vocs
    browser <-->|"WebRTC audio"| proxy

    cc -->|"users, loops"| vocs
    proxy --- vocs
    mixer --- vocs
    vad --- vocs
    merge --- vocs

    proxy -->|"who talks"| loops
    loops -->|"joined loops"| mixer
    mixer -->|"the mix"| proxy
    loops --> vad
    loops <--> merge
    loops <--> inter
```

Not drawn: each service is connected with `ov_cc`, which gives it its
configuration and gets its log messages.

Four ideas explain most of the code:

1. **A loop is a multicast group.** Nobody owns the audio of a loop. Whoever talks
   sends RTP to the group, whoever listens joins it. So a recorder, a SIP gateway
   or another instance takes part like a user does, and no service has to know the
   others.
2. **Signaling and audio have separate ways.** `ov_cc_vocs` decides who may hear
   and talk, and tells proxies and mixers what to do. It never sees audio.
3. **Workers connect to their manager, not the other way round.** Proxies, mixers,
   the voice detection and the merge service connect to `ov_cc_vocs`, all services to `ov_cc`.
   More of them are added by starting them, also on other hosts.
4. **Configuration is in one place, running does not need it.** `ov_cc` keeps
   configurations, users and loops. Once a service has its own, it goes on while
   `ov_cc` is gone.

## The services

| Service | Its job | Library |
|---|---|---|
| `ov_cc` | Configurations, users, roles, loops, layouts and passwords, import from LDAP, log messages of all, web page for admins | `ov_core` |
| `ov_cc_vocs` | Web server and API of the voice clients, manager of proxies, mixers, voice detection and merge service | `ov_vocs` |
| `ov_cc_ice_proxy` | End of the WebRTC connections, passes the audio to the loops and the mix to the client | `ov_ice_proxy` |
| `ov_cc_mixer` | Mixes the loops of one user. One process for each user at the same time | `ov_mixer` |
| `ov_cc_vad` | Listens to all loops, tells in which ones somebody talks | `ov_vad` |
| `ov_cc_merge` | Forwards the audio of two loops to each other, as long as users merge them | `ov_merge` |
| `ov_cc_interconnect` | Connects loops with another instance | `ov_interconnect` |
| `ov_mfa` | Example of a login with a second factor, not part of the packages | `ov_webauthn` |

The main program of each one, `src/service/<service>/src/<service>.c`, is small: it
reads the config file, creates the event loop and `ov_io`, and runs the library.

With systemd `openvocs.target` starts all but the interconnect, which has a target
of its own. The order does not matter, each service tries again until the other
one is there.

These connections are made, with the ports `ov_config.sh` uses:

| From | To | Port | Content |
|---|---|---|---|
| all services | `ov_cc` | 11600, TLS | login, configuration, log messages |
| browser of admins | `ov_cc` | 1445, HTTPS | web page, its events |
| voice clients | `ov_cc_vocs` | 443, HTTPS | web page, API |
| `ov_cc_ice_proxy` | `ov_cc_vocs` | 11601 | sessions, candidates, who talks |
| `ov_cc_mixer` | `ov_cc_vocs` | 11602 | users, loops, volumes |
| `ov_cc_vad` | `ov_cc_vocs` | 11603 | loops, voice on and off |
| `ov_cc_merge` | `ov_cc_vocs` | 11614 | merges, active or not |

The ports between the services are one range: 11600 is the one of `ov_cc`, each
further use has the next one. Keep to it for new services.

| Port | Use |
|---|---|
| 11600 | `ov_cc`, socket of the services |
| 11601 | `ov_cc_vocs`, frontend (ICE proxies) |
| 11602 | `ov_cc_vocs`, backend (mixers) |
| 11603 | `ov_cc_vocs`, voice detection |
| 11604 | `ov_cc_vocs`, plugin of the recorder (repository recorder) |
| 11605 | `ov_cc_vocs`, plugin of the SIP gateway (repository sip_gateway) |
| 11606 | `ov_cc_interconnect`, signaling between the instances |
| 11607 | `ov_cc_interconnect`, media between the instances |
| 11608 | `ov_cc_interconnect`, loops and mixers |
| 11609 | `ov_cc_interconnect`, its mixers |
| 11610–11612 | `ov_cc_interconnect`, media, loops and mixers of the second instance of the examples at one host |
| 11613 | `ov_cc_vocs`, plugin of the ALSA gateway (repository alsa_gateway) |
| 11614 | `ov_cc_vocs`, merge service |

Not within it: the web pages (443, 1443 and 1445 for development, 1444 of `ov_mfa`),
the audio of the clients and the loops, SIP and STUN.

All of these are messages in JSON, with the same form (`ov_value_api.h`): an event
with a `uuid` and `parameter`, and an answer which repeats it and has a `response` or
an `error`.

## How a service gets its configuration

The config file of a service only tells how to connect to `ov_cc`. The rest is done
by `ov_core_client` (library `ov_app`), the same for each service:

```mermaid
sequenceDiagram
    participant S as service
    participant C as ov_cc
    participant A as admin (web page)
    S->>C: connect with TLS, both show a certificate
    S->>C: login (user, password)
    S->>C: register (type, name)
    S->>C: get_configuration
    C-->>S: configuration, empty if there is none
    Note over S: starts to work with it
    S->>C: log (messages), confirmed
    A->>C: set_configuration (type, name)
    C->>S: configuration_changed
    S->>C: get_configuration
    C-->>S: the new one
    Note over S: starts again with it
```

- A configuration belongs to a **type** (`vocs`, `ice_proxy`, `mixer`, `vad`,
  `merge`, `interconnect`) and a **name**, the host name by default. All mixers of a host have
  the same name and so the same configuration.
- Without a configuration, or if it cannot start with it, the service asks again.
- If the new one is the same nothing happens. Another one starts the service again,
  which ends its sessions.

Each library has a `..._daemon` which does this, e.g. `ov_mixer_daemon`. Below it
is a part which knows nothing of `ov_cc`, e.g. `ov_mixer_app`. `ov_vocs` is both.

A vocs gets more than its configuration: the users, roles and loops
(`update_configuration`), after its register and after each change.

Admins at the web page of `ov_cc` reach the clients of each vocs through the same
connection (page "Clients", `ov_cc_live.js`). The events are defined in
`ov_core_admin.h`, used by both sides:

```mermaid
sequenceDiagram
    participant A as admin (web page)
    participant C as ov_cc
    participant V as each vocs
    V->>C: register (..., admin_version)
    A->>C: admin_state, or admin_broadcast (message, target)
    Note over C: checks the admin and the target
    C->>V: the same, with the admin, to each vocs with admin_version
    Note over V: checks the admin again, chooses its clients
    V-->>C: mixers, proxies, clients / number reached
    Note over C: waits 3 s at most
    C-->>A: each vocs: ok, timeout or not_supported
```

The vocs uses the code of its own events `broadcast` and `db_get_clients`
(`ov_vocs_api_control_admin`); its admins in the voice client keep these. Neither
event touches the DB of the vocs.

## Inside of ov_cc_vocs

```mermaid
flowchart TB
    vocs["ov_vocs<br>daemon of ov_cc, starts the rest"] --> api["ov_vocs_api<br>events of the clients"]
    vocs --> client["ov_core_client<br>connection to ov_cc"]
    vocs --> db
    api --> frontend["ov_vocs_frontend<br>manager of the ICE proxies"]
    api --> backend["ov_vocs_backend<br>manager of the mixers"]
    api --> voice["ov_vocs_vad<br>manager of the voice detection"]
    api --> merges["ov_vocs_merge<br>manager of the merge service"]
    api --> db["ov_vocs_db<br>users, roles, loops"]
    api --> app["ov_app<br>connections, login, threads"]
    frontend -.->|"socket"| proxy["ov_ice_proxy_vocs_app"]
    backend -.->|"socket"| mixer["ov_mixer_app"]
    voice -.->|"socket"| vad["ov_vad_app"]
    merges -.->|"socket"| merge["ov_merge_app"]
```

`ov_vocs_api` is where everything comes together. It is split into several files:

| File | Content |
|---|---|
| `ov_vocs_api.c` | create, free, changes of rights |
| `ov_vocs_api_events.c` | the events of the clients |
| `ov_vocs_api_conn.c` | connections and requests |
| `ov_vocs_api_media.c` | media session of a connection: proxy and mixer |
| `ov_vocs_api_loops.c` | join, leave, talk, volume |
| `ov_vocs_api_data.c` | what is read from the DB, and settings of the users |
| `ov_vocs_api_send.c` | answers and broadcasts |
| `ov_vocs_api_admin.c` | events of admins |
| `ov_vocs_api_log.c` | log messages of the clients |

Frontend and backend have the same pattern: a request has a `uuid` chosen by the
caller, and is answered exactly once with it, by an answer, a timeout, or the loss
of the proxy or mixer. The API keeps each request until then (`Request` in
`ov_vocs_api_internal.h`).

A new session is created at the proxy with the fewest sessions. A mixer serves one
user at a time, and is free again after its release.

## From the login to the first loop

```mermaid
sequenceDiagram
    participant B as browser
    participant V as ov_cc_vocs
    participant P as ICE proxy
    participant M as mixer
    B->>V: login (user, password)
    V-->>B: session, instead of the password later on
    B->>V: db_get_user_roles, authorize (role)
    B->>V: db_get_role_loops
    B->>V: media (request)
    V->>P: create a session
    P-->>V: offer, socket and SSRC for the mix
    V->>M: acquire (send the mix to this socket)
    V-->>B: offer
    B->>V: media (answer), candidates
    V->>P: answer, candidates
    B->>P: ICE, DTLS
    P->>V: connected
    Note over V: proxy connected and mixer acquired
    V->>B: media_ready
    B->>V: client_switch_loop_state (recv)
    V->>M: join (multicast group, volume)
    V-->>B: response, others get a broadcast
    B->>V: client_switch_loop_state (send)
    V->>P: talk (multicast group)
    V-->>B: response
```

- The DB is asked for the permission of the role, the client is not trusted with it.
- Each step of a loop is done by one service: listening by the mixer (`join`,
  `leave`), talking by the proxy (`talk`). From `none` to `send` both are needed, one
  after the other (`step_unlocked` in `ov_vocs_api_loops.c`).
- The requests for one loop of a connection wait in a queue, each starts once the
  one before is answered.
- If an admin takes a permission away, or changes the multicast group of a loop, the
  vocs switches the loop by itself.

## Audio

```mermaid
flowchart TB
    mic["microphone"] -->|"Opus,<br>DTLS-SRTP"| in["ICE proxy<br>decrypts"]
    in -->|"RTP, to the group of<br>each loop talked in"| group(["multicast groups"])
    group -->|"groups of<br>joined loops"| buffer["frame buffer,<br>Opus decoder for<br>each talker"]

    subgraph mix["Mixer of the user"]
        buffer --> level["level (AGC),<br>volume of the loop"] --> sum["mix, each 20 ms"] --> opus["Opus encoder"]
    end

    opus -->|"RTP to the socket<br>of the session"| out["ICE proxy<br>encrypts"]
    out -->|"Opus,<br>DTLS-SRTP"| ear["headphones"]
```

- **The proxy does not decode.** It takes RTP out of SRTP, and sends it as it is to
  the group of each loop the user talks in (`stream_io` and `send_to_loop` in
  `ov_ice_proxy_vocs.c`). RTCP stays at the proxy.
- **Audio within the system is RTP with Opus, 48 kHz, 20 ms per packet.** Whoever
  wants to take part in a loop sends this.
- **Nobody hears themselves.** The mixer ignores packets with the SSRC it got with
  `acquire`, the one of its user (`cb_io_multicast` in `ov_mixer_core.c`).
- **Who talks in several loops is mixed once**, as loud as in the loudest of them.
  The mixer finds the copies by SSRC and sequence number. Of a copy from another address
  (a merge service at another host) only the volume of its loop is used, and only if it
  is the same packet.
- **A stream is the one of the address its first packet came from.** Packets of
  its SSRC from another address are dropped by the mixer and the voice detection
  (`stream_for_frame` in `ov_mixer_core.c`, `talker_find` in `ov_vad_core.c`),
  with a warning at most once a minute. The port does not count. After 100 ms
  (mixer) or 200 ms (voice detection) without a packet the new address takes over: a
  sender which moved, or who talks in one of two merged loops and then in the other
  one, where he was heard from the merge service before.
- The mixer sends each 20 ms. Without anybody who talks this is comfort noise, if it
  is configured.
- The socket of a session for the mix is a UDP socket of its own (`internal` of the
  proxy). The proxy does not check who sends to it: it belongs to the internal
  network only.

What the interface of a multicast group is, and which router passes it on, is a
matter of the network: proxies, mixers and voice detection have to reach the same
groups. On a host with several interfaces set `multicast/interface` in
`/etc/openvocs/config.yaml` to the address of this host in the network of the loops:
mixers, voice detection, merge service, interconnect and ICE proxy use this interface
to join the groups and to send to them. Without it the routing table of the system selects
the interface, but the ICE proxy and the interconnect send on the one of
`proxy/internal` and `socket/internal`, unless this is a loopback address. See
[configuration.md](configuration.md).

## Voice detection

`ov_cc_vad` listens to the groups of all loops. A loop is active as soon as one of
its talkers has voice for some packets (`activate`, 3), and inactive after some
without (`deactivate`, 25). Only the change is sent to the vocs, which tells each
client with the loop (`vad`). The vocs uses one voice detection at a time.

This is independent of the event `client_talking`, which a client sends if its user
presses the button to talk.

## Merging two loops

Whoever may talk in two loops can merge them (`merge_loops`): `ov_cc_vocs` keeps the
list of the merges, tells it to all clients (`loop_merges`), and to `ov_cc_merge`,
which joins the groups of both loops and sends the packets of each one to the other
one. Any user may end a merge (`unmerge_loops`).

- The packets are not changed. As they keep their SSRC a mixer leaves out its own user
  in the other loop as well, and mixes a talker once who is in both.
- `ov_cc_merge` knows the packets it sent itself by their source address, and does not
  forward them again. A loop is part of one merge only, so there are no longer circles.
  A sequence number of a talker is forwarded once only, and the numbers may start again
  once in a second at most (what continues the former ones is forwarded still), so two installations in one network which merge the same
  loops do not send each other their copies for ever.
- **Known limit:** who changes from talking in one of the loops to the other one without
  a pause is missing for up to 200 ms (10 packets) for those who listen to the first loop
  only: `ov_cc_merge` takes them for talking in both, and does not forward a copy. The
  web client changes the loop without a pause. Nothing is lost if the user begins to
  speak 200 ms after the change.
- A merge changes neither permissions nor participants: who listens to one loop hears
  who talks in the other one, but does not join it. This includes users whose role has
  no permission for the other loop at all.
- Whatever uses the group of a loop gets the audio of both: the mixers, the voice
  detection (both loops show a voice), recorders, SIP gateways, and the interconnect with
  whoever is connected there.
- **With an interconnect:** if two instances share both loops by one connection of
  `ov_cc_interconnect`, they may be merged at one of the instances or at both. The audio
  of the other instance is never sent back to it, see
  [Connecting two instances](#connecting-two-instances):
  - Merged at both: everybody hears everybody, in both loops. Who talks arrives at the
    other instance by both loops, and is mixed twice there: 3 to 6 dB louder, or with an
    echo of about 20 ms.
  - Merged at one of them, X: who talks at X is heard in both loops at both instances.
    Who talks in one loop at the other instance Y is heard in both loops at X, but at Y
    in his loop only. Everybody is heard once.
  - While the instances connect, a frame or two (20 to 40 ms) may come back, until the
    mixers of the interconnect know the SSRCs which they leave out.
- The merges belong to the running vocs. They are not part of the DB, and end with it.
  They also end if one of their loops is removed.

## Connecting two instances

`ov_cc_interconnect` runs at both instances, one as server and one as client:

```mermaid
flowchart LR
    subgraph one["Instance A"]
        g1(["loop, multicast"]) --> m1["mixer"] --> i1["interconnect<br>(client)"] --> g1
    end
    subgraph two["Instance B"]
        g2(["loop, multicast"]) --> m2["mixer"] --> i2["interconnect<br>(server)"] --> g2
    end
    i1 <-->|"signaling: TLS<br>audio: DTLS-SRTP"| i2
```

1. The client connects to the signaling socket and logs in with its name and the
   password the server has for the peer of that name (`register`).
2. Both tell each other their media socket, the fingerprint of their certificate
   and a part of the key which signs the keepalives of the media
   (`connect_media`). The client starts the DTLS handshake.
3. Once this is done the client tells its loops (`connect_loops`), the ones both
   have, and the peer is allowed to have, are connected.

Each loop has a mixer of its own, started by the interconnect (`ov_cc_mixer` with
`-h`, `-p` and `-l`). It puts all who talk into one stream. What comes from the
other side is sent to the group with an SSRC of its own, and is left out of the mix
which goes back.

If loops are merged, what came from the other side for one loop is in the group of
another one as well. So the interconnect tells each of its mixers the SSRCs of all loops
of the same connection (`ignore`), and none of them is mixed for the way back. Mixers
of a version before 4.8.0 do not know this message, they leave out the SSRC of their own
loop only. One of two instances which has it is enough: the audio does not go round.

The audio of **other** connections is mixed: a server with two clients sends the audio
of each one to the other. So the connections must not form a circle, whether loops are
merged or not:

- Three instances A, B and C which share a loop are connected as A-B and B-C. With C-A
  in addition the audio goes round between them for ever.
- Two instances use one connection for all loops they share. With a second one, of
  another `ov_cc_interconnect`, a loop which both of them have goes round, and so do two
  loops which are merged at both instances, if each connection has one of them.

## Users, roles and loops

`ov_vocs_db` is a tree of domains, projects, and within both of them users, roles
and loops:

```mermaid
flowchart TB
    domain["domain"] --> project["project"]
    domain --> dl["users, roles, loops"]
    project --> pl["users, roles, loops"]
    user["user"] -->|"has"| role["role"]
    role -->|"true: talk<br>false: listen"| loop["loop<br>with its multicast group"]
```

- A loop lists its roles: `true` allows to talk, `false` to listen, without entry the
  loop is not seen.
- The role `admin` of a domain or project makes its users admins. It grants no loop.
- The **auth** part (the tree above) comes from `ov_cc`. The **state** part is what
  users set at a vocs, e.g. states and volumes of loops. It stays there.

Changes have one direction:

```mermaid
flowchart LR
    page["web page of ov_cc"] -->|"db_update, ..."| cc["ov_cc<br>checks, saves"]
    ldap["LDAP"] -->|"import"| cc
    cc -->|"update_configuration,<br>everything"| v1["ov_cc_vocs"]
    cc -->|"update_configuration,<br>everything"| v2["another ov_cc_vocs"]
    plugin["plugin of a vocs"] -->|"db_changed,<br>what changed"| cc
```

The vocs replaces what it has and applies the difference to its clients: whoever lost
the user is disconnected, whoever lost a permission is taken out of the loop.

## The libraries

Each library depends only on ones before it in `OV_LIB_DIRS` of
[`src/lib/makefile`](../src/lib/makefile). `scripts/ci.sh lint` checks this. From
bottom to top:

| Layer | Libraries | Content |
|---|---|---|
| Base | `ov_arch`, `ov_log`, `ov_test`, `ov_base` | memory, logging, tests, lists, dictionaries, buffers |
| Data | `ov_value`, `ov_xml`, `ov_sdp`, `ov_rtp` | JSON, YAML, TOML, CBOR and other formats |
| Network | `ov_net`, `ov_os` (`ov_os_linux`, `ov_os_macOS`), `ov_encryption` | event loop, sockets, threads, TLS and DTLS |
| Audio | `ov_pcm16s`, `ov_mp3`, `ov_amr_wb`, `ov_codec`, `ov_format`, `ov_pcm_gen`, `ov_media` | samples, codecs, files, frames |
| Protocols | `ov_http`, `ov_io`, `ov_sip`, `ov_ice`, `ov_ldap` | web server and websockets, SIP, ICE, STUN and TURN, LDAP |
| System | `ov_auth`, `ov_loop`, `ov_worm`, `ov_vocs_db`, `ov_webauthn`, `ov_license`, `ov_app` | passwords, messages for mixers, audit log, users and loops, second factor, licensing, events |
| Services | `ov_interconnect`, `ov_vad`, `ov_merge`, `ov_ice_proxy`, `ov_mixer`, `ov_vocs`, `ov_core` | one for each service |

The most important ones for a new service:

- `ov_event_loop` calls back for sockets and timers. `ov_os_event_loop` chooses the
  one for the platform: epoll on Linux, kqueue on macOS.
- `ov_io` opens connections and listeners over TCP, TLS and websocket, and serves web
  pages.
- `ov_app` is built upon it: it parses messages, calls the function registered for an
  event (`ov_app_register`), checks logins, and sends answers.
- `ov_core_client` makes a daemon of `ov_cc` out of it.
- `ov_value` is the data between all of them.

## Threads

- **The event loop** of a process is one thread. It receives, sends and runs timers.
  It must not be blocked.
- **`ov_app` has workers** (`limits.threads`) for the events. Different connections are
  processed at the same time, the messages of one connection in their order. Data of
  several connections needs a lock.
- With `events_in_loop` there are no workers: the event loop calls the functions. The
  mixer does so, as its work belongs to the event loop anyway.

Names help to find the rules: functions ending with `_unlocked` are to be called with
the lock held. `create` and `free` belong to the thread of the event loop. What else
is allowed is told by the headers ("Threads"), the rules for locks by
[CONTRIBUTING](../CONTRIBUTING.md#locks).

## Plugins and modules

| | Plugin | Module |
|---|---|---|
| What | `<name>.so`, part of the process | pages within the web page of `ov_cc` |
| Loaded by | `ov_cc_vocs` or `ov_cc` | `ov_cc.js`, after the login |
| Adds | events, its own sockets, a look at messages | a page of the navigation |
| Described by | `ov_app_plugin.h`, `src/lib/ov_app/test_plugin` | [MODULES.md](../src/service/ov_cc/MODULES.md) |

A plugin gets the app, the DB and the event loop of the service. It may add events and
subscribe to existing ones, but not replace them. A plugin of `ov_cc` may read the log
messages of all services as well (`subscribe_log`).

A plugin has the version of `ov_app_plugin.h` it was built with (`OV_APP_PLUGIN_VERSION`,
5). A service loads the versions from `OV_APP_PLUGIN_VERSION_MIN` (4, the one before 4.8.0) to its
own. One which is newer than the service is not loaded, the log tells both versions. This
is about the interface of the plugins only: a plugin which links libraries of openvocs
has to be built again for each minor release, as their names have it (`libov_*.so.4.8`).
Only one which links none of them is loaded by later minor releases as it is.

Repositories outside of this one, with community as submodule:

| Repository | Service | Plugin |
|---|---|---|
| `sip_gateway` | `ov_sip_gateway`: phones in loops | `ov_sip_plugin` of the vocs |
| `recorder` | `ov_recorder`: records loops | `ov_recorder_plugin` of the vocs, `ov_recorder_request_plugin` of `ov_cc` |
| `pro` | none | `ov_siem_plugin` and `ov_overview_plugin` of `ov_cc`, `ov_fail2ban_plugin` of `ov_cc` and `ov_cc_vocs` |
| `pbx` | `ov_pbx`: telephone system with loops | none |
| `alsa_gateway` | `ov_alsa_gateway`: audio interfaces of a host in loops | `ov_alsa_gateway_plugin` of the vocs |
| `ed137` | `ov_ed137_service`: radios (ED-137) in loops | `ov_ed137_plugin` of the vocs |
| `logbook` | `ov_logbook`: transcribes loops | `ov_logbook_plugin` of `ov_cc` |
| `turn-server` | `ov_turn_server`: TURN server for the voice clients | none |

They have a `docs/ARCHITECTURE.md` of their own.

## What happens if something is gone

| Gone | Effect | Back again |
|---|---|---|
| `ov_cc` | Everything goes on. No changes of users and configurations, log messages are kept (the last 10000) | The services connect again by themselves |
| `ov_cc_vocs` | No signaling, the clients connect again. Proxies and mixers drop their sessions | The client logs in again with its session |
| An ICE proxy | Its sessions end, the connections of these clients are closed | The clients connect again, with another proxy if there is one |
| A mixer | Its user is disconnected | The client connects again and gets another mixer |
| `ov_cc_vad` | Loops are shown as inactive, audio is not affected | It is told the loops again |
| `ov_cc_merge` | No audio between merged loops, the clients show it. The loops themselves are not affected | It is told the merges again, they go on |

Once a user has no free mixer or proxy, `media` is answered with an error: start more
of them. A user with too many media sessions (`limits.media_per_user`, 10) gets an error
as well, so that one user cannot take all mixers.

## Files

Paths of an installation, which the services of the packages load without `-c`
as well. For development each service has a `default_config.yaml` with paths
within the repository, the default of a build of the source tree.

| What | Where | Written by |
|---|---|---|
| Connection to `ov_cc` | `/etc/openvocs/config.yaml` | `ov_config.sh` |
| Settings of `ov_cc` | `/etc/openvocs/ov_cc/config.json` | `ov_config.sh` |
| Connection of the recorders to `ov_cc` and their plugin | `/etc/openvocs/recorder/config.json` | `ov_config.sh` with `SETUP_RECORDER=yes` |
| Configurations of all services | `/var/lib/openvocs/ov_cc/config_store.json` | `ov_cc` |
| Users, roles, loops | `auth/` below `db/path`, one `config.json` for each domain and project | `ov_cc`, and each vocs its copy |
| States of the users | `state.json` below `db/path` | `ov_cc` and each vocs its own |
| Log messages | `<path>/<host>/<pid>/audit_<date>.log` below `control/messages/path` | `ov_cc`, read with `ov_cc_log` |
| Log messages of more processes than a service may have stores for | `<path>/<name of the service>/0.client/audit_<date>.log` | `ov_cc` |
| Voice client | `src/HTML`, installed to `/srv/openvocs/HTML` | |
| Web page of `ov_cc` | `src/service/ov_cc/HTML`, installed to `/srv/openvocs/ov_cc` | |

## Security

- **Services at `ov_cc`**: TLS with certificates of both sides, and a user which is an
  admin of the control or listed in `daemon_users`. Only `vocs_users` (and these admins) may
  be a vocs, as it gets the password hashes of all users. `daemon_identities` binds a user
  to the types and names it may register as. What a vocs changes within the DB
  (`db_changed`) never includes the admins, nor the users the services log in with.
- **Admins at the web page** send messages to the voice clients and see the clients of
  each vocs: of their own domains, or all of them for the users of `control/admins`.
  Both `ov_cc` and the vocs check it, the vocs takes these events from its control
  only, and both bound their number and size (`ov_core_admin.h`).
- **Admins of the control** see and change the configurations of all services, passwords
  within included. These are the users of `control/admins` of `ov_cc`, without it there
  is none (up to 4.6.3: the admins of any domain). The admin of a project changes this project only.
- **Services at the vocs**: proxies, mixers, voice detection and merge service log in
  with a password from a file (`ov_peer_login`). These connections use TCP, in the
  clear: keep them within one host. Between hosts they need a protected network or a
  tunnel (e.g. WireGuard), and `plaintext` at both sides, see
  [SECURITY.md](SECURITY.md), 2.7.
- **Users**: password (or LDAP) and, if required, WebAuthn. Failed logins are slowed
  down (`ov_auth_throttle`). At `ov_cc` the second factor is always required, the password alone is enough for the
  first registration only. A lost one is removed by an admin, or by the file `reset_mfa` at
  the host (see `ov_core.h`).
- **Audio** is encrypted between browser and proxy and between two instances. Within the
  multicast groups it is not: whoever is in this network hears all loops, and may
  talk in them. It has to be a network of its own.
- **Log messages** are stored encrypted and chained (`ov_worm`), a change is noticed, a
  missing file as well if the whole directory is checked (`ov_cc_log`, `ov_worm_verify`).
  That the oldest files are gone is none, they are removed after some days. The
  key is derived from the key file with PBKDF2 and a random salt (no secret, part of
  each record). More about the stores is told by the
  [README of the configuration](../src/service/config/README).
- **A plugin** is part of the process, not a sandbox.

## Where to change what

| I want to ... | Place |
|---|---|
| add an event of the voice clients | `ov_vocs_api_events.c`, or a plugin |
| add an event of the admins | `ov_core.c` |
| tell the admins at `ov_cc` more of each vocs | `ov_core_admin.h`, `ov_vocs_api_control_admin` (`ov_vocs_api_admin.c`), `ov_cc_live.js` |
| add a setting of a service | `..._config_from_value` of its library, README of the service, web page (`ov_cc_config.js`) |
| change what happens with a loop | `ov_vocs_api_loops.c` |
| add a message for the mixer | `ov_mixer_msg.h`, `ov_mixer_app.c`, `ov_vocs_backend.c` |
| add a message for the proxy | `ov_ice_proxy_vocs_msg.h`, `ov_ice_proxy_vocs_app.c`, `ov_vocs_frontend.c` |
| change the mix | `ov_mixer_core.c` |
| add a codec | `src/lib/ov_codec`, `ov_codec_factory.c` |
| change the checks of users and loops | `ov_vocs_db` |
| change the voice client | `src/HTML/app/vocs`, its library in `src/HTML/lib` |
| write a service of my own | `ov_core_client.h`, `ov_vad_daemon.c` as a short example |

Each source file has its tests next to it (`<source>_test.c`). `scripts/ci.sh plain`
builds and runs all, see [CONTRIBUTING](../CONTRIBUTING.md).
