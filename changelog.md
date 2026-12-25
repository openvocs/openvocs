# Changelog

## Version 4.8.0 - 2026-12-25

### ADDED

- fuzzer for `ov_log_forward_add()`. ov_xml has one fuzzer instead of two.
- Packages: the licenses of openvocs and of what is part of the packages: `/usr/share/doc/<package>/copyright` (.deb), `/usr/share/licenses/openvocs-common/copyright` (.rpm). (Medium)
- Packages: the copyright file names the logo of DLR (license of DLR, used with its permission) and `speaker_3.svg` (Fluent UI System Icons, MIT, changed).
- ABI: the baseline has inline functions, prototypes, includes and `#if` conditions of the public headers. `[allow_nested]` in `abi/abignore` allows reserved room of the callbacks within a config.
- `OV_SOAK_FDS=1`: `soak` fails at its start if file descriptors cannot be read; set in the jobs `soak` and `soak-release`.
- `OV_TOML_TEST_URL`, `OV_YAML_TEST_SUITE_URL`: mirrors for the job `conformance`.
- `RELEASE_POLICY.md`: the candidate of a line with long term support is started under systemd on each platform. `SUPPORT.md`: 4.7.x.
- ov_vocs: `webauthn/require_user_verification` of ov_cc_vocs: with `mfa` the login of voice clients needs PIN or biometrics. The default is false, as before.
- ABI: `ov_vocs_api_config` has the member `webauthn`.
- ov_vocs: the event `is_module_enabled` with the parameter `name`: whether the vocs loaded a module (plugin), for any client which is logged in. `is_module_enabled()` of `ov_vocs.js` asks it, `ov_app_plugins_is_loaded()` is new in ov_app. See api.md.
- ov_net: `ov_mc_sender.h`, sends to the loops for whoever has a socket bound to an internal address: `ov_mc_sender_send()`, `ov_mc_sender_address()`, `ov_mc_sender_close()`, `ov_mc_sender_log_due()`.
- ov_net: `ov_mc_socket_sender_any()`, a socket which sends to any number of multicast groups, on the interface of `ov_mc_socket_set_interface()` or the one given.
- ov_mixer: `ov_mixer_core_set_ignored()`, the SSRCs of the message. The state has their number (`ignored`).
- ov_loop: `ov_mixer_msg_ignore()` and `ov_mixer_msg_ignore_get_ssrcs()`, the message `ignore` for a mixer: SSRCs which are not mixed, in addition to the one of its forward. There is no response, a mixer of a former version does not use it.
- The days left of the certificates are logged when they are loaded and once a day while the service runs: a warning below 30 days, an error once expired. For the domains, listeners and clients of ov_io, and for DTLS (ov_dtls, ov_ice, ov_ice_proxy). An intermediate of the chain which is expired, or below 30 days, is a warning which names it: only peers which need it refuse the certificate.
- ov_encryption: `ov_dtls_ctx_certificate_days()`, `ov_dtls_ctx_log_expiry()` and `ov_dtls_ctx_log_expiry_daily()`.
- docs: a renewed certificate is used after a restart of the services only, with a hook for the ACME client (Installation.md 9.3, configuration.md). When to switch `deny_private_candidates` on; false stays the default of the LTS versions.
- Tests of ov_ice and ov_ice_proxy: a DTLS ClientHello in fragments (MTU 256 to 1200, DTLS 1.2 and the highest version of the OpenSSL in use).
- Plugins of codecs can have a version: `openvocs_plugin_codec_version()` returns the interface of `ov_codec.h` it was built for (`OV_CODEC_PLUGIN_VERSION`, 1). A plugin without it is one of a former release and is loaded as before, one with another version is refused with the reason. Documented in `ov_codec_factory.h`. (Medium)
- ov_format_crypt: files of version 4 (`OVRECEN4`) are read, their header has the iterations of the key derivation, the size of the chunks and an id of the key. Version 3 is still the one written. The formats are described in `ov_format_crypt.h` and are not changed any more.
- ov_worm: `OV_WORM_ERRNO_KEY`, the `errno` of a file which was written with another key (`EKEYREJECTED` on Linux, `EAUTH` on macOS). The other values of `errno` are documented in `ov_worm.h`.
- Tests read stores of ov_worm (versions 1 and 2) and files of ov_format_crypt (version 3) which were written by the code of that time.
- ov_net: `ov_mc_socket_membership_lost()`, whether a multicast socket is no member of its group any more because the interface was deleted and created again (see FIXED). To be asked every few seconds by whoever keeps such a socket.
- ov_mixer: `ov_mixer_loop_check()` joins the group of a loop again if it is lost. `ov_mixer_core` calls it for its loops every 5 s.
- ov_interconnect: `register` and its response tell the version of the signaling (`version`, 2) and `capabilities`. An instance of a former version ignores both, and one which tells none has version 1. `ov_interconnect_msg_set_capabilities()`, `ov_interconnect_msg_get_version()` and `ov_interconnect_msg_has_capability()`.
- ov_mixer: the mixer tells its PID with its register (`pid`, `OV_MIXER_MSG_KEY_PID`), managers which do not know it ignore it.
- ov_sip_ua.h documents what the user agent does not do: session timers (RFC 4028), keepalives for a NAT over UDP (RFC 5626), and to notice that the other side of a long call is gone; and what the application has to do.
- ABI: ov_vocs_db, ov_app, ov_vocs, ov_webauthn, ov_license, ov_ldap, ov_core, ov_auth: the configs, `ov_vocs_db_api_call`, `ov_peer_login_local` and `ov_password_hash_parameter` end with `reserved[8]`, `ov_vocs_env` and `ov_ldap_auth_callback` with `reserved[4]`, room for later versions. They MUST be 0, which a designated initialiser or `{0}` gives. The headers tell which other structs are frozen, and which are allocated by the library only.
- ABI: ov_app: version 5 of the plugins: `ov_app_plugin_host` has its `size` and room for later members, `ov_app_plugin` has room as well. `OV_APP_PLUGIN_HOST_HAS()` tells whether a host has a member.
- A file `format` in the directories of the DB, of `control/path` of ov_cc and of the login sessions (`{"format":1,"minor":0,"written_by":"x.y.z"}`), written once. Without it the format is 1 (the versions before 4.8.0, which ignore the file). A directory with a later format is neither read nor changed, ov_cc and ov_cc_vocs do not start with such a DB, and the log tells which version wrote it. See docs/Installation.md, section 10.2.
- ov_vocs_db: `ov_disk_format.h` (the file `format`, the limits of the JSON files, files kept aside).
- ov_net: `ov_timer_keep.h` (a timer which is set as soon as the event loop has one).
- ov_core: `ov_core_io_config()`, the default of the send queue for a control.
- ov_app: `ov_app_protocol.h`: the daemons tell the version of the protocol with `register` (`protocol_version`, optional). One which differs is logged by the receiver, none is refused.
- ov_auth: the key `algorithm` of a password record is reserved for later versions. A record with it is refused at the login as a wrong password is, in the same time, and the log tells the reason. `ov_password_algorithm_known()`.
- ov_core: `ov_core_log_write_package()`, which does not write what it wrote before of a package which is sent again.
- docs: Installation.md tells the order of an update with several hosts, the formats of the files and the way back to a former version. api.md tells what a client has to ignore, and what stays within a major version.
- fuzzers for `ov_merge` (datagrams and messages of the manager) and `ov_vocs_merge`.
- ABI: `ov_merge_core_config`, `ov_merge_core_stats`, `ov_merge_app_config`, `ov_merge_daemon_config` and `ov_vocs_merge_config` have reserved room at their end, which must be 0. `ov_merge_core_stats` counts datagrams which were forwarded already (`repeated`).
- `docs/Upgrade.md`: updates from 4.7.0, whose configurations work unchanged, and how openvocs is configured anew after 4.6 or older, and which data is taken along.
- `docs/Installation.md`: sections "Backup, rollback and restore" and "Packages of modules", and how the key and the checksums of signed packages are checked.
- `SUPPORT.md`: the date each platform is supported until, what happens if one ends within the 24 months of a line with long term support (openSUSE Leap 16.0, Debian 13), and the criteria for such a line. The planned one is 4.8.
- `RELEASE_POLICY.md`: a patch release of a line with long term support refuses nothing which was accepted, but for a hole which can be exploited; its written formats are frozen; reserved members of structs; severities in the changelog; how changes are reviewed today; what a patch release of such a line may contain, how a fix gets there and a template of its changelog; a check list to cut the line 4.8; the settings of the GitLab project.
- `abi/lts_lines`: the lines with long term support, 4.8 from its `.0` release on. `scripts/check_abi.sh check --require-baseline` fails without a complete baseline of the same line: the step `abi` uses it for `support/*` and for tags of such a line, and makes the baseline to `build/ci/abi` if there is none. `scripts/release_tag.sh` creates and verifies no tag of such a line without its committed baseline.
- `scripts/test_abi.sh` tests `scripts/check_abi.sh` with small libraries: a member appended, inserted, a parameter added, a function removed or added, reserved room used, additions in a line with long term support. Run by the steps `abi` and `lint-scripts`.
- ABI: a patch release of a line with long term support adds nothing a module could use: the step `abi` fails for a new function, variable or library, and for a new or changed macro or enum of the public headers (`scripts/api_names.py`), compared with the `.0` release. Functions named `ov_<library>_internal_...` in no public header are allowed.
- `scripts/test_module_line.sh`, part of the step `abi`: a module (library, program, plugin) built with `X.Y.0` runs with a later patch release, and the other way round, and is refused by the libraries of another minor release.
- `scripts/check_support.sh`, part of the step `lint-scripts` for `support/<line>` and merge requests to it: version, baseline of the ABI, an entry in the changelog and no new feature.
- `scripts/ci.sh netns`: the tests which create a network interface again, as root by hand; a skipped one is a failure.
- `scripts/test_ci.sh`: a suite of `test/fuzz` which is in no job of the CI is a failure.
- `scripts/ci_docker.sh --abi-baseline`: writes the baseline of the ABI for the `.0` release of a line with long term support, with the image of the CI.
- `scripts/ci_update_test.sh`, job `update`: the packages of 4.7.0 are installed, updated to the new ones and taken back, on each platform; all services run after each step with the DB and the configuration of before, and a backup is restored. It goes back and forth without the backup as well, and a DB of a later format is refused.
- `scripts/ci.sh mixed`: the test `e2e` with ov_cc of 4.7.0 and the other services of the present sources, and the other way round.
- `scripts/ci.sh soak [minutes]`, `scripts/soak_test.py`: the services run while voice clients come and go. It fails if after the warm-up memory grows by 2 % or more, or threads, file descriptors (read as root only) or the logs for each session grow. Job `soak` (2 hours, nightly) and `soak-release` (72 hours, by hand).
- `scripts/publish_packages.sh`, job `publish`: puts the signed packages of a tag to the package registry of the project, started by hand, with the token of the job. It refuses unsigned packages and to replace a file.
- `scripts/sign_packages.sh sums` writes `SHA256SUMS` without a key as well, `verify-sums` checks them and their signature.
- `ov_config.sh`: a warning if the name of the server is at the loopback (`127.0.1.1 <name>` in `/etc/hosts`, as the installers of Debian and Ubuntu write it): nobody else reaches the web pages and the audio then. (Medium)
- `scripts/release_tag.sh create`: `X.Y.0` of a line with long term support needs a signed release candidate whose job `soak-release` succeeded, and after which only `abi/`, `docs/` and `*.md` changed. A failed `soak-release` left its pipeline green, and nothing told.
- ABI: the baseline has all types of the public headers (`types.abi`), the values of enums and the names of types (`api.txt`).
- ov_interconnect: a warning names the loops which only one of two connected instances has or allows (`loops without audio`), e.g. as a name is misspelled: the session was up, and nothing told why there was no audio. At most once a minute for a connection, the remote is not told.
- Tests: `e2e` runs two connected ov_cc_interconnect with the example configurations, with audio in both directions. With `OV_E2E_MULTICAST=1` a check which is skipped is a failure.
- Tests: `soak` runs ov_cc_merge and two connected ov_cc_interconnect as well, and fails if no audio went through them (with `OV_E2E_MULTICAST=1` also if this cannot be checked), or if ov_cc_vocs refuses its directory of the sessions.

### CHANGED

- ov_base: `ov_buffer_push()` takes `const void *`.
- ov_net: `OV_MC_IO_BUFFER_DEFAULT_MAX_BYTES` is 1 MiB (was 64 MiB) for each of up to 1024 senders: whoever sends to the group could use 64 GiB. `max_bytes` sets another limit.
- ov_interconnect: a client without `tls/dtls/CA file` or `CA path` logs an error at the start: each DTLS handshake fails without it, and nothing told why. It starts as before.
- ov_ldap: `ov_ldap_import_write_domain_file()` refuses empty users or roles: all users but admin, or all roles, were removed. The import tools never did this.
- `scripts/ci.sh abi` makes a baseline in each run where none is committed, and compares the build with it.
- `[allow_api]` in `abi/abignore` allows neither a new symbol nor that a name is gone.
- ABI: `ov_version()`, `ov_version_build_id()` and `ov_version_build_date()` are no inline functions any more: they tell the version of the library which is loaded. A module got its own or the one of the library, as the compiler liked.
- ABI: ov_rtp_frame.h: the counters `num_frames_created` and `num_frames_freed` of debug builds are removed.
- ov_log is not linked with libsystemd any more, which it does not use.
- ov_io: the Close frame of a message which is too large (1009) is followed by a time in which the peer can read it, what it still sends is dropped. The connection was reset, and a browser had 1006 instead of the reason.
- ov_vocs: `noise` above 0 dB and an `agc` the mixers cannot use are refused with the configuration of the backend, each mixer refused them and came again without end. ov_interconnect refuses such a `noise` as well.
- `scripts/fault_inject.py` fails if a test does not run without a failure, or no allocation failed. `scripts/check_support.sh` fetches the base of a merge request and fails if it cannot, `scripts/check_abi.sh` fails if no symbol is found.
- Tests which depended on the speed of the host wait for what they need, files in `/tmp` have the process id in their name.
- Tests of ov_os: a test which is killed leaves no `sh` behind which runs without end.
- ABI: `ov_frame_data` (ov_media) is frozen as well and ends with `reserved[]`: the header said that only the library allocates it, but ov_mixer has one of its own.
- ABI: `ov_value_json_framer` ends with `reserved[2]`.
- ABI: `libov_source_file`, the library of the tool `ov_source`, is no part of the baseline: it is in no package.
- systemd: the configuration of the interconnect (`/etc/openvocs/ov_cc_interconnect`) is hidden from the vocs, the ICE proxy, the mixers, the VAD and the merge service.
- ABI: `ov_domain` (ov_io) and `ov_log_entry` (ov_log) are frozen and end with `reserved[]`, which MUST be 0. The headers said that members are appended later, but callers index an array of the first and allocate the second: that would have broken modules. (Medium)
- ABI: ov_interconnect: `ov_interconnect_dtls_filter.h` is internal, its three functions are not exported any more. `ov_interconnect.h` does not include `srtp2/srtp.h`, and `ov_domain.h` not `openssl/conf.h`: include them yourself if you use them.
- ov_ice: the headers tell that the members of `ov_ice_pair`, `ov_ice_session` and `ov_ice_stream` are not for modules, as they have types of OpenSSL and libsrtp2.
- ov_xml: at most 16384 attributes and names of 64 KiB, also if a configuration of the parser allows more.
- ov_merge is not linked with ov_codec, ov_pcm16s and OpenSSL any more, which it does not use.
- ov_mixer: with `max_num_frames` no memory is allocated for each mix of up to 64 streams.
- `scripts/null_args.py` fails if the calls of a library do not compile, writes which functions were left out (`left_out.txt`), and can limit their number (`--max-left-out`).
- `SUPPORT.md`: security updates of the libraries come from the distribution, the ones of libsrtp2 on Ubuntu with Ubuntu Pro only; on ARM there are no packages, and modules are built anew with each update.
- `RELEASE_POLICY.md`: when a patch release may break the ABI (a hole of severity High or Critical which can be exploited and cannot be closed otherwise), and what comes with it.
- docs: `vad/drop` cuts speech; who changes between two merged loops while talking is missing for up to 200 ms in the first one; a log store without permission is not set aside. Corrected: the example configuration of ov_cc told that without `admins` each admin of a domain is one of the control (nobody is), and comments in `ov_vad_core.h`, `ov_vocs_db_api.h`, `ov_rtp_frame.h`, `ov_rtp_frame_buffer.h` and `ov_mixer_msg.h`.
- ABI: ov_license.h: the layouts of `ov_license`, `ov_license_revocation` and `ov_license_crl` are frozen for 4.8.
- Examples (example DB of ov_cc, interconnect, web pages, docs): the loops use multicast groups of 239.255.0.0/16 instead of 224.0.0.x and 225.0.0.x, which are reserved; 224.0.0.1 reaches every host. Existing installations keep their addresses. With groups of 239.0.0.0/8 a network with IGMP snooping needs an IGMP querier.
- ABI: ov_net, ov_http, ov_encryption, ov_io, ov_ice, ov_ice_proxy, ov_rtp, ov_sdp: the public structs which callers allocate, embed or pass by value end with `reserved[]`, for options of later versions. It MUST be 0, which it is for any struct initialised with `{0}` or by its members. Programs and modules have to be compiled again.
- ABI: the headers of these libraries tell which layouts are frozen (e.g. `ov_socket_configuration`, `ov_socket_data`, `ov_rtp_frame`), and which structs are allocated by the library only, so members are appended (e.g. `ov_ice_pair`, `ov_ice_stream`, `ov_ice_session`, `ov_ice_base`, `ov_domain`).
- ov_io: no callback runs within `ov_io_open_connection()` any more. A connection which fails while it is set up returns -1 as before, its close callback is called by the event loop afterwards. A listener which cannot be opened gets no close callback.
- ov_io: up to an eighth is added to the reconnect interval at random, the clients of a server which was restarted do not come back all at once.
- ov_io: `ov_io.h` tells that the socket is closed already within the close callback, that `connected` comes before the TLS handshake, and that `ov_io_close()` of a client with `auto_reconnect` connects it again.
- Configs of ov_io, ov_net, ov_http, ov_ice and ov_ice_proxy with a value which is not usable (a limit which is no number, a broken socket, domain or ICE server) are logged. They were taken as if the value was missing, which stays.
- ABI: the structs of ov_value, ov_xml, ov_base, ov_log, ov_test, ov_format, ov_media, ov_mp3, ov_pcm16s and ov_pcm_gen which callers allocate for options have `uint64_t reserved[8]` at their end, those with function pointers (also `ov_codec`, `ov_format_handler`, `ov_list`, `ov_dict`) `void (*reserved[4])(void)`. They MUST be 0, as with `{0}` or named members. Code which uses them has to be built again, no source has to be changed. The headers tell which layouts are frozen, and which structs only the library allocates.
- ov_worm: with a changed key the next record begins a new file instead of one which no key could read as a whole. The first write to a store derives the key once more to check the file which is there. From part 900 of a day on the record goes to the file of the other key, which is logged as an error. (Medium)
- ov_worm: `ov_worm_verify()` of a store with files of several keys is false with `OV_WORM_ERRNO_KEY` if nothing else is wrong, a damaged file has `EBADMSG`. See docs/configuration.md, 5.3.
- ov_worm: the functions which lock a store are no cancellation points any more.
- ov_codec: a plugin which is not loaded gives its reason in the `ov_result` (path, mode, owner, the message of `dlopen`), and as a warning when a directory is loaded. On macOS a plugin is refused too if an ACL lets others write to it or to a directory above it.
- ov_log: the messages which are in a log file already count for `log/messages_per_file`.
- ov_value: `ov_value_api_get_error_code()` and `ov_value_api_get_error_parameter()` give `OV_ERROR_CODE_PROCESSING_ERROR` (1000) for an error without a valid code. No `error`, an empty one, and the code 0 are no error, as before.
- ABI: ov_sip, ov_interconnect, ov_mixer, ov_vad and ov_loop: the configurations and other structs callers have on their side end with `reserved`, which MUST be 0, and so do the callbacks within them. The room is for options of later 4.x versions without another change of the ABI. `ov_sip_message` has its room in front of `header`. The types whose layout is frozen are named in their headers. The messages of `ov_mixer_msg` are the same.
- ov_interconnect: the default of `limits/keepalive (sec)` is 30 (was 300), and 4 keepalives without answer (were 5) set the session up again: a dead media path is found within 150 seconds, not after 25 minutes. A configured value is kept, e.g. the 300 of the examples: remove it or set 30. An instance of a former version at the other side works with it, each one counts the answers to its own keepalives.
- ov_interconnect: a mixer process which runs but is not registered for 120 seconds is ended (SIGTERM, then SIGKILL), and another one is started for it. Its loop had no audio until somebody ended it. Not done if some registered mixer does not tell its PID (a former version).
- ov_sip_auth.h documents `now_sec` of the nonces and the replay table: always the same clock, best a monotonic one if the secret is made at each start.
- ov_interconnect_session.h, docs/configuration.md: the client refuses the DTLS handshake of a server whose certificate is expired although its fingerprint was signaled. This is wanted, and was so before.
- ov_app: plugins of version 4 (built for a version before 4.8.0) are loaded still, the version had to be the one of the service. A plugin of a later version than the service is not loaded. This helps only plugins which do not link a library of openvocs: the ones built for 4.7 or older name `libov_*.so.4` and have to be built again.
- ov_app: at most 64 MiB of login sessions are saved, more than 250000: the ones used last. The others end with a restart, which is logged.
- ov_app, ov_core, ov_license: a file with login sessions, or `rejected.json` of the licenses, which is damaged is kept as `<name>.damaged-<time>` and told. It was replaced by the next save.
- ov_app: an event of the admins of the control which arrives while the event loop has no timer is done as soon as it has one, it was answered with an error.
- ov_cc: up to 80 MiB may wait to be sent to a connection if `io/limits/max_send_queue_bytes` is not set (was 16 MiB), see FIXED.
- ov_core: old log messages are kept longer if the clock went on by more than the host was running, `<path>/.clock` has the time known. A clock which was set wrong does not remove all of them.
- ov_vocs_db: `ov_vocs_db_add_permission()` removes the permissions of the loop which ended more than 7 days ago.
- ov_vocs_merge: `merge_loops` with a loop whose multicast address is none is refused (1008). It was merged before, and never active.
- docs: who hears what in merged loops (also without a permission for the other loop), and in ones which are shared with another instance by an interconnect. Connections of interconnects must not form a circle.
- Packages: the release names the distribution, `4.6.11-812~deb13`, `4.6.11-812~ubuntu24.04`, `4.6.11-812.lp160`: those of different distributions had the same name and version. An update from the former names works. `OV_DIST_SUFFIX` sets another one. A build id of 0 is 1 in the packages.
- Packages of modules (`makefile_module_version.mk`): built with any patch release of a line with long term support they accept the whole line (built with 4.8.3: `>= 4.8.0`, `<< 4.9`) instead of the patch release they were built with only. Other lines as before.
- ABI: the libraries are named by the minor release (`libov_base2.so.4.8` instead of `libov_base2.so.4`), those of modules by theirs (`libov_<name>1.so.1.1`). A program or plugin built with another minor release does not start and tells which library is missing, instead of using structs of another layout. Within a minor release nothing has to be built anew.
- macOS: a program looks for this name as well, and no longer for the file of the patch release it was linked with.
- `scripts/build_repo.sh apt`: the packages are at `pool/<codename>/<component>`: a repository of several distributions listed the packages of all of them for each one.
- CI: `support/*` has all jobs of `development`, also `package`. Packages, SBOM, `SHA256SUMS` and signatures are at `dist/<distribution>`, those of a tag do not expire (job `package-release`). Without a key the log tells that they are UNSIGNED, the tag of a line with long term support fails then.
- CI: `coverage` runs in four parts, `coverage-report` adds them up (`scripts/ci.sh coverage 1/4`): one job took longer than the runner allows.
- LTS criteria (SUPPORT.md): for 4.8.0 a signed release candidate which was verified and installed takes the place of the signed packages of the two releases before. RELEASE_POLICY.md, section 7: the order of candidate, `soak-release`, baseline and tag, `support/4.8` is created in the web interface or by the API.
- docs: openvocs.target does not start, stop or restart `ov_cc_interconnect`, which is optional: update, backup, rollback and restore name `ov_cc_interconnect.target` as well, where it is installed. (Medium)
- docs: the packages of a release are verified before they are installed (Installation.md, section 5). `--allow-unsigned-rpm` is for packages built without a key, and for going back to 4.7.0.
- `scripts/build_repo.sh`, `make apt-repo`, `make rpm-repo`: without `--url` (`OV_REPO_URL`) a placeholder is written to `openvocs.sources` and `openvocs.repo`, and told, instead of an address which does not exist.
- CI: `e2e` and `mixed` fail if multicast is not delivered (`OV_E2E_MULTICAST=1`), they skipped the checks of the audio then.
- Conformance: a listed case of the MP3 encoder which passes counts as fixed only if the SNR of ov_mp3 is better than the one of the list, not if the version of lame is worse. An improvement of a case which depends on lame is told.
- ov_net: `ov_thread_pool.h` does not declare `OV_THREADPOOL_NOTIFY_SIGNAL` any more. It was defined nowhere, a program which used it could not be linked.

