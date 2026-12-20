# Changelog

## Unreleased

### ADDED
- ov_io: limit `max_unauthenticated_bytes` (default 64 KiB): what an accepted WebSocket connection which is not logged in (and has no client certificate) may hold of a message or a JSON value, twice that of a frame.
- ov_net: `ov_mc_socket_set_interface()`, config `multicast/interface` of ov_cc_mixer, ov_cc_vad and ov_cc_interconnect: the interface the loop groups are joined on and sent from.
- ov_vocs_db: `ov_vocs_db_user_is_ldap()`.
- ov_io: `ov_io_subscribe_peers()` tells each connection accepted, refused for a limit, and closed, with the reason of the io (handshake, incomplete or login timeout, idle, slow reader, too large, invalid HTTP/WebSocket, TLS, evicted); `ov_app_subscribe_peers()` for plugins. Used by ov_fail2ban_plugin of openvocs-pro for its detection of floods of connections (DDoS) and the jail `openvocs-ddos`.
- ov_webauthn: user key `mfa_enrol` (`OV_WEBAUTHN_KEY_ENROL`), `ov_webauthn_user_may_enrol()`, `ov_auth_user_may_enrol_mfa()`.
- ov_vocs_db_api: `ov_vocs_db_api_call.may_create_domain`, the check of who creates a domain; ov_core leaves it to the admins of the control.
- ov_ice: a limit per source address (8 at once, 8/s, slots of a secret hash) of the answers to unauthenticated STUN requests, besides the ones per base and per instance, as ov_ice_proxy.
- CI: jobs `nullargs` (each pipeline) and `fault` (scheduled pipelines).
- ov_app_plugin_host: `is_service_admin` (ov_cc: an admin of the control, `ov_app_plugins_config.is_service_admin`); NULL in ov_cc_vocs.
- ov_domain: `csp/origins` of a domain (at most 8 `wss://` / `https://` origins of host and port, `ov_domain_csp_origin_valid()`): part of `connect-src` and `media-src`, the `https://` ones accepted as WebSocket `Origin` (backup servers of `config_vocs.js`).
- ov_vocs_db: `OV_VOCS_DB_KEY_MFA_ENROL` (`OV_WEBAUTHN_KEY_ENROL` is it); error code `OV_ERROR_CODE_AUTH_RATE` (5008).
- web client: the second factor (WebAuthn) at the login of a vocs with `mfa`, the first authenticator registered if an admin allowed it (`ov_websocket.js`: `mfa_pending`, `mfa_complete`, `mfa_register`, `mfa_login`).

