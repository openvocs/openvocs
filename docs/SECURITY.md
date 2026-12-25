# Security of OPENVOCS® community

This document describes the security mechanisms of this repository as they are
implemented: the services `ov_cc`, `ov_cc_vocs`, `ov_cc_ice_proxy`, `ov_cc_mixer`,
`ov_cc_vad`, `ov_cc_merge`, `ov_cc_interconnect`, the example `ov_mfa`, and the libraries they use.
Paths are relative to the root of the repository. Module repositories (recorder,
sip_gateway, alsa_gateway, ed137, logbook, turn-server, pro, pbx) include this
repository as submodule and refer to this file for the shared mechanisms.

See [ARCHITECTURE.md](ARCHITECTURE.md) for how the services work together.

## 1. Scope and trust boundaries

`ov_cc` is the root of trust: it holds users, roles, loops, password hashes and the
configurations of all services, and stores the log messages of all of them. All
other services connect out to it. `ov_cc_vocs` serves the voice clients and manages
the worker services (ICE proxies, mixers, VAD). Audio between the services travels
as RTP over multicast groups, one group per loop.

Ports as written by `resources/debian/scripts/ov_config.sh`:

| From | To | Port | Protocol | Encryption / authentication |
|---|---|---|---|---|
| all services | `ov_cc` | 11600 | JSON over TLS | TLS 1.3, mutual certificates (mTLS) + login with user/password |
| admin browser | `ov_cc` | 1445 | HTTPS + WebSocket | TLS 1.3, password + WebAuthn (always) |
| voice client | `ov_cc_vocs` | 443 | HTTPS + WSS `/api` | TLS 1.3, password (or LDAP), optional WebAuthn |
| `ov_cc_ice_proxy` | `ov_cc_vocs` | 11601 | JSON over TCP | plain TCP at loopback; between hosts a protected network or tunnel and `plaintext` (see 2.7); shared password (`broker_login`) |
| `ov_cc_mixer` | `ov_cc_vocs` | 11602 | JSON over TCP | as 11601 |
| `ov_cc_vad` | `ov_cc_vocs` | 11603 | JSON over TCP | as 11601 |
| `ov_cc_merge` | `ov_cc_vocs` | 11614 | JSON over TCP | as 11601 |
| browser | `ov_cc_ice_proxy` | UDP (ICE) | STUN / DTLS-SRTP | DTLS fingerprint from SDP verified, SRTP |
| ICE proxy, mixers, VAD, merge service | multicast loop groups | UDP | RTP (Opus) | **none** |
| mixer | ICE proxy (session socket) | UDP | RTP | **none** |
| `ov_cc_interconnect` | remote instance | 11606 | JSON signaling | TLS recommended, TCP allowed with warning; password per peer (see 3.3) |
| `ov_cc_interconnect` | remote instance | 11607 | DTLS-SRTP | always encrypted (see 3.3) |
| interconnect mixers | `ov_cc_interconnect` | 11608/11609 | RTP / JSON | local host only, mixer password |
| `ov_cc`, `ov_cc_vocs` | LDAP server | 389/636 | LDAP | STARTTLS by default, LDAPS or none configurable |
| browser | `ov_mfa` (example) | 1444 | HTTPS + WSS | TLS, not packaged |

Trust assumptions stated in the code and docs:

- The multicast network carrying the loops is trusted. Whoever is in it hears all
  loops and can talk in them (docs/ARCHITECTURE.md, "Security").
- The connections between `ov_cc_vocs` and its workers are expected on one host or a
  protected network (docs/ARCHITECTURE.md; `src/lib/ov_app/include/ov_peer_login.h`).
- Plugins (`.so`) run inside the service process; they are not sandboxed.

## 2. Authentication and authorization

### 2.1 Users, roles and permissions (`ov_vocs_db`)

- Users, roles and loops are kept in a tree of domains and projects
  (`src/lib/ov_vocs_db/include/ov_vocs_db.h`). A loop lists roles with `true`
  (send and receive) or `false` (receive only); `ov_vocs_db` returns SEND, RECV or
  NONE. Each domain and project has a role `admin`, which grants no loop.
- `ov_cc_vocs` checks every loop operation of a client against the role the client
  authorized with (`src/lib/ov_vocs/src/ov_vocs_api_loops.c`).
- Merging two loops (`merge_loops`, only if `merge` is configured) needs the
  permission to talk in both. From then on whoever may listen to one of them hears the
  other one, **also without any permission for it**, as if a user repeated there what
  is said here; recorders and interconnects of one loop get the audio of both. All
  users see each merge, with the names of both loops, and **any user can end it**.
  Merging and ending is logged with the name of the user. A merge does not end when
  its user logs out or loses the permission.