### FIXED

- docs: TLS was recommended between hosts for the connections of ICE proxy, mixer, VAD and merge to ov_cc_vocs, which cannot use it: they need a protected network or a tunnel. The password file and `plaintext` of these services are the ones of their local config file. (Medium)
- docs: README_VOCSDB.md told that an update of the DB deletes nothing: users, roles, loops and projects missing in it are deleted. api.md: a login with a session gives a new session, the second factor, limits of `broadcast`. (Medium)
- docs: compared with the code: mixers at a host of their own and more than 10 of them, `control/admins` in the example of ov_cc, `multicast/interface`, the interconnect with an instance before 4.5.7, the picture of the services with ov_cc_merge, the Handbook (settings of PTT, second factor, rights of admins), manual tests.
- Voice client: talk clicked in two loops, and the later one ended before the former one was answered: it was in talk again. A loop followed without an answer in time was in talk next to another one. (Medium)
- Voice client: the page shown changed, and its loops were left, if the settings of the user could not be loaded once. What another client of the user stored for a page, or did seconds after this one, was not taken over. (Medium)
- Voice client: the page stayed blank if a file of it was not received once: it is loaded again. (Low)
- ov_cc web page: the configuration another admin saved meanwhile was overwritten if the list was loaded again while it was edited. A late answer of another page replaced what was typed. (Medium)
- ov_license: the state was not saved until the next start if its directory was out of reach at first, and there was no `state.json`. (Medium)
- ov_sip: a multicast or unspecified IPv4 address written as IPv6 (`::ffff:224.0.0.1`) is refused as well. (Low)
- ov_core: on a file system without hard links the key of the message log another process created first is used. (Low)
- Release: `release_tag.sh verify`, and the pipeline of a tag, refuse a candidate which is not named `vX.Y.Z-rc.N`. (Low)
- Release: `release_tag.sh` accepts a candidate as `vX.Y.Z-rc.N` only: another one, e.g. `-rc1`, was not found for the release. (Low)
- docs: an update from 4.7.0 with `webauthn/require_user_verification`, the versions of `openvocs-common` a module requires, where the packages are. (Low)
- ov_license: the license IDs rejected before were lost as well if the directory of `rejected.json` was out of reach at the start. (Low)
- Voice client: two loops stayed in talk if the server failed once to lower the former one. (Medium)
- Voice client: the login after a reconnect had no answer, or the server was busy: the session was dropped, and the user had to log in. It is tried again now. (Medium)
- Voice client: a change of the page stored the loops of all pages, and overwrote what another client of the same user had stored for the other ones. (Medium)
- Voice client: the page stayed empty if the loops could not be loaded once: it connects again. (Low)
- Voice client: a loop on several pages, joined again by the server, was shown in talk on the other page and was not joined. The loops stored for a page were lost if the connection was lost twice shortly after each other and the page was changed. A change by another client of the user was not followed while the start of talking was told. (Medium)
- Voice client: a loop joined only after its answer was given up stayed joined and hidden if the page was left, and talking in it was not told. A former connection of the client showed the loop in talk as listening. (Low)
- ov_value: the YAML encoder quotes strings such as `0x91,` and `0b1,0`, which are numbers to a YAML 1.1 reader. (Low)
- Voice client: talk was clicked in two loops, and the first one was answered last: it took the talk from the one clicked last. (High)
- Voice client: two reconnects shortly after each other drew the loops and the buttons of the pages twice. The loops stored for the other pages were lost if the settings could not be loaded after a reconnect, or if the DB had another page than the one shown. (High)
- Voice client: a click without an answer was forgotten once another one was answered. Talk which was refused lowered the loop in talk with the next reconnect. Two loops were in talk if the answer came too late. A loop on several pages was asked for once for each of them. (Medium)
- ov_cc web page: a configuration was removed, and the page could not be loaded again: it told "Saved". (Low)
- Voice client: the multicast group of a loop changed, and the user talked in another loop or changed the page meanwhile: both were in talk, or it stayed joined and hidden. A page asked for without a connection was forgotten. A loop with a right to talk which was taken away meanwhile is joined to listen. (Medium)
- ov_vocs: the state which is stored after a loop was joined again is the one it ended with, also if a right was taken away or the loop left meanwhile. (Low)
- ov_license: a `rejected.json` or `state.json` which cannot be read is not replaced: the license IDs rejected before were lost. No ID can be rejected until it can be read. (Low)
- ov_core: the key of the message log is put in place as a whole. The host went down while it was created: nothing was logged until somebody removed the file. (Low)
- ov_cc web page: another domain which could not be loaded was shown as selected, and the one before was saved. (Low)
- Release: `publish` is for releases only, not for candidates. A tag of an LTS line without `OV_RELEASE_KEYRING` fails. The changelog and the README are checked for a candidate as well. (Low)
- Voice client: two clients of one user and role, which follow each other, switched a loop between listen and talk for ever if it was clicked twice quickly on a slow connection. What another client only followed is recognized by its id, and not followed again. (High)
- Voice client: a loop which was clicked while its page was left, or right before that, stayed joined and hidden, in talk as well, or was joined again on return. A page asked for while the connection was closing was forgotten. A client joins no loop of a page it does not show if another client of the user joins it. (High)
- Voice client: of two loops clicked quickly the last one is in talk, also if the page is changed before the server answers. A click whose answer is lost with the connection counts once it is back, and a page asked for while the loops are drawn again is shown. A loop which the server refuses to leave is tried once more. Who holds PTT is heard in a loop which was joined without an answer. (Medium)
- ov_vocs: the multicast group of a loop changed, and the connection of a client or a mixer was lost while the server joined the loop again: the user was not in the loop any more after the next login. (Medium)
- ov_ice_proxy: a STUN or TURN server with another type than `UDP` gave no candidates, and nothing told why. It is asked by UDP, and a warning is logged. (Low)
- ov_interconnect: a client sends the intermediates of its certificate file as well. (Low)
- ov_mc_sender, ov_value, ov_encryption: nothing was sent for up to a second after `ov_mc_sender_close()`; strings like `+,950`, and with `?` within a flow, are quoted in YAML for older readers; the log told one day too few for a certificate which expired full days ago. (Low)
- Voice client: a page of loops was changed, each page with a loop in talk: the one which was left was often joined again as a listener, and was not in talk any more on return. (High)
- Voice client: after a lost connection or a reload during a change of the page, loops of a page which is not shown were joined, in talk as well, or the loops stored for a page were lost. Only those of the page shown are joined, and a change which was interrupted is done once the connection is back: a loop in talk could be one to listen to only. (High)
- Voice client: a loop the user had left was joined again after a reconnect, if it was joined when its page was left before. (Medium)
- Voice client: a volume the server refused stayed at the slider, the number of a page blinked after the voice had ended, "Switching Page..." was hidden before all loops had answered, and the mouse moved from the PTT button to its icon ended talking. (Low)
- ov_cc web page: "could not write it to its disk" was not told if a password was saved with the same changes. (Medium)
- ov_cc web page: an editor without content was shown if the page to go back to could not be loaded after saving. (Low)
- `make install` failed with links of the libraries which are there already. (Low)
- Tests: `scripts/ci.sh mixed` loads the helper built for each release on macOS: both checks of ov_cc_interconnect failed there.
- Voice client: pages of loops changed quickly: a loop of a page which is not shown any more stayed joined, in talk as well, and PTT was sent to it. One change is made after the other. (High)
- Voice client: PTT held with the mouse ended when the loading screen covered the button, e.g. as the audio connection was interrupted for a moment. It ends once the mouse is released. (Medium)
- CI: the key of the packages is for the job `package-release` only, by its environment `release-packages`: the scope to be set for `OV_GPG_PRIVATE_KEY` and `OV_GPG_PASSPHRASE` (`RELEASE_POLICY.md`, section 8). Packages of `development` are unsigned then.
- CI: the job `release-tag` installs `ca-certificates`: the tag of the .0 release is fetched for one of a patch.
- `scripts/api_names.py`: a type which is only declared, and the length of an array, are looked at in the baseline of the ABI. `scripts/sbom.py`: `speaker_3.svg`.
- `RELEASE_POLICY.md`: the ABI is kept within a minor version, not within a major one. `docs/Upgrade.md`: the command for openSUSE.
- Packages: the voice client showed the version of a former release if the packages were built in a new checkout: `src/HTML/VERSION.js` is no part of the repository any more, the build makes it whenever its version differs. (High)
- Packages (.rpm): openvocs-common requires `gawk`. Without it ov_config.sh left the password of the example to the user admin, and did not tell. It ends with an error if there is no awk. (High)
- Packages (.deb): the directories of a service installed after openvocs-common are root:openvocs 0750 as well.
- ov_cc_merge, ov_cc_vad: up to 10000 open files, 1024 ended at about 250 merges.
- Page of ov_cc: the CA file of a new configuration of an ICE proxy was one which nothing creates, the proxy did not start: it is the certificate of the host. The one of another instance of the interconnect is asked for. (High)
- Page of ov_cc: a login of a user meanwhile was taken for a change of somebody else, and what the admin had entered was lost. (Medium)
- Page of ov_cc: another page could be opened while users were saved: new ones were stored without a password. (Medium)
- Page of ov_cc: multicast address and port of new and changed loops are checked, also the limits of the automatic level as the mixer has them. Changes which ov_cc could not write to its disk are told. (Medium)
- Page of ov_cc: signing out asks before changes are lost. Whoever is no admin any more after saving is told that it was saved. "Back" works if the list cannot be loaded.
- Voice client: a page loaded while the server is down stayed at the login once it was back, though the session was used: the voice client is shown. A page is not loaded again while there is no server. (Medium)
- Voice client: a duplicated tab had the session and the id of the first one, and showed loops it was not in: it asks for the login. (Medium)
- Voice client: who comes back to a loop to listen is not shown as talking any more, and the end of a former connection does not end the own talking.
- Voice client: the loops of a page were not joined again for users without stored settings. A loop with an empty `layout_position` is shown.
- Voice client: a second factor which was cancelled is told as that, not as a lost connection. Secure voice: talking ends when the microphone is exchanged, until something is heard of the new one.
- ov_license_tool: an option without its argument, e.g. `verify --crl`, ends the tool with an error. The license was checked without it, and told to be valid. (Medium)
- ov_encryption: errors of a hash, a HMAC or the random numbers do not stay in the queue of OpenSSL, where the next connection of the thread found them.
- ov_password: a password given as argument is wiped from the list of processes. ov_interconnect_command: an empty `-x` is refused.
- ov_vocs_db, ov_core: a change of the DB which could not be written to the disk is told to the admin who made it (`errors/db` of the response, there is no error): it is written with the next snapshot, and lost if ov_cc is restarted before. (Medium)
- ov_vocs_db: the reason is told if an id is not valid or in use already, instead of "in use" for both, or none.
- ov_mc_sender: opened again after a full buffer it sends from the same port. ov_merge took it for another talker, who was not heard in merged loops for 5 s. A buffer which is full once in a while is not taken for a broken socket. (Medium)
- ov_merge: a socket which takes nothing for a second is opened again, and logged. It was silent for ever. (Medium)
- ov_vocs: a talker whose connection is lost while the same client is connected again stayed shown as talking for all others. (Medium)
- ov_vocs: who joins a loop is told whether there is a voice, also that there is none: a voice which ended just then, or while the right was taken away, stayed shown. It is told as well if the loop was joined for listening only, because talking was refused. (Medium)
- Page of ov_cc: a configuration which another admin changed meanwhile: "Back" loads it, it was shown as before until the list was refreshed.
- Page of ov_cc: the text of a new file is selected again, and the first wrong field has the focus.
- Page of ov_cc: the name of a service with a blank is refused when it is entered, not with "input error" at the end.
- Voice client: a role without a layout was not offered, and loops which its layout does not have were drawn on top of each other: they are shown in the free cells of the first page. The page of ov_cc creates roles and loops without one. (High)
- docs/api.md: `layout_position` is an array of places, the layout of a role is described.
- Voice client: after a reconnect the loops were shown as left once the server noticed the end of the former connection, while the client was within and able to talk. (High)
- Voice client: joined again while talking, because the group of the loop was changed: talking is told again. (Medium)
- Voice client: a right taken away within the round trip in which talking was told: the own name stayed shown. A loop joined while the audio connection is interrupted is not told as talking.
- Voice client: the reason is shown if the server gives no audio connection, e.g. that no mixer is available. It was "Server closed connection".
- Voice client: it registered for the messages of the admins before the login, which was refused: they reached nobody until the page was loaded again. (Medium)
- Voice client: a connection made while the end of the former one was told, because the server did not answer the close, was given up as well.
- ov_net: `ov_mc_sender` opens its socket again if its buffer is full for a second without a break: nothing was sent any more until the restart otherwise.
- ov_vocs: who joins a loop is told who talks there, and whether there is a voice. It was shown with the next change only. (Medium)
- ov_vocs: a client which loses the right to talk while it talks: the others are told that it does not any more. Its name stayed shown. (Medium)
- ov_vocs: the group of a loop changed while a client is within: it is told the state it has in the end. It stayed at `recv` while it was able to talk. (Medium)
- Voice client: a loop which the server refuses after the login or a reconnect was shown as joined, or as talking, as it is stored. It is shown as the server answers, and no more is asked for than the role may do. (High)
- Voice client: a right taken away while the client is connected: the loop stayed shown as talking or listening, and was asked for again. (High)
- Voice client: a media connection which is interrupted is told at once, the PTT button is not green meanwhile. A server which is gone is noticed about a second after the connection was given up (`ICE_DISCONNECTED_GRACE_MS`), not up to a minute later. (High)
- Voice client: a microphone chosen while the devices change was replaced by the former one. (Medium)
- Voice client: a microphone which is muted by the browser or the system is told, it was shown as talking. (Medium)
- Voice client: secure voice without a chosen microphone: the one which was used is taken again with Chrome as well, once it is plugged in.
- ov_app: the sessions were not saved any more until the restart after the file `format` could not be read once (no descriptor left, for example): sessions which were ended meanwhile were valid again afterwards. (Medium)
- ov_vocs_db: `ov_disk_format_check()` and `ov_disk_format_check_at()` set `errno`: 0 for a format which is refused, else why the file could not be read.
- ov_cc web page: a configuration which somebody else changed meanwhile is not removed. What is edited cannot be changed while it is saved: such a change was lost. The text about `mfa` told that the voice client does not support it.
- docs: notes for the update from 4.7.0 (keepalive of the interconnect, `noise` and `agc` of the mixers), modes of the files of the services and of the TURN secret.
- ov_license: an entry of a revocation list without `revoked_at` got the time at which the list was read. It has none now (0).
- ov_base: `ov_registered_cache_register_configurer()` copies the name, it kept the pointer of the caller.
- ov_pcm_gen: a leak for files of AMR-WB if the configuration of the codec is no object, or without memory.
- Headers of ov_sip, ov_io, ov_pcm16s and ov_merge tell what the code does (`ov_sip_transport_free()` does not block for a lookup, `ov_io_enable_domain()` invalidates each `ov_domain` got before).
- systemd: one mixer which fails to start no longer fails `ov_cc_mixer.target`: a restart of `openvocs.target` did not reach the other mixers then. Also for the mixers of the interconnect. (Medium)
- `scripts/release_tag.sh`: the baseline of a patch release was not compared with the one of the .0 release in a shallow clone, and nothing told. (Medium)
- Job `package`: the units were not checked, as `systemd-analyze` was missing. (Medium)
- ov_core: with files of a later version (`format`) the control did not start, but had removed `accepted.json` and `reset_mfa` before. (Medium)
- ov_vocs_db: a state of the DB which could not be copied for want of memory was told as saved. (Medium)
- ov_app: the login sessions are not written over files of a later version which came after the start, e.g. as a volume was mounted late.
- ov_worm: a record written by a later version was told as a changed one. `errno` is `ENOTSUP` now, and `ov_cc_log` tells it.
- ov_log: a thread which was cancelled (`pthread_cancel`) while it logged left the output locked, the next one which logged there waited for ever. None of the services cancels threads.
- ov_mixer: no warning of another sender with the same SSRC if a copy of a merged loop is read before the frame itself.
- ov_sip: a TLS listener with `no_client_cert` needs no CA.
- ov_value: numbers of a forwarded log message which are no integers were cast without a check.
- Voice client: a press of PTT, or speech with secure voice PTT, hid the message of a lost connection, and the client looked as if it was transmitting. The message stays until the connection is back, PTT is not shown as active until then, and a trigger still held is told again. (Medium)
- Voice client: a microphone which was unplugged, or whose permission was withdrawn, was only logged, and the user was shown as talking without audio. Another one is taken; without one a message stays until a microphone works again. (Medium)
- Voice client: with secure voice PTT the default microphone was opened if the chosen one was unplugged or missing, and no hardware muted it. No other one is taken any more, a message stays until the microphone is back or the user chooses another one. (Medium)
- Voice client: a user whose connection was lost while talking stayed shown as speaking. (Medium)
- Voice client: nothing was heard after the chosen speaker was unplugged. The default one is used until it is back. (Medium)
- Voice client: a speaker chosen in a former session was not used again in Firefox. "Choose speaker" allows it again, and a note tells if the chosen speaker is not available.
- Voice client: with secure voice PTT a loop joined to talk was told as talking while the hardware muted.
- ov_core: an import from LDAP which an admin started and which was done but could not be saved (e.g. the disk is full) was not sent to the vocs: users and roles it removed kept their rights there until some other change. (Medium)
- ov_vocs: the limit of the log messages per user keeps the windows of 1024 users at most, more within 10 s are refused until one is over. `is_ldap_enabled` without memory is an error.
- ov_ice: an association which is done and waits for the SDP answer is not dropped if its last flight cannot be sent again.
- ov_merge: if the multicast group of a loop is changed and the new one cannot be opened, the merge is told as not active.
- ov_worm: `ov_worm_purge_old_logs` removes nothing if the directory was replaced while it was opened.
- ov_core: a very long `license/reload_interval_sec` made the license be read four times a second. `license_verify` without memory is an error.
- Page of ov_cc: no empty column in tables without buttons.
- ov_vocs: the file of the TURN secret (`turn/secret/path`) has to be a regular file, or a link to one. A FIFO at its place stopped the service with the next `get_ice_servers`. No warning any more for a file root:openvocs 0640, as ov_config.sh makes them. (Low)
- Voice client: the bar with the menu, PTT and page buttons was hidden from screen readers (`aria-hidden`), its buttons had no names, and the page could not be zoomed.
- Voice client: the state of the server was drawn twice a second for good once the menu was closed by its close button or a click beside it.
- Voice client: in browsers which list a speaker only after the user chose it (Firefox) there is a button "Choose speaker".
- Voice client: the test sound is `speaker_test.wav` (48 kB, any browser) instead of `bass.ogg` (7.8 MB, not played by older versions of Safari).
- Page of ov_cc: the message "Switch to another server" is gone, voice clients ignore it since 4.6.0.
- User handbook: describes the voice client since 4.6.0 (one server, no phone calls, choice of microphone and speaker, `config_vocs.js`), how long a login is kept, that a new password ends the logins, and that authenticators are allowed and reset by an administrator.
- ov_sip: the ACK for a 2xx had the credentials of the INVITE (`Authorization`, `Proxy-Authorization`), also if it was sent to a host the other side named in its `Contact`, which could try passwords for them. Only hosts which may ask for them get them now, as with a 401 or 407. (Medium)
- ov_sip: at most 16 ACKs are sent for the 2xx of a dialog nobody wants, each one received was acknowledged.
- ov_vocs: the loops of a role are not told any more once the role was taken from the user. The log messages of all connections of a user together are limited to four times the ones of a connection. `is_module_enabled` without memory is an error.
- ov_ice: a DTLS record OpenSSL cannot read does not end an association which is done, as in ov_ice_proxy.
- ov_interconnect: without memory for a copy of the configuration in use, the one which runs is not stopped.
- ov_log: signals do not prolong the wait for a journald which hangs.
- ov_app, ov_core, ov_net: the threads which save sessions, write the log and connect sockets take no signals of the service.
- ABI: `scripts/check_abi.sh` finds a member added to a union without a name within a struct.
- docs: the user login has 3 free failures, not 5 (SECURITY.md).
- ov_interconnect: a configuration of the control which cannot be used (password, certificate, domains, mixer) ended the connection which runs. It is checked before; if the start fails with the sockets, the former configuration is started again. (Medium)
- ov_sip: a BYE for a dialog nobody wants which could not be sent (the name of the contact was not resolved) is tried with the next 2xx. The phone stayed connected with nobody.
- ov_ice: datagrams which arrive while a finished DTLS handshake waits for the SDP answer are read. Some 100 of them ended the association.
- ov_rtp: a late frame received over two loops counted twice as the begin of a new stream: the audio of a talker was missing for up to 2 s.
- ov_log: a signal while a slow reader is waited for does not cut the message.
- ov_worm: the directory is synced after a new file is created, a power failure could take the whole file along.
- ov_net: with no timer left, `ov_timer_keep` tried each waiting one every 50 ms, with an error in the log for each. It is one try for all of a loop, at intervals up to 800 ms.
- ov_arch: on ARM Linux a backtrace through code without a frame pointer could end the service with SIGSEGV.
- ov_value: the YAML encoder writes `8.0e+17` instead of `8e+17`, which is a string to YAML 1.1 readers, and quotes `1_0.5e+3`, `.5_0`, and within `[]` and `{}` strings with `:` or a `?` at their end.
- ov_vocs: a connection of a proxy or mixer which was replaced and could not be closed at once is closed with the next check.
- ov_base: a linked list which is made shorter counted twice.
- `scripts/check_abi.sh`: a member of a struct which got another name, and one added to a union, are found.
- ov_sip: who was called could keep a user agent from calls, OPTIONS and registrations for 32 s with 2xx of ever other tags, each got a BYE transaction, and made it send 11 times the data to an address of its choice. At most 8 dialogs of one INVITE are ended, a 2xx which is sent again gets its ACK only. (Medium)
- ov_app: a logout, and a session found expired, saved all sessions on the event loop, with the lock of the vocs: nobody could talk or switch loops while the disk was busy. A thread saves them. After a crash within that save (some milliseconds, longer with a busy disk) a session deleted just before is there again until it expires, see ov_event_session.h. (Medium)
- ci: test programs which did not run, as a shell of xargs was killed, were not noticed, the step was green. It fails now, as it does for a library without tests and a list of former releases without entry. What tests skipped is listed, and in `support/*` a test which hung once fails the step. (Medium)
- ov_arch: on ARM processors which check signed return addresses, a condition of `OV_ASSERT` which did not hold (no memory, for example) ended the service with SIGILL while the backtrace was made, instead of being logged. The fault injection had the same fault, and reported crashes there which were none.
- ov_ice_proxy: with OpenSSL 3.0, one forged record between the handshake and a late SDP answer left the session without audio.
- ov_ice, ov_ice_proxy: a handshake which is done waits for the SDP answer as long as the session waits to be completed, no longer 15 s only.
- ov_https: an interim response (103) before the one to the request was taken for it, the download failed.
- ov_base: `ov_list_set` and `ov_list_insert` beyond the end of a linked list leave it as it was if there is no memory halfway.
- ov_log: a socket which is read slowly holds a thread for 100 ms at most for each message, not 300.
- ov_value: the YAML encoder quotes `1,000` with a sign or alone (`007,`) and `=`, which are no strings to some YAML 1.1 readers.
- `scripts/check_abi.sh`: suppressions of an unknown form are refused, a public header which is renamed or removed is found. `scripts/check_support.sh` fetches the tag of the `.0` release, and fails without it.
- docs: `webauthn/rp_id` and `allowed_origins`, limits of the mixer, the frame buffer, ov_io and ov_ldap, several comments of headers.
- RELEASE_POLICY.md, SUPPORT.md: 4.7 is no reference any more. The line 4.8 keeps to the configurations 4.8.0 accepts.
- ov_ice_proxy: a client whose DTLS handshake was done before its SDP answer got to the proxy (a lost segment of its WebSocket, a busy vocs) had no audio for the whole session. The association is kept, without keys, until the fingerprint is there to check it with, for 15 s at most. (Medium)
- ov_log: a journald which hangs stopped each thread which logs, the event loops with audio and signaling as well, and the watchdog ended the service. The journal, and a stdout which is a socket to it, are waited for 100 ms at most; what is dropped is counted and told. With `systemd` and `file: stdout`, as configured by `ov_config.sh`, each message was twice in the journal: plain text is there once now. (Medium)
- ov_cc_ice_proxy: with `multicast/interface` which is no address, a configuration 4.7.0 accepted, it did not start. It is ignored there, with an error in the log; so is the address of another host told, with which nobody is heard (Upgrade.md). (Medium)
- ov_mixer: a configuration assigned while the file of the password cannot be read does not stop the mixer which runs.
- ov_app: `ov_event_session_delete_user()` saves the sessions by a thread, many users deleted at once are one save. Each was written and synced on the event loop.
- ov_sip: a phone which answers a forked INVITE after the call ended gets ACK and BYE. It stayed connected with nobody until it gave up.
- ov_os: a heartbeat systemd did not take is sent again after 1 s, not when its time is over.
- ov_vad: an error of a socket is logged every 10 s at most.
- ov_codec: `raw` and `pcm16_signed` warn about `sample_rate_hz`, which they never looked at.
- ov_value: the YAML encoder quotes strings which are numbers, dates or line breaks to a YAML 1.1 reader (`12:30`, `2020-01-01`, U+0085).
- docs: what is different from 4.7.0 (Upgrade.md), the measured values of the MP3 encoder, several headers.
- ov_ldap: the timeout holds as well if the server (or the network) stops within an answer. The thread waited for good: four of them, and nobody logged in with LDAP any more, and the service did not stop.
- ov_mixer, ov_merge, ov_vad: a configuration of the control which cannot be used (a manager without TLS on another host, `noise` above 0 dB) is refused before the mixer or app which runs is stopped, and that one is kept.
- ov_net: `ov_timer_keep_unset()` waits for a callback at work also if its timer was set late, because the event loop had none left.
- ov_log: after a record was cut (no space left) the next one starts a new line.
- ov_io: `ov_io_free()` does not wait for a name server which does not answer.
- ov_ice: a pair which was nominated and does not answer blocks the other valid pairs for some 3 s only, not until the timeout of the session (dynamic ICE proxy).
- ov_sip: `ov_sip_permission_to_value()` without memory for a caller or callee returns NULL, not a permission for anyone.
- `scripts/check_abi.sh`: a struct may grow only if its public header of the `.0` release says that the library alone allocates it (`library_only.txt` of the baseline).
- ov_ice: an id of a STUN transaction with a byte of 0 is none of ours and is not looked up, instead of the part before it.
- ov_core: the file `.clock` of the log is read only if it is a regular file.
- ov_core: the reason why a configuration cannot be read is told by a function which is safe with several threads.
- Fuzzers of ov_ice_proxy: they were not linked.
- `ov_cc_ice_proxy.service`: `LimitNOFILE` is 65536 instead of 10000, which was used up by some 2000 to 3300 sessions: the proxy takes 4096, and each needs several sockets and timers.
- ov_ice_proxy: audio which cannot be sent to the peer of a session (e.g. no route) is logged, once in 10 s for all sessions. It was lost without a message.
- ABI: `scripts/check_abi.sh` did not see types which no function of a library uses: the structs of the plugins (`ov_app_plugin`, `ov_app_plugin_host`) and 9 others could change in a patch release. A public type which is missing in the baseline is an error now. libov_test and the headers which are not installed are no part of it any more. (High)
- `scripts/release_tag.sh create`: a green nightly pipeline of the same commit hid that the one of the push had failed. The nightly one does not count any more, a failed one is told. (Medium)
- CI: the job `publish` could be started while `abi`, `mixed`, `conformance`, `fuzz` or others still ran, or after they had failed. It needs each job of the tag now. (Medium)
- `scripts/publish_packages.sh`: the token of the job was sent to the host GitLab redirects a download to (object storage).
- ov_ice_proxy: with a loopback address as `proxy/internal`, as in `config_store.example.json`, nobody at the network was heard: who talks was sent to the multicast groups of the loops by the socket bound to this address, and no mixer, voice detection or recorder got it, without an error. A socket of its own for each session sends now, on `multicast/interface`, which ov_cc_ice_proxy reads as well; without it on the interface of `proxy/internal`, or of the routing table if this is a loopback address. Frames which are not sent are logged as an error, at most every 10 s. (High)
- ov_interconnect: with a loopback address as `socket/internal`, the one recommended, the audio of the remote reached a loop only if its multicast group was at the loopback interface: the frames were sent by the socket bound to this address, and nobody on the network got them, without an error. One socket of its own sends for all loops now, on `multicast/interface`; without it on the interface of `socket/internal`, or of the routing table if this is a loopback address. Frames which are not sent are logged as an error, at most every 10 s. (High)
- ov_interconnect: two loops which are merged at both instances of a connection fed back for ever as soon as somebody talked. The mixers are told the SSRCs of all loops of their connection, and do not send back what came by any of them. It is enough if one of the instances has this version. Merged at one instance only, who talks at the other one is not heard in the other loop there any more, as he was. (Medium)
- ov_io: `ov_io_close_userdata()` closed nothing if there was no memory, and the connections and reconnects used the userdata, which the caller freed. It needs no memory any more.
- ov_io: a reconnect which was cancelled while a thread connected was remembered until no reconnect at all was with a thread, which may never happen with a peer which is down.
- ov_ice, ov_ice_proxy: timers which could not be set (all of the event loop taken) are set again later: consent checks, keepalives, TURN permissions, the start of trickling and nomination, and the report of the state of a session. A session failed, or stayed without them.
- ov_ice_proxy: no memory for the transaction of a connectivity check failed the pair, it is a lost check now.
- ov_ice_proxy: a DTLS handshake left errors in the OpenSSL error queue of the thread, where the next connection may take them for its own.
- ov_net: ov_timed called up to 1 ms before the time: a daily callback which adds itself again was due again at once.
- ov_net: `ov_event_add_default_connection_accept()` accepted no connection at a listener with the file descriptor 0.
- ov_http: a connect of ov_https which was interrupted by a signal gave up the address.
- ov_format_crypt: a recording whose last octets are damaged (e.g. zeros after a power failure) was refused as a whole in recovery mode. The end is searched backwards, all before the damage can be read, and the recording is told as incomplete. (Medium)
- ov_format_crypt: a file of an unknown version (`OVRECEN` and another digit) was given out as plaintext. It is refused with `ENOTSUP`, in both modes. (Medium)
- ov_worm: a store whose key was changed could neither be read nor verified with any key. (Medium)
- ov_worm: temporary files (`.enc.tmp.*`) of a process which was killed stayed forever, `ov_worm_purge()` removes them.
- ov_base: `ov_file_write_atomic()` lost the ACL of the file it replaced, and the group could get more rights than it had. The access ACL is copied, or the file is written in place if that is not possible.
- ov_base: `ov_file_write_atomic()` takes a file system without `fsync` (`EINVAL`, `ENOTSUP`) as the write in place does, not as a failure.
- ov_log: a service which restarted before it had written `messages_per_file` messages never rotated its file.
- ov_codec: `ov_codec_factory_free()` lost memory and plugins if it was out of memory.
- ov_xml: `ov_xml_element_for_each_attribute()` read freed memory if the callback deleted the attribute it was called for.
- ov_value: the header tells that an `ov_value_config` of zeros is not the default, use `ov_value_config_default()`.
- ov_sip_ua: if the event loop had no timer once, a registration was never refreshed again and the application was not told, and a 2xx was not repeated and its call stayed without the 408. The user agent sets the timer with its next event and holds a spare one. A binding which expired meanwhile is told with 503 and 0 seconds, then registered again. (Medium)
- ov_sip: the same for the timeouts of transactions and of the lookups of names.
- ov_sip_ua: a re-INVITE or a request which was started within `established` could be sent before the ACK if the Contact of the 2xx is a name. It waits for the ACK.
- ov_sip_auth: with a wall clock which was set back the replay table refused all new nonces until the former time was reached. It starts anew, credentials which were captured before stay refused.
- ov_mixer, ov_vad: if the interface of the loops was deleted and created again, nothing was received any more until a restart. The group is joined again within 5 s.
- ov_mixer: a loop whose socket failed while the event loop had no timer was not opened again, and the mix stood still without a timer until somebody talked.
- ov_interconnect: without a timer the start of a missing mixer waited for the next event, and the socket of a loop for the next frame sent to it.
- ov_interconnect: a request of the signaling which could neither be sent nor answered (e.g. no memory), and a `connect_loops` response without any valid loop, left the peer registered but without media. The connection is closed, the client connects again.
- ov_mixer_msg.h said that `soft_limiter` is not part of the messages, it is.
- Tests of ov_sip_ua and ov_interconnect: they failed if the machine stood still for a second or two (deadlines of 0.5 to 3 seconds), those of ov_interconnect also if another test took a port they had chosen.
- ov_app: with more than some 16600 login sessions the file was written, but refused at the next start (100000 values): everybody had to log in again, and the file was replaced. It is written and read with the same limits. (Medium)
- ov_vocs_db: the state of a role or loop which was deleted (also with its project or domain) stayed, a new one with the same id got it. It is removed with it, and at the load.
- Timers which could not be set again once (no file descriptor, or no timer left) ended their job until the restart: snapshots of the DB, distribution of its changes, checks of the mixers and proxies, expiry of sessions and requests, login at the control, forwarding of the log, results of LDAP the event loop did not take. They are set as soon as it is possible.
- ov_vocs: the checks of the mixers and of the proxies ended if their lock failed once.
- ov_core: the daily import from LDAP was not done for as long as the clock was ahead once. One which failed is tried again after an hour, not the next day only.
- ov_core: log messages were stored twice if a package of them was written in part, or if its answer was lost.
- ov_app: a daemon which could not take a configuration, or an update of users, roles and loops, for want of memory went on with the former one. It closes the connection, the control sends everything with the next one.
- ov_core: users, roles and loops of more than 64 MiB closed the connection of the vocs again and again. They are not sent, which is logged, the vocs goes on with the ones it has. More than 16 MiB closed it if anything else was waiting to be sent.
- ov_vocs_db, ov_core, ov_ldap: up to 512 MiB were written, but 256 MiB are read at most: the DB and the configurations of the daemons have the limits of the parser for both.
- ov_app: sessions were copied and written as JSON with their lock held, logins waited for it with some 10000 sessions.
- ov_app: no error is logged at the first start for the directory of the sessions which does not exist yet.
- Tests: `ov_vocs_api_test` failed on a busy host, as the 10 s of the limit of broadcasts were over within the test. It, `ov_core_test` and `ov_core_client_test` wait for a condition, not for a number of turns or a short time, and hash passwords with a low cost.
- ov_app_plugin.h told that without `control/admins` each admin of a domain is an admin of the service: nobody is, since 4.6.4.
- ov_mixer, ov_vad: who talked in one of two merged loops and then in the other one himself was not heard there for 5 seconds, if ov_cc_merge and the ICE proxy are on two hosts: another address takes over an SSRC after 100 ms (mixer) and 200 ms (voice detection) without frames now. (Medium)
- ov_merge: two instances which merge the same loops sent each other a datagram for ever, if one of them had stood still for more than 5 seconds: each sequence number of a talker is forwarded once. (Medium)
- ov_merge: if the vocs refused to tell the merges, or a request could not be sent, the service stayed connected and merged nothing: it connects again.
- ov_merge: a merge which the service refuses is told as not active, the vocs may have shown it as active.
- ov_merge: if the event loop once had no timer left, the sockets of merges could stay closed: a second timer sets it again.
- ov_merge: a merge whose network interface was deleted and created again was active, but forwarded nothing any more: its groups are joined again within some seconds. (Medium)
- ov_vocs_merge: a loop whose multicast group was changed at the moment it was merged could be merged with the former group.
- ABI: `scripts/check_abi.sh` passed incompatible changes: a struct passed by value which grew, inserted members, added parameters. The types of the baseline were taken for private ones, and only one bit of the exit code of abidiff was looked at. Each change but an addition fails now, one which is allowed is named with its reason in `abi/abignore`. (High)
- `scripts/sign_packages.sh`: .rpm packages could not be signed ("Could not exec gpg"), the job `package` with a key failed on openSUSE Leap. A package is signed with a throwaway key where there is none, to test it. (Medium)
- `ov_config.sh`: a file `format` next to the DB of ov_cc is moved with it, and never stops the move, whichever version wrote it. A damaged file kept aside (`*.json.damaged-<time>`) is readable by openvocs only, as the file itself.
- ov_worm: `ov_worm_verify()` reported tampering (`EBADMSG`) now and then if several old files were removed, or new ones added, while it read. It verifies the files as they are at its start, without the ones removed since: a large store which was written to often could not be verified (`EAGAIN`). A file which is missing is reported also while records are written all the time.
- ov_worm: `.enc` or `.intent` which could not be read (e.g. `EIO`) counted as a damaged store, and ov_core set the store aside. `errno` is the one of the read now, the next write tries again, and it is logged once with the path until the file can be read. The records can be read nevertheless, `ov_worm_verify()` fails. The record of an interrupted write is not removed because it cannot be read. (Medium)
- ov_worm: `ov_worm.h` tells that a file which two processes with different keys share after 900 changes of the key on one day is readable with none of them.
- ov_format: `ov_format_close_checked()` reports an error of the file system on closing the written file (NFS, a quota), it was ignored and not logged.
- ov_base: `ov_dir_sync()` accepts `EOPNOTSUPP` of a file system without fsync of directories on macOS, too.
- Tests: `ov_worm_test` failed now and then if the second changed within `test_verify`.
- ov_vad, ov_ice_proxy, ov_mixer, ov_merge: `protocol_version` is told with `register` at ov_cc_vocs as well, not at ov_cc only: the vocs never logged a daemon of another version. ov_cc_vocs checks the one of ov_cc_merge too. (Medium)
- ov_core: log messages are kept longer after a jump of the clock until the host was running for twice `control/messages/days` with it, 30 days in all with the default. One start with a clock of 2020 before NTP, or one with each start, had them kept for years. After a jump ahead none are removed before `days` are over, a jump of a day at most (a restart, a host which is off at night) is not counted. Documented in configuration.md, section 5.3. (Medium)
- ov_core: a store of log messages which cannot be read (`EIO`, `ESTALE`) kept back the messages of all other processes of the same package, for good. These are stored, and the store is set aside as `<pid>.damaged-<time>` if the error lasts for a minute, later each time while the next one has it as well. (Medium)
- ov_core: `control/messages/max_mb` removes files written within the same second in the order of their names. Another order left a gap, which `ov_cc_log` told as a missing file.
- ov_vocs: an update of the control is used without memory for a copy as well, or tried again (up to 10 times, later each time, if it cannot be put into the DB): users who were deleted at ov_cc could log in at the vocs until the next update.
- ov_vocs: without memory for a copy of the DB the control was told that all domains are deleted, and changes of a plugin were lost. They are taken with the next try. `ov_vocs_db_eject()` sets `errno` to `ENOMEM` then, and to 0 if there is nothing within.
- ov_cc_log: files of another key (it was changed) are told as such, with exit code 2. They were told as changed, as files which somebody tampered with. The exit codes are documented in configuration.md, section 5.3.
- ov_vocs_db: `ov_disk_format_check()` refuses a directory which cannot be opened for another reason than that there is none, and checks one which may be searched but not listed.
- ov_core: `admin_state` and `admin_broadcast` tell a vocs whose connection was closed meanwhile as `error`, it was missing in the answer.
- ov_core: the error for users, roles and loops of more than 64 MiB tells that whoever was deleted since can log in at each vocs as before.
- ov_license: a path of the configuration which is too long is logged, the default is used as before.
- ov_app: the reason is logged if the file of the login sessions cannot be opened.
- ov_app_plugin.h: members of later versions of `ov_app_plugin_host` come after the reserved ones, only then `OV_APP_PLUGIN_HOST_HAS()` is right.
- docs: without `control/admins` nobody is an admin of ov_cc, configuration.md and SECURITY.md told that the admins of all domains are.
- CI: `scripts/fault_inject.py` listed crashes of the tests themselves as findings if gcc had made a variant of the function (`name.constprop.0`) or the test had called `abort()`: the job `fault` of the nightly pipeline failed.
- CI: `soak-release` could not reach its 72 hours if another job started meanwhile: each removes the checkouts of others which are older than 12 hours. The jobs `soak` and `soak-release` keep theirs, and set `OV_E2E_MULTICAST=1`.
- ov_mixer: crashed with `vad/enabled` and `vad/drop` if a talker without voice sent an Opus frame of 80 ms or more, and one which cannot be decoded after it. Both are off by default. Found by the nightly fuzzer, in all versions since 4.5.7.
- ov_merge: two instances which merge the same loops sent each other datagrams for ever, as fast as the network was, if more than 64 had waited while one of them stood still. The sequence numbers of a talker start again once within a second at most now, so any burst ends after its second round. What continues the numbers from before is forwarded still: single datagrams with the SSRC of a talker and other numbers do not silence the talker. (Medium)
- ov_mixer: if the merge service runs at another host than the ICE proxy, who had muted the loop of a talker did not hear him in the loop merged with it either: the volume of the copy was not used. Only the volume of the loop is taken of a copy from another address, never its audio. (Medium)
- ov_merge: up to 63 packets of a talker who started again with the same SSRC were not forwarded. After a pause of 200 ms none is lost.
- ov_vad: if the vocs refused to tell the loops, or a request could not be sent, the service stayed connected and detected no voice: it connects again. ov_mixer does so as well if its registration could not be sent.
- ov_merge: if multicast has no route by a network interface with an address, the message that a merge cannot be opened tells this, not `errno 0`.