### CHANGED
- ov_auth / ov_app: with LDAP on, only users of the import (`"ldap": true`) are checked by the directory; local users, of the LDAP domain too, keep the password of the DB. A grant of the DB is one for a user of the DB.
- ov_vocs_db_api: the admin role of a domain or project (`db_update`, `db_update_key` with `roles`, or `projects` of a domain) gets users of its scope only, as `db_add_domain_admin` / `db_add_project_admin`; admins it had stay.
- ov_ice, ov_ice_proxy: `deny_private_candidates` covers the sources of checks (peer reflexive candidates): no answer, no pair. IPv6 addresses which carry an IPv4 one (IPv4-compatible, 6to4, Teredo) are checked as that one, the NAT64 local-use prefix is refused.
- ov_interconnect: a `socket/internal` which is no loopback address is warned about.
- ov_sdes_srtp: a state to unprotect takes the packets of 16 SSRCs at most.
- ov_codec_factory: without /proc (macOS) a plugin is loaded by its path only if none of its directories is writable by others than root and the user.
- web client: no STUN server by default (`ICE_SERVERS = []`, was one of openvocs.net); the session id is kept in `sessionStorage` (gone with the tab), ids of `localStorage` of former versions are removed; `?host=` names the console for that page only.
- CI: the openSUSE test install checks the signatures of the repositories (`--allow-unsigned-rpm` for the packages of the build only).
- docs: SECURITY.md on the limits of received data, multicast interfaces and the systemd hardening.
- **MFA**: the first authenticator of a user is registered with the password alone only if an admin allowed it (`"mfa_enrol": true` at the user, by `db_update_key`, removed with the registration). `reset_mfa` (event and file) allows the next one; the user `admin` of a new installation has it. Users of `ov_cc_vocs` with `"mfa": true` and no authenticator yet need it after the update.
- ov_core: a domain is created by an admin of the control only (`control/admins`, without them a domain admin), not by the admin of another domain.
- ov_interconnect: `require_signed_keepalive` is true by default: peers before 4.5.7 get no session unless it is set to false.
- ov_cc: its DB is in `/var/lib/openvocs/ov_cc/db`, its configuration directory `/etc/openvocs/ov_cc` is read only for it (systemd `ReadWritePaths`). ov_config.sh, run by the package of ov_cc, moves the DB of 4.5.7 and before (`db/path` `/etc/openvocs/ov_cc`), stops ov_cc for it and starts it again. Another `db/path` below `/etc/openvocs/ov_cc` has to be moved by hand.
- ov_io: a message of an unauthenticated WebSocket connection holds 16 JSON values at most; a frame larger than its limit is refused at its header. HTTP refusals of the policy (Host, Origin) are no reason of a peer event, malformed requests are (`PROTOCOL`), too large ones `TOO_LARGE`.
- ov_io: the peer events are told from a copy of the subscribers, CLOSED only for a connection ACCEPTED was told of.
- ov_app: with LDAP on, a login of a user of the DB is checked by the worker thread, not within the event loop.
- ov_net: `IP_MULTICAST_ALL` is off for multicast sockets (Linux), a membership is dropped on the interface it was joined on.
- build: `-Werror` only with `OV_WERROR=1` (default, not for `OV_BUILD_MODE=STRIP`); package builds keep `-Werror=format-security`, `implicit-function-declaration` and `return-type`.
- localdist: test pages (`/lib/test/`, `dev.html`) are not installed.
- web client: the service worker caches static GET responses of its origin only (`openvocs_v2`), nothing marked `no-store` or `private`; `ov_log` masks `credential` as well.
- **Configuration owners**: `/etc/openvocs` (but for the directory itself) belongs to `root:openvocs`, directories 0750, files 0640, set by ov_config.sh (per entry, links not followed) and the rpm: the services read their configuration, none of them changes another one's (one user for all). What ov_config.sh keeps (parameters, backups, the password of admin) is in `/var/lib/openvocs-config` (root, 0700); `/var/lib/openvocs/ov_config` of 4.5.7 and before is moved there if it is a directory of root.
- ov_config.sh: ov_cc gets `control/admins: ["admin"]` and `daemon_identities` (`ov_vocs` registers as `vocs` only; `ov_services` stays unbound, the services of other hosts use it with their names). The default config of ov_cc sets `admins: [admin]`; ov_cc warns at the start without `admins`.
- systemd: the daemons get no access to the configuration and state of ov_cc and ov_cc_vocs (`InaccessiblePaths`: `ov_cc`, `ov_cc_vocs`, `control.key`, `password_vocs`, `/var/lib/openvocs`, `/var/lib/openvocs-config`; mixers and VAD also `certificate`), `fail2ban.log` is read only for them; ov_cc_vocs none to ov_cc, ov_cc none to the state of ov_cc_vocs.
- ov_app: another authenticator is registered within 5 minutes after the login with one (`OV_APP_MFA_ADD_KEY_USEC`), not by whoever took over an open connection later.
- ov_vocs_db_api: `db_check_id_exists` answers an admin 30 times at once, then one per 0.5 s (`OV_ERROR_CODE_AUTH_RATE`): the ids of other domains are not listed by it.
- ov_http: the head of a message which arrives line by line is parsed again with the first line, the end of the head and a head above its limit only, not with each line.
- ov_sip_transaction: a final response to an INVITE which is no 2xx is sent again 3 times at most (Timer G), the INVITE sent again is answered as before; with half of the table taken, completed server transactions end after 8 * T1 (Timer H, J); stateless 503s are 50 a second at most.
- ov_sip_auth: a nonce whose count was not seen within the window of the replay tracker, or which was created before it, is stale, not counted anew.
- ov_ice_proxy: a check whose source gets no pair (all pairs taken, the address registered for another stream) is not answered.
- ov_ice: an unknown STUN method is logged as debug.
- web client: `?keysetname=` is shown only as a name (`[\w .-]`, 40 characters).
- localdist: the former admin console (`HTML/admin`) and the demo pages of the components are not installed.

### FIXED
- ov_io: pre-auth memory exhaustion: about 12 MiB of received data per connection before any login, 4096 connections, with a send limit only in total.
- ov_app: a uid of the directory logged in as the local user of the same name of the LDAP domain (`admin` included), and "Alice" of LDAP as "alice"; local users of that domain could not log in.
- ov_vocs_db_api: a project or domain admin made users of other domains admins through `roles`, out of the reach of their own domain admins.
- recorder test page: a login for openvocs.net was part of it, and of the package.
- ov_ice: one source could take all unauthenticated STUN answers of an instance (reflection budget of others).
- systemd: ov_cc_vocs had `/etc/openvocs/ov_mc_vocs` of 4.0.3 writable.
- ov_vocs_db_api: the admin of a project allowed the first authenticator (`mfa_enrol`) of a user it may not set the password of, the admin of its domain.
- ov_config.sh: the DB of ov_cc was moved through links put into `/etc/openvocs/ov_cc` or `/var/lib/openvocs/ov_cc` as root; it is moved as openvocs now, links are not moved. `fix_ownership` gave the owner of `/etc/openvocs` through a link which was put there meanwhile (`find -exec chown`).
- recorder config page: a login as admin/admin when there was no session; it goes to the login of the voice client.
- recorder test page: debug output of the player.