- IDs are restricted to 1..255 octets without `/`, `\`, control characters, or a
  leading `.` (prevents path traversal in the per-domain files).

### 2.2 Passwords (`ov_auth`, `ov_password`)

- Hashes are PBKDF2-HMAC-SHA3-512 (600000 iterations for new hashes) or scrypt,
  with a random salt of the hash length (`src/lib/ov_auth/src/ov_password.c`).
  Stored parameters are bounded (PBKDF2 at most 10 million iterations, scrypt at
  most 256 MiB) so a manipulated record cannot exhaust the host.
- Comparison is constant time (`CRYPTO_memcmp`).
- Records of former versions (no `workfactor`: 1024 iterations) and records with
  a low workfactor stay valid, so nobody is locked out by an update. A login at
  `ov_cc` with such a record replaces it by a hash of the current parameters
  (`ov_password_needs_rehash`, `ov_vocs_db_authenticate`). `ov_cc_vocs` does
  not: its hashes are the ones of the control (`"db"/"password"/"upgrade"` false
  turns it off elsewhere). The vocs sees the new hash as another password: the
  user has to log in again there, once. Users who log in at `ov_cc_vocs` only
  keep their record until their password is set again.
- New hashes are never created with a workfactor below 1024, whatever the
  configuration of the DB tells (`ov_vocs_db_create`).
- `db_update_password`: users change their own password only with the current
  one (`current_password`), wrong ones are throttled as failed logins are. An
  admin sets the password of a user of its scope without it. A new password has
  at least 12 characters (`"db"/"password"/"min_length"`) and is not the id of
  the user (`ov_vocs_db_check_password`). Passwords which are stored are not
  checked against these rules.
- Unknown users and empty passwords are checked against a dummy hash, so the
  response time does not reveal which users exist
  (`src/lib/ov_vocs_db/src/ov_vocs_db_auth.c`).
- With LDAP enabled, passwords are verified by bind against LDAP
  (`src/lib/ov_ldap/src/ov_ldap.c`); `ov_cc` imports LDAP users into a domain.

### 2.3 Sessions

- After a password login the client gets a session id (32 random hex digits from
  `getentropy`, `src/lib/ov_base/src/random/ov_random.c`) instead of the password.
- Only the SHA-256 of the id is stored (`sha256:` prefix,
  `src/lib/ov_app/src/ov_event_session.c`). Sliding lifetime 60 min, absolute
  lifetime 24 h, at most 16 sessions per user. Sessions of a user whose password
  changed are dropped and the connections of the user are closed, at `ov_cc` (but
  the one which changed it) and at each vocs
  (`src/lib/ov_vocs/include/ov_vocs_api.h`).

### 2.4 Second factor (`ov_webauthn`)

- WebAuthn with ES256 keys, attestation `none`
  (`src/lib/ov_webauthn/include/ov_webauthn.h`). The RP ID is the domain; the
  browser origin must be `https://<domain>[:port]`. Challenges are single use,
  bound to purpose and user, valid 60 s, at most 10000 open at once.
  `require_user_verification` is off by default.
- At `ov_cc` the second factor is always required; a password alone only allows
  the registration of the first authenticator, and only if an admin allowed it
  (`"mfa_enrol": true` at the user, removed with the registration; the user
  `admin` of a new installation has it). A stolen password alone does not
  register the authenticator of the thief. A lost authenticator is removed
  by an admin (`reset_mfa` event) or by writing the user ids to the file
  `reset_mfa` in the control path and restarting (`src/lib/ov_core/include/ov_core.h`);
  both allow the next registration.
- Users of `admins`, `daemon_users` and `vocs_users` are changed, created,
  deleted, given a password or an MFA reset at the web only by an admin of the
  control (one of `admins`: without it nobody). An own reset of the
  authenticator needs `current_password`; users of LDAP are reset by an admin.
- At `ov_cc_vocs` WebAuthn is optional, config `"mfa": false` by default
  (`src/lib/ov_vocs/include/ov_vocs_api.h`). The first registration needs
  `"mfa_enrol"` as well.
- A domain (a tenant) is created by an admin of the control only, not by the
  admin of another domain (`may_create_domain` of `ov_vocs_db_api_call`).
- `src/service/ov_mfa` is an example login page, not part of the packages.

### 2.5 Brute force throttling (`ov_auth_throttle`)