### UPDATE

- Configurations of 4.6 and older are not supported any more, and may be refused: configure openvocs anew, `docs/Upgrade.md` tells how. Users, roles, loops, logs and recordings are kept. Those of 4.7.0 work unchanged, but for three cases `docs/Upgrade.md` names.

## Version 4.7.0 - 2026-12-22

### ADDED

- ov_cc_merge: new service (package `openvocs-merge`, `ov_cc_merge.service`, part of `openvocs.target`), which merges two loops: the RTP which arrives at the multicast group of one loop is forwarded to the group of the other one, and the other way round. It is a daemon of ov_cc with the configuration type `merge`, and connects to ov_cc_vocs (`merge/socket`, port 11614). Its packets do not go in circles, and nobody hears himself, see `src/service/ov_cc_merge/README`.
- ov_vocs: the events `merge_loops` (who has the permission to talk in both loops), `unmerge_loops` (any user) and `loop_merges`. Each client is told the merges and each change of them (`system_broadcast`). Merges are kept by the running vocs only, the DB is not changed.
- web client: a merged loop shows the loop it is merged with, also if no audio is exchanged at the moment. The dialog "Merged loops" lists all merges, creates and ends them.
- ov_cc: the web page configures the type `merge`, and `merge` of the vocs server. `ov_config.sh` writes both for a new installation.
- ov_merge: new library, the core of the service. ov_net: `ov_mc_socket_sender()`, a socket which sends to a multicast group and knows its own address.