## Version 4.5.7 - 2026-12-19

### ADDED
- ov_ice: `ov_ice_srtp_learn()` learns the SSRC of a peer which did not announce it (probe, keys for the SSRC, unprotect); the keys are removed again if the packet fails (e.g. a replay), used by ov_ice and ov_ice_proxy.
- ov_interconnect: config `require_signed_keepalive` refuses a peer which does not sign its keepalives (an instance of a former version); default false, with a warning.
- ov_vocs_db_api: `ov_vocs_db_api_call.want_users` / `users` name the users whose rights a change took away (update or delete of a domain, project or user, a password set).
- ov_host: the loaded instances of systemd templates (`name@.service`) are listed with their state.

### CHANGED
- ov_core: the sessions of the users a DB change of the web API touched are dropped by the users the DB API names (`want_users`), the own one is logged out if the user is gone.
- ov_vocs_db_api: an entity created is saved at once; an update of the users of a scope keeps users the caller may not change if they stay as they were.
- ov_ice_proxy: an SSRC of an answer which is in use within the session is ignored, the SSRC of the stream is learned from its media then.
- services: builds of the packages (`OV_BUILD_MODE=STRIP` or `OV_SERVICE_CONFIG_DIR`) load `/etc/openvocs/ov_cc/config.json` / `/etc/openvocs/config.yaml` without `-c`, other builds the example config of the source tree.
- ov_io: a websocket uri enabled again by the same owner keeps its input and close callbacks; another owner gets it without them, with a warning.
- ov_chunker: the buffer grown by a burst is replaced by one of 64 KiB once little is waiting.
- ov_log_forward / ov_log_value: an entry without origin is refused.
- ov_config: `ov_config_default_config_file_for` returns a buffer of the calling thread; getopt is reset before the command line is parsed.
- ov_codec_factory: plugins are loaded only from regular files which are not group- or world-writable and are owned by root or the effective user, on Linux through the descriptor checked (`/proc/self/fd`).
- packages: `ov_relink_units.sh` enables the enabled instances of templates again; `scripts/ci_package.sh` tests it.
- ov_ice: a role conflict switches the role and recomputes the priorities of the pairs (RFC 8445 7.3.1.1); the pairs, their checks and DTLS associations stay, nominations of the former role are void (all pairs but the selected one were freed and the checklist made again).
- ov_ice: an offer without `a=setup` is taken as active (RFC 4145), an answer with `a=setup:actpass` is refused (RFC 5763).
- ov_file_write_atomic: the fallback of writing in place is logged as a warning with its reason.
- web client: an ICE connection "disconnected" is given `ICE_DISCONNECTED_GRACE_MS` (default 10 s) to recover before the session is closed; "failed" closes at once.
- build: the build date is the one of `SOURCE_DATE_EPOCH` or of the last commit (UTC); package builds (`OV_BUILD_MODE=STRIP`) map the source directory out of the binaries; `scripts/ci_package.sh` exports `SOURCE_DATE_EPOCH`.
- build: the makefile notes the kind of a build (compiler, sanitizer, coverage, debug, strip) in `build/.ov_build_kind` and refuses to mix objects of another kind; `scripts/ci.sh` cleans the build then.
- CI: the container images are pinned by digest (`.gitlab-ci.yml`, `scripts/ci_docker.sh`, `resources/docker/Dockerfile.ci`).

### FIXED
- ov_vocs: a request of the client is capped to the permission of the role at each step: a client which asked for less (e.g. `recv`) while its loop was taken away was joined again and listened without permission; a request to talk carried on after the right to talk was taken away.
- ov_ice_proxy, ov_ice: passive DTLS 1.3 handshakes count against the limit of a pair only once the peer returned our cookie: 5 spoofed ClientHellos in 30 s kept the peer from any handshake at the pair.
- ov_ice_proxy: an address registered for a stream on check requests only (whose source may be spoofed) is taken over by the stream whose check was answered at it: a client with its own credentials kept another peer out by registering its address first.
- ov_mixer: a frame which cannot be decoded is concealed as a lost one, it was a gap with hard edges.
- ov_codec_factory: plugins are named by descriptor numbers of closed plugins again once all numbers up to the limit were used: plugin loads failed for good after about RLIMIT_NOFILE of them.
- web client: answers of the signaling resolve the request with their uuid and client only (an answer without `type` resolved all requests of its event); a request while not connected is not sent.
- web client: the session id is no longer written to the console.