`src/lib/ov_auth/include/ov_auth_throttle.h`: 5 free failures, then exponential
backoff from 1 s up to 30 s, state forgotten after 15 min of inactivity, tracked per
socket, per IP (with an aggregate per network) and per user name, bounded to 4096
entries per table. The user login has 3 free failures instead of 5
(`LOGIN_FREE_FAILURES` of `ov_app`). Used by the user login (`ov_app_login.c`), the service login at
`ov_cc` (`ov_core.c`), the worker login (`ov_peer_login.c`), and interconnect
registration (`ov_interconnect_signaling.c`). Connections per address are limited
only if `io/limits/max_connections_per_ip` is set (default 0: no limit); banning of
addresses is left to `ov_fail2ban_plugin` of the `pro` repository
(`src/lib/ov_io/include/ov_io.h`).

### 2.6 Services at `ov_cc`

`src/lib/ov_core/include/ov_core.h`, `src/lib/ov_app/include/ov_core_client.h`:

- With a TLS socket a service must present a certificate signed by `client_ca`
  and then log in with a DB user. Only admins of the control or users in
  `daemon_users` (default `ov_services`) may register. Only `vocs_users` may
  register as type `vocs`, because a vocs receives the password hashes of all
  users. Without `vocs_users` in the config it is `ov_vocs` (the user of
  `ov_config.sh`); no other daemon user is ever a vocs (`is_daemon_user`).
- A service chooses the type and name it registers with, and gets the
  configuration stored for them. `control/daemon_identities` binds a user to
  the types and names it may register as (`may_register_as`); users without
  entry are not bound, and `ov_cc` warns at its start if there is no entry at
  all. Type and name are printable ASCII without spaces (at most 63 and 255
  characters), others are refused before they are logged.
- `db_changed` is accepted from a daemon registered as `vocs` only, and its
  user must still be one of `vocs_users` or an admin at each change: a user
  deleted or removed from `vocs_users` since the register is refused
  (`daemon_db_changed`). Over TLS the changes are then applied without the
  rights of that user (the vocs checked the ones of its own users), so the CA in
  `client_ca` should sign service certificates only.
- No vocs changes who has rights at `ov_cc`, with or without TLS: changes which
  add, remove or change a user of `admins`, `daemon_users` or `vocs_users`, the
  role `admin` of a domain or project, or a user who is such an admin, are
  refused as a whole (`check_vocs_changes`). These are changed at `ov_cc` only.
- A `db_changed` which was accepted is answered again without being applied
  again. It is known by its uuid together with the user and the name of the
  vocs, so the uuid of one vocs is not accepted for another one.
- Admins of the control are the users of `control/admins`, nobody without it
  (up to 4.6.3 the admins of any domain). They see and change all service configurations.
- `ov_config.sh` creates the users `ov_services` and `ov_vocs` with random
  32-byte passwords in `/etc/openvocs/services/password` and `password_vocs` (root:openvocs 0640),
  and sets `daemon_users` / `vocs_users` accordingly.
- Admins at the web page of `ov_cc` send messages to the voice clients
  (`admin_broadcast`) and see the clients, mixers and proxies of each vocs
  (`admin_state`), see `src/lib/ov_app/include/ov_core_admin.h`. Admins of
  domains reach and see the clients whose user or role is of one of their
  domains, the users of `control/admins` all of them; the target of a broadcast
  (domain, project, role or loop) must be within the domains of the admin.
  `ov_cc` sends the request with the id of the admin to each registered vocs
  over its daemon connection. The vocs takes these events from its connection
  to the control only, once its register was accepted (never from a client:
  they are no events of its web app), checks the admin again with its own DB
  and chooses the clients itself with the code of its own `broadcast` and
  `db_get_clients` (`ov_vocs_api_control_admin`). `ov_cc` drops answers of other
  connections and checks the clients told once more with its DB. Both log the
  admin. Bounded: a message of at most 4 KiB, 500 clients and 512 KiB of answer
  per vocs, 64 vocs asked, 3 s to answer, 8 requests open at `ov_cc` and at each
  vocs, one of each admin at a time and one a second. A vocs without these
  events is told as `not_supported`. Neither event reads or changes the DB of a
  vocs.

### 2.7 Workers at `ov_cc_vocs` (`ov_peer_login`)

ICE proxies, mixers, VAD and merge service log in with `broker_login` and a password from a file
(`/etc/openvocs/services/password_media`, 32 random bytes base64, root:openvocs 0640). The file is
re-read on each login, compared with `CRYPTO_memcmp`, and wiped from memory after
use. `ov_peer_login_check_file` warns if the file is accessible by group/others or
contains the example password `test` (`src/lib/ov_app/src/ov_peer_login.c`).