### FIXED

- web client: the styles of the menu bar, the PTT buttons (green while talking) and parts of the settings had no effect, as a rule of `vocs.css` was opened twice.

### UPDATE

- The configuration of an existing installation is not changed: to merge loops there, add "Loop merge" to the configuration of the vocs server and create a configuration of the type `merge` at the web page of ov_cc, see `docs/configuration.md`, 8.11 and 19.

### REMOVED

- Support for Debian 12 and openSUSE Leap 15.6: the regular support of both by their vendors has ended. They are no longer built, tested and packaged by the CI, supported are Debian 13, Ubuntu 24.04 and 26.04, and openSUSE Leap 16.0. Hosts with one of them stay at 4.6.11, or are upgraded to a supported release first.

## Version 4.6.11 - 2026-12-22

### ADDED

- `ov_config.sh --check` changes nothing and ends with 3 if `--service cc` has something to do though all files are there: an admin with the password of the example, or a DB of ov_cc left in `/etc/openvocs/ov_cc`. The package `openvocs-cc` asks it at each update.
- `scripts/ci.sh lint-scripts`: the part of `lint` which builds nothing (layers of the libraries, shellcheck, the tests of the scripts). `scripts/test_hooks.sh` (run by it) tests the `pre-push` hook.
- `CI_CHECKOUT_RIGHTS` of `scripts/ci.sh`: `private` takes the write bits of group and others from the checkout, the default if `CI` is set (the GitLab runner checks out with umask 0); `open` gives them, which the `pre-push` hook does to find a test which depends on them. See CONTRIBUTING.md.
- `scripts/ci_ov_config.sh`: the order of sync and removal when the DB of ov_cc is moved, `systemctl` within a chroot, an ov_cc which runs, an aborted move, a full disk, FIFOs, links, and the commands told for two DBs, which are run as they are told.
- Tests of ov_format_crypt read files of the versions 1 and 2 (`OVRECENC`, `OVRECEN2`) which were written by the code of that time (`src/lib/ov_format/resources/test/crypt`).
- ov_net: `ov_config_fd_acl_is_private()`, whether the ACL of a file lets nobody else read or write it (POSIX access ACL of Linux, ACL of macOS); documented in `ov_config.h`.
- ov_ice: `ov_ice_candidate_set_ufrag()` and `ov_ice_candidate_is_of_ufrag()`, the username fragment a candidate was trickled with, and whether it belongs to an ICE session.
- ov_ice: `ov_stun_attribute_frame_copy_from()`, as `ov_stun_attribute_frame_copy()` with the size of the source: nothing behind it is read. The header of the latter tells that its source must be checked before.
- Fuzzer `fuzz_value` of ov_sdp with seeds: any JSON to `ov_sdp_from_value()`. What is accepted is written as valid SDP, and its JSON form is accepted again and stays the same.
- ov_auth: `ov_password_params_usable()`, whether a password can be hashed with these parameters and length.
- ov_app: `ov_event_session_delete_user_checked()`, false if the sessions of the user may still be there. `ov_event_session_delete_user()` returns 0 for none and for a failure, as before.
- ov_ldap: `ov_ldap_import_valid_id()`, the check of the ids of ov_vocs_db, which uses it.
- Tests: `testrun_run`, `RUN_TESTS` and `OV_TEST_RUN` run no test if there are files in `/var/lib/openvocs` which it may overwrite (e.g. as root on a host with openvocs), and fail if a test left files there.
- Voice client: `test/js/voice_client_test.mjs` tests PTT with fake gamepads and HID devices which get lost while pressed, `manual_tests_vocs.md` lists what needs a real device.
- docs/Installation.md: section "Owners and file modes": the required owners and modes, what the services refuse or warn of, commands to install own files, to check and to repair.

### CHANGED

- packaging: an update of `openvocs-cc` (and each run of `ov_config.sh`) gives the user admin of the example DB a random password if it still has the public one, also if ov_cc runs: it is stopped for that and started again. The same for an example user (`user1` ...) which is one of `control/admins`, its password is in `/var/lib/openvocs-config/admin_password.<user>`. The other example users keep theirs.
- packaging: `ov_config.sh` starts an ov_cc it stopped at its end, after all files are written, not right after the move of the DB.
- packaging: a DB of 4.5.7 with something else than files and directories (a link, a FIFO) is not moved, and told.
- `pre-push` hook: runs `lint` with the cppcheck and clang-tidy (18) of the CI, else `lint-scripts`, and tells why. A step which ends by a signal (a tool which crashed) is run once more; `js`, `doc` and `lint` which crash twice do not stop the push, which is told. A second push waits for the first one (`OV_PRE_PUSH_WAIT`).
- CI: a test which dies by a signal fails the step, it is not run again as a flaky one. One killed before its time is up is told as `SIGKILL`, not as `TIMEOUT`.
- CI: `fuzz-long` runs at most four jobs at a time (`resource_group`, about 5 hours), not 35 next to the tests of the nightly pipeline. `package` waits for `asan` and `tsan` as well.
- ov_worm: the lock of a store is one of the open file description on Linux (`F_OFD_SETLKW`, from 3.15), the POSIX one of the process elsewhere and with an older kernel or libc. Both exclude each other: processes with this and with a former version can use a store at the same time. See FIXED.
- ov_format_crypt: `ov_format_crypt_writer()` and the open of a reader are no cancellation points any more: a thread which is cancelled there ends at the next one behind them. Documented in `ov_format_crypt.h`.
- ov_format_ogg: the search for the next page behind damaged octets has a limit for the whole stream (16 MiB read again, and 8 octets for each one read), the stream ends there and `ov_format_has_more_data()` is false. One line is logged for a search, with the number of pages refused, instead of one or two for each of them.
- ov_test: the summary of `testrun_run` with skipped tests is `(2/3 tests, 1 skipped)`, the ones which passed of all, as the ones of `RUN_TESTS` and `OV_TEST_RUN` count (was `(3 tests, 1 skipped)`). Without a skipped test it is as before.
- `make -C src/lib/<lib> target_test` creates the directory of the tests, `make target_prepare` is not needed before it for that.
- ov_value.h documents that `ov_value_free()` and `ov_value_clear()` do not wipe, ov_format.h how long the buffer given to `ov_format_buffered_update()` is used, ov_format_codec.h that samples a codec holds back are lost at the close.
- ov_encryption: `ov_dtls_private_key_open()` refuses a private key with an ACL which lets another user or group read or write it. On macOS the mode shows nothing of an ACL, on Linux a named user or group with read looked like 0640. Fine are entries for root, the owner and the effective user, and on Linux read for a group of the process; on macOS an entry for any group is refused.
- ov_net: `ov_config_load()` and `ov_config_fd_trusted()` accept an ACL which grants write to the effective user of the process, e.g. a config of root the service may change: it was refused. Documented in `ov_config.h`.
- ov_ice: at most 128 transactions of one pair or candidate, the oldest one goes. If all 65536 are taken the oldest one of all goes, see FIXED.
- ov_ice: a pair whose checks cannot be sent (no route to the candidate) waits after 3 errors in a row, 100 ms at first and 500 ms at most, and fails after 60, some 28 seconds. It took up to 100 checks from the pace of the others.
- ov_ice, ov_ice_proxy: the connectivity pace is 5 ms at least (RFC 8445), a lower one is raised with a warning. Documented in `docs/configuration.md`.
- ov_ice, ov_ice_proxy: a trickled candidate with the username fragment of another ICE session of the peer (before or after a restart) is ignored, as RFC 8838 tells; the request is answered with success. `ov_ice_proxy_vocs_app` takes the `ufrag` of the message if the candidate line has none, one with spaces or control characters is an input error.
- ov_net, ov_os_macOS: the loops with poll and kqueue accept a timer of `UINT64_MAX` microseconds, as the one with epoll does: practically never. It was refused.
- ov_net: the loop with poll tells that the peer is done sending (half close) with `OV_EVENT_IO_CLOSE` on Linux, as the one with epoll does.
- ov_sip_ua: `reinvite_result` of a 2xx is called once its ACK is sent, i.e. after the lookup if the Contact is a name. A call whose ACK cannot be sent (`terminated` with 503) is counted by `ov_sip_ua_calls()` until its BYE is answered. Documented in `ov_sip_ua.h`.
- ov_vocs_db: `ov_vocs_db_create()` logs parameters of `password` no password can be hashed with, and uses the defaults: no password could be set.
- ov_app: `ov_app_drop_user()` returns false if the sessions of the user could not be deleted, its connections are closed nevertheless. ov_core and ov_vocs log the user.
- Voice client: with PTT the microphone is open as long as one input (mouse, key, touch, gamepad, HID device) is pressed. The release of any of them closed it while another one was still held.
- Voice client: a repeat of the PTT key is no press: after the window lost the focus or ESC the key has to be pressed again. The command key (macOS) closes a press of the PTT key, as the browser does not tell its release then.
- Voice client: with PTT a page which gets hidden closes the microphone, as a window which loses the focus does.

### FIXED

- packaging: a power loss within seconds after the update from 4.5.7 could lose the whole DB of ov_cc: the copy and the configuration which names it are written to the disk before the former DB is removed. Each file `ov_config.sh` writes is synced before it gets its name.
- packaging: an installation within a chroot left the user admin with the password `admin`, as `systemctl is-active --quiet` ends with 0 there: what it prints counts. Hosts installed so are repaired by the update.
- packaging: the commands told for two DBs of ov_cc lost the authenticators of the users (`state.json`, which 4.6.9 had moved alone) and the logins of the services: they are copied by them.
- packaging: a DB of ov_cc which 4.6.9 left in `/etc/openvocs/ov_cc` when it ran with another name, while the configuration named a new, nearly empty one, was told by nothing: each run tells it with the commands to use or to remove it. What an interrupted move left there (password hashes) is removed if all of it is in the DB used.
- packaging: ov_cc stayed stopped if `ov_config.sh` was aborted while it moved the DB (a signal, a full `/tmp`).
- packaging: a FIFO in place of `state.json` or `config.json` of ov_cc made `ov_config.sh`, run by root, wait for ever.
- packaging: `ov_config.sh` created directories where a link in place of one of its directories led (`domains` for `/etc/openvocs/ov_cc`), and left `.ov_config.*` files if the disk was full.
- `pre-push` hook: only the first of several branches pushed at once was tested, if a step read its stdin. The steps get none.
- `scripts/ci_docker.sh`: the step `package` failed, as the containers have no `.git` to tell the time of the commit: it is handed over.
- `scripts/fault_inject.py`: a test which does not end is killed with all it started, not alone.
- ov_worm: a write or read was refused with `EDEADLK` if two processes used two stores at the same time, each with a thread for each store: the kernel takes that for a deadlock with the POSIX locks of a process. Where these are used still (macOS), it is tried again for up to 10 seconds of pauses.
- ov_worm: on macOS the first write to a new store failed now and then (`ENOENT`) if two processes began it at the same time.
- ov_worm, ov_format_crypt, ov_base (`ov_teardown_register()`): a child forked while another thread of the parent was within one of them could wait for ever for a lock nobody has there. A child does not keep the `.lock` of a store open either. A child of ov_worm does not wait for the random generator of OpenSSL with the lock of the store either (all writers waited then): the random numbers are of the kernel. The other locks of OpenSSL are not covered: a fork during its first use by another thread can still leave a child waiting there, documented in `ov_worm.h` and `ov_format_crypt.h`.
- ov_format_crypt: a thread which was cancelled while it waited for a key left with the lock of all keys locked, one which was cancelled while it derived a key let all others wait for it for ever.
- ov_format_ipv4, ov_format_udp: `ov_format_ipv4_checksum_valid()` and `ov_format_udp_checksum_valid()` read the packet again, which may be freed after `ov_format_buffered_update()`. The checksum is computed when the packet is read.
- ov_format_ogg: a crafted stream (a capture pattern each few octets, a valid page now and then) let each octet be read some 1000 times.
- ov_value: `ov_value_json_read_file()` and `ov_value_json_write_file()` freed the text of the file without wiping it, the JSON parser the keys with escapes.
- ov_xml: pretty print indented the children of an element without text of its own within one which has text (`<p>text<b><i/></b></p>`), and changed that text so.
- ov_base: `ov_file_write_atomic()` failed with `errno` 0 if nothing could be written without an error (`EIO` now), and did not sync a file which it writes in place.
- Tests of ov_worm, ov_core and ov_cc_log failed as root on Linux: the files of ov_worm are append-only then, and were not removed or changed. A test for root checks that they are.
- Tests of ov_codec: `test_unique_fd_name_reused` failed as root if the test plugin was built by another user. The tests which cannot load the plugin are counted as skipped.
- ov_io: use after free if the userdata of a client with `auto_reconnect` was torn down within its own close callback: `ov_io_close_userdata()` and `ov_io_close_permanent()` found nothing there, and the reconnect queued afterwards used the userdata freed. Both end that reconnect now, a connection opened again within the callback is the only one, and the second close callback of a HTTPS connection is not called with userdata the first one tore down. Documented in `ov_io.h`.
- ov_io, ov_ice, ov_ice_proxy: a timer which could not be set again once (all of the loop are taken) was lost for good: no reconnects or timeouts, no transaction expired, the keys of the DTLS cookies stayed the same, no keepalive of a STUN server or refresh of a TURN allocation. It is told in the log and set again with the next opportunity. `ov_ice_create()` fails if the timer for the transactions cannot be set.
- ov_os: the heartbeat of the systemd watchdog ended if its timer could not be set once, and systemd killed the service. It is tried 3 times, an error is logged if all fail.
- ov_ice: with a full table of transactions a check failed its pair for good, for all sessions. A transaction is created and dropped without a walk of the list, one more than the lifetime old goes with the next one created, and a very long lifetime does not wrap.
- ov_ice: a check dropped by a rule of the local firewall (`EPERM`), or without memory for its transaction, is one which got lost: the pair failed for good.
- ov_ice: `ov_turn_attr_address_error_code_encoding_length()` returns the length with the padding, as its header and the other attributes do.
- ov_ice: the copies of the credentials of a TURN server within `ov_ice_add_server()` and `ov_ice_update_server_auth()` are wiped in each case.
- ov_io: a connection with the file descriptor 0 (a service without stdin) was taken for none: no timeouts, not closed with its userdata or its listener.
- docs: `docs/SECURITY.md` and `docs/configuration.md` told that private keys and configs others may change are only warned about. They are refused.
- Tests: `ov_mc_test_common_test` and `ov_ice_gather_test` failed on a host with the loopback interface only, or with the address 192.0.2.1. They skip what cannot be tested, visibly, or use another address.
- ov_ldap_user_import, ov_ldap_role_import: an id ov_vocs_db refuses (e.g. `host/a`), or one used elsewhere in the DB, was written to the file of the domain, and ov_cc did not start any more: it is left out and logged. The log of ov_vocs_db tells the domain and project of an id which is invalid or used twice.
- ov_vocs_db: the list of all loops copied the domain and the project for each loop: 1000 loops with 2000 users took 0.4 s, now a few ms.
- ov_app: `ov_app_push()` and a close ran the handlers of events in the thread of the caller if no worker could be woken, where they failed for a lock it held: an ICE proxy which closed stayed listed. The messages for the workers are made in advance, and whatever is left wakes a worker within 100 ms.
- ov_app: an async request which expired was freed without its callback if there was no memory.
- ov_core_client: an event of an admin which was refused, as no timer could be set, was run with the next one all the same.
- ov_core: a file which is there but cannot be read could be taken for a missing one, without a message.
- ov_core: messages of its own log which were stored already were written again each second while the ones of another process could not be stored.
- ov_core: the message for a file of the configs of the daemons which is a symbolic link tells so. `ov_core_config_store_get()` is documented to return an empty object without configs.
- ov_license: a `state.json` which cannot be saved is tried again, and logged, once a minute at most instead of with each check.
- ov_vocs: a voice (VAD) which could not be kept for want of memory was told to the clients, but never its end: it is not told, and logged.
- ov_vocs: a mixer which refused to change the multicast group of a loop left the user in the former group without a message in the log.
- ov_auth: the check of a password with unusable parameters of the config took no time for an unknown user, which told who exists: the defaults are used. A hash whose salt has a zero byte, which takes twice the time, is replaced at the next login.
- ov_sip_ua: a re-INVITE whose 2xx names a Contact which cannot be resolved ended the call without a BYE: it is sent to the target used before. A hang-up while the name was looked up lost the BYE.
- ov_sip_ua: a 401 or 407 for a re-INVITE or another request of a call was answered with a new request after the hang-up.
- ov_sip_ua: an INVITE or re-INVITE of the other side which was open when the call ended for another reason (e.g. a request without an answer) got no response: it is answered with 487.
- ov_vad: loops which are to be removed counted while others were set: of 600 loops instead of 600 others 176 were refused.
- Tests: ov_core_test wrote to `/var/lib/openvocs` if run as root and overwrote `accepted.json`, the sessions and the DB of an installation. Tests of ov_app, ov_core, ov_ldap, ov_sip, ov_vad, ov_vocs and ov_vocs_db wait by the clock instead of a number of turns of the event loop.
- Voice client: a gamepad or HID device which was unplugged, closed or not readable while pressed left the microphone open. It gives up its own press now, another input which is still held keeps the microphone open, and in the mute-button mode nothing is toggled. The same if the browser tells no event (no gamepad at the index, `connected` false, an exception), and if the view is left.
- Voice client: releases of the mouse and the PTT key which got lost left the microphone open: the mouse button released over the loading screen (e.g. during a reconnect) or taken by a context menu, the key released in a form, with shift, or after its trigger was switched off.
- Voice client: with `SECURE_VOICE_PTT` a press and release of a gamepad or HID device muted the microphone for good, they are ignored now. Switching "microphone with secure voice PTT" off in the settings left the microphone open while the PTT button showed it closed.
- Voice client: a gamepad there at the start was polled twice, a HID device told twice reported twice: one press toggled the microphone twice in the mute-button mode.
- Voice client: a refused or unanswered change of a loop state set the number of participants to 0. After one refused while talking the server is told again that the user talks, and a press or release of PTT while the server answers is told as well.
- docs/configuration.md: a config file of another owner, one writable by its group and one with an ACL for others to write are refused, not only warned of. `mixer_config.json` and `public.pem` are `root:openvocs` 0640: with 0600 of root the services could not read the first one.

## Version 4.6.10 - 2026-12-22

### ADDED

- `scripts/test_ci.sh` (run by `scripts/ci.sh lint`): tests how `scripts/ci.sh` judges flaky, leaking and hanging test programs and JS tests which do not run to their end.
- `scripts/ci_ov_config.sh`: the update from 4.5.7 with the package of each other service configured before the one of ov_cc, the hosts 4.6.9 left with a DB of root or a DB moved partly, two DBs which differ, a DB which cannot be copied, and `--service mixer` with a DB which is left.
- CONTRIBUTING.md: the nightly pipeline schedule (0:00 Europe/Berlin, `development`), what it runs and how to create it in another project. docs/configuration.md: the move of the DB of ov_cc.
- ov_test: `testrun_log_skipped("why")`, returned by a test which cannot be run here (no root, another system): no failure, but the summaries of `testrun_run`, `RUN_TESTS` and `OV_TEST_RUN` count it as skipped instead of as passed. Used by tests of ov_base, ov_value and ov_worm; `ov_test_disabled` counts as skipped too.
- Fuzzer `fuzz_crypt`: files of version 3 (`OVRECEN3`) with seeds. The makefile of the fuzzers derives keys with 1 iteration of PBKDF2 (`OV_FORMAT_CRYPT_KDF_ITERATIONS`), `ov_format_crypt.c` does not compile with it unless `FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION` is set.
- ov_ice: `ov_ice_candidate_address_canonical()`, the address of a candidate spelled as the source address of a packet is (`inet_ntop`). A name, an address with a scope (`%eth0`) and any other text are copied as they are, an IPv4-mapped address stays IPv6.
- ov_auth: `ov_password_is_valid_padded()`, the check of a password with the work of given parameters at least: a record which is weaker, broken or missing (unknown user) takes as long as one of these.
- ov_vocs_db: `ov_vocs_db_refused()`, why the last change was refused, if there is a reason to tell.
- ov_ldap_user_import: `config/default_config.json` shows `reserved_users` (empty) and `cc_config` as `null`, which is not set (told in the `README.md`): a path which cannot be loaded fails the import, the default is to work at a host without ov_cc.

### CHANGED

- CI: `fuzz` and `package` wait only for the jobs they need (`needs:`) and `fuzz-long` for none, not for the whole test stage with `coverage` (an hour) and `fault` (hours). `scripts/release_tag.sh create` asks for the whole pipeline to be green as before.
- CI: `fuzz-long` fuzzes 20 minutes per target (was an hour), its timeout is 2 hours (was 4), and its corpus is cached if the job fails, too.
- CI: the minimum of `scripts/ci.sh coverage` is 92 % of the lines and 85 % of the branches (was 80 and 70, measured 93.0 and 85.9).
- CI: a test whose failed check also leaks (LeakSanitizer only, with a `[FAIL]` or `[ERROR]`) is run again alone as any failed test, and listed as flaky if it passes then. A leak in a test which passes, and any other finding of a sanitizer, fails as before.
- ov_format_crypt: a reader keeps a derived key only once a chunk was authenticated with it, the 256 keys used last (was: 8 in turns, whatever the file was), and threads which need the same key at the same time wait for one derivation. Reading files of more than 8 starts of a writer in turns ran PBKDF2 (50 to 100 ms) for each open. The file format is unchanged. The cost of an open is documented in `ov_format_crypt.h`: who opens files within an event loop opens them in a thread. Each open with a wrong key, or of a file made up, costs a derivation.
- ov_base: `ov_file_write_atomic()` writes in place only if no file next to it can be created for want of permission or because of the path (`EACCES`, `EPERM`, `EROFS`, `ENAMETOOLONG`), the file has more links, or its owner or mode cannot be kept. Any other error is `OV_FILE_FAILURE` with `errno`, see FIXED.
- ov_worm: a lock for each store (one of 64, chosen by device and inode of the directory) instead of one for all stores of the process, which waited for the fsyncs and reads of each other. The file `.lock` is used as before.
- ov_test: `RUN_TESTS` and `OV_TEST_RUN` fail without any test, as `testrun_run` does. The summary of `RUN_TESTS` and `OV_TEST_RUN` ends with the number of skipped tests, which are not among the succeeded ones.
- ov_format_ogg_opus: `ov_format_ogg_opus_comment_set()` refuses a comment with which the comment header is larger than the 1 MiB a reader takes: the file was written and could not be opened again.
- ov_net: `ov_config_load()` and `ov_config_fd_trusted()` refuse a file or directory with an ACL which grants write to a user other than root and the owner, or to a group (the POSIX access ACL of Linux, the ACL of macOS): the mode alone was checked. An ACL for reading only is fine, one which cannot be read is refused. Documented in `ov_config.h`.
- ov_ice: a check of a pair which cannot be sent as there is no way to the peer right now (`ENETUNREACH`, `EHOSTUNREACH`, `ENETDOWN`, `EHOSTDOWN`, `EADDRNOTAVAIL`) is a check which got lost, as one without room in the socket is: the pair failed for good with the first one, e.g. while an interface changes.
- ov_core: `ov_core_config_store_create()` fails, and ov_core does not start, if the file of the configs of the daemons is there but cannot be read (an I/O error, no memory, no permission, a link, no regular file); the log tells why, the file is left as it is. It was moved away as damaged, all daemons were without configuration and the next one stored replaced it. A file without configs in it is kept as `.damaged-<seconds>` as before. Documented in `ov_core_config_store.h`.
- ov_interconnect: `ov_interconnect_load_loops()` refuses more loops of a client for its server than a session has (1024) with their number, nothing is loaded: the server refused them, the client connected again without end. Documented in `ov_interconnect.h`.
- ov_sip: `ov_sip_ua_call_reject_headers()` returns false if no response was sent (an offered call is gone nevertheless), and sends the response without the headers of the application if it cannot be made with them. Documented in `ov_sip_ua.h`.
- ov_auth_throttle: look-alikes with a key of 4 letters share the bucket of these as well (the Roman numeral eight and `viii`, `(10)` .. `(20)`, `kcal`, `a.m.`, `p.m.`), 1791 entries.