## Version 4.5.5 - 2026-12-19

### ADDED
- ov_pcm16s: `ov_pcm_16_resampler_delay_samples()` gives the delay of the streaming resampler.
- ov_vocs_db: `ov_vocs_db_api_call.may_change_user` / `userdata`, `ov_vocs_db_api_check_password`.

### CHANGED
- ov_mixer: a stream unused for 5 s is taken over by its SSRC from another address (a sender which moved), dropped frames of another sender are logged at most once a minute.
- ov_xml: `ov_xml_write_file` replaces the file atomically (`ov_file_write_atomic`).
- ov_file_write_atomic: the docs say how to write secrets (narrow mode first, or umask 077).
- ov_license: the header documents the window of a clock set back after a reboot (the downtime is made up over 8 times its length).
- packages: the systemd units of community move to /usr/lib/systemd/system (deb) / %{_unitdir} (rpm), units enabled before are enabled again (ov_relink_units.sh).
- ov_host: ov_get_services and ov_host_restart_services look at /etc/systemd/system and /usr/lib/systemd/system, each unit once.

### FIXED
- ov_pcm_gen: files that need resampling are resampled in chunks, files longer than about 25 s were refused below the documented limit of 128 MiB.
- ov_pcm_gen: a damaged frame near the size limit is logged as damaged, not as exceeding the limit.
- ov_ice: an SSRC learned from media and announced later in an answer keeps its libsrtp state (ROC and replay window), audio was lost after the sequence number wrapped.
- ov_io: TLS output the socket takes on writable events counts as progress for the idle and stall limits as for plain TCP, a slow reader of a large buffer is not closed as stalled.
- ov_encryption: the check of a DTLS cookie keeps a match when the HMAC of another generation fails.
- ov_cc web: only an admin of the control (control/admins) changes, creates, deletes, sets the password of or resets the MFA of a user named in admins, daemon_users or vocs_users, a domain admin could take over a control admin.
- ov_cc web: resetting the own MFA needs `current_password`.
- ov_config_service.sh refuses an /etc/openvocs/ov_config.sh that is not owned by root, is a link or is writable by group or others.

## Version 4.5.4 - 2026-12-18

### FIXED
- `ov_config.sh`: `fix_ownership()` excludes root-owned paths (`/etc/openvocs`, `/etc/openvocs/ov_config.sh`, `/var/lib/openvocs/ov_config`) from bulk `chown -R openvocs:openvocs`, eliminating the temporary ownership window.
- `ov_file_write_atomic`: creates temporary replacement files with mode `0600` before `fchown`/`fchmod` to eliminate the temporary mode-widening window on private files.
- `ov_vocs`: `cb_ice_servers` handles `!conn` while holding the lock and avoids closing potentially reused sockets on OOM or post-relock mismatch.
- `ov_mfa`: keys sessions by SHA-256 token digest and verifies tokens in constant time with `CRYPTO_memcmp`.
- `ov_value_toml_write_file`: writes empty TOML objects atomically as `"\n"` instead of failing on zero-length input.

## Version 4.5.3 - 2026-12-18

### ADDED
- ov_sip_ua: `callbacks.reinvite_ack` tells the application the ACK of a 2xx it sent for a re-INVITE of the other side, with the answer if the re-INVITE had no offer.
- ov_file_write_atomic: writes a temporary file, fsync, rename, keeps mode, owner and group of an existing file.
- ov_ice: `ov_ice_srtp_probe()` and `ov_ice_srtp_probe_free()`.

### CHANGED
- ov_value_*_write_file replace the file atomically (ov_file_write_atomic).
- docs: ov_io idle_timeout_usec and the websocket message limit can not be switched off, the macOS fork lock covers the forks of ov_os_spawn and ov_host_run only.
- ov_ice_proxy: get_ssrc of the dynamic proxy returns 0 for none, the message to create a session with SDP carries the API version like the others.