The password is in the clear over TCP. `ov_peer_login_socket_allowed` therefore
refuses a TCP socket at or to a host that is not a loopback address (127.0.0.0/8,
`::1`, `::ffff:127.0.0.0/104`, `localhost`; `0.0.0.0` is not one), on both sides:
the listeners of `ov_cc_vocs` (`frontend`, `backend`, `vad`, `merge`) and the
manager sockets of ICE proxy, mixer, VAD and merge service. `ov_config.sh` uses
127.0.0.1.

TLS cannot be used for these connections: the workers have no setting for the CA of
the manager, and a TLS client without one does not connect. For workers at other
hosts use a protected network or a tunnel (e.g. WireGuard), and allow TCP at both
sides, which logs a warning:

- `"plaintext": true` next to the socket (`frontend`, `backend`, `vad`, `merge`) in
  the configuration of `ov_cc_vocs`,
- `control/service/plaintext: true` in the local config file of the worker
  (`/etc/openvocs/config.yaml`). `plaintext` of its configuration at `ov_cc` is
  ignored.

## 3. Transport security

### 3.1 TLS (`ov_io`, `ov_encryption`)

- Servers (`src/lib/ov_io/src/ov_io_tls.c`, `ov_domain.c`) accept TLS 1.3 only and
  fail instead of falling back if OpenSSL lacks it. Certificates are selected per
  domain via SNI.
- Clients use TLS 1.3 minimum (`allow_tls12` lowers it to 1.2), require a CA file
  or path (no CA: connection refused), verify the chain (`SSL_VERIFY_PEER`) and the
  peer name or IP against the configured domain/host.
- With `client_ca` a server requires a client certificate
  (`SSL_VERIFY_FAIL_IF_NO_PEER_CERT`) verified only against that CA, and disables
  session tickets. `no_client_cert` cannot be combined with `client_ca`.
- Key exchange groups (`src/lib/ov_encryption/include/ov_pqc.h`): default policy
  `hybrid` prefers X25519MLKEM768 / SecP256r1MLKEM768 / SecP384r1MLKEM1024 with
  ECDHE fallback; `strict` (PQC only) and `classical` are selectable.
- `ov_config.sh` creates self-signed P-384 certificates `control.crt` and
  `services.crt` for port 11600; each side trusts exactly the other one.
- HTTPS responses carry HSTS, CSP (`default-src 'self'`, `frame-ancestors 'none'`),
  `X-Frame-Options: DENY`, `nosniff`, `Referrer-Policy: no-referrer`
  (`src/lib/ov_io/src/ov_io_http.c`). A WebSocket `Origin` header, if present, must
  match the domain; `require_origin` (default on, off for clients which are no browser) also rejects a missing one.

### 3.2 WebRTC media (`ov_cc_ice_proxy`)

- ICE with STUN message integrity (`src/lib/ov_ice/src/ov_stun_message_integrity.c`),
  DTLS with cookie exchange (`ov_dtls_cookie.c`), and the peer certificate must
  match the fingerprint signaled in the SDP
  (`src/lib/ov_ice_proxy/src/ov_ice_proxy_mux_dtls.c`).
- SRTP profiles offered: AEAD_AES_256_GCM, AEAD_AES_128_GCM, AES128_CM_SHA1_80
  (`src/lib/ov_encryption/include/ov_dtls.h`); AES128_CM_SHA1_32 only if configured.
- The proxy decrypts and forwards plain RTP to the multicast groups; the mix from
  the mixer arrives as plain RTP and is encrypted toward the browser.
- TURN credentials: with `"turn"` in its config `ov_cc_vocs` answers the event
  `get_ice_servers` of a logged-in client with the TURN URLs, the username
  `<end>:<user>` and the credential `base64(HMAC-SHA1(secret, username))`, valid
  for `turn/ttl` seconds (default 86400, 60 to 30 days), as `ov_turn_server`
  verifies them (`src/lib/ov_vocs/src/ov_vocs_turn.c`). The secret is read from
  its file for each request (first line; a regular file, or a link to one; one which
  others may access is warned about) and wiped afterwards. Without `"turn"` (error 1003) the web client uses
  `ICE_SERVERS` of `config_vocs.js` (default none), which anybody who loads the page can read.
- An SSRC in use within an ICE session (sent by one of its streams, or the peer
  SSRC of another stream) is never given the SRTP keys of another stream, in
  `ov_ice` and `ov_ice_proxy`: an `a=ssrc` with such an SSRC is ignored, and
  media with it is dropped.
- Passive DTLS 1.3 handshakes are limited to 5 per pair in 30 s. Only those
  whose peer returned our cookie count: ClientHellos with a spoofed source
  address do not use up the attempts of the peer at that address.
