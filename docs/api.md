<!--
SPDX-FileCopyrightText: 2026 Spacecomms GmbH
SPDX-License-Identifier: Apache-2.0
-->

# Client API of openvocs

The API the voice clients (web browsers) use to talk to `ov_cc_vocs`: login, role,
WebRTC media, loops, the data of the DB they may see, and the messages they are
sent without asking. For whoever writes a client, or a test of one.

The source is the reference: `src/lib/ov_vocs/include/ov_vocs_api.h` for the
events of the clients, `src/lib/ov_app/include/ov_app.h` for the login,
`src/lib/ov_vocs_db/include/ov_vocs_db_api.h` for the events of the DB, and
`src/lib/ov_vocs/include/ov_vocs_turn.h` for the TURN credentials. How the services
work together behind the API is told by [ARCHITECTURE.md](ARCHITECTURE.md).

- [Connection](#connection)
- [Messages](#messages)
- [Error codes](#error-codes)
- [The usual order](#the-usual-order)
- [Session](#session)
- [Media](#media)
- [Loops](#loops)
- [Data of the DB](#data-of-the-db)
- [Messages of the server](#messages-of-the-server)
- [Log messages of the client](#log-messages-of-the-client)
- [Events of admins](#events-of-admins)
- [When the connection is closed](#when-the-connection-is-closed)
- [Limits](#limits)
- [Not part of this API](#not-part-of-this-api)

## Connection

The clients connect to the websocket of `ov_cc_vocs`:

```
wss://<host>/api
```

Each websocket frame is one JSON object. Until a connection is logged in, it gets
the events of the [session](#session) only (`login`, `extend_login_session`,
`login_update`, `is_ldap_enabled`, `logout` and the events of the second factor).
Any other event of this API is refused with 5000, the connection stays open.

## Messages

### Events of the client

```json
{
    "event"     : "<name>",
    "uuid"      : "<uuid of the message>",
    "client"    : "<id of the client>",
    "parameter" : { }
}
```

| key | |
|---|---|
| `event` | name of the event, required |
| `uuid` | chosen by the client, returned with the answer. Required for `login`. It need not be unique for the server: the client finds its answer by it. |
| `client` | an id the client gives itself, 255 bytes at most. The first one of a connection is kept and is part of each message about the connection, so the clients tell what they did themselves. A session of a login is bound to it. |
| `parameter` | the parameter of the event, an object |

The examples below leave out `uuid` and `client`.

### Answers

Each event is answered once. The answer has the event and uuid of the request, the
request itself (without password and session), and the `response`. If the event
was refused there is an `error` as well:

```json
{
    "event"    : "<name>",
    "uuid"     : "<uuid of the request>",
    "client"   : "<client of the request>",
    "request"  : { "event" : "<name>", "uuid" : "...", "parameter" : { } },
    "response" : { },
    "error"    : { "code" : 5004, "description" : "<text>" }
}
```

An answer may come later than the answers of events sent after it: the ones which
wait for an ICE proxy or a mixer (`media`, `candidate`, `client_switch_loop_state`,
`client_switch_loop_volume`, `monitor_state_session`) are answered once that one
answered. A connection may have 100 requests waiting at most.

### Messages nobody asked for

They have an event, a uuid of the server, a `type` and a `parameter`, see
[Messages of the server](#messages-of-the-server):

```json
{
    "event"     : "<name>",
    "uuid"      : "<uuid>",
    "type"      : "unicast | loop_broadcast | user_broadcast | system_broadcast",
    "parameter" : { }
}
```

### Versions

The API is extended within a major version of openvocs, nothing of it is removed or
gets another meaning. For both sides:

- Fields which are not known are ignored, in messages and in answers. A client must
  not refuse a message because of one.
- A new field is optional: without it the server does what it did before.
- An event which is not known is not answered by the server: a client which asks for
  one of a later version needs a timeout. A client ignores the ones it does not know.
- New values may be added where the documentation lists some (e.g. `state`, `type`).

The same holds for the messages between the services, see
[Installation.md](Installation.md#101-hosts-with-different-versions). These tell the
version of the protocol with `register`:

```json
{ "event" : "register", "parameter" : { "protocol_version" : "1.0", "...": "..." } }
```

The field is optional, services before 4.8.0 do not send it. A service logs a version
which differs from its own, and refuses none.

## Error codes

| code | meaning |
|---|---|
| 1000 | the event could not be processed, e.g. no ICE proxy or no mixer available |
| 1002 | too many log messages or broadcasts, try again later |
| 1003 | not enabled: no TURN server configured (`get_ice_servers`), no log forwarding (`log`), no merge service (`merge_loops`) |
| 1008 | a parameter is missing or wrong |
| 1009 | there is a media session already, or a loop is part of a merge already (`merge_loops`) |
| 1011 | not found: there is no such merge (`unmerge_loops`) |
| 2002 | the media session is unknown, or not ready yet (no `media_ready`) |
| 5000 | not logged in, not authorized, or not allowed |
| 5004 | no permission for this loop, or the user has too many media sessions |
| 5005 | the user is one of LDAP, its password is none of the DB |
| 5006 | too many logins checked at the same time, try again |
| 5007 | the password could not be checked, e.g. the LDAP server is not available |
| 5008 | asked too often, try again later |
| 9999 | not implemented, e.g. a second `authorize` |
| 20001 | timeout: the password check, the ICE proxy or the mixer did not answer in time |

5006 and 5007 do not count as failed logins.

## The usual order

```
login ─► db_get_user_roles ─► authorize ─► db_get_role_loops
      ─► get_ice_servers ─► media (request) ◄─ offer
      ─► media (answer) ─► candidate … end_of_candidates  (both directions)
      ◄─ media_ready
      ─► client_switch_loop_state, client_talking, client_switch_loop_volume …
      ─► logout
```

`register` may be sent at any time after the login, to get the messages of the
admins.

## Session

### login

```json
{
    "event"     : "login",
    "uuid"      : "<uuid>",
    "client"    : "<id of the client>",
    "parameter" : {
        "user"     : "<user>",
        "password" : "<password, or the session of a former login>"
    }
}
```

Response, without a second factor:

```json
{ "session" : "<session id>" }
```

The session is used instead of the password later on, so no client has to store
a password. It is bound to the `client` it was created for, and accepted from a
login with the same `client` only: a client which logs in again with its session
has to keep its id. Sessions outlast a restart of `ov_cc_vocs`, and are dropped
when the password of the user is changed, or the user is deleted.

A login with a session is answered with a new session id, the former one is not
valid any more: the client has to store the new one. Without `client` in the login
there is no session in the response. With a [second factor](#second-factor-webauthn)
a session is no login of its own: it is accepted only from a connection which is
logged in as the same user already, a new connection needs the password and the
second factor.

A connection has one login pending at most. After 3 failed logins in a row further
ones are refused for a while, which gets longer with each (1 to 30 seconds). They
are counted for the name, and for the address of the client.

With LDAP (`"ldap"` in the configuration) the password is checked by the LDAP
server; the user still has to be one of the DB (imported by `ov_cc`).

### Second factor (WebAuthn)

If `ov_cc_vocs` requires a second factor (`"mfa" : true`), the response of a
correct password has no session yet, but `mfa_required`, and the challenge of a
WebAuthn login if the user has an authenticator:

```json
{
    "mfa_required" : true,
    "mfa" : { "challenge" : "...", "rpId" : "...", "allowCredentials" : [ ... ], ... }
}
```

The client passes `mfa` to `navigator.credentials.get()` and completes the login with
`login_perform_mfa_login`. Without `mfa` the user has no authenticator yet: the client
registers one (`login_request_mfa_challenge`, `login_register_mfa_credential`), and
asks for the challenge with `login_request_mfa_login` then.

| event | parameter | response |
|---|---|---|
| `login_request_mfa_login` | `{ "user" : "<user>" }` (optional) | `{ "mfa" : <options of navigator.credentials.get()> }` — a new challenge |
| `login_perform_mfa_login` | the `PublicKeyCredential` of the browser, as JSON (`id`, `rawId`, `type`, `response` with `clientDataJSON`, `authenticatorData`, `signature`, base64url) | `{ "session" : "<session id>" }` |
| `login_request_mfa_challenge` | `{ "user" : "<user>" }` (optional) | `{ "mfa" : <options of navigator.credentials.create()> }` |
| `login_register_mfa_credential` | the `PublicKeyCredential` of `navigator.credentials.create()`, as JSON | empty |

Each one is for the user logged in with its password at this connection only. A
first credential is registered with the password alone if an admin allowed it, a
further one within a short time after a login with the second factor.

### extend_login_session

Keeps the session valid. `login_update` is the same event.

```json
{
    "event"     : "extend_login_session",
    "client"    : "<id of the client>",
    "parameter" : { "user" : "<user>", "session" : "<session id>" }
}
```

Response: `{ "user" : "<user>", "session" : "<session id>" }`. A session which is
unknown, or not the one of this user and client, is refused with 1000. Without
`client`, `user` or `session` the error is 1008. It is 5000 after too many failed
logins, or if the connection is not logged in as this user (with a second factor only).

### is_ldap_enabled

May be asked before the login: whether the passwords (`users`), and the roles, are
the ones of LDAP.

```json
{ "event" : "is_ldap_enabled", "parameter" : { } }
```

Response: `{ "users" : true | false, "roles" : true | false }`.

### is_module_enabled

Whether this vocs has loaded a module (plugin). May be asked once logged in, also
before `authorize`.

```json
{ "event" : "is_module_enabled", "parameter" : { "name" : "ov_recorder_plugin" } }
```

Response: `{ "name" : "ov_recorder_plugin", "enabled" : true | false }`.

- `name` is the one of `plugins/load` in the configuration of the vocs, e.g.
  `ov_recorder_plugin` or `ov_sip_plugin`. Without a name the answer is 1008.
- `enabled` is `false` for a module which is not configured, not known, or was left
  out at the start (no license, wrong version, failed).
- It tells nothing about a service the module needs, e.g. whether a recorder is
  connected, nor about the modules of `ov_cc`.
- A vocs before 4.8.0 does not know the event, and does not answer.
- The modules are loaded at the start of the vocs: the answer stays the same for a
  connection.

### authorize

Chooses the role of the connection. Once only: for another role the client logs in
with a new connection.

```json
{ "event" : "authorize", "parameter" : { "role" : "<role id>" } }
```

Response: `{ "id" : "<role id>" }`. Errors: 5000 if the user does not have the
role, 9999 if the connection has a role already. `authorise` is the same event.

### logout

```json
{ "event" : "logout" }
```

Answered with an empty response. The session of the login is dropped, the media
session released, and the connection closed.

## Media

The client has one WebRTC session at most per connection: with an ICE proxy, which
gets its audio, and a mixer, which sends it the mix of the loops it listens to.
The proxy makes the offer, the client answers.

### get_ice_servers

The TURN servers for the `RTCPeerConnection`, with a username and a credential
which end, made of the secret `ov_cc_vocs` shares with the TURN server.

```json
{ "event" : "get_ice_servers", "parameter" : { } }
```

Response:

```json
{
    "ice_servers" : [ {
        "urls"       : [ "turn:192.0.2.1:3478" ],
        "username"   : "<end, seconds since 1970>:<user>",
        "credential" : "<base64 of HMAC-SHA1(secret, username)>"
    } ],
    "ttl"     : 86400,
    "expires" : 1798761600
}
```

Without `"turn"` in the configuration the error is 1003, if the secret cannot be
read 1000. The client uses ICE servers of its own then.

### media

Request a session, after `authorize`:

```json
{ "event" : "media", "parameter" : { "type" : "request" } }
```

Response, the offer of the proxy:

```json
{ "type" : "offer", "sdp" : "<SDP of the proxy>" }
```

Then the answer of the client:

```json
{ "event" : "media", "parameter" : { "type" : "answer", "sdp" : "<SDP of the client>" } }
```

answered with an empty response.

| error | |
|---|---|
| 1000 | no ICE proxy, or no mixer available. The client may request again with the same connection. |
| 1008 | `type` is neither `request` nor `answer`, or an answer without `sdp` |
| 1009 | the connection has a session already, or requested one |
| 2002 | an answer without a session |
| 5000 | no role yet |
| 5004 | the user has `limits.media_per_user` sessions already (10 by default), over all of its connections |

### candidate, end_of_candidates

ICE candidates, in both directions: the client sends its own, and is sent the ones
of the proxy (type `unicast`).

```json
{
    "event"     : "candidate",
    "parameter" : {
        "candidate"     : "candidate:1 1 UDP 2122252543 192.0.2.10 54321 typ host",
        "sdpMid"        : "0",
        "sdpMLineIndex" : 0,
        "ufrag"         : "<ICE user fragment>"
    }
}
```

```json
{ "event" : "end_of_candidates", "parameter" : { } }
```

`candidate` and `ufrag` are required (1008). Without a session the error is 2002.

### media_ready

Sent to the client (type `unicast`, empty parameter) once ICE is completed and the
mixer is there. Loops can be joined from then on.

## Loops

A loop is used with the role of the connection only. The permission of the role
for a loop is `none`, `recv` (listen) or `send` (listen and talk). The state of
the connection in a loop is one of the same, and never more than the permission.

### db_get_role_loops

The loops of the role, with the state and volume the user had there last time.
From then on the client is told who joins, leaves and talks in these loops, and
when a voice is detected there.

```json
{ "event" : "db_get_role_loops", "parameter" : { } }
```

Response:

```json
{
    "loops" : {
        "<loop id>" : {
            "name"            : "<name>",
            "type"            : "audio",
            "permission"      : "none | recv | send",
            "state"           : "none | recv | send",
            "volume"          : 50,
            "layout_position" : [ { "page" : 1, "row" : 1, "column" : 1 } ],
            ...
        }
    }
}
```

`layout_position` is what the `layout` of the role has for the loop, one entry for
each place it is shown at: `"layout" : { "<loop id>" : [ { "page" : 1, "row" : 1,
"column" : 1 } ] }` within the role of the DB. It is missing for a loop the layout does
not have. The voice client shows such a loop on page 1 in the next free cell.

Further keys are the ones of the loop within the DB. 5000 without a role.

### client_switch_loop_state

Join a loop to listen (`recv`) or to talk (`send`), or leave it (`none`).

```json
{
    "event"     : "client_switch_loop_state",
    "parameter" : { "loop" : "<loop id>", "state" : "recv" }
}
```

Response, the state of the connection and who is in the loop:

```json
{
    "loop"         : "<loop id>",
    "state"        : "recv",
    "participants" : [
        { "client" : "<id of the client>", "user" : "<user>", "role" : "<role>" }
    ]
}
```

The requests for one loop of a connection are done one after the other. A request
may fail halfway (e.g. joined, but not talking): the response tells the state the
loop is in nevertheless, also with an error. A loop may always be left, or be
listened to only, also when the permission was taken away meanwhile.

| error | |
|---|---|
| 1008 | no `loop`, or `state` is none of `none`, `recv`, `send` |
| 2002 | no `media_ready` yet |
| 5000 | no role, or the user lost it |
| 5004 | the role does not have the permission |

The state is stored for the user and role, and is the one of `db_get_role_loops`
next time.

### client_switch_loop_volume

```json
{
    "event"     : "client_switch_loop_volume",
    "parameter" : { "loop" : "<loop id>", "volume" : 70 }
}
```

`volume` is a number from 0 to 100. Response: `{ "loop" : "<loop id>", "volume" : 70 }`.
The volume is stored, and used by the mixer once the loop is joined. 5004 if the
role has no permission for the loop.

### client_talking

Push to talk: tells the others in the loop that the user talks, or stopped. The
state of the loop is not changed, the audio is sent as long as the state is `send`.

```json
{
    "event"     : "client_talking",
    "parameter" : { "loop" : "<loop id>", "state" : true }
}
```

Response: `{ "loop" : "<loop id>", "state" : true, "user" : "<user>", "role" : "<role>" }`.
`true` needs the state `send` in the loop (else 5004). `false` is accepted as well
after the loop was left meanwhile.

### merge_loops

Merges two loops: what is said in one of them is heard in the other one as well,
until the merge ends. The role needs the permission to talk (`send`) in both, else
the answer is 5004. A loop can be part of one merge at a time (1009). The loops have
to be two different ones, with different multicast groups (1008). Without a merge
service, or if it is not connected, the error is 1003, with 100 merges already 1000.

```json
{ "event" : "merge_loops", "parameter" : { "loops" : [ "loop1", "loop2" ] } }
```

Response: `{ "id" : "<id of the merge>" }`. All clients which asked for
[loop_merges](#loop_merges) are sent it.

A merge changes neither the permissions nor the participants of a loop: who listens
to one of them hears both, also without a permission for the other one. It ends
with `unmerge_loops`, if one of its loops is removed, and with the vocs: it is not
stored. It goes on if the role which made it loses a permission, or its user logs out.

### unmerge_loops

Ends a merge. Any user may do that, whatever loops the role has.

```json
{ "event" : "unmerge_loops", "parameter" : { "id" : "<id of the merge>" } }
```

Response: `{ "id" : "<id of the merge>" }`. All clients which asked for
[loop_merges](#loop_merges) are sent it.

### loop_merges

The merges of all loops, also of those the role does not have. From then on the
client is sent them again after each change, as long as it is connected.

```json
{ "event" : "loop_merges", "parameter" : { } }
```

Response, and `parameter` of the message `loop_merges` after each change:

```json
{
    "enabled" : true,
    "available" : true,
    "revision" : 7,
    "merges" : [ {
        "id" : "<id of the merge>",
        "loops" : [ { "id" : "loop1", "name" : "Loop 1" },
                    { "id" : "loop2", "name" : "Loop 2" } ],
        "user" : "alice",
        "role" : "operator",
        "created" : 1798000000,
        "active" : true
    } ]
}
```

- `enabled`: this vocs is configured to merge loops
- `available`: the merge service is connected. Without it no merge can be created,
  those which exist go on once it is back
- `revision`: higher with each change. A message with a lower one than the last is
  out of date
- `user`, `role`, `created` (seconds since 1970): who merged the loops, and when
- `active`: the audio is exchanged right now

## Data of the DB

The client reads what its user may see. Users, roles, loops, layouts and passwords
are changed at `ov_cc` only, the events which change them are not offered by
`ov_cc_vocs`. A user changes its own data (`db_set_user_data`) only.

| event | parameter | response |
|---|---|---|
| `db_get_user_roles` | – | `{ "roles" : { "<role id>" : { ... } } }` |
| `db_get` | `{ "type" : "user \| role \| loop \| project \| domain", "id" : "<id>" }` | `{ "type" : "<type>", "data" : { ... } }`. A user has `origin` (its domain and project) in addition. |
| `db_get_key` | `{ "type" : ..., "id" : ..., "key" : "<key>" }` | `{ "type", "id", "key", "result" : <value> }`. `password` is refused. |
| `db_get_layout` | `{ "role" : "<role id>" }` | `{ "layout" : { ... } }` |
| `db_get_keyset_layout` | `{ "domain" : "<domain id>", "layout" : "<name>" }` | `{ "layout" : { ... } }` |
| `db_get_user_data` | – | `{ "data" : { ... } }` |
| `db_set_user_data` | any object, the settings of the client | `{ "data" : { ... } }` |
| `db_get_admin_domains` | `{ "user" : "<user>" }` (optional, default: itself) | `{ "domains" : [ ... ] }` |
| `db_get_admin_projects` | `{ "user" : "<user>" }` (optional) | `{ "projects" : { "<project id>" : { "id", "domain", "name" } } }` |
| `db_get_all_loops` | – | `{ "loops" : { ... } }`, the loops of the domains the user is admin of |
| `db_get_highest_port` | – | `{ "port" : <number> }`, admins only |
| `db_check_id_exists` | `{ "id" : "<id>", "scope" : "<type>" }` (scope optional) | `true` or `false`, admins only, 5008 if asked too often |
| `db_verify` | `{ "type" : ..., "id" : ..., "data" : { ... } }` | empty if the data is valid, else the error 1000, with `{ "errors" : { "<id or key>" : "<reason>" } }` if the reason is known. Admins of the entity only, 5008 if asked too often |

Whatever the user may not see is refused with 5000, a missing parameter with 1008.

`db_set_user_data` replaces all data of the user, 256 kB and a depth of 32 at most.
The keys `auth` and `webauthn_user_id` are never stored nor returned. The other
connections of the same user are told (`user_broadcast`), the data is kept by each
vocs on its own.

## Messages of the server

Besides the answers a client is sent these messages. Broadcasts are sent to the
connection which caused them as well: `client` within the `parameter` tells which
one that was, together with its `user` and `role`.

| event | type | sent to | parameter |
|---|---|---|---|
| `media_ready` | `unicast` | the connection | `{}` |
| `candidate` | `unicast` | the connection | a candidate of the proxy, as above |
| `end_of_candidates` | `unicast` | the connection | `{}` |
| `client_switch_loop_state` | `loop_broadcast` | connections which asked for the loops of a role with this loop | someone joined or left: `{ "loop", "state", "participants", "user", "client", "role" }` |
| `client_talking` | `loop_broadcast` | as above | `{ "loop", "state" : true \| false, "user", "client", "role" }` |
| `vad` | `loop_broadcast` | as above | `{ "loop" : "<loop id>", "on" : true \| false }`, a voice is detected in the loop, or not any more |
| `client_switch_loop_state` | `user_broadcast` | all connections of the same user | the user changed the state: as the response, with `user`, `client`, `role` |
| `client_switch_loop_volume` | `user_broadcast` | as above | `{ "loop", "volume", "user", "client", "role" }` |
| `db_set_user_data` | `user_broadcast` | as above | `{ "data" : { ... }, "user", "client", "role" }`, `role` once the connection has one |
| `loop_merges` | `system_broadcast` | connections which asked for [loop_merges](#loop_merges) | the merges changed: as the response of [loop_merges](#loop_merges) |
| `broadcast` | `system_broadcast` | connections which sent `register` | the message of an admin, as it was sent |

Who joins a loop is sent `client_talking` for each client which talks there already,
and `vad`: whether a voice is detected, `false` as well. If a client loses the right to talk while it talks,
the server sends `client_talking` with `false` for it.

Another client of the same user and role follows such a change. The voice client joins
only loops of the page it shows: one with another page is not joined to a loop it does
not show.

A state may be changed without a request of the client, e.g. when the permission
for a loop is taken away: the `user_broadcast` is sent to the connection itself
then, without `client`.

### register

Registers the connection for the messages of the admins (`broadcast`).

```json
{ "event" : "register", "parameter" : { } }
```

## Log messages of the client

A client may send its log messages to `ov_cc`, where they are stored with the ones
of the services.

```json
{
    "event"     : "log",
    "parameter" : {
        "messages" : [ {
            "uuid"        : "<uuid of the message>",
            "time"        : "2026-12-13T10:11:12.123456Z",
            "host"        : "<host of the client>",
            "pid"         : 1234,
            "application" : "ov_web_client",
            "level"       : "info",
            "file"        : "main.js",
            "function"    : "connect",
            "line"        : 42,
            "message"     : "<text>"
        } ]
    }
}
```

All keys are required, see `src/lib/ov_value/include/ov_log_value.h`. `host` and
`pid` have to be the same for the whole connection. `ov_cc_vocs` adds the origin,
`<user>@<address>`. All messages of an event are taken or none, unless the error is 1000:

| limit | |
|---|---|
| 100 | messages per event (1008) |
| 8192 bytes | of `message`, 255 bytes of the other strings (1008) |
| 1000 messages and 1 MB | per connection within 10 seconds (1002) |
| 4000 messages and 4 MB | per user within 10 seconds, over all of its connections (1002) |

The error is 1000 if the queue of the vocs has no space left for clients: some of the
messages may have been taken. After an error the same messages may be sent again; the
ones taken before arrive twice then, with the same uuid. Without log forwarding the
error is 1003.

## Events of admins

For users who are admin of some domain (else 5000). An admin is told of, and
reaches, the connections whose user or role is of a domain it is admin of only
(projects included).

### broadcast

```json
{ "event" : "broadcast", "parameter" : { "message" : "Maintenance at 18:00" } }
```

The `parameter` is sent as it is, as event `broadcast` of type
`system_broadcast`, to the registered connections of the admin's domains. It has to be
an object of 4096 bytes (as JSON) at most (1008). An admin may send 10 broadcasts
within 10 seconds, over all of its connections (1002).

Response: `{ "reached" : <number of connections it was sent to> }`.

### monitor_state_mixer

```json
{ "event" : "monitor_state_mixer", "parameter" : { } }
```

Response: `{ "mixer" : <mixers ready>, "used" : <used by some client> }`, of all
of them.

### monitor_state_session

```json
{ "event" : "monitor_state_session", "parameter" : { "session" : "<media session id>" } }
```

Response:

```json
{
    "frontend" : {
        "user"        : "<user>",
        "role"        : "<role>",
        "client"      : "<id of the client>",
        "session"     : "<media session id>",
        "proxy"       : "<ICE proxy>",
        "ice"         : true,
        "media_ready" : true,
        "loops"       : { "<loop id>" : "recv" }
    },
    "backend" : { "...state of the mixer..." : "" }
}
```

A session of another domain is unknown (2002).

### db_get_clients

```json
{ "event" : "db_get_clients", "parameter" : { } }
```

Response: `{ "result" : { "<socket>" : { ...as frontend above..., "remote" : { "host", "port" } } }, "truncated" : true | false }`.
It has 500 connections at most, `truncated` tells that there are more.

The admins of `ov_cc` get the same from there, see `ov_vocs_api_control_admin` and
`src/lib/ov_app/include/ov_core_admin.h`.

## When the connection is closed

`ov_cc_vocs` closes the connection, and the client has to connect and log in again,
if

- the media session is lost: the ICE proxy is gone, ICE failed, or the mixer is gone,
- the password of the user was changed, or the user was deleted (at `ov_cc`),
- the user lost the role of the connection,
- a permission was taken away, but the mixer or proxy could not take it,
- the client sent `logout`,
- the client logged in as another user with the same connection: it is closed at its
  next event which is not one of the [session](#session),
- it is not logged in, and was idle for 5 minutes (by default).

When the permission for a loop is taken away while the connection is in it, the
loop is left, or listened to only, without a request of the client: it is told by
a `user_broadcast`.

## Limits

| limit | default | configuration of `ov_cc_vocs` |
|---|---|---|
| media sessions of a user, over all of its connections | 10 | `limits.media_per_user` |
| requests of a connection waiting for an answer | 100 | – |
| length of `client` | 255 bytes | – |
| `db_set_user_data` | 256 kB, depth 32 | – |
| broadcasts of an admin, over all of its connections | 10 within 10 s, 4096 bytes each | – |
| failed logins before a pause | 3 | – |
| TURN credentials valid | 86400 s | `turn.ttl` |

See [src/service/config/README](../src/service/config/README) for the configuration.

## Not part of this API

- Changes of users, roles, loops, layouts and passwords: at `ov_cc`, see
  `src/lib/ov_core/include/ov_core.h`.
- Recording and SIP: events of the plugins of those services.
- Plugins add events of their own, see `src/lib/ov_app/include/ov_app_plugin.h`
  and the [README](../README.md#plugins).