### FIXED
- ov_worm: a writer continues with the next file of the day when a file holds records of 64 processes (salts), such files were refused as tampered after more than 64 starts a day.
- ov_worm: a read derives each key of a file once, the keys of the own process stay cached, PBKDF2 iterations of a record limited to 1200000 (was 10000000).
- ov_worm, ov_format_crypt: derived keys are wiped by each ov_teardown, also those derived after a former one.
- log files: an existing file is narrowed to mode 0640 when it is opened.
- ov_pcm_gen: decoded PCM above the limit is logged as such, not as a damaged frame.
- ov_ice_proxy: spoofed RTP with random SSRCs can not starve the SSRC learning of a peer without a=ssrc: packets are probed with a libsrtp template of the stream (one key derivation) instead of a limit of failures.
- ov_ice: learning the SSRC of a peer without a=ssrc no longer adds and removes libsrtp streams for each unauthenticated packet (the same probe as the proxy).
- ov_ice, ov_ice_proxy: a failed SRTP rekey removes the kept keys of the stream, ov_ice decrypts no media of a stream whose SRTP is not completed.
- ov_ice_proxy dynamic: copies of the TURN password are wiped after use and on free.
- ov_vocs: the answer of a DB event is sent only if the same user is still logged in at that socket, a reused socket gets no data of another user.
- ov_app: the service password is compared as SHA-256 digests in constant time, its length does not show in the timing.
- ov_app: ov_app_plugins_stop is not held up by a steady stream of log messages (counter of calls instead of a rwlock).
- ov_mixer, ov_vad: frames of a known SSRC from another address are dropped instead of being decoded into that stream or talker.
- packages: /var/lib/openvocs/sessions is created and set through `cd -P` and `.`, a link put there is not followed.

## Version 4.5.2 - 2026-12-18

### ADDED
- `ov_cc/HTML/ov_cc_config.js`: UI configuration fields for `mixer/streams_per_sender`, `vad/limits/talkers_per_sender`, `interconnect/command/password/path`, and `interconnect/peers`.

### FIXED
- Packaging maintainer scripts (`debian` & `suse/config.inc`): validate physical parent directories (`cd -P` / `pwd -P`) and reject symlinks before root file operations under `/etc/openvocs`, `/srv/openvocs`, `/var/lib/openvocs`, and `/var/log/openvocs`; add `Requires(pre): gawk` to `openvocs.spec`.
- `ov_app_plugins` & `ov_core`: drain in-flight `ov_app_plugins_tell_log` calls with an atomic stop flag and `rwlock` before plugin teardown; fail closed under OOM in `web_admin_event`; drop the caller's own session when an admin deletes their own user via `db_delete`.
- `ov_ice_proxy`: rate-limit failed SSRC-learning probes per stream on `recvonly` answers without `a=ssrc`.
- `ov_license` & `ov_license_tool`: saturate anti-rollback timestamp arithmetic against `INT64_MAX`, reload `state.json` before `install`/`verify_candidate`, and bound file reads with `ov_file_read_max(..., OV_LICENSE_FILE_MAX)`.
- `ov_interconnect`: cleanse `peer->keepalive.part` immediately on error paths in `send_connect_media`.
- `ov_cc/HTML/ov_cc_config.js`: use `Object.create(null)` in `loops_from_text` and handle IPv6 `[host]:port` brackets cleanly.

## Version 4.5.1 - 2026-12-18

### ADDED
- ov_mixer: `streams_per_sender` (mixer audio settings): the streams one sender address may hold, default all 256. With the table full the sender which holds most gives one up for a new sender.
- ov_vad: `limits/talkers_per_sender`: the talkers one sender address may hold in a loop, default all 32. Talkers which are on may be replaced from the sender which holds most. `OV_VAD_CORE_MAX_TALKERS_PER_LOOP`.

### CHANGED
- ov_mixer, ov_vad: the share of one sender of 4.5.0 (half of the streams, half of the talkers) is off by default, see `streams_per_sender` and `limits/talkers_per_sender`.
- ov_rtp: README and ov_rtcp state exactly when a second free of an RTCP message is refused.
- docs: `io/limits/idle_timeout_usec` is the stall limit for unsent output of each connection as well.
- ov_pcm_gen.h: MP3 and AMR-WB files are read and decoded up to the 128 MiB limit, not refused unread.

### FIXED
- deb update from 4.4.2: openvocs-common replaces openvocs-services (openvocs.target).
- The example DB of ov_cc is no file of a package any more (`/usr/share/openvocs/ov_cc/auth`, copied by ov_config.sh only for an ov_cc without configuration and DB): updates no longer bring back domains removed at ov_cc, a purge of openvocs-config or openvocs-cc keeps the DB.
- rpm update from 4.4.2: services stopped by the removed openvocs-services are started again at the end of the update.
- ov_config.sh does not follow links put into the directories of the services when it writes, changes modes or owners.
- ov_ice_proxy: an answer without a=ssrc (recvonly of a browser without microphone) is accepted, the SSRC is learned from the first authenticated packet; SSRC 0 is accepted.
- ov_ice_proxy: session drop, update, candidate and end of candidates always get a response.
- ov_sip: a multicast destination (maddr of the request URI or Route) is never an auth challenger and never noted as one.
- ov_sip_ua: ov_sip_ua_request_source is also valid within callbacks.incoming.
- ov_app plugins on Linux: a second plugin no longer gets the handle of the first one, each keeps the descriptor it was loaded by while it is loaded.
- ov_license: a clock ahead at a restart of the services is not taken for downtime, within one boot the latest time seen catches up only by the time the monotonic clock proves (`state.json`: `boot_id`, `boot_seen`).
- `ov_host_restart_services` restarts the running instances of the `ov_*@.service` templates (mixers) as well and the unit of the caller last, no `ov_daemon.service` any more.
- macOS: a pipe of `ov_os_spawn` / `ov_host_run` is not passed to a child another thread forks at the same time (fork lock).
- YAML: a single pair in a flow sequence with a number, bool or null key (`[1: one]`) is decoded with the key text, as in a flow mapping.
- ov_mixer: frames still buffered for a stream which was replaced are dropped, they no longer create the stream again.
- ov_codec opus: a frame after a gap which does not fit the output, or is invalid, is refused before the decoder walks through the gap.
- ov_pcm_gen: an MP3 frame header with another sample rate or channels than the first frame (a false sync in a tag, an appended file) is skipped.

## Version 4.5.0 - 2026-12-18

### ADDED
- `ov_sip_ua_call_from`: From user and display name of an outgoing call.
- `ov_sip_transport_config.dscp` marks the signalling sockets and connections.
- Packages (deb and rpm): each service is a package of its own, `openvocs-cc`, `openvocs-vocs`, `openvocs-ice-proxy`, `openvocs-mixer`, `openvocs-vad` and `openvocs-interconnect`, on `openvocs-common` (libraries, tools, ov_config.sh, the user openvocs, openvocs.target). `openvocs` installs all of them. `openvocs-services` and `openvocs-config` are transitional (deb) or obsoleted (rpm); an update from 4.4.2 moves the files, the configuration stays.
- A service package creates the default configuration of its service when there is none (`/usr/lib/openvocs/ov_config_service.sh`): an existing one is not touched. A failure does not fail the installation; the services are not started.
- `ov_config.sh --service <cc|vocs|ice_proxy|mixer|vad|interconnect|daemon> [name]`: only what that service needs, and only files which are missing. The name is the one of the last run, or the host name. Only what it creates gets the owner openvocs (and `ov_cc/`). The new password of admin is written to `/var/lib/openvocs/ov_config/admin_password` (root, 0600) instead of the output, which ends up in the logs of apt and zypper.
- `ov_config_service.sh daemon`: the default `config.yaml` for the packages of modules with a daemon of ov_cc. `OV_CONFIG_SKIP=1` creates no configuration at all (images).
- ov_cc: admin broadcast and a live overview of clients, mixers and proxies of all vocs, page "Clients" of the web admin (events `admin_broadcast`, `admin_state`). A vocs announces it with `admin_version` in its register; older ones are reported `not_supported`. The vocs keeps its own admin events.
- ov_cc: `control/daemon_identities`, the services which may register with which user, type and name (at most 64). An invalid list is an error.
- ov_interconnect: `peers` with a password, allowed loops, a limit of sessions and the media network for each peer, and `command.password`. The single password of before still works, with a warning.
- ov_interconnect: keepalives are signed with a negotiated key.
- `scripts/ci.sh e2e`: ov_cc, vocs, ICE proxy, mixers and voice clients with media end to end (`scripts/e2e_test.py`, `test/e2e`).
- Conformance tests of ov_mp3 against lame and mpg123, and of ov_amr_wb against opencore-amrwb and vo-amrwbenc (`test/conformance`). CI needs these tools now.
- `make OV_SERVICE_PASSWORD_DIR=<dir>/`: another directory of the password files of mixer, ice_proxy, vad and interconnect, e.g. for local development.
- `make experiments` builds the experiments, `make` does not any more.

### CHANGED
- ov_sip_ua answers 401/407 only for the domain, the registrars, `auth.challengers` (`*` any host) and the addresses they resolved to. Others end the request with their code.
- ov_sip_transport: at most 10 stateless 400/505 per UDP source and second (16 sources).
- ov_mixer: one sender address holds at most half of the streams of a loop, with the table full the sender which holds most gives one up.
- ov_vad: one sender holds at most half of the talkers of a loop, talkers which are on may be replaced from the sender which holds most.
- ov_pcm_gen: MP3 files (ID3 tags skipped) and AMR-WB storage files are decoded frame by frame, Opus files are refused (a file of one Opus packet was decoded before).
- ov_interconnect: a failed (re-)REGISTER ends the registration and the session (media, SRTP) of the connection.
- A log config with a `systemd` that is not a bool (e.g. YAML `yes`) or a `file` that is not a path logs an error and logs to stdout instead of nowhere.
- The YAML parser warns for plain `yes`, `no`, `on`, `off`, `y`, `n` (strings in YAML 1.2), the YAML writer quotes them.
- Directories created by `ov_dir_tree_create` are 0750 (were 0777 minus the umask). `ov_format_open` (OV_WRITE) takes the mode bits beyond 0640 from an existing file.
- `ov_hashtable_create_c_string` and `ov_hash_c_string_64` use keyed SipHash.
- `ov_host_restart_services` uses `systemctl try-restart`: stopped units stay stopped.
- Test binaries (OV_TEST_RUN) run all tests and report the number of failures.
- Plugins are loaded only from a directory and files of root or the service user which neither the group nor others may write. On Linux they are loaded by the checked descriptor.
- ov_license keeps the latest time seen only as far as the monotonic clock went on: a clock set forward by mistake no longer expires the licenses after it is corrected.
- openvocs.target `Wants=` its services instead of `Requires=`: it starts those which are installed.
- An installation or update no longer gives all of `/etc/openvocs` to the user openvocs (`chown -R`): an existing configuration keeps its owners. The rpm packages own their directories below `/etc/openvocs` as `openvocs` (`/etc/openvocs` as `root:openvocs` 1775), so an update does not reset them.
- `/var/lib/openvocs/ov_config` (what ov_config.sh created, the backups) belongs to root, mode 0700: it has copies of the secrets.
- A failure of `ov_cc_modules.sh` in the postinst of openvocs-cc is a warning, it does not fail the installation.
- `scripts/package_deb.sh`: every directory of RESOURCES with a control is a package (the layout software, services, config of the modules is unchanged). `scripts/fill_placeholders.sh` replaces each placeholder of a line.
- A vocs may change neither admins, daemon users, vocs users nor admin roles through `db_changed`: such a list of changes is refused by ov_cc, with and without TLS.
- The file of accepted changes of ov_cc (`accepted.json`) holds uuid, user and name of the vocs: entries of the former format are dropped once.
- Changing one's own password requires `current_password` and is throttled. New passwords need 12 characters at least and must not be the user id. A change logs out every connection of the user.
- ov_cc replaces a password hash of former parameters at the next login and distributes it; the vocs does not replace hashes of the DB it got from ov_cc. Users are logged out of the vocs once after that.
- New password hashes have a work factor of 1024 at least.
- ov_interconnect: the media address of a peer must be its signaling address or in its media network. Setups behind NAT need `media` of the peer.
- ov_license waits for the lock of its store instead of failing.
- The LDAP tools take credentials as arguments or from stdin, their example configs contain no hosts or users any more.
- ov_amr_wb: the gain of the noise of the high band is limited as in 3GPP: loud signals were too loud between 6 and 7 kHz.

### FIXED
- ov_rtcp: a double free of a cached SDES message put it into the cache twice.
- ov_codec: an encode or decode with resampling which fails for its sizes no longer changes the state of the resampler or the decoder.
- ov_ice_proxy: a talk request always gets a response.
- ov_interconnect: the parts of the keepalive key are cleansed on each exit and with the peer.
- A VAD config without thresholds no longer logs "is not a number".
- A websocket message in fragments with `max_websocket_message_bytes` 0 is no longer refused.
- ov_cc logged "No JSON given" at each start without LDAP threads configured.
- The DB persistence reads `db/timeout/ldap_request_usec`, the key of ov_vocs_db and of the examples; `db/timeout/ldap` is still accepted.
- ov_cc_vocs takes `control/plaintext` as the other services do.
- ov_cc takes `webauthn/require_user_verification` (of `control` or the top level, as ov_mfa) for the WebAuthn login of its web page.
- Default of `control/path` of ov_cc is `/var/lib/openvocs/ov_cc` (was `/etc/openvocs/config`, which the unit cannot write), default of `db/path` is `/var/lib/openvocs/db` (was `/opt/vocsdb`). Configs which set them (all of ov_config.sh) are not changed.
- ov_interconnect: the mixer socket is TCP by default, as the mixers it starts connect (was TLS).
- ov_config.sh: the web servers are written as TLS (as they always are), the unused limits of the ICE proxy are left out, the VAD thresholds are the defaults of the code (10000 Hz, -50 dB), and the key of the recorder is `/var/lib/openvocs/recorder/recordings.key`, which its unit may write.
- Examples and the web page of ov_cc: absolute password files below `/etc/openvocs/services/`, no `mixer_process/binary` at ov_cc (it is ignored there), paths of DB and domains of a new vocs as ov_config.sh writes them.
- ov_mp3 refuses band tables with odd region limits, which its decoder does not support.
- Logs of OpenSSL errors of ov_io TLS connections, wrong SPDX headers and version numbers in the docs.

### REMOVED
- `test/config/gsoc_config.tar` (also removed from the history), the scripts of `test/01`..`test/06`, `test/backend_start.py`, `testrunner.sh`, `ov_mixer_massif.sh`, `various/screen_test.py`.

## Version 4.4.2 - 2026-12-16

### ADDED
- `make sbom`: bill of materials of a build (CycloneDX).

### FIXED
- The admin of a project was able to delete the admin of a domain, by leaving it out of the users of the project (`db_update`). Whoever removes users, with a key, a project or a domain as well, needs the rights to delete each of them.
- `ov_io_free` within a callback of a TLS, HTTPS or websocket connection used the memory after it was freed.
- `ov_mc_io_buffer_push` within the callback for the same remote did so too. It is refused now.
- ov_codec builds with clang 23.
- ov_license closes a file which cannot be synced.

## Version 4.4.1 - 2026-12-16

### CHANGED
- Plugins need `OV_APP_PLUGIN_NAME_SYMBOL` if licensing is enabled: the name of the file alone does not tell which plugin it is. Nothing changes without licenses.
- `ov_license_tool issue` requires one of `--expires`, `--days` and `--unlimited`.

### FIXED
- 4.2.0 to 4.4.0 did not build with gcc, and their packages did not contain libov_license: no service started.
- A license in use is kept if its file is gone or incomplete when it is read again: the services were disconnected.
- A revocation list is not replaced by an older one, nor dropped because of its size.
- `ov_license_tool` replaces no existing key, and signs nothing which is refused later.
- The feature `ed137` is the one of ov_ed137_plugin as well.

## Version 4.4.0 - 2026-12-16

### ADDED
- `ov_mp3`: MP3 encoder and decoder of our own (MPEG 1, 2 and 2.5, layer III).
- `ov_amr_wb`: AMR-WB (G.722.2) encoder and decoder of our own, with DTX and concealment of lost frames. It is not bit-exact, homing frames are not supported.

### CHANGED
- The codecs MP3 and AMR-WB use these libraries. Their parameters and payloads are the same.

### REMOVED
- LAME, opencore-amr, vo-amrwbenc and libpulse are not required any more, neither to build nor to run openvocs.
- ov_rtp_cli: the options `-d` (`--pulseout`) and `-m` (`--pulsein`) are gone, with the support of PulseAudio. Generated tones, sending from a file (`-a`) and receiving to a file (`-o`) are kept.
- The header `ov_arch_uuid.h` is gone, use `ov_id_fill_with_uuid()`.

## Version 4.3.0 - 2026-12-16

### ADDED
Libraries for plugins and other services, no service of this repository uses them yet:
- `ov_format_crypt`: encrypted files (AES-256-GCM in chunks). Any part can be read without decrypting the rest.
- `ov_sdes_srtp`: SRTP with keys exchanged within SDP (SDES, RFC 4568).
- `ov_crypto_util`: random bytes, hashes, HMAC, comparison in constant time and wiping of memory, without the headers of OpenSSL.

## Version 4.2.0 - 2026-12-16

### ADDED
- Licenses, signed with Ed25519, for plugins and for services which are not part of this repository. The services of this repository never need one. Licensing is off unless `license` is configured or a public key is compiled in. Once it is on, plugins and such services without a valid license are refused.
- ov_cc: admins can show, verify, install, reject, remove and reload licenses (events `license_*` of the websocket API).
- `ov_license_tool`: creates keys, issues, verifies and revokes licenses.

### FIXED
- A HTTP request which was too large or malformed caused memory behind the answer to be read. Anybody could send one: update 4.1.0.

## Version 4.1.0 - 2026-12-16

### CHANGED
- The package is split into three: `openvocs` (software), `openvocs-services` (units of systemd) and `openvocs-config` (configuration). Install all three together for an update, see README.md.
- The directory /etc/openvocs/ov_mc_vocs is gone: run ov_config.sh once after an update, it moves the files, see README.md. ov_cc_vocs gets no users of its own any more, they are the ones of ov_cc. The files with MIME types, which no service read, are gone as well.
- The configuration shared by the services is YAML now, /etc/openvocs/config.yaml. The config.json of an update is renamed, ov_config.sh replaces it if it was not changed.
- A TLS listener without a certificate of its own, but with a CA or other options of one, is refused: it does not start any more. Check the configuration before an update.