- The address of a peer is registered for the stream of the first
  authenticated check request from it; DTLS and SRTP of the address go to
  that stream. A request may have a spoofed source address. A check of the
  proxy answered at the address (our transaction id, symmetric, with the
  credentials of the stream) takes the address over from a stream which was
  not answered at it as well: a client with credentials of its own cannot keep
  another peer out by registering its address first.

### 3.3 Interconnect between instances (`ov_interconnect`)

- Signaling (11606): each remote instance is a peer of `"peers"`, with a name, a
  password file and loops of its own. A client registers with its name and the
  password of the peer of that name (compared in constant time, failures are
  throttled); it gets the loops of that peer only, up to `"sessions"` connections
  with media at a time. A client checks that its server answers with the name of
  its peer. Without `"peers"` the deprecated `"password"` is one secret for all:
  anybody who knows it is accepted under any name and gets each loop (warning at
  start). The client role is refused without a CA to verify the server. A non-TLS
  signaling socket is accepted with a warning ("password is sent in the clear"),
  for setups that use a tunnel (`src/lib/ov_interconnect/src/ov_interconnect_core.c`).
- Peers are not bound to a TLS client certificate: `ov_io` has `client_ca` for a
  listener with a certificate of its own only, not for the listeners which select
  the certificate by SNI (as the signaling does), and does not tell the subject
  of the certificate of a connection.
- The media address a peer tells with `connect_media` has to be the address of
  its signaling connection, or within `"media"` of the peer. Multicast, broadcast
  and unspecified addresses are refused, loopback unless the signaling is of the
  same host: a peer cannot point the media of an instance at a third party.
- The command socket (`socket/cc`, `ov_interconnect_command`) has a password of
  its own (`command/password/path`), which is no password of a peer; without it
  the deprecated `"password"` is used, with a warning.
- Media (11607): DTLS-SRTP. The certificate fingerprints are exchanged over the
  signaling (`connect_media`), and the DTLS peer certificate must match
  (`src/lib/ov_interconnect/src/ov_interconnect_session_srtp.c`).