### FIXED

- packaging: the update from 4.5.7 split the DB of ov_cc if the package of another service (ice-proxy, mixer, vad, vocs, interconnect) was configured before `openvocs-cc`: `ov_config.sh --service` made the DB in `/etc/openvocs/ov_cc` root's, ov_cc moved `state.json` but not `auth`, and could not save its users, roles and loops any more. `--service` of another service leaves the directory as it is until the DB is moved, and creates no user in a DB which is not used. The move copies all of the DB, compares, changes `db/path` and removes the former one last: it is moved completely or not at all.
- packaging: hosts 4.6.9 left so are repaired by the update of `openvocs-cc` (or `ov_config.sh --service cc`): a DB of root, and `state.json` moved without `auth`. If there are two DBs which differ neither is changed, and the commands to choose one are told.
- packaging: `ov_config.sh` run again with another name while the DB of ov_cc is left in `/etc/openvocs/ov_cc` wrote a configuration of ov_cc which named the new, empty place: it names the DB in use. An ov_cc without `config.json` but with a DB of 4.5.7 keeps that DB instead of getting the example.
- `scripts/smoke_test.py`: the step `smoke` failed in the pipeline since 4.6.9 (checkout with umask 0), as `ov_domain_load()` refuses a directory of domains others may write to: the write bits of group and others are taken from the directories too, not only from the files.
- `scripts/ci.sh nullargs` (and `coverage`) called `ov_host_restart_services()`, which has no arguments: on a host where sudo needs no password it restarted the installed ov_ services. It is not called any more, and on Linux no call can get root by sudo (`PR_SET_NO_NEW_PRIVS`).
- `scripts/ci.sh js` under jsc ended with success if a test never settled: the summary `JS tests: N/N passed` is required.
- `scripts/ci.sh`: a test which ignores SIGTERM is killed 30 seconds after its timeout (`timeout -k`, `CI_KILL_AFTER`).
- `test/conformance/run.sh` uses toml-test and yaml-test-suite only at the commits their tags had, a moved tag or a changed clone fails.
- ov_base: `ov_file_write_atomic()` truncated the file and wrote it in place after any error of the file next to it, also without an inode or space left (`ENOSPC`): the content (a config e.g.) was lost. The existing file is left as it was.
- ov_base: `ov_dir_tree_remove()` emptied a bind mount of a directory of the same file system, within the tree or as its root (same device). On Linux the number of the mount is compared too (`statx`, or `/proc/self/fdinfo` with an older kernel or libc): `EXDEV` within the tree, `EINVAL` for the root. Where neither is there, and on other systems, such a mount is not noticed, documented in `ov_dir.h`.
- ov_format_crypt: a file which cannot be complete by its size (nothing but a header e.g.) cost a key derivation with each open, and replaced the key of a good file. It is refused before, and recovered as empty without a derivation.
- ov_format_crypt: a format readied twice (`ov_format_get_memory()` called twice) gave no octets, and its close reported a failure of a complete file. Writes behind it are refused still.
- ov_format_wav: a write whose audio was written, but not the sizes in the headers, returned -1, and written again the audio was there twice. The failure is for good: each further write is refused, the close fails (it sets the sizes once more).
- ov_value: `ov_config_log`: `"format" : "text"` within the object of `"file"` did not replace a `"json"` around it; one which is not valid there counts as not set. The key `format` is documented in `ov_config_log.h`.
- ov_value: the JSON encoder and parser left copies of their text in memory which was freed (buffers which grew, strings with escapes, base64): they are wiped, as the buffers were at their end already.
- ov_worm: `ov_worm_write()` freed its copy of the message without wiping it.
- ov_format_crypt.h names `OVRECEN3` with `require_encrypted`.
- Tests ov_worm: `test_read_while_writing` writes until something was read (on a fast file system all records were written before the reading thread got its turn).
- Tests ov_base: `ov_dir_test` uses a directory of its own instead of a fixed name in `/tmp`, which was left behind: run as root once, it failed for any other user.
- ov_net: `ov_config_load()` and `ov_config_fd_trusted()` took an error of `getpwent` for the end of the users: another user with the group of a group-writable config was not seen, the config was accepted. An error, and a list without any user, refuse it now.
- ov_ice, ov_ice_proxy: a remote IPv6 candidate not spelled as `inet_ntop` does (`2001:DB8::1`, `2001:db8:0:0:0:0:0:1`) was never found by the source address of its packets, which are compared as text. It is spelled so once, when it is taken from the peer; the filter of the candidates sees the same text.
- ov_sdp: `ov_sdp_validate()` compared the type of each `b=` line with all others of its description (up to 1024, in each media description): about a second for a crafted SDP of 1 MB. They are sorted and compared with their neighbour.
- ov_rtp: `ENETDOWN`, `EHOSTDOWN`, `ENOPROTOOPT`, `EMSGSIZE` and `ENONET` at a socket are transient, as `ECONNREFUSED` is: one ICMP message sets them at a connected socket, which `ov_rtp_buffering_io` then took out of the event loop.
- ov_io: the thread which opens the connections due unlocked the lock of the reconnects also if it did not get it, while the io is freed.
- ov_io: a domain file which could not be read, or is too big, was logged as "is no JSON" too.
- ov_io: a certificate or key which cannot be used is logged with its reason at all places (the error of OpenSSL, else `errno`), for clients as well: one helper loads them for domains and for TLS (`ov_io_certificate.c`).
- ov_encryption: the message about a key refused by `ov_dtls_config_from_item()` told of its mode only, also if its owner was the reason: it tells the reason of `errno`.
- ov_net: `ov_socket_async.h` said its threads are of `ov_thread_loop`, they are its own.
- Tests ov_net, ov_encryption, ov_io: `ov_config_test`, `ov_dtls_test` and `ov_domain_test` failed as root in a checkout of another user, they use copies of their files in a temporary directory. `ov_socket_addr_test` and `ov_socket_config_test` left `/tmp/socket` and `/tmp/some_unix_socket` behind, which failed them for any other user: they use a directory of their own and remove it.
- ov_vocs_db: a wrong password of a user with a weaker hash than the current parameters, or a broken one, was refused faster than the one of an unknown user, which told that the user exists: all take the same work. Documented in `ov_vocs_db.h`.
- ov_vocs_db: ids which differ only in ASCII case were refused by their number: a change which removed one such pair and added another was taken. The ids are compared. The checks of an id and of an item tell such ids, `db_create`, `db_update_key` and the changes of a vocs are answered with the reason.
- ov_vocs_db: `ov_vocs_db_inject()` removed the reserved users of LDAP from the data of the caller also if it refused them.
- ov_vocs_db: the log of an entity saved to another directory told that the file system takes the id for another one also where it refuses the name (`EINVAL`, `EILSEQ`, `ENAMETOOLONG`).
- ov_sip: the 2xx of a re-INVITE whose ACK could not be sent was told as success, the other side was sent neither ACK nor BYE: the call is ended with a BYE (to the former target if nothing can be sent to the new one), `terminated` tells 503. Documented in `ov_sip_ua.h`.
- ov_sip: the ACK of the 2xx of a re-INVITE which is sent after a lookup had the credentials of the first INVITE, not those of the re-INVITE (RFC 3261 22.1).
- ov_sip: a request sent again with credentials keeps its CSeq below 2^31, as others do.
- ov_app: input which was ready while no worker ran and none could be woken (no memory) waited for the next input of any connection: it is processed at once.
- Tests: `ov_vocs_backend_test` has at most 100 open requests (it left more than were answered within its 10 s on a machine under load); the large state of `ov_vocs_db_persistance_core_test` has 40 instead of 200 loops of each user with a sanitizer (74 s instead of 250 s with gcc and ASan); the flows of `ov_sip_ua_test` have a T1 of 250 ms instead of 20 ms (a stall of 1.3 s ended a transaction), each wait ends with its condition or after 10 s; its peer takes another port if the one of UDP is in use for TCP.

## Version 4.6.9 - 2026-12-22

### ADDED

- ov_net: `ov_config_fd_trusted()`, the check of `ov_config_load()` on a descriptor of a file or directory (regular file or directory, not writable by others, of root or the effective user, group-writable only as a user private group), used for the domain configs of ov_io.
- ov_ldap_user_import: `"cc_config"`, the path of the config of ov_cc: its `control/admins`, `daemon_users` and `vocs_users` are reserved as well (a path which cannot be loaded fails the import). Without it the lists of the config of the tool are to be the ones of ov_cc, told in its new `README.md`.

### CHANGED

- ov_net: `ov_config_load()` refuses a group-writable config of the effective user and group too, unless the group has no other user (no member listed but the user, no other user of `getpwent` with it as primary group): it was warned of only, as if every such group were a user private group (e.g. "staff" of macOS is not). Documented in `ov_config.h`.
- ov_io: `ov_domain_load()` refuses a domain directory which others may write to, of another user than root and the effective one, or group-writable but by a user private group, and ignores (logged) each domain file which is so: who may add or change a file there may add a domain with a certificate and key of their choice. Each file is checked (`ov_config_fd_trusted`) on the descriptor it is read from, not by its path before it is read by its path again. Backups of editors and package managers (`x~`, `#x#`, `.bak`, `.orig`, `.rej`, `.swp`, `.tmp`, `.dpkg-*`, `.rpmnew`, `.rpmsave`, `.rpmorig`) are skipped (one of a domain made it a duplicate, which failed the load). Documented in `ov_domain.h`.
- ov_encryption: `ov_dtls_private_key_open()` refuses a key of another user than root and the effective one (`EPERM`), as `ov_config_load()` does a config.
- ov_base: `ov_dir_tree_remove()` refuses `"/"`, a directory which is the root of its file system (its `..` is itself) and the root of a mount (`EINVAL`, nothing removed): its contents were removed, itself never.
- ov_arch: `ov_arch_pthread_cond_wait_usec()` with a cond not of `ov_arch_pthread_cond_init()` (CLOCK_REALTIME, Linux) returns `ETIMEDOUT` at once (warned once): it waited again on CLOCK_REALTIME without returning, the first wait had unlocked the mutex, a signal of that time was lost and the wait slept all of its time. Documented in `ov_arch_pthread.h`.
- `scripts/hooks/pre-push` runs `scripts/ci.sh doc` only with the doxygen of the CI (major.minor `ci_doxygen` in the hook, 1.9 of ubuntu:24.04), else it is skipped with a note (`OV_PRE_PUSH_DOXYGEN=any` runs it with any): a newer doxygen (1.18 of Homebrew) warns about members the CI accepts, which failed every push.
- ov_format_crypt: files are written as version 3 (`"OVRECEN3"`): a random salt of PBKDF2 (16 bytes) follows the magic, one per writing process and secret, so PBKDF2 (600000 iterations) runs once per process, not per file. Version 2 (`"OVRECEN2"`) salted PBKDF2 with the constant `"openvocs recording"` only, the same for each installation (a table of the keys of common passwords served all). Versions 2 and 1 are read still, never written; readers derive a key once per salt (8 are cached). Documented in `ov_format_crypt.h`.
- ov_vocs_db: a change which adds a domain, or a project of a domain, whose id differs from a sibling only in ASCII case is refused (`ov_vocs_db_txn_end`, a replace of the auth data): the ids are names of directories, on a file system without case (APFS) the second one made every save of auth fail, of all domains. Ones loaded are kept (logged once). The save writes an entity whose directory the file system refuses or takes for another one (`EEXIST`, `EILSEQ`: case, normalization of Unicode) to `~<n>-<letters and digits of the id>`; the loader reads the id of its `config.json`. Documented in `ov_vocs_db.h`.
- ov_vocs_db: `ov_vocs_db_inject()` (a load, the data of somebody) drops the users of LDAP with a name of `ov_vocs_db_set_ldap_reserved_users()` (logged), as the set does.
- ov_core: changes of the DB by a vocs (`db_changed`, without TLS) which create a domain are refused unless the user of the vocs is one of `control/admins` (as at the web): `ov_vocs_db_api_apply_changes()` has no `may_create_domain`, a vocs whose user was admin of some domain created a new one. Documented in `ov_core.h`.
- ov_auth_throttle: look-alikes outside the blocks of Latin, Greek and Cyrillic share the bucket of their letters (KELVIN SIGN, mathematical and enclosed alphanumerics, `ª` `º`, superscripts, micro sign, Roman numerals, ...): a second table, `ov_auth_throttle_fold_compat.h` (1775 entries, `src/lib/ov_auth/tools/gen_auth_fold_compat.py`, with the key function of `scripts/gen_auth_fold_table.py`).

### FIXED

- ov_io: a private key of a domain refused by its mode or owner was logged as `error:00000000:lib(0)::reason(0)` (no error of OpenSSL queued), it tells the reason of `errno` now.
- ov_test: `ov_test_file.h` said `ov_test_temp_dir(NULL)` makes `/tmp/tmp.XXXXXX`, it is in `$TMPDIR` first; `ov_test_file_tmp_write()` uses `/tmp` whenever `$TMPDIR/openvocsXXXXXX` does not fit into its 20 bytes. Documented.
- API documentation: the members doxygen 1.18 found undocumented are documented (`daemon_identities` of `ov_core_config`, `userdata` of the callbacks of `ov_core_client_config`, `ov_mixer_loop_config` and `ov_vocs_api_config`, `io` of `ov_mixer_loop_config`, `prflx` of `ov_ice_stream`), `ov_mimetype.h` is in no group which does not exist; doc comments only.
- Voice Client: `ov_WebRTC.set_output_device()` runs one change at a time, in the order of the calls, as `set_input_device()` does (the speaker of a new inbound stream too): two quick changes called `setSinkId` on an element concurrently, and the one which finished last won, not the one asked for last.
- packaging: `ov_config.sh` with the DB of 4.5.7 left within `/etc/openvocs/ov_cc` (not moved, the directory still of openvocs): the chmod passes of `protect_config` and the per-file chmod of `--service` no longer go into it, as the chown did not already. An entry of root there was changed by its path, which openvocs could replace by a link between the check and the chmod (which follows it). Tested in `scripts/ci_ov_config.sh`.
- ov_app: the login chooses LDAP or the DB by `ov_auth_uses_ldap()`, as the check of the password does (a reserved name is never one of LDAP).
- ov_app: `ov_event_session` tested `errno` of `openat()` after `close()` of the directory.
- ov_ice_proxy_vocs: `io_internal` took `EAGAIN`/`EINTR` of the read as an error (as `io_external` does not).
- ov_format_wav: a write which continued in the pad octet and failed for the rest returned -1, though the octet was written and counted in the sizes: the octets written are returned.
- Tests ov_sip: the retransmissions of Timer E and G are checked by the times between them (at least T1, 2*T1) instead of a count within T1*5 of real time (5 ms T1), `test_many` runs until the transactions are gone; the flows of `ov_sip_ua_test` wait 10 s at most instead of 1.5 s (ended by their condition).

## Version 4.6.8 - 2026-12-21

### ADDED

- ov_encryption: `ov_dtls_private_key_open()` (the check of a private key: regular file, `st_mode & 0027` refused with `errno` `EPERM`) and `ov_dtls_ctx_use_private_key_file()` (uses the key read from the descriptor checked), shared by ov_dtls and ov_io.
- Voice Client (shipped in 4.6.7, missing from its entry): the speaker and the microphone are chosen in the menu slider (`audio_settings.js`, new `ov_audio_devices.js`). The microphone is switched at runtime by replacing the tracks sent (`replaceTrack`, no renegotiation; mute state, level indicator and activity detection kept), the speaker by `setSinkId` for the loops and the test sound (the list is hidden where the browser cannot choose, e.g. Safari). The choice is kept in the local storage; a missing device falls back to the system default and is taken again once it is back. `ov_Audio.replace_stream()`, `ov_WebRTC.set_input_device()` / `set_output_device()`.
- `scripts/hooks/pre-push` runs `scripts/ci.sh js` (with node or jsc) and `scripts/ci.sh doc` (with doxygen) after `plain`, each skipped with a note without its tool.
- `scripts/release_tag.sh`: `OV_RELEASE_PROJECT` names the GitLab project whose pipeline gates `create` (default `openvocs/community/backend`, URL-encoded); `scripts/test_release_tag.sh` tests it.
- `scripts/ci_package.sh` runs the postinst of openvocs-common with `/var/lib/openvocs` as a link; `scripts/ci_ov_config.sh` tests the warning of an empty `control/admins` and of one in another section, and that the check of the secrets finds a key readable by others or by another group.
- ov_vocs_db: `ov_vocs_db_user_is_ldap_reserved()`. ov_ldap: `ov_ldap_import_merge_users_reserved()` and `ov_ldap_import_write_domain_file_reserved()` (names an import never takes, in any ASCII case: not added, one of LDAP there before dropped, a local one kept, also with `drop_unflagged`). ov_sip: `ov_sip_value_iterator_malformed()` and `ov_sip_message_values_valid()`.

### CHANGED

- ov_net: `ov_config_load()` refuses a config of another user than root and the effective one (was a warning), and one its group may write to (the packages never make one so, `ov_config.sh` removes `g+w`), unless it is of the effective user and group of the process (a checkout with umask 002: warned only). World-writable was refused already. Documented in `ov_config.h`.
- ov_encryption: `ov_dtls_ctx_load_certificates()` and `ov_dtls_config_parse_object()` (with the check of the files) refuse a private key which others may access, or its group may write to, as ov_io does (a world-writable key was loaded silently).
- packaging: the postinst of openvocs-common (deb and %post of rpm) creates `sessions`, `license`, `recorder`, `recordings` of `/var/lib/openvocs` and `messages` of `/var/log/openvocs` also where a link of root there leads (as `ov_config.sh` does, see `real_dir`), the link and its target are left as they are; a link to no directory is told. A full run of `ov_config.sh` gives the state and the logs to openvocs there too.
- packaging: the warning of `ov_config_service.sh` and `ov_config.sh` of a configuration of ov_cc without admins of the control parses `control/admins` (jq or python3, if there is one): an empty list, or `admins` in another section, is told as well. Without either, a non-empty `"admins"` list anywhere counts.
- ov_vocs_db: `ov_vocs_db_set_ldap_reserved_users()` drops the users of LDAP (`"ldap" : true`) with one of the names at once (logged, saved): one imported before the name was reserved stayed until the next import (up to a day with `ldap/update_time`, for ever without), and its owner in the directory logged in with LDAP and the rights of the user of the config. Dropped, not made a local user, which kept what the import gave it (the roles of LDAP). A local one is kept.
- ov_ldap_user_import: the users of the config of ov_cc are reserved, `control/admins`, `control/daemon_users`, `control/vocs_users` (with the defaults of ov_core, `ov_services` and `ov_vocs`) and `reserved_users` of its config; a list which is no array of names is refused.
- ov_sip: `ov_sip_message_value_next()` ends at a line whose value is malformed (brackets or quotes which do not end) instead of skipping it.

### FIXED

- Tests ov_net: `test_impl_event_loop_run` polls `is_running` with a deadline (10 s) instead of a fixed sleep of 10 ms, and stops and joins its runner thread before it fails (its container on the stack was used after the return).
- ov_test: `ov_test_get_random_port()` checks the port on IPv6 as well (`in6addr_any`, `IPV6_V6ONLY`, TCP and UDP) if the host has IPv6: a port in use on IPv6 only was handed out.
- ov_worm: a `.lock` which is no regular file (a FIFO, a directory) failed the write and the reads without `errno` set: `EPERM` now (`EISDIR` of the open for a directory to write). Documented in `ov_worm.h`. `.enc` and `.intent` are still written by their path (documented).
- ov_base: `ov_dir_tree_remove("link/")` (slashes at the end) followed the link and removed what was within its target: the slashes at the end are ignored now (`"/"` stays), the link is removed; a last component `.` or `..` is refused (`EINVAL`). A tree deeper than descriptors may be opened failed with `EMFILE`: the walk holds two descriptors at most, an emptied directory is left by its `..`, checked to be the directory it was entered from (dev, inode; else `EAGAIN`).
- ov_os: `ov_os_systemd_ready()` and `ov_os_systemd_stopping()` never unset the watchdog timer of an earlier registration, not even on a loop at the same address: that loop may be a new one (the earlier freed without `ov_os_systemd_stopping`) whose timer of the same id is one of the application, which was cancelled (ABA). The registration is forgotten, its timer fires once more at most, without a heartbeat. Documented in `ov_os.h`, tested with a loop at one address.
- ov_io, ov_encryption: the private key is read from the descriptor whose mode was checked (BIO on the fd, `PEM_read_bio_PrivateKey`), not opened again by its path by `SSL_CTX_use_PrivateKey_file` (a key swapped between check and load was used).
- packaging: `ov_config.sh` (the package of ov_cc, an update from 4.5.7) failed after it had moved the DB of ov_cc out of `/etc/openvocs/ov_cc` (`protect_config: command not found`, the function was defined later): the move was not told and the rest of the configuration not created. A link at the new place of the DB which openvocs may not follow made it fail as well (`mkdir: Permission denied`), it is told now and nothing is moved.
- Voice Client: `ov_WebRTC.set_input_device()` runs one change at a time, in order: two quick changes interleaved the replacement of the tracks sent, a sender could keep the track of the first one, which the second one had stopped (no audio sent).
- `scripts/ci_ov_config.sh`: "nothing secret is readable" refused the keys of the services, which are root:openvocs 0640 by design; it refuses access of others, group write, and group read of a group but openvocs or root. "no directory link is followed" expected a link of root in `/var/lib` to be refused, which `ov_config.sh` follows by design: it tests a link of openvocs within `/var/lib/openvocs` (refused, nothing written) and the link of root (followed) apart.
- ov_app: `ov_auth_uses_ldap()` refuses LDAP for a reserved name; ov_core: `is_control_admin` and `is_daemon_user` grant nothing to a user of LDAP.
- ov_app: the sessions are saved and loaded within the directory resolved and checked (opened, `openat`/`renameat`), not by the configured path built again after the check.
- ov_ice_proxy: the IPv4-mapped wildcard `::ffff:0.0.0.0` (all IPv4 addresses on Linux) is refused as internal host and as the address a socket is bound to, as `::` and `0.0.0.0` are.
- ov_sip: a malformed list line (Via, Route, Record-Route, Contact, Require, Proxy-Require, Allow, Supported, Unsupported) is refused by `ov_sip_message_validate()` (400): the Via behind a malformed top one was taken (also by "exactly one Via" of a response), a malformed Record-Route was left out of the route set (the dialog fails now), a malformed Require was ignored (no 420; the UA answers 400).
- ov_sip: a continuation line of whitespace only at the end of a header value is LWS and cut, the message was refused.
- ov_sip test: the mock registrar of `test_ov_sip_ua_register_auth_423_and_unregister` ignores UDP retransmissions (same branch and CSeq), which it counted as a replay now and then.
- ov_interconnect: inbound RTP of more than `OV_UDP_PAYLOAD_OCTETS` (unencrypted or after SRTP) is dropped, not forwarded to a loop.
- ov_mixer: errors of `recvmsg` on a loop other than `EAGAIN`/`EWOULDBLOCK`/`EINTR` are logged (at most one per 10 s, with the number not logged); the test `check_mix_rate` bounds the mixes by the deadlines passed, a catch-up burst of a loaded host exceeded the bound by the start time.
- ov_format: the WAV writer refuses a lower layer without overwrite before it writes anything to it (the 44 bytes of the headers were left in the encrypted file).
- ov_mfa: a login check whose answer was lost with a wrong password is a failure of the user and the IP at the throttle (a right one is no failure); the checks of an IP are limited by the checks in work, not by the pending entries of the connections, which the drop of stale ones after 2 minutes reset while the checks were in work still.

## Version 4.6.7 - 2026-12-21

### ADDED

- ov_vocs_db: `ov_vocs_db_set_ldap_reserved_users()`: names an LDAP import never takes (in any ASCII case), whether there is such a user in the DB or not; one imported before is dropped by the next import, a local one is kept. `ov_core_create` reserves the users of its config (`control/admins`, `daemon_users`, `vocs_users`).
- ov_app: test of a login whose backend an LDAP import changed between routing and check (`LOGIN_NOT_CHECKED`, processing error, no failure at the throttle); a fake directory for the auth of the test fixture (hidden `ov_auth_i_swap_ldap`, for tests).
- Tests: regression tests of the 4.6.5 batch policy of `db_changes` (with the refused escalations) and of `db_delete_key` of `mfa_enrol`, of the `rp_id` re-check of a pending WebAuthn challenge, and of the 4.6.5 fixes of the voice client (PTT bar press/release race, `blur`, `touchcancel`, secure voice mode of the settings, `vocs.js` without a microphone, disconnect detail, role without `sessionStorage`).
- `scripts/release_tag.sh create` refuses to tag unless the latest GitLab pipeline of `HEAD` succeeded (`glab api projects/:id/pipelines?sha=...`); a missing glab, no pipeline, or a running/failed one is refused with a clear error, `--force` tags anyway with a warning. `OV_RELEASE_GLAB` names the glab command; `scripts/test_release_tag.sh` tests the gate with a fake one. Documented in `RELEASE_POLICY.md`.
- `scripts/ci_package.sh`: `OV_RELEASE_KEYRING` (the published public release key) is passed to `build_repo.sh verify-apt|verify-rpm --keyring`; a value naming no file fails the job. After the installation it checks that `/var/lib/openvocs/{sessions,license,recorder,recordings}` are directories of openvocs, 0700.
- Voice Client: `ov_Connection.reconnect_delay()` and `ov_Connection.one_at_a_time()`.
- fuzz ov_mixer: `fuzz_rtp` takes one of 4 IPv4 senders from the flags and ages the streams on request (idle/takeover, lifetime, new-stream budget window), seed `senders_age`.

### CHANGED

- ov_worm: `ov_worm_log()` opens its root directory with `O_NOFOLLOW | O_DIRECTORY` and refuses a symbolic link and a directory of another user than the writing one (`st_uid != geteuid()`, also for root), with an error logged and `errno` `EPERM`, besides one which group or others may write to. The lock and the file of the day are opened relative to the descriptor checked (`openat`); a root which was replaced (renamed) after its check fails the write (`EPERM`). The append-only flag is set on the descriptor written to.
- ov_io: a private key which others may access in any way, or its group may write to (`st_mode & 0027`), is refused by `ov_domain` and `ov_io_tls` (was a warning only); group read (root:openvocs 0640, as packaged) is still accepted. `make target_prepare` (and the module `target_prepare`) removes the access of group and others from the test keys of the checkout (`resources/certificate/*.key`, `src/lib/*/resources/test/*.key`), the tests write the keys they create with 0600.
- ov_arch: `ov_arch_pthread_cond_wait_usec()` on Linux detects a cond which is not one of `ov_arch_pthread_cond_init()` (a wait on `CLOCK_REALTIME` timed out at once before its monotonic deadline), writes a warning to stderr once per process and waits for the rest on `CLOCK_REALTIME`.
- ov_encryption: if the timer which renews the DTLS cookie keys cannot be set again, a retry timer (1 s) sets it later; if neither can be set, the next `ov_dtls_get_ctx()` (each new handshake) renews the overdue keys and sets the timer. Before, the keys were never rotated again.
- ov_test: `ov_test_get_random_port()` checks the port on `INADDR_ANY` (was the loopback only): a port in use on any IPv4 address of the host is not handed out, callers which bind `INADDR_ANY` no longer fail now and then.
- fuzz ov_xml: `fuzz_xml` asserts that parse → encode → parse succeeds and gives the same encoding again, and takes the limits of depth and attributes per element from the input (bits 6 and 7 of the first byte).
- fuzz ov_http: `run-pointer` and `smoke-pointer` use `-max_len=65536` and `-len_control=0` (`FUZZ_MAX_LEN_pointer`, `FUZZ_ARGS_pointer`): the 64 KiB streaming differential is fuzzed.
- ov_format: the WAV writer refuses a lower layer which cannot overwrite (e.g. `ov_format_crypt`) when it is created (before, each write was reported as failed although the audio was written, and the headers said size 0); the warning about a file beyond `OV_FORMAT_FILE_READ_MAX_OCTETS` is logged only if the lower layer is a file. Documented in `ov_format_wav.h`.
- ov_mp3: no decoder is created if the Huffman trees do not fit `MAX_NODES` or a code is the prefix of another one; a code missing in a tree marks the frame damaged instead of being decoded as code 0.
- ov_ice: `ov_ice_rtp_sender` documents that one internal sender at a time is supported: interleaving senders rebase almost each packet.
- ov_loop: `ov_mixer_registry_free()` documents that the callers stop all users before, and that it returns the registry when it is not freed (lock not taken).
- fuzz ov_rtp: `fuzz_frame_buffer` checks the invariants of each stream after each operation (no sequence number twice, ordered flag and span, pop order of a stream in order) and keeps its buffer for the next input of the same configuration (cleared, checked to be as new).
- ov_app: `ov_auth_authenticate_password()` documents that it is called from the thread of the event loop of the auth (LDAP refuses other threads, the DB check is a slow hash).
- packaging: `ov_config_service.sh` (postinst / %post of ov_cc) and `ov_config.sh` warn of a kept ov_cc configuration without `control/admins` (an update from 4.6.3 or before: nobody is an admin of the control), with what to add. Nothing is granted.
- ov_core: `admins_set` of `ov_core_config` is informational: the rights of an admin of the control depend on the names within `admins` alone, in every check (as since 4.6.6 in `admin_may` and `web_reset_mfa`); `ov_core.h` documents it, the tests no longer expect a gate.
- ov_core: `ov_core_config_store_set` runs one at a time, from its change in memory until the file is written or the change rolled back; a get still never waits for the disk. The internal `persisted` copy of the store is gone.
- ov_net: `callback.unset` of a socket never registered returns true with `*userdata` NULL in each loop (poll, epoll, kqueue), also beyond the slots of the poll loop; the poll loop refuses its internal wakeup fds (false). Documented in `ov_event_loop.h`, tested for all loops.
- ov_base: `ov_dir_tree_remove` walks the tree by descriptors (`openat` with `O_NOFOLLOW|O_DIRECTORY`, `unlinkat` relative to each directory) instead of `nftw` and `remove()` by path; a directory of another file system is not entered (false, `EXDEV`). `ov_dir_tree_create` sets `errno` `ENOTDIR` when a component is no directory.
- ov_ice_proxy: an empty or missing `proxy/internal` host, and short forms of the wildcard address (`0`, `0.0`, `0x0`), are refused like `0.0.0.0` and `::`; the socket of each session is refused if it is bound to the wildcard address (a name resolving to it).
- Voice Client: the unbound "PTT" checkbox (`advanced_ptt_checkbox`) of the advanced options is removed; "lock PTT" is the setting.

### FIXED

- ov_worm: the plaintext of a record within its values (the copy of the message, the record parsed again, the records parsed by a read) is wiped before it is freed, as its JSON already was.
- ov_net: `ov_config` grows the buffer of a config read by malloc, copy and wipe of the old one (no `realloc`, which left the old one as it was), and wipes the whole buffer of an error, not only the part read.
- ov_io test: `check_open_remote_address_at_once` probes a plain connect to the own LAN address first and skips the rest (logged) if a firewall of the host drops or refuses it.
- docs: `ov_thread_pool.h` describes the pool as it is (`process_func` and `incoming.lock` required, one queue, no default processing, no notification signal); `ov_thread_loop_reconfigure()` documents that no other thread may send meanwhile; `ov_socket_async.h` documents that `on_cancel` runs on the caller's thread within `ov_socket_async_free()`; `ov_sdes_srtp.h` documents use by one thread at a time; `ov_dtls_get_ctx()` documents its re-arm of the renew timer.
- ov_rtp: the frame buffer refuses a duplicate frame of a stream not in order: the comparison of sequence numbers is not transitive there, the frame could be carried past one of the same sequence number and handed out twice.
- ov_mixer: a takeover of an SSRC idle for `STREAM_TAKEOVER_SECS` by another sender deletes the old stream only once the new one is there; a new stream refused (no room) or not created left no stream before. The stream replaced does not count for room.
- ov_interconnect: `io_from_mixer` reads with `recvmsg()` and drops a datagram truncated (`MSG_TRUNC`) instead of taking it cut short as RTP; `EAGAIN`/`EWOULDBLOCK` is no error.
- ov_amr_wb: the pause counter of the decoder saturates (wrapped to 0, speech, after 2^32 frames).
- Tests: `ov_ice_proxy` expects `io_external` to return true on `EAGAIN` (failed on each run since 4.6.5) and checks the datagrams ignored were not processed; `test_io_external_rtcp` counts the calls of `srtp_unprotect_rtcp` (an RTCP packet of an unknown SSRC is dropped before); `ov_interconnect` tests the `MSG_TRUNC` drop of the external media socket; `check_audio_of_loops` measures a level out of bounds again (up to 3 times) instead of failing under CPU load; `ov_vad` comment of `new_talker_allowed` fixed.
- ov_core, ov_vocs_db: an LDAP import could take a name of `control/admins`, `daemon_users` or `vocs_users` which was no user of the DB yet (only `admin` was reserved): the owner of that uid in the directory logged in at ov_cc with the rights of the config.
- ov_vocs_db: a new user of a new project of a new domain can be made admin of that domain in the same `db_changes` batch (the users of the projects of a domain are in its scope, as for `ov_vocs_db_i_user_in_scope`); a user existing elsewhere is still refused.
- ov_mfa: a login check whose answer a thread could not queue back left the connection "login pending" until closed: pending entries older than 2 minutes are dropped (cleanup timer, and before each login), counted and logged.
- ov_app: `test_login_messages` failed since 4.6.5 (APP_MSG_LDAP with LDAP enabled for the app only, not its auth).
- Voice Client: a clean close of the server was shown as an error (`ov_Connection` passed an error object for each disconnect): the disconnect callback gets `undefined` without an error, an error as it is.
- tests: the test plugin of ov_app and its directory are 0755 (as ov_codec's); `ov_vocs_api_plugin_test` and `ov_core_test` skip what needs the plugin in a build tree others may write to (umask 002) instead of failing, and `test_licensing` frees before it checks the plugin.
- ov_core: a set of the config store whose write failed while another set of the same config was written rolled back to the config before that one (memory old, file new, the other told stored). It rolls back to the config in the file now.
- ov_os: `ov_os_systemd_ready()` unset the watchdog timer of the loop of an earlier call, which may have been freed (use after free with ready(A), free(A), ready(B)): only a timer of the same loop is unset, another registration is forgotten. A stale tick no longer sends `WATCHDOG=1`. The lifetime rule is in `ov_os.h`.
- ov_net: `ov_socket_connect()` passes the exact length of an `AF_UNIX` address (a Linux abstract name with `sizeof(struct sockaddr_un)` never matched its listener).
- ov_net: `read_fd` of `ov_config.c` grows its buffer by malloc, copy, wipe and free: `realloc` could leave a copy of the config in the block it released.
- ov_http: `max_bytes_line` applies to a complete status line too, not only to an incomplete one: a response was accepted or refused depending on its segmentation (fuzz_pointer). The minimized input is a seed.
- ov_base: `ov_dir_tree_remove` no longer follows a directory replaced by a link while it runs (deleting within the target).
- ov_ice_proxy: an empty internal host bound the unauthenticated internal RTP socket to all interfaces (`getaddrinfo(NULL, AI_PASSIVE)`) without the wildcard refusal or the public-IP warning.
- ov_ice_proxy: a controlled proxy sends at most one immediate check per pair per Ta for authenticated Binding requests with USE-CANDIDATE; further ones are left to the paced trigger queue.
- ov_ice: a peer-reflexive pair whose check was never answered is checked once more only, then failed (it got up to 100 checks toward a maybe spoofed source); a request of the peer triggers a check again. Stale comment about role changes in `ov_ice_base_stun.c` corrected.
- ov_mixer, ov_vad: `recvmsg()` with `MSG_TRUNC` detection for the multicast sockets of the loops (datagrams larger than `OV_UDP_PAYLOAD_OCTETS` are dropped, not passed on cut), `EINTR` retried, `EAGAIN` is no error.
- ov_worm: the root is taken without trailing slashes (`"/"` kept) before it is opened (`"link/"` resolved a link which `"link"` refuses); `ov_worm_purge_old_logs()` refuses a link, a root of another user, and one group or others may write to (`EPERM`); `ov_worm_remove_file()` clears `FS_APPEND_FL` of regular files only (`fstat` `S_ISREG`); a root which exists but is no directory reports `ENOTDIR`. FIFO regression tests for `.lock`, `.enc`, `.intent` and the log on the write, read, verify and purge paths.
- ov_app: `remove_stale_temps()` opens the resolved (`realpath`) sessions directory which `path_is_private()` checked: a linked sessions directory kept its stale temporary files.
- Voice Client: `app/vocs/index.js` waits `PERS_ERROR_TIMEOUT` before a reconnect unless the session expired (`5000`), also after a clean close, as `vocs.js` does, and runs `authorize()` one at a time (a reconnect while one ran rendered the views twice).
- packaging: the deb `postinst` and rpm `%post common` create `/var/lib/openvocs/recorder` and `recordings` (0700 openvocs, as `ov_config.sh`), which `ov_cc.service` and `ov_cc_vocs.service` hide with `InaccessiblePaths=-`; the unit comments name who creates which.
- tests: `test_ov_sip_ua_register_auth_423_and_unregister` waits up to 10 s for its registration flow (1.5 s was flaky under load); `ov_mixer_core_test` `check_audio_of_loops` uses a multicast group and port of its run (not the port of the forward, not `229.0.0.7`), measures from the first mixed frame on and is skipped where multicast is not delivered; tests of the 4.6.6 `may_change_enrolment(merged)` fix (domain `projects` replacement) and of the `allowed_origins` `:443` replacement.

## Version 4.6.6 - 2026-12-21

### FIXED

- Voice Client: fix blank-page startup regression in `app/vocs/index.js` where top-level `await load_site_config("/config_vocs.js")` caused `DOMContentLoaded` to fire before listener registration; guard all `ov_Websocket` handlers against stale sockets, recover cleanly from synchronous `WebSocket` constructor errors, close sockets on `LOGOUT`, clear in-memory `#session` on error `5000` / `clear_session()`, check in-memory session in `ov_Auth.has_valid_session()`, and preserve `.role` across `EXTEND_SESSION` without `sessionStorage`.
- Voice Client UI: dispose mid-handshake WebRTC instances on signaling disconnect, ignore failed `AUTHORIZE_ROLE` events, return to login screen on expired session reconnect in `auth.js`, clear role list before repopulating, remove duplicate `id="ptt_checkbox"` in `vocs.html`, fix Hardware PTT unmute ordering and touch double-triggering, guard loop event/page/DOM handlers (including `show_page()` bounds & `finally` loading-screen hide), and make SDP token masking in `ov_log.js` case-insensitive.
- ov_worm: apply `O_NONBLOCK` + `fstat(S_ISREG)` + `clear_nonblock()` across all remaining file and lock `open()` sites (`salt_fits`, `enforce_os_append_only`, `acquire_shared_lock_path`, `acquire_dir_lock`, `read_previous_hash`, `intent_read`, `intent_recover`, `read_file`) to eliminate FIFO-TOCTOU deadlocks on `g_worm_mutex` and `.lock`.
- ov_net, ov_os, ov_log: protect internal wakeup FDs and wait unconditionally in `ov_event_loop_poll` `callback_set`/`callback_unset`, honor mid-batch `stop()` via `!loop->stop` (compatible with `OV_RUN_ONCE`), clear `*userdata = NULL` on `fd >= fd_cap` unset; fix `ov_os_systemd_ready()` preemption race with a monotonic generation token; report failure when `ov_log.c` reformat fails on writer retry; cap `ov_config.c` `read_fd` to `max + 1` and wipe raw config buffers; fix `ov_socket_connect()` for `AF_UNIX` & `fd == 0` and `ov_test_net.c` partial writes / under-read.
- ov_app, ov_vocs_db, ov_core, ov_webauthn: redact `current_password`/`new_password` and cleanse error-path clones in `ov_event_cc.c`; enforce `merged`-aware `may_change_enrolment()` for domain `projects` replacement in `ov_vocs_db_api.c`; retain a persisted baseline (`self->data.persisted`) and immediate rollback on encode failure in `ov_core_config_store.c`; tighten WebAuthn `normalize_origin()` and replace `:443` entries cleanly in `valid_origin()`; gate `remove_stale_temps()` on `path_is_private()`, `O_DIRECTORY|O_NOFOLLOW`, and UID match; drop redundant `admins_set` gate in `ov_core.c`.
- packaging, signing, ABI, systemd & CI: quote `'%{_gpg_name}'` and enforce strict `validate_key_id()` / `validate_macro_safe()` checks in `scripts/sign_packages.sh`, require `SHA256SUMS.asc` when `SHA256SUMS` exists, add `--keyring` pin & `InRelease`-vs-`Release` payload verification in `scripts/build_repo.sh`, mask `/var/lib/openvocs/recorder` & `/var/lib/openvocs/recordings` in `ov_cc_vocs.service` / `ov_cc.service` and pre-create them `0700` in `ov_config.sh`, suppress satellite `__<PREFIX>_LD_*` symbols in `abi/abignore`, remove temporary `--trace`/watcher diagnostics from `scripts/ci.sh`, and harden `sanitizers_work()` in `test/conformance/run.sh`.

## Version 4.6.5 - 2026-12-21

### FIXED

- ov_net: fix unsigned `tv_nsec` underflow in `ov_socket_async_free()` join wait across monotonic second boundaries, and cancel any remaining messages in the active `on_notify_readable()` batch synchronously during re-entrant `ov_socket_async_free()` before returning.
- ov_net: register and replace `accept_container` slots in `ov_event_add_default_connection_accept()` only after `loop->callback.set()` succeeds, preventing a dangling pointer on failure.
- ov_net: require `incoming.lock` in `ov_thread_pool_create()` even for `num_threads == 1`, and mark the `ov_thread_loop` catch socket non-blocking (`O_NONBLOCK`) with clean `EAGAIN`/`EWOULDBLOCK` handling.
- ov_rtp: maintain `s->span` when a reordered frame is inserted at `pos == 1` into a full `ov_rtp_frame_buffer` ring (dropping `seq[0]` and placing the new frame at `pos == 0`), preventing `uint32_t` span underflow and preserving the `s->ordered` invariant.
- ov_ice: reject unlearned remote SSRCs in `io_external_rtcp()` (`!stream->remote.ssrc_is_seen || ssrc != stream->remote.ssrc_seen`) before invoking `srtp_unprotect_rtcp()` on the session-wide `srtp_t`.
- ov_ice_proxy, ov_interconnect: handle `EAGAIN`/`EWOULDBLOCK`/`EINTR` cleanly in `ov_ice_proxy` `io_external()`, and use `recvmsg()` with `MSG_TRUNC` detection in `ov_interconnect_i_io_external_media()`.
- ov_app: enforce routed LDAP vs. local DB backend consistency in internal `ov_auth_i_authenticate_password()` to avoid thread/backend TOCTOU during concurrent LDAP imports; perform case-insensitive length-bounded SDP token redaction (`ice-pwd:`, `inline:`) and recursive nested string cleansing in `ov_event_cc.c`.
- ov_vocs_db: enforce `may_allow_enrolment()` in `run_delete_key()` and allow valid batched creation of new domains/projects/users with `roles/admin` and `mfa_enrol` in `changes_policy_allowed()`.
- ov_webauthn, ov_ldap, ov_worm, ov_base: re-check `rp_ids` on pending challenges in `take_challenge()`, read existing domain JSON directly from the verified `O_NOFOLLOW` descriptor and saturate search deadlines in `ov_ldap_import.c`, cleanse `json_str` before freeing in `ov_worm_log()`, and guard `dm_len > sc_len - i` in `ov_string_find()`.
- Voice Client: stop initialization (`return`) on microphone setup failure in `vocs.js` to avoid an infinite reconnect loop overwriting the prompt; preserve session across failed reconnects, await in-flight `ov_Auth.connect()` promises, preserve `event.detail.code` in `ov_Connection`, keep in-memory `#session` on `AUTHORIZE_ROLE` without `sessionStorage`, harden `ov_WebRTC` dispose/track/detail guards, fix `SECURE_VOICE_PTT` button mode in `settings_slider.js`, and handle `blur`/`touchcancel`/rapid-press races in `ptt_bar.js`.
- build, ABI, packaging & systemd: fix undefined `$(OV_INCDIR)` → `$(OV_BUILDDIR)/include` in `makefile` ABI targets, allow satellite `__<PREFIX>_LD_{VERSION,EDITION}` symbols in `scripts/check_abi.sh`, stop passing `TEST_DEFINITIONS` to production `.o` rules, keep `umask 077` inside a subshell and validate macro-safe arguments in `scripts/sign_packages.sh` & `scripts/build_repo.sh`, lock directories top-down in `ov_config.sh:protect_config()`, keep `plugins_owned_safely()` `chmod` strictly inside `$ROOT` in `scripts/ci.sh`, and add `-/var/lib/openvocs/recorder` to `InaccessiblePaths` in `ov_cc.service`.

## Version 4.6.4 - 2026-12-21

### ADDED

- ov_ice: `OV_ICE_RTP_SENDER_MAX_TS_GAP` (60 s at 48 kHz): timestamp gap a forward jump of the sequence may have beyond 4 steps per packet (a pause of the sender).
- ov_format: `OV_FORMAT_FILE_READ_MAX_OCTETS` (512 MiB), the largest file `ov_format_open` reads.
- ov_pcm_gen: `OV_PCM_GEN_FREQUENCY_MAX_RATES` (1e6).
- Voice Client: optional site configuration `/srv/openvocs/HTML/config_vocs.js` again, now an ES module whose default export overrides the defaults of `lib/ov_config.js`. It is loaded before the client modules; a missing or invalid file (including the global-variable format up to 4.5) is logged and the defaults are used. Shipped as a commented example and a conffile (deb `conffiles`, rpm `%config(noreplace)`); `docs/SECURITY.md`, `docs/configuration.md` and `src/service/config/README` name it instead of the removed `default_config.js`.
- `scripts/ci_package.sh` checks that `config_vocs.js` belongs to openvocs-vocs and that the development pages (`lib/test`, the dummy-websocket view pages) are not installed.
- `scripts/ci.sh` lists the tests which failed in parallel and passed only when run again alone (flaky) at the end of each step; `CI_STRICT_FLAKY=1` makes them fail the step (default off).
- fuzz ov_value: `fuzz_value_api` removes and re-inserts the keys of a parsed object (one by one, then all in an order taken from the input): each key keeps its value, counts match.
- ov_core: `ov_core_config_wipe_secrets()`: wipes and deletes the LDAP bind password (`ldap/password` of `control`, `central` or the top level) from a config read. ov_cc calls it after `ov_core_create`: the password no longer stays within the parsed config for the run.

### CHANGED

- ov_ice: `ov_ice_rtp_sender_rebase()` judges the jump of the timestamp together with the one of the sequence: a packet counts as lost-packets-ahead only if its timestamp is 0 .. delta * step * 4 + `OV_ICE_RTP_SENDER_MAX_TS_GAP` ahead, as reordered or duplicate only if it is at most -delta * step * 4 behind, anything else is rebased. A rebased packet gets the RTP marker bit. `OV_ICE_RTP_SENDER_MAX_REORDER` is 8 (was 64). After a rebase forced by a real forward gap of more than `OV_ICE_RTP_SENDER_MAX_FORWARD` packets the timestamp continues one step after the last one sent (documented).
- ov_pcm_gen: a sinusoid generator with `|frequency_hertz|` or `|wobble.frequency_disp_hertz|` beyond `OV_PCM_GEN_FREQUENCY_MAX_RATES` times the sample rate is refused (before, the step of the wobble was not reduced and each sample did an `fmod` of up to 1e297). The fuzzer takes any double as displacement.
- ov_rtp: the frame buffer takes a frame more than `LATE_FRAMES_MAX` (100) behind the last one played for a restart of the stream only if the next frame follows it; one delayed duplicate is late and no longer drops all buffered frames of the stream.
- ov_format: the WAV writer logs a warning once when the file it writes grows beyond `OV_FORMAT_FILE_READ_MAX_OCTETS`, which `ov_format_open` cannot read again.
- ov_sip: no more than `message.buffer.max_size` bytes are buffered per socket by `ov_sip_io_buffer` (was up to twice that): input is taken in slices of what is left. A drop of the socket within the success callback stops the parsing of the rest of the input.
- ov_sip: the status line parser accepts codes 700 .. 999 again (still refuses < 100), `ov_sip_message_validate` refuses them: over TCP/TLS a 7xx response with intact framing is dropped alone instead of closing the connection.
- ov_worm: `ov_worm_log()` refuses a root directory which group or others may write to (documented 0700 requirement), with an error logged and `errno` `EPERM`.
- ov_test: `ov_test_bind_random_port()` binds the loopback (127.0.0.1) instead of any interface.
- ov_loop: `ov_mixer_registry` logs a warning when its lock cannot be taken (answered as without mixer), documented in `ov_mixer_registry.h`.
- systemd units: `PrivateIPC=yes`, `RemoveIPC=yes`, `SystemCallFilter=~@privileged @resources`; filtered calls fail with `EPERM` (`SystemCallErrorNumber`) instead of killing the service.
- Voice Client: the log masks objects by structure: values of secret keys (password, session, credential, secret, token, pin) are masked whatever their type, also nested or in arrays, cycle-safe.
- `resources/monitoring/memmon.sh` logs to `MEMMON_DIR` (default `~/.local/state/openvocs-memmon`, private) instead of `/tmp`; `pull.sh` needs `MEMMON_REMOTE` instead of a fixed host, and plots the RSS instead of the PID.
- ov_core: without `control/admins` nobody is an admin of the control (up to 4.6.3 each admin of a domain was one, saw the configurations of all daemons with their passwords and created domains). `ov_config.sh` and the default configs set `"admins" : [ "admin" ]`; a config kept from an older installation without it has to get it. `ov_core_create` logs an error without admins (was a warning).
- ov_core: a daemon registered as `vocs` stays connected only as long as its user is one of `vocs_users` (or an admin of the control), as for its registration: one of `daemon_users` only is closed after a change of the DB.
- ov_core: a damaged `config_store.json` is kept as `config_store.json.damaged-<seconds>` (never replacing an earlier copy, at most 8 of them, the oldest removed), not as `config_store.json.damaged` which the next one replaced. Temporary files `.ov_pro_cfg_*` of a write which never ended are removed at start.
- ov_auth: the throttle key of a user name drops default ignorable code points (zero width space and joiners, soft hyphen, bidi controls, variation selectors, BOM, tags) and combining marks, takes all Unicode white space as a space, and maps the letters of Latin, Greek, Cyrillic, the Latin ligatures and fullwidth ASCII by a generated table (`scripts/gen_auth_fold_table.py`, `ov_auth_throttle_fold.h`) to their base letter with full case folding: `ａlice`, `alice` + U+200B, `al` U+00AD `ice`, `émile` and `e` + U+0301 `mile`, `Άlpha` and `άLPHA`, `ΟΔΥΣ` and `οδυς` each share one bucket. The doc no longer claims RFC 4518; the key is coarser on purpose. The throttle fuzzer generates non-ASCII spellings and checks that they share the bucket of their ASCII name.

### FIXED

- ov_net: `ov_socket_async_free()` with a worker still busy: a request finished within the join window was cancelled after the unlock and counted down `pending` of the async object, which the last worker may have freed already (use after free). Its count is settled under the lock and the message detached from the object before.
- ov_io: a TLS listener with `ca.file` / `ca.path` but without `client_ca` asks no client for a certificate (`SSL_VERIFY_NONE`): an optional one was requested from each client, and a client sending a certificate of another CA failed the handshake, although the result was never used (only `client_ca` authenticates clients).
- ov_http: an incomplete request line is no longer limited by `max_bytes_line`, as a complete one is not: a URI of 8178 to 8192 bytes was accepted or refused depending on how TCP split the line, and an overlong URI was answered 431 instead of 414. The method and URI limits bound it (URI beyond `OV_HTTP_MAX_URI_BYTES`: `OV_HTTP_LIMIT_URI`, 414).
- ov_http: a WebSocket upgrade with `Connection` or `Upgrade` sent as several header lines (a list, RFC 9110 5.3) was refused: each line is searched for the token.
- ov_os: the command of `ov_host_run()` gets the default action of each signal and an empty signal mask (before only SIGPIPE was reset), as a process of `ov_os_spawn()` does; `NOTIFY_SOCKET` is no longer handed on to a spawned process, which could send the systemd state of the unit of its parent.
- fuzz ov_http (`fuzz_pointer`): the streaming differential asserts that `ov_http_message_pop_resume()` on the input in slices gives as many messages as the whole-buffer pop and ends the same way (consumed, waiting, refused); a stream refused where the whole input was accepted was ignored. It runs for inputs up to 64 KiB (was 2048 bytes, below the `max_len` of 8192).
- ov_os_linux: the epoll loop keeps at most 64 idle timerfds for reuse (was up to `min(max.timers, 1024)` open files after a burst of timers).
- ov_os_linux: a half close of the peer (`shutdown(SHUT_WR)`) is reported as `OV_EVENT_IO_CLOSE` (`EPOLLRDHUP`) and the socket released once no input is left, as the kqueue loop does; it was IN only, with each pass, as long as the socket stayed registered (a callback which neither read the end nor unset was called in a busy loop).
- ov_net: `ov_event_loop.h`: a failed `callback.set` of a registered socket keeps the old registration in the epoll and kqueue loops (the doc said it was dropped); the half close semantics of the loops are documented.
- ov_ice, ov_ice_proxy: a restarted internal RTP sender whose new random sequence landed 1..63 behind the old one was taken as reordering (SRTP indices reused, libsrtp refused up to 63 packets, timestamps went backwards); one landing up to 1000 ahead kept its new random timestamp base (a jump of some 3e9).
- ov_ice_proxy: the external socket (`io_external`) and the internal sockets of `ov_ice_proxy_vocs` read with `recvmsg` and drop a datagram cut by the buffer (`MSG_TRUNC`) instead of processing or forwarding its first part.
- ov_rtp: the hash of the SSRCs of the frame buffer is seeded per buffer (`ov_random_uint32`): SSRCs chosen as multiples of 244002641 all shared one slot of the unseeded multiplicative hash (`get_current_frames` some 270 times slower).
- ov_codec: without `/proc` (macOS) a plugin is loaded by the path without links whose directories were checked, and only if device and inode at it are the ones of the file checked, before and after `dlopen` (before, `dlopen` followed the links of the path again: a link in a directory others may write to could be swapped after the check).
- ov_codec tests: the test plugin is built with mode 0755 (a build under umask 002 made it group-writable: 9 tests failed and 7 factories leaked); the tests needing it skip if `plugin_file_is_trusted` refuses it.
- fuzz ov_ice_proxy `mux_io`: checks that no session, stream or remote stays registered after an input. The RSS growing to some 400 MB is the ASan quarantine (with `ASAN_OPTIONS=quarantine_size_mb=0` it stays at some 55 MB), not state of the proxy (documented in the harness).
- ov_worm: the file of a day is opened with `O_NONBLOCK` (cleared once it is known to be a regular file): a FIFO swapped in after `lstat()` no longer blocks the writer forever.
- ov_log: a line which waited for the lock of the output's descriptor (no descriptor left for a copy) is written to the new descriptor of an output rotated meanwhile instead of being dropped.
- ov_mixer: the stream given up for a new SSRC is removed only once the new stream and its codec exist: a failed allocation costs no other stream. `check_audio_of_loops` takes the median of the measured frames, checks `sendto()` and clears `errno` (was flaky).
- ov_vad: the new-talker budget is charged only once the talker and its codec exist.
- ov_sip: the stream transport drops the io buffer of a connection whose framing is lost (no further parsing of the input).
- `scripts/ci.sh js` failed under node (fetch of the stylesheets/templates at module load without a base URL, unhandled rejections): failed loads are logged, the JS test stubs fetch, `CSSStyleSheet` and `DOMParser`.
- Voice Client: `ov_websocket` uses `Object.hasOwn` and ignores non-object messages; `"error": null` in an event no longer throws.
- `ov_config.sh`: compares an existing configuration file as a copy read without following links, not by its path in the directories of the services; `--service` no longer prints "fix_ownership: command not found" when files of 4.0.3 are present.
- `scripts/interconnect_rpm.sh`: checked `cd` before `rm -rf`, quoted paths; no longer packages `libov_interconnect2` (part of openvocs-common); adds the interconnect targets and mixer unit; architecture from `uname -m`.
- shellcheck findings in `scripts/hooks/pre-push`, `scripts/compile_commands.sh`, `scripts/postgres.sh` (no longer overwrites `USER`), `scripts/start_mc.sh`.
- ov_webauthn: an entry of `webauthn/allowed_origins` with the default port (`https://host:443`) is stored without it (it never matched, a browser tells the origin without the default port); the origin of the client data is compared lowercase and without `:443`, against the domain as against `allowed_origins` (one was compared with case, the other without).
- fuzz ov_mfa: the session of the harness is made as `session_create_with_state` makes it (keyed by `session_token_key`, with `token_hash`, `state`, `socket`, `expires_usecs`), so `session_of` finds it; the seeds use the events of the service (`register`, `login`, `mfa_register`, `mfa_login`, not `mfa_login_start`, `mfa_register_start` or `logout`). The second-factor handlers are reached now (`session_take_challenge`, `ov_webauthn_process_login_challenge`). ov_mfa: the comment on freeing the sessions at the end tells the order of the code.
- ov_app: temporary files `.sessions.json.XXXXXX` of a save which never ended (older than 60 s) are removed by `ov_event_session_create`; the doc of `ov_core_client_send_changes` tells that the registration has to be accepted (with TLS too), as the code does; `ov_app_login_test` no longer races with the login worker on `login.queued`.
- ov_vocs_api: the broadcasts of an admin are limited per user (`OV_VOCS_API_BROADCAST_MAX` within `OV_VOCS_API_BROADCAST_WINDOW_USEC` of all its connections, also after a reconnect), not per connection: a reconnect or a second client gave another 10. A broadcast reaching at least one client is a success (one client which could not be sent to made it an error before), the response tells `reached` as one of the control.
- ov_vocs_db: the members LDAP gave a role (`ldap_users`) are set by the import only, as the `ldap` flag of a user: `ov_vocs_db_update_entity_key` / `_delete_entity_key` refuse the key for a role, an update of a role, of the roles of a project or of the projects of a domain keeps the stored ones (a new role gets none), and `ov_vocs_db_api_apply_changes` refuses a change of them (not trusted). Before, an admin chose the members the next import removed.
- fuzz ov_vocs_db: cheap password hashes (scrypt N = 1024) in the harness: 700 inputs a second instead of 2.
- ov_core: a set of the config store which fails to write rolled back its config in memory, but a set of another config which took its JSON meanwhile wrote it to the file: the refused config was used after a restart. After a rollback the store is written once more, newer than such a set.

## Version 4.6.3 - 2026-12-21

### FIXED
- ov_app: create `login.tloop` whenever a DB is configured (even with LDAP enabled) so local DB accounts including `admin` can log in; redact RFC 4568 SDES-SRTP `inline:` keying material in `ov_event_cc.c`.
- ov_interconnect: start SRTP rollover probing at `i = 1` so replayed or duplicate packets from the active epoch (`ROC >= 1`) do not tear down the session.
- ov_net: cancel in-flight `ov_socket_async` requests on the caller thread before detaching busy workers and use monotonic condvar waits; enforce `STARTING` state and require `incoming.lock` for multi-thread `ov_thread_pool`; fix POSIX `connect()` `EINTR` handling, keepalive overflow checks, `get_sockaddr()` port/`!result` validation, and accept-container registration order.
- ov_base, ov_value, ov_worm: atomic acquire/release global cache pointers (`ov_buffer`, `ov_ringbuffer`, `ov_linked_list`), re-entrancy-safe `ov_hashtable_remove()`, YAML merge-key OOM null checks, JSON string-length check before buffer allocation, `SIZE_MAX` worklist guards, `ov_worm` `salt_fits()` `pread()` retry loop and `FS_APPEND_FL` re-application after recovery.
- ov_vocs_db, ov_core, ov_ice, ov_ice_proxy, ov_io, ov_sip, ov_license: strip/deny `users`/`roles`/`loops` on non-admin `OV_VOCS_DB_PROJECT` reads; enforce parent-domain, `mfa_enrol`, and admin-scope policy in `ov_vocs_db_api_apply_changes()`; validate daemon IDs in `web_set_configuration()` and fix pointer UB in `reset_mfa_by_file()`; enforce `deny_private_candidates` on `allow_plain_stun` and SSRC/state checks on RTCP; honor `Connection: close` on 404 WS upgrades; chunk `ov_sip_io_buffer_push()` to bound memory and cleanse password on `ov_sip_ua_create()` success; reject non-string optional license timestamps.
- web client: recreate disposed `ov_WebRTC` wrapper on reconnect; guard WebRTC renegotiation (`getSenders()`, return `null` on error, empty `event.streams`, dispose prior local stream), concurrent `ov_Websocket.connect()`, `MFA_LOGIN` missing session, `EXTEND_SESSION`/logout race, PTT unmute race, Service Worker cache invalidation, component DOM guards, compound secret key masking, and `10*log10(mean_sq)` VAD dB formula.
- packaging & CI: enforce embedded PGP signature in `scripts/sign_packages.sh` (`rpm --checksig`), isolate `/var/log/openvocs/messages` on all worker systemd units, harden `ov_config.sh` two-pass directory/file permissions and upgrade order, escape `OV_DEB_LIBRARIES` in `package_deb.sh`, close `Packages.gz` handle in `build_repo.sh`, run POSIX `-s sh` and `-s bash` `shellcheck` + packaging/release-tag self-tests in `scripts/ci.sh lint`, and include `ov_pcm16s`/`ov_pcm_gen` in `CI_TSAN_LIBS`.
- CI: `scripts/ci.sh` takes the group/others write bits from the test plugins of ov_app, their directory and its parents before the tests (only with `CI` set, by hand it warns): a runner checking out with umask 0000 made `ov_app_plugins` refuse the test plugin (`ov_core_test`, `ov_vocs_api_plugin_test`).

## Version 4.6.2 - 2026-12-21

### ADDED

- ov_sip: `OV_SIP_TRANSPORT_STREAM_MAX_MESSAGE` (64 KiB).
- ov_webauthn: `ov_webauthn_set_relying_party()`: optional `webauthn/rp_id` (a host name or a list of them) and `webauthn/allowed_origins` (`https://` origins). With `rp_id` a challenge is created for one of them only, with `allowed_origins` for a domain one of them is of, and the origin of the browser has to be one of them. Without them (default) nothing changes. Passed on by `ov_auth_set_webauthn_relying_party()`, `ov_app_set_webauthn_relying_party()`, `ov_core_set_webauthn_relying_party()` (ov_cc: `control/webauthn` or `webauthn`), `ov_vocs_api_set_webauthn_relying_party()` (ov_vocs: `webauthn` of the configuration the control assigns), and read by ov_mfa.
- ov_ldap: `OV_LDAP_IMPORT_KEY_LDAP_USERS` (`"ldap_users"`): the members an import of LDAP added to a local role.
- ov_vocs_api: `OV_VOCS_API_BROADCAST_MAX`, `OV_VOCS_API_BROADCAST_WINDOW_USEC`.
- ov_arch: `ov_arch_min_i()` … `ov_arch_min_ull()`, `ov_arch_max_i()` … `ov_arch_max_ull()` (all compilers); the internal macros of `OV_MIN` / `OV_MAX` are `OV_ARCH_MIN_IMPL` / `OV_ARCH_MAX_IMPL`.
- ov_http: `OV_HTTP_MAX_URI_BYTES` (8192).
- ov_test: `ov_test_bind_random_port()`, a socket bound to a port chosen by the system (listening for TCP) and its port, without the race of `ov_test_get_random_port()` (documented as racy).
- ov_ice: `ov_ice_rtp_sender` with `ov_ice_rtp_sender_rebase()` and `ov_ice_rtp_sender_error_log_due()` (`ov_ice_stream.h`), the outbound sequence state of an SRTP stream; field `rtp_out` appended to `struct ov_ice_stream` (allocated by `ov_ice_stream_create()` only).
- ov_ice_proxy: `OV_ICE_PROXY_MULTIPLEXING_SESSIONS_MAX` (4096, was a hard-coded limit) and `OV_ICE_PROXY_MULTIPLEXING_KEEPALIVE_MIN_USECS`.
- fuzz ov_sdp: differential oracle: `ov_sdp_validate(x)` MUST equal `ov_sdp_parse(x) != NULL`, the output of `ov_sdp_stringify` of a parsed session is valid and a fixpoint (parse + stringify again gives the same string, as `ov_sdp_session_copy`); seed of a WebRTC offer.
- ov_rtp: fuzz targets `frame_buffer` and `stream_buffer` (`test/fuzz/ov_rtp`): operations on an `ov_rtp_frame_buffer` / `ov_rtp_stream_buffer` read from the input.

### CHANGED

- ov_sip: a message received over TCP or TLS is at most 64 KiB (`OV_SIP_TRANSPORT_STREAM_MAX_MESSAGE`) unless `ov_sip_transport_config.message.buffer.max_size` is set (before 1 MiB, buffered for each connection). Datagrams keep their limit.
- ov_sip: a status line with a code outside 100 .. 699 (e.g. `SIP/2.0 000`) is no SIP message: the parser refuses it (before, a code 0 made it a request without method, answered with 400).
- ov_sip: `ov_sip_message_create_response()` returns NULL for a message without request method.
- ov_vad: one sender address gets at most a quarter of the new talkers of a loop within a window (before half): flooding addresses leave more to the senders without a talker.
- ov_ldap: an import searches with `ldap_search_ext` / `ldap_result` and counts the entries as they come: one more than the limit (100000) abandons the search, a server which does not keep to the size limit is not read whole.
- ov_auth: the throttle folds the case of user names by a table of its own, independent of the locale (ASCII, Latin-1, Latin Extended-A, Greek, Cyrillic), and takes inner runs of blanks (space, tab, no-break space) as one space. Its tables use the seeded SipHash of ov_base and a quarter as many slots as entries (256 to 16384). A full table evicts the entry of the fewest failures (the oldest of them) first, not the oldest one.
- ov_app: a session created or renewed (`ov_event_session_init_id`, `_renew_id`) is saved by a thread, the login does not wait for the file to be written and synced; a delete still saves before it returns.
- ov_vocs_api: `broadcast` of an admin takes an object of `OV_CORE_ADMIN_MESSAGE_MAX` bytes of JSON at most, 10 within 10 s per connection (else `OV_ERROR_CODE_MAX_ERROR`); `db_get_clients` tells of `OV_CORE_ADMIN_CLIENTS_MAX` (500) clients at most, with `truncated` beside `result`.
- ov_core: the store of the daemon configurations writes its file outside the lock of the store (in the order of the changes): a `get_configuration` does not wait for the disk.
- ov_vocs_db: `ov_vocs_db_is_admin` (internal) takes the lock of the DB itself.
- docs: ov_ldap.h tells that `ov_ldap_free` and `ov_ldap_reconfigure` wait for blocked workers (up to about three network timeouts); ov_core.h tells right who may register as a vocs (an admin of the control or one of `vocs_users`, default ov_vocs, never one of `daemon_users` only).
- ov_arch: the polls of the fallback of `ov_arch_pthread_mutex_timedlock()` (macOS, TSan) start with 50 µs and double up to 1 ms (were 1 ms each).
- ov_arch: `__OV_MIN`, `__OV_MAX` and `__ov_min_*` / `__ov_max_*` (reserved identifiers) are deprecated aliases.
- ov_http: the URI of a request line, parsed or created, may have 8192 bytes (`OV_HTTP_MAX_URI_BYTES`) on each platform, it was `PATH_MAX` (1024 on macOS, 4096 on Linux). A longer one is refused as before (`OV_HTTP_LIMIT_URI`, 414).
- ov_net: `ov_socket_close_local()` closes a socket which is no local one as well (returns 1, nothing unlinked); it returned -1 and left it open (leaked, as callers expect the descriptor to be closed). The return values are documented.
- ov_log: the files of a rotation are created and renamed without the lock of the whole log: a slow disk stops the threads which log to the file rotated (they wait for its end, each file keeps its number of messages), not every thread which logs. A line written without a copy of its descriptor (none left) goes to a copy if one has become free by then; without one it is still written under that lock, as the descriptor may be closed by whoever holds it.
- ov_value: removing a key of a large object renumbers only the entries behind it if they are few (a key added late), all index slots in one pass otherwise: removing 40000 keys from the end takes 5 ms instead of 1 s, in random order 1.2 s instead of 2.8 s (debug build). From the front it stays O(n) per key (the entries keep their order).
- ov_value: `ov_value_pointer_get()` allocates nothing for segments of up to 128 bytes (it allocated a buffer with each call).
- docs: `ov_value.h` tells that NaN and infinite doubles are written as null by the JSON and YAML encoders (unchanged).
- docs: `ov_hashtable.h` warns of the fixed number of buckets (lists, no growth) and tells the bucket of `ov_hashtable_create_c_string()` (SipHash-2-4, all 64 bit modulo); `ov_hash_simple_c_string()` and `ov_hash_pearson_c_string()` are documented as unseeded 8 bit hashes, not for keys of untrusted input.
- ov_loop: the getters of mixer messages (`ov_mixer_msg_acquire_get_username()`, `_get_forward()`, `ov_mixer_msg_join_from_value()`, `ov_mixer_msg_leave_from_value()`, `ov_mixer_msg_volume_get_name()`, `_get_volume()`) refuse a message (a value with `event`) without `parameter`; its top level was read as the parameters. The parameter object itself is still taken. Every producer in this repository (ov_vocs, ov_interconnect, by the builders of ov_mixer_msg) sends `parameter`.
- ov_ice, ov_ice_proxy: the RTP sent is protected with rewritten sequence numbers and timestamps: a jump back of more than 64 or forward of more than 1000 (a mixer restarts, a second sender, one packet far ahead) is rebased, so the sequence libsrtp protects stays continuous. SRTP protect errors are logged at most once a second per stream, with the count of those not logged.
- ov_ice_proxy: the multiplexing proxy honours `timeouts/keepalive pace (usec)`: the mean time between the consent checks of a selected pair (±20 %, within 0.5 s and 10 s); 0 keeps the checks every 4 to 6 s.
- ov_ice_proxy: `limits/deny_private_candidates` false (still the default, LAN deployments rely on it) logs a warning when a proxy is created.
- ov_ice: `ov_ice_free()` called from within a callback of the ICE is refused (logged, returns the instance) instead of freeing memory the caller of the callback still uses; documented in `ov_ice.h`, as well as the SDP of `ov_ice_create_session_offer()` / `ov_ice_create_session_answer()`.
- ov_ice: ports of a port range are searched from behind the one taken last (a rotating cursor) instead of from `min` each time.
- ov_ice: the configuration is read without a copy (about 17 KB) for each STUN request and timer.
- ov_sdp: documented that the strings of a parsed session point into its internal buffer (persist after setting strings of the caller), that `ov_sdp_from_value` builds the session with borrowed strings of the value but returns its own copy, and that `ov_sdp_del_fmtp`/`ov_sdp_del_rtpmap` change the (const) description.
- ov_rtp: `ov_rtp_frame_buffer` keeps the frames of each SSRC in a ring of its own, found by a hash of the SSRC: adding a frame takes constant time for a stream in order (was linear in stages x SSRCs, about 90 us per frame with 256 streams of 50 frames, now about 0.05 us). Behaviour and API unchanged (frames which are not in order are sorted in as before).
- ov_rtp: documented the memory bound of `ov_rtp_frame_buffer` (at most 256 SSRCs of `num_frames_to_buffer_per_stream` frames) and that it is not thread-safe; documented that `ov_rtp_stream_buffer` is one stream (one active SSRC at a time, slots are keyed by the sequence number only).

### FIXED

- ov_net: `ov_socket_async_free()` read `self` after handing it to the last worker (a use-after-free found by ThreadSanitizer).
- makefiles: `-MJ $@.json` of clang is expanded per object again (`OV_COMMON_CFLAGS_MJ`): each compile wrote `.json` of its directory, so `ci.sh lint` had no compile commands.
- ov_vocs_db: the LDAP stubs of the tests are exported again (`-fvisibility=hidden` made ov_ldap call libldap).
- ov_ice_gather_test: GCC `-Werror=sign-compare`; ov_rtp_frame_buffer_test: leak of a dropped frame.
- ov_http: a WebSocket upgrade request with a list of protocols in `Upgrade` (`h2c, websocket`) is accepted, the token case-insensitive; it had to be `websocket` alone.
- ov_http: the cache of HTTP messages is read atomically (`ov_http_message_enable_caching()` while other threads create messages), as the one of WebSocket frames.
- ov_io: the WebSocket close codes 1012 (service restart), 1013 (try again later) and 1014 (bad gateway) of a peer are valid and answered with their code; they were answered with 1002.
- ov_io: a TLS connection switched to another domain by SNI takes the verification (mode, depth), the options and the session tickets of that domain's context too, as nginx: a domain with a client CA (mTLS) asked no client for a certificate if the connection was created with the context of a domain without one.
- ov_net: the handler of the trigger socket of `ov_thread_loop` returns true (stays registered), it returned false (0), the answer of a callback done with its socket; no loop acts on it yet.
- ov_worm: an entry which is no regular file (directory, FIFO, link) under the name of the next part of a day is skipped with an error logged, the record goes to the part after it; it blocked every write of the day. The directory of the files has to be one of the writing user only (0700), documented.
- ov_codec: `ov_codec_enable_resampling()` recognises the built-in codecs (g711, opus, amr_wb, mp3) by their type, not by their id: a plugin installed under the id of a built-in codec at another rate is resampled like any other codec (before, each of its encodes failed and its decode had less room).
- ov_media: `ov_frame_data_list_push_data()` with a frame which is in the list already changes nothing and returns 0 (before, it returned the frame, which the caller then freed while the list still held it).
- ov_sip: a message of `ov_sip_message_pop()` knows its header capacity (`header_allocated`): freed into the cache it is used again (before, each one was thrown away when taken out of the cache).
- ov_mixer: the budget of new streams within a window is charged only once the stream is created: frames of new SSRCs refused for want of room (`streams_per_sender`, all streams in use) no longer use up the budget of their sender.
- ov_pcm_gen: the sinusoid generator reduces its phase steps modulo 2 pi once instead of for each sample: a huge frequency or a tiny wobble period at a long frame took seconds (fmod of huge numbers), now as long as any other.
- ov_codec: the tests of plugins in ov_codec_factory_test are skipped with a message where the test plugin cannot be loaded (no /proc and a directory above the tree writable by others, e.g. macOS /private/tmp).
- ov_ldap: a member LDAP gave a local role (one without `"ldap": true`) is removed again when LDAP no longer has it in the group (or at all, or the group is gone): it is listed in the role's `ldap_users`. Members the role had before LDAP gave them to it stay. Members added by imports before this version are not listed and stay until removed by hand.
- ov_ldap: `OV_LDAP_DEFAULT_NETWORK_TIMEOUT_USEC` and `OV_LDAP_DEFAULT_THREAD_LOCK_TIMEOUT_USEC` are in parentheses.
- ov_auth: the memory check of scrypt parameters is the one of OpenSSL, 128·r·(N+p+2) (was 128·r·(N+p)).
- ov_webauthn: the challenges of a user are counted by an index of their own, not by a scan of all challenges under the lock.
- ov_core: `ov_socket_json_set` and the lists of the daemons take socket 0. A daily LDAP import whose next time cannot be found is tried again in 24 hours, not switched off for good.
- ov_app: a plugin loaded by its path (macOS, or each of the 64 `/proc/self/fd` names taken) is compared by device and inode with the file checked before `dlopen` as well, not only after it.
- tests: ov_vocs_api_plugin_test builds the test plugin of ov_app itself and keeps its files in a directory of `mkdtemp`.
- ov_ice, ov_ice_proxy: after a backward jump of the sequence of the internal sender each outbound packet failed with `srtp_err_status_replay_old`: minutes of silence at the browser.
- ov_ice: `ov_stun_add_fingerprint()`, `ov_turn_create_data()`, `ov_turn_create_send()` and `ov_turn_create_permission()` refuse a frame whose length does not fit the 16 bit length of the STUN header (was cut).
- ov_ice: a Binding request of two ufrags of 256 characters (513 bytes of USERNAME) was refused: the buffer had no room for the terminating zero.
- ov_ice: a failure of `ov_ice_dtls_filter_init()` fails `ov_ice_create()`; `ov_ice_free()` gives the filter back only if it was taken.
- ov_ice: datagrams larger than the 2048 bytes of the receive buffer are dropped instead of being processed cut (`recvmsg`, `MSG_TRUNC`).
- ov_ice: an answer without media description kept the uuid of the session as SDP name (borrowed memory): it is persisted as well.
- ov_ice_proxy: designated initializer `.socket` in `ov_ice_proxy_vocs_session_data` (positional one after `.ssrc`).
- ov_sdp: intermediate SDP strings (ICE credentials, DTLS fingerprints) are set to 0 before they are freed: the buffers of `ov_sdp_stringify` which were too small or failed, the SDP written by `ov_sdp_session_persist`, `ov_sdp_session_copy`, `ov_sdp_from_value` and `ov_sdp_session_to_value`, and the line-end-replaced string of `ov_sdp_session_from_value`.
- ov_rtp: `ov_rtp_app` and `ov_rtp_buffering_io` drop a datagram larger than `OV_UDP_PAYLOAD_OCTETS` (2048) instead of decoding its truncated start as a frame; `ov_rtp_app` checks its handler data before it reads the socket.
- ov_rtp: include guard of `ov_rtp_buffering_io.h` is `OV_RTP_BUFFERING_IO_H` (was `OV_MIXER_IO_H`).

## Version 4.6.1 - 2026-12-20

### FIXED
- ov_mp3: guard against zero Huffman tree nodes in `read_code()`.
- ov_codec: defer `dlclose()` on OOM outside `g_entries_lock` in `ov_codec_factory.c`.
- ov_format: move teardown registration outside `g_master_lock` and free `self->ctx` on key failure in `ov_format_crypt.c`.
- ov_net, ov_worm: retry `read()` on `EINTR` / short reads in `ov_thread_loop.c` and `ov_worm.c`.
- ov_xml: clamp parser limits (`max_nodes`, `max_text_length`, `max_input_size`) to bounded maximums.
- ov_value, ov_os, ov_mixer, ov_ice: atomic hash-seed fallback counter, thread-safe `ov_arch_strerror()`, `clock_gettime()` error checks, and reduced stack `ssrc` buffer.
- fuzz: update `fuzz_http_range.c` for `allow_missing_origin`.
- web client: fix WebRTC/WebSocket/Audio resource & listener leaks, null guards, recursive config cloning, RFC-4122 UUIDv4 generation, circular model import, storage error handling, and remove dead `generateDemo.js` and unused `ov_db.js` admin wrappers.

## Version 4.6.0 - 2026-12-20

### ADDED
- web client: centralized ES-module configuration store (`lib/ov_config.js`) and `AudioWorkletNode` audio activity / VAD processor (`lib/ov_media/ov_audio_worklet_processor.js`) with `AnalyserNode` fallback.
- web client: simplified single-server connection managers (`lib/ov_connection.js`, `lib/ov_media/ov_webrtc_client.js`).

### CHANGED
- ov_net: raised `ov_thread_pool` worker thread cap from 10 to `OV_THREAD_POOL_MAX_THREADS` (256); made `ov_socket_async_free()` non-blocking with a bounded 50 ms join and safe refcounted worker cleanup.
- web client: connects exclusively to a single server (`wss://<host>/api`); simplified `ov_auth.js`, `ov_vocs.js`, `ov_db.js`, `ov_monitor.js`, `ov_log.js`, and Voice Client views accordingly.

### REMOVED
- web client: removed `config_vocs.js` and legacy `default_config.js` configuration loading as well as multi-server failover/switching (`ov_websocket_list.js`, `ov_webrtc_list.js`, backup-server relogin dialog).
- web client: removed SIP and Recorder extensions (`src/HTML/extensions/` and related UI/library hooks).

## Version 4.5.8 - 2026-12-20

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
- ov_app_plugin_host: `licensed`, whether a license store checked the plugin; the plugins of openvocs-pro refuse to start without it. `OV_APP_PLUGIN_VERSION` is 4 (with `is_service_admin`): plugins of version 3 are not loaded.
- ov_os: `ov_os_protect_process()`, called at the start of each service: not dumpable (`PR_SET_DUMPABLE` 0, not with a sanitizer), the other services of the user `openvocs` read neither its memory nor files through its `/proc/<pid>/root`.
- ov_domain: `hsts/subdomains` (default true; false: `Strict-Transport-Security` without `includeSubDomains`).
- ov_app: the reply of a password login with MFA has `"mfa_required": true`.
- CI: shellcheck of ov_config.sh, the scripts of the packages and of the CI (`lint`).
- ov_peer_login: `ov_peer_login_local_from_value()`, `ov_peer_login_local_apply()`: `control/service/login/path` (default `password_media`) and `control/service/plaintext` of the local configuration.
- ov_sip_dialog: `ov_sip_dialog_verify_request()`, `ov_sip_dialog_accept_request()`; ov_sip_auth: `ov_sip_auth_verify_request()` (realm, uri, nonce, digest, then the replay tracker; `require_qop`).
- ov_config.sh, packages: `/var/lib/openvocs/license` and `/var/log/openvocs/messages` (openvocs, 0700) are created: the unit of ov_cc_vocs hides them (`InaccessiblePaths=-` skips a missing path, ov_cc_vocs could have created it).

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
- **ov_io: `webserver/require_origin` is true by default**: a WebSocket upgrade without `Origin` is refused. Clients which are no browser (scripts at the web API) need `"require_origin": false`.
- ov_io: the Content-Security-Policy allows no inline style (`style-src 'self'`); the views of the web client link their stylesheets, the entry page has `css/index.css`, the icons have no style attributes; ov_mfa has no inline handlers. A file of an unknown type is `application/octet-stream`, whole or as a range (was `text/plain`).
- `/etc/openvocs` is `root:openvocs` 0755 (was 1775): nobody but root creates entries in it.
- systemd: the daemons but ov_cc and ov_cc_vocs have `/var/log/openvocs` read only (they log to the journal), not only `fail2ban.log`, which was writable while it was missing at their start.
- packages: modes of their files independent of the umask of the build (readable by all, written by root), `ov_config.sh` 0755 in the rpm as well.
- localdist: the pages of the views of the extensions (stub data, inline scripts) are not installed.
- ov_sip_transaction: a server transaction answers 16 retransmissions of its request at most.
- ov_ice: a request with the credentials from a source which gets no answer (`deny_private_candidates`) changes no role.
- ov_sip_message: a message of the cache keeps the header limit asked for, not the larger one it was allocated with.
- ov_vocs_db_api: the limit of `db_check_id_exists` is one bucket per user (two slots of its hash, taken over once full), not shared by users of one slot.
- web client: a request fails after 6 periods of `SIGNALING_REQUEST_TIMEOUT` without an answer; a message which is no JSON is ignored; a login reply with neither a session nor `mfa_required` is an error.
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
- **ov_cc_mixer, ov_cc_vad, ov_cc_ice_proxy: the password file and `plaintext` of the login at the manager are of the local configuration only** (`control/service/login/path`, `control/service/plaintext`); those of a configuration of ov_cc are ignored with a warning. A manager it assigns is reached by TLS, by TCP only on loopback. ov_cc_interconnect: `plaintext` local only. A control which named another file than `password_media` needs `control/service/login/path` locally.
- ov_sip_ua: a 2xx without ACK is sent again 6 times at most over UDP while nothing of the dialog came back; a call without ACK ends locally, no BYE to a Contact or Record-Route nobody confirmed. INVITEs have to be authenticated before they are answered (header).
- ov_sip_transaction: the timer is set again in O(1) per message, not by a scan of all transactions.
- ov_sip_ua: a re-INVITE takes CSeq and target with its 2xx only, a BYE its CSeq once accepted; an in-dialog OPTIONS takes no CSeq.
- ov_sip_transport: a multicast or unspecified `maddr` or host is not resolved.
- ov_ice: peer reflexive pairs of a host the peer was seen at have a bound of their own (replays from spoofed hosts no longer block a new port of the peer), as ov_ice_proxy.
- ov_ice, ov_ice_proxy: no STUN error response (487 included) to a source refused by `deny_private_candidates`; authenticated 487s are limited per source address.
- ov_interconnect: an SSRC the remote replaced is refused until the next SRTP keys (no replay by announcing it again), 4096 at most (`OV_INTERCONNECT_SESSION_RETIRED_SSRCS_MAX`).
- ov_vocs_db_api: `db_verify`, `db_create`, `db_update` and `db_update_key` take a token of the bucket of `db_check_id_exists` for each id in use in another scope, refused (`AUTH_RATE`) with an empty one: they listed the ids of other domains without a limit.
- ov_mfa: the challenges of login and registration are bound to the session they were issued for; the password alone does not mark the connection as logged in (ov_io), the second factor or the first registration does.
- ov_app: plugins are loaded only if each directory up to `/` belongs to root or the user of the service and nobody else writes to it, from the path without links.
- ov_app: with MFA, `login_update` renews the session of the user of the connection only.
- ov_cc_mixer: not dumpable as one of a manager (`-h`, `-p`) as well. ov_peer_login does not warn about a password file `root:openvocs` 0640.
- systemd: ov_cc_vocs has no access to `/var/log/openvocs/messages`, the messages of ov_cc (it removed or replaced them before).
- ov_config.sh, run by a package: the configuration of 4.5.7 (of openvocs) is made `root:openvocs` on each host, also of services only and with nothing missing (`ov_config_service.sh` runs it for an entry of `/etc/openvocs` not of root or writable by others). The Debian packages set their directories below `/etc/openvocs` to `root:openvocs` 0750 as the rpm.
- ov_config.sh: the owner of what it created in directories of openvocs is changed by name, not of a file with a second name (hard link).
- **ov_io: `ov_io_https_config.require_origin` is `allow_missing_origin`** (the inverse): a configuration of zeros refuses WebSocket upgrades without `Origin`. The JSON key `require_origin` stays.
- ov_io: an `https://` origin of `csp/origins` is part of `connect-src` as `wss://` as well (CSP3 does not match one by the other): the pages of a backup server reach its WebSocket.
- ov_io: a private key `root:openvocs` 0640 (ov_config.sh) is not warned about; one readable by the group of another owner, writable by its group or accessible by everybody is.
- web client: incoming and outgoing events are not logged by default (`DEBUG_LOG_INCOMING_EVENTS`, `DEBUG_LOG_OUTGOING_EVENTS` false; the log goes to ov_cc); `ov_log` masks `pass`, `secret`, `token`, `pin` and numbers of these keys as well, and the SRTP keys of SDP (`inline:`); `?host=` is a name only (`[A-Za-z0-9._:@-]`).
- localdist: the style guide (`HTML/documentation`), the former `app/index.html`, the demo data of `lib/test` and the notes of manual tests are not installed.
- docs: the keys and passwords of `/etc/openvocs` are `root:openvocs` 0640 (SECURITY.md said 0600), `fs.protected_hardlinks`.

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
- ov_config.sh: the files of the script of 4.5.7 were checked before they were moved (`/var/lib/openvocs/ov_config`, which openvocs could swap meanwhile), and links within were followed as root later (backups of the DB move). They are moved first and checked then, links within removed, backups replace what is there.
- ov_config.sh: `service_name` read the former `/var/lib/openvocs/ov_config/parameters`, not `/var/lib/openvocs-config/parameters` (a name chosen was lost after the update, and openvocs could set it).
- ov_config.sh: the DB of ov_cc of 4.5.7 was not moved on openSUSE (the rpm sets `/etc/openvocs/ov_cc` to `root:openvocs` 0750 before `%post`).
- ov_vocs_db_api: the admin of a project allowed the first authenticator (`mfa_enrol`) of a user through the users of the project (`db_update` / `db_update_key` of a project), not only directly.
- ov_app_plugin_host: `is_service_admin` was appended without a new `OV_APP_PLUGIN_VERSION`: a plugin which uses it read beyond the host of an older ov_cc.
- ov_webauthn: the first registration removed `mfa_enrol` with the DB locked, which takes the lock of the persistance (a snapshot takes them the other way round: the event loop stalled); a registration which failed to be saved lost the allowance as well.
- openSUSE: the update from 4.5.7 put a copy of the former DB of ov_cc (password hashes of that time) back to `/etc/openvocs/ov_cc/auth` after it was moved (`%posttrans`).
- ov_config.sh: `service_name` ran before the directories were set: the name of the last run was not read (`hostname -f` was used); of 4.5.7 the one of the former directory, before it is moved. The DB move read the configuration by its path (a link put there meanwhile), it is read once, without following a link.
- web client: the number pad of the SIP extension failed on small screens (`style.display = none`); a role id with `'` or `]` broke the navigation (CSS selector, `CSS.escape`); `logout()` kept extending the session; the mute key name is text, not HTML.
- ov_mfa page: it worked at `/` only (the WebSocket of the URL of the page, with its path and query), `send()` without a connection threw.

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