- Keepalive of the media: STUN binding requests and responses carry
  MESSAGE-INTEGRITY with a key of the session, derived from random parts both
  instances exchange with `connect_media` (`keepalive_key`). One without valid
  signature is not answered and does not count as answer. An instance of a former
  version sends no part: the session with it has no signatures (warning "does not
  sign its keepalives"), and somebody on the path of the media can answer its
  keepalives.
  By default (`"require_signed_keepalive": true`) such an instance gets no
  session (`connect_media` refused or connection closed); `false` lets it in
  while instances are updated, with a warning.
- The socket of a loop (`socket/internal`) takes RTP from any port of the host of
  its mixer or of its own address: the media port of a mixer is not known to the
  interconnect. Bind `socket/internal` to a loopback address, so that no other
  host can send audio into a loop.
- Encryption cannot be switched off from a configuration: `ov_interconnect_config_from_value`
  always sets `encryption = true`; a leftover `"encryption_off"` key is ignored with
  a warning. The `encryption` field of `ov_interconnect_config` still exists in the
  C API (`src/lib/ov_interconnect/include/ov_interconnect.h`) and could be set to
  false by code that builds the struct itself.
- The mixer listener accepts only connections from the local host, after
  `broker_login` with the mixer password file.

### 3.4 Plain transports

- RTP inside the multicast loop groups and between mixer and ICE proxy.
- Worker connections 11601-11603 and 11614 at 127.0.0.1 (`"type": "TCP"` in
  `ov_config.sh`); between hosts in a protected network or tunnel, with
  `plaintext` at both sides (see 2.7).
- LDAP with `tls.mode = "none"` (warning logged).

## 4. Secrets and key material

| Secret | Location (package) | Protection |
|---|---|---|
| TLS keys of the web domains | `/etc/openvocs/certificate/<ip>.key` | root:openvocs 0640, RSA-4096 (default), P-384 or ML-DSA-65 (`OV_KEY_TYPE`) |
| Control / service keys | `/etc/openvocs/services/{control,services}.key` | root:openvocs 0640, P-384 |
| Service passwords | `/etc/openvocs/services/password{,_vocs,_media}` | root:openvocs 0640, 32 random bytes |
| Password hashes | `auth/` below `db/path` of `ov_cc` and each vocs | owner `openvocs`, `ov_config.sh` sets 0600 |
| Session hashes | `/var/lib/openvocs/sessions` | dir 0700 |
| Log encryption key | `/var/lib/openvocs/ov_cc/log.key` | created by `ov_cc` with `O_EXCL\|O_NOFOLLOW`, 0600, 64 hex digits (`ov_core_log.c`) |
| Interconnect peer passwords | files named by `peers/<name>/password/path` of the interconnect | first line of the file, no symbolic link; set by `ov_cc` only below `/etc/openvocs/services/`; keep 0600 |
| Interconnect command password | file named by `command/password/path` of the interconnect | as the peer passwords; given to `ov_interconnect_command -f` |
| Interconnect password (deprecated) | config of the interconnect | clear text in config and process memory; one secret for all peers and the command socket |
| TURN shared secret | file named by `turn/secret/path` of `ov_cc_vocs` (e.g. `/etc/openvocs/ov_turn_server/secret` of `ov_turn_server`) | 0600, owner `openvocs`, or root:openvocs 0640; read per request, wiped after use; mints TURN credentials for any name |
| License public key | `/etc/openvocs/license/public.pem` | public |

- A private key (TLS and DTLS, `ov_dtls_private_key_open`) is refused if others
  may access it in any way or its group may write it (mode & 0027; 0640
  `root:openvocs`, as packaged, is fine), if it is neither of root nor of the
  effective user, or if an ACL lets another user or group read or write it (on
  Linux a read entry for a group of the service is fine). A key which its group
  may read is warned about if it is not of root.
- Passwords read from files and temporary buffers are wiped with
  `ov_arch_explicit_bzero` (peer login, dummy hash, log key).
- The admin user shipped with the example DB has the public password `admin`;
  `ov_config.sh` replaces it with a random one (shown once) unless `ov_cc` or
  `ov_cc_vocs` are running. The example users `user1`, `user2`, ... keep their user
  names as passwords.
- `get_configurations` returns all service configurations to admins of the
  control, including passwords contained in them (`ov_core.h`).
- Files written with `ov_file_write_atomic` (and `ov_value_*_write_file`,
  `ov_xml_write_file`) are created with mode 0644 minus the umask; an existing
  file keeps its mode, owner and group. Code writing secrets must create the
  file with a narrow mode first (e.g. 0600) or run with umask 077.
  Where the directory is not writable, the file has more hard links, or its
  owner, group or mode cannot be set on the new file, it is written in place
  instead (not atomic: a reader or a crash may see it empty or in part). A warning
  with the reason is logged then; code which needs the atomic replacement
  writes into a directory of its own.

## 5. Input handling and robustness

- Limits in `ov_io` (`src/lib/ov_io/include/ov_io.h`): 4 MiB receive buffer and
  WebSocket message, 16 MiB send queue (`ov_cc`: 80 MiB), 256 MiB of send queues in total, 4096
  connections; slow incomplete messages and idle unauthenticated connections are
  closed. What is received is limited per connection, not in total: a WebSocket
  connection which is not logged in (and has no client certificate) holds at most
  `max_unauthenticated_bytes` (64 KiB) of a message or JSON value, twice that of a
  frame, so 4096 such connections hold some 1 GiB at most (about 3 x 4 MiB each
  before).
  When full, the longest idle unauthenticated connection of the peer with the
  most connections is dropped. HTTP: 64 KiB head, 1 MiB body, 16 MiB per served file.
- Floods of connections: `ov_io_subscribe_peers()` tells each accepted, refused
  and closed connection with the reason of `ov_io` (timeouts of the handshake, of
  a message or of the login, slow reader, too large, invalid HTTP/WebSocket, TLS).
  `ov_fail2ban_plugin` of `pro` counts them per address (IPv6: per /64) within a
  window and writes an address over a limit for the fail2ban jail `openvocs-ddos`,
  which bans it at the firewall. Loopback is not counted by default.
- `limits.media_per_user` (default 10) keeps one user from taking all mixers.
- Plugin paths of `ov_cc_vocs` are not taken from the configuration sent by `ov_cc`
  (`src/lib/ov_vocs/include/ov_vocs_api.h`): a config change can only select among
  installed plugins. Plugins are loaded with `dlopen(RTLD_NOW|RTLD_LOCAL)`.
- Fuzzing: `test/fuzz/` has more than 90 libFuzzer targets for the parsers and
  protocol handlers (JSON/YAML/TOML/CBOR, HTTP, WebSocket, SDP, STUN/ICE/TURN, RTP,
  DTLS, SDES-SRTP, SIP, LDAP DN, WebAuthn, passwords, throttle, licenses, WORM,
  the vocs/mixer/ICE proxy/interconnect messages, codecs and file formats).
  `scripts/ci.sh fuzz` runs the seeds and fuzzes each target (default 60 s); the
  `fuzz` job of `.gitlab-ci.yml` runs it in seven shards.
- `scripts/ci.sh` steps run in CI: `asan` (AddressSanitizer + UBSan), `tsan`
  (ThreadSanitizer for 30+ libraries), `lint` (clang-tidy/cppcheck against a list
  of known findings), `coverage`, `fault` (allocation failure injection),
  `nullargs` (NULL arguments to all public functions), `smoke`, `e2e`,
  `conformance`.
- Release builds use `-D_FORTIFY_SOURCE=3 -fstack-protector-strong
  -fstack-clash-protection -fcf-protection=full` (x86_64; aarch64 has
  `-mbranch-protection=standard` instead of the last one), `-Wformat-security -Werror` (in
  package builds, `OV_BUILD_MODE=STRIP`, only format-security, implicit declarations
  and return types are errors),
  PIE and full RELRO (`makefiles/makefile_flags.mk`).

## 6. Licensing (`ov_license`)

`src/lib/ov_license/include/ov_license.h`: licenses and revocation lists are JSON
envelopes signed with Ed25519, verified offline against an embedded or configured
public key, with `not_before` / `expires_at`. The core services never require a
license. When licensing is enabled, add-on services and all loadable plugins are
gated default-deny by the features of the active license. The store is reloaded
every 60 s from `/var/lib/openvocs/license`.

The clock is never taken as earlier than the latest time seen (`state.json`),
so setting the clock back does not revive an expired license. After a reboot
the latest time seen makes up the downtime D only gradually, over 8·D of run
time (one minute plus 1/8 of the elapsed monotonic time). Until then, a clock
set back by up to the part not yet made up is not detected. Operators who rely
on expiry should keep NTP enabled and protect the system clock and
`/var/lib/openvocs/license/state.json`.

## 7. Deployment hardening

- Packages create the system user and group `openvocs` without home and shell
  (`resources/debian/software/postinst`). All services run as this user.
- `/etc/openvocs` is `root:openvocs` mode 0755, what is below it `root:openvocs`
  0750/0640 (read by the services, written by none); `ov_config.sh` is
  `root:root`; `/var/lib/openvocs` 0750, sessions 0700, `/var/log/openvocs`
  0750, written by ov_cc and ov_cc_vocs only.
- systemd units (`resources/systemd/global/*.service`) set `NoNewPrivileges`,
  `PrivateTmp`, `PrivateDevices`, `ProtectSystem=strict`, `ProtectHome`,
  `ProtectKernelTunables`, `ProtectKernelModules`, `ProtectControlGroups`,
  `RestrictSUIDSGID`, `LockPersonality`, an empty `CapabilityBoundingSet`, and
  explicit `ReadWritePaths`. Only `ov_cc_vocs` gets `CAP_NET_BIND_SERVICE` (port 443).
- Units are installed in `/usr/lib/systemd/system`. `ov_config_service.sh`
  (run as root by the maintainer scripts) runs only an
  `/etc/openvocs/ov_config.sh` owned by root, not a link, not group/other
  writable, in a root-owned directory.
- Firewall: expose 443 (clients), 30001/UDP of the ICE proxy (with `multiplexing`
  false the range `proxy/dynamic/port` instead: make it narrow), and 11606/11607 for an
  interconnect peer. Restrict 1445 to admins, 11600 to service hosts, and
  11601-11603 and 11614 to the vocs host. Keep the multicast network separate.

## 8. Logging and audit

- All services send their log messages to `ov_cc` (event `log`); while `ov_cc` is
  unreachable the last 10000 are kept.
- `ov_cc` stores them per host and pid with `ov_worm` (`src/lib/ov_worm/include/ov_worm.h`):
  each record is SHA-256 hash-chained to the previous one and encrypted with
  AES-256-GCM, key derived by PBKDF2-HMAC-SHA256 (600000 iterations, random salt
  per process). Changes and missing files within a checked directory are detected
  by `ov_cc_log` (`src/tools/ov_cc_log`). Files are removed after `days` (10 in
  `ov_config.sh`), limited by `max_mb`.
- Messages a daemon forwards for clients are stored separately (`<pid>.client`),
  and the number of stores per daemon is capped to prevent store flooding
  (`src/lib/ov_core/include/ov_core_log.h`).
- Logins, refused logins and throttling are logged. SIEM forwarding and fail2ban
  integration are provided by `ov_siem_plugin` / `ov_fail2ban_plugin` of the `pro`
  repository, not by this one.

## 9. Known limitations and recommendations

1. **Loop audio is unencrypted and unauthenticated** in the multicast network.
   Run it on a dedicated, isolated network segment/VLAN. On a host with several
   networks set `multicast/interface` in `/etc/openvocs/config.yaml` (mixer, VAD,
   merge service, interconnect, ICE proxy): else the groups are joined on the
   interface the routing table has for them, maybe not the one of the loops.
2. Worker connections (11601-11603, 11614) are plain TCP, TLS cannot be used for them.
   Between hosts they are refused unless `plaintext` is set at both sides (2.7);
   the shared password travels in the clear then: use a protected network or a tunnel.
3. **Interconnect signaling may be plain TCP** (warning only). Then the password
   and the DTLS fingerprints are exposed; an attacker on the path could replace
   the fingerprints and intercept the media. Use TLS for 11606.
4. The deprecated interconnect `"password"` is stored in clear text in the
   configuration and is one secret for all instances and the command socket.
   Configure `"peers"` and `"command"` with password files instead. An
   interconnect peer of a former version does not sign the keepalives of the
   media (section 3.3).
5. **MFA at `ov_cc_vocs` is off by default** (`"mfa": false`), and WebAuthn user
   verification is not required by default.
6. `ov_config.sh` creates **self-signed certificates** for the web servers; replace
   them for operation. The example users keep **passwords equal to their names**,
   and `admin` keeps `admin` if `ov_config.sh` runs while services are active.
7. A vocs over TLS changes the DB without the rights of its user (`db_changed`
   needs a registered vocs whose user is one of `vocs_users`): whoever has a
   certificate of `client_ca` and the password of a vocs user can change the
   users, roles and loops of the DB, the passwords of users who are no admins
   included. Admins and the users of `admins`, `daemon_users` and `vocs_users`
   are not changed this way (2.6). Use a CA dedicated to the services and keep
   `password_vocs` protected. Without `control/daemon_identities` a user of
   `daemon_users` registers as any service but a vocs, and gets its
   configuration.
8. A private key file of the service's own user which its group may read (0640)
   is only warned about, not refused; looser ones are refused.
9. All services share the single OS user `openvocs`. The units hide the secrets
   of `ov_cc` from the workers (`InaccessiblePaths`), and every service makes
   itself not dumpable at its start (`PR_SET_DUMPABLE` 0), which keeps the
   others out of its memory and its `/proc/<pid>/root`. A kernel bug, or a
   build with a sanitizer, undoes that: separate users per service would be a
   real boundary.
10. The systemd units set `SystemCallFilter` (`@system-service` without
    `@privileged` and `@resources`, filtered calls fail with `EPERM`),
    `RestrictAddressFamilies`, `MemoryDenyWriteExecute`,
    `ProtectProc=invisible`, `PrivateIPC`, `RemoveIPC` and
    `RestrictNamespaces` (no `ProcSubset`); all services still share one user
    (9).
11. `ov_io` limits connections per address (`max_connections_per_ip`, off by
    default) but bans nobody: IP banning, of failed logins and of floods of
    connections, requires the fail2ban plugin of `pro`. A flood of many addresses
    (botnet) is logged, not banned as a whole: it needs filtering upstream.
    A WebSocket upgrade without `Origin` is refused by default
    (`require_origin`, set it false for clients which are no browser).
12. Plugins run in-process with full rights of the service.
13. `ov_worm` detects tampering but deletes old files by design; the log key lives
    on the same host as the logs. Forward logs off-host for long-term retention.
14. The C API of `ov_interconnect` still allows `encryption = false` when the
    config struct is built in code.
15. The rights of `admin_broadcast` and `admin_state` (2.6) are checked at
    `ov_cc` and again at each vocs, each with its own copy of the DB: until a
    vocs got a change of `ov_cc`, it uses the domain admins it had. `ov_cc`
    trusts the flag `all` it sends; a vocs takes it from its control only.
16. **TURN credentials of the web client.** Without `"turn"` at `ov_cc_vocs` the
    voice client uses a fixed TURN password from `ICE_SERVERS` of its page,
    readable by anybody who can load it. Configure `"turn"` (event
    `get_ice_servers`, section 3.2) and remove the password from
    `config_vocs.js`. Credentials handed out stay valid until their end
    (`turn/ttl`, default one day) after a logout, and an allocation made with
    one goes on as long as it is refreshed: keep `ttl` short where this matters.

## 10. Reporting security issues

Report vulnerabilities to Spacecomms GmbH, security@spacecomms.com. Please do not
open public issues for undisclosed vulnerabilities.

How reports are handled (scope, response times, disclosure, safe harbour):
[CVD_POLICY.md](CVD_POLICY.md).
