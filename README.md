<!--
SPDX-FileCopyrightText: 2025 German Aerospace Center (DLR)
SPDX-License-Identifier: Apache-2.0
-->

# **O P E N V O C S ®** 
##### Last Update 2026-12-25 - OPENVOCS® 4.8.0

[![CI](https://github.com/openvocs/openvocs/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/openvocs/openvocs/actions/workflows/ci.yml)
[![Packages](https://github.com/openvocs/openvocs/actions/workflows/packages.yml/badge.svg?branch=main)](https://github.com/openvocs/openvocs/actions/workflows/packages.yml)
[![Nightly](https://github.com/openvocs/openvocs/actions/workflows/nightly.yml/badge.svg)](https://github.com/openvocs/openvocs/actions/workflows/nightly.yml)
[![Release](https://img.shields.io/github/v/release/openvocs/openvocs?sort=semver)](https://github.com/openvocs/openvocs/releases)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)


---
## Table of Content {#table-of-content}
<!--* -->
* [1. Introduction to OPENVOCS®](#Introduction)
* [2. Description and general overview](#Description)
* [3. Installation](#Installation)
    * [3.1 Installation - Linux](#Installation_linux)
    * [3.2 Installation - Base system](#Installation_baselinux)
    * [3.3 Tests](#Tests)
* [4. HowTo OPENVOCS services](#OV_service)
* [5. The OPENVOCS API](#OV_api)
    * [5.1 Client API](#client_api)
    * [5.2 Plugins](#plugins)
    * [5.3 Licenses of modules](#module_licenses)
* [6. Citation](#Citation)
* [7. Contributors](#Contributors)
* [8. Contact](#Contact)
* [9. Licenses](#Licenses)

---
## [1. Introduction to OPENVOCS®][toc] {#Introduction}
OPENVOCS® is a pure software-based voice communication system developed within the department 'Space Operations and Astronaut Training'. It was developed especially for space mission operations. Therefore, the voice communication is organized via voice loops (multiple audio conferences held in parallel). The underlying system concept is a simple server-client structure. The voice interface can operate from within a standard internet browser (**Note** Firefox is tested and recommended, other browser also work, may lead to unexpected behavior).

The following sections provide a detailed guide to build, install and use OPENVOCS®.

## [2. Description and general overview][toc] {#Description}

The sources are found under src:
1. **lib**          core libraries
2. **service**      services using the libraries
3. **tools**        supporting development tools
4. **HTML**         html clients used for OPENVOCS®

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) tells how the services work together, and what happens inside.

### Service Architecture & Interaction

OPENVOCS® is built as a set of collaborating services that can run on a single host or distributed across multiple machines:

![OPENVOCS Community Service Architecture](docs/services_architecture.svg)

At a high level, the services interact across three separated planes:

1. **Control & Configuration (`ov_cc`):** All services (`ov_cc_vocs`, `ov_cc_ice_proxy`, `ov_cc_mixer`, `ov_cc_vad`, `ov_cc_merge`, and `ov_cc_interconnect`) connect out to `ov_cc` over mTLS (`:11600`) to fetch their configuration and forward logs. Administrators manage configurations, users, roles, loops, layouts, and LDAP imports via the `ov_cc` web interface (`:1445`). Once running, services keep operating even if `ov_cc` is temporarily offline.
2. **Signaling & Orchestration (`ov_cc_vocs`):** Voice clients connect to `ov_cc_vocs` over HTTPS/WebSocket (`:443 /api`) to authenticate, select a role, and join or talk on voice loops. `ov_cc_vocs` enforces permissions based on the database received from `ov_cc` and coordinates the worker services (`ov_cc_ice_proxy` on `:11601`, `ov_cc_mixer` on `:11602`, `ov_cc_vad` on `:11603`, and `ov_cc_merge` on `:11614`) — it never processes audio itself.
3. **Decoupled Audio & Media (`ov_cc_ice_proxy`, `ov_cc_mixer`, `ov_cc_vad`, `ov_cc_merge`, `ov_cc_interconnect`):**
   - **WebRTC ingress/egress (`ov_cc_ice_proxy`):** Terminates each browser's WebRTC connection (ICE + DTLS-SRTP). Incoming speech from a user is forwarded as plain Opus RTP to the multicast group(s) of the loop(s) the user is currently talking on; outgoing audio from the user's mixer is encrypted and sent back to the browser.
   - **Per-user mixing (`ov_cc_mixer`):** One mixer process is assigned per active user. It joins the multicast groups of all loops the user listens to, mixes all other talkers every 20 ms (applying AGC and loop volume while filtering out the user's own SSRC), and sends the resulting personal mix via unicast RTP to the user's session socket on `ov_cc_ice_proxy`.
   - **Voice Activity Detection (`ov_cc_vad`):** Listens to all multicast loop groups and notifies `ov_cc_vocs` whenever speech starts or stops on a loop so clients can display live activity indicators.
   - **Merging loops (`ov_cc_merge`):** Forwards the audio of two loops to each other for as long as users have merged them. Whoever may talk in both loops can merge them, every client shows it, and every user can end it.
   - **Instance bridging (`ov_cc_interconnect`, optional):** Connects selected multicast loops between two OPENVOCS® instances using TLS signaling (`:11606`), DTLS-SRTP media (`:11607`), and dedicated per-loop mixer processes.

Because every voice loop is an independent multicast RTP group, additional components (such as recorders, SIP gateways, or PBX integrations) can participate in loops without modifying the core services. For an in-depth walkthrough, see [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

### lib
The libraries provide the core functions to build services for an OPENVOCS® system, each with its tests. Some of them are:

| library | content |
|---|---|
| ov_base, ov_log, ov_value | basic data structures, logging, and values with their JSON, YAML, TOML and CBOR parsers |
| ov_net, ov_io, ov_http | event loop, sockets, TLS, web server and websockets |
| ov_app, ov_auth, ov_webauthn, ov_ldap | events of the API, plugins, login with password, second factor or LDAP |
| ov_ice, ov_ice_proxy, ov_rtp, ov_sdp | WebRTC media of the clients |
| ov_mixer, ov_codec, ov_mp3, ov_amr_wb, ov_vad | audio mixing, codecs, voice activity detection |
| ov_vocs_db, ov_vocs | users, roles and loops, and the voice communication itself |
| ov_core | control of all services |

### Service
Each service is a program on top of the libraries. They are described in [4. HowTo OPENVOCS services](#OV_service), and most of them have a README of their own in src/service.

### Tools
Tools are executable helper programs for development, tests and operation, e.g. to create the hash of a password (ov_password) or to check configurations (ov_domain_config_verify).

### System requirements

Generally, the more resources provided, the more users will be able to speak in parallel without service degradation.

#### Load test
**100 clients at the same time** worked without impaired audio on a virtual machine with 4 cores and 4 GB RAM (Debian 13, arm64, Apple M6 host, OPENVOCS® 3.0.1, December 2026). They were simulated, sent audio all the time and listened to 5 loops with 3 speakers, or 10 loops with 8 speakers, for 2 x 10 minutes each. From 120 clients on there were short dropouts. Other hardware may give other results.

## [3. Installation][toc] {#Installation}

Building OPENVOCS® is straight forward and requires 3 steps:

1) install required dependencies \
2) source env.sh to setup the build environment \
3) run make

### [3.1. Installation - Linux][toc] {#Installation_linux}
#### Installing required libraries

To build OPENVOCS® some libraries must be present.
There are lists of them for Debian, Ubuntu, Raspberry Pi OS and openSUSE Leap 16. For other distros you may install the required libraries manually.
To show required libraries you may use:

```
source env.sh
scripts/show_packages.sh debian
```

To install all required libraries use:

```
for item in `./scripts/show_packages.sh debian`; do sudo apt install -y $item; done
```

Ubuntu, and openSUSE Leap 16:

```
for item in `./scripts/show_packages.sh debian ubuntu`; do sudo apt install -y $item; done
for item in `./scripts/show_packages.sh suse leap`; do sudo zypper install -y $item; done
```




You will have to take into consideration that OPENVOCS® creates abundantly lot of logging, which might cause problems if you do not restrict the size of the logs retained.
You will have to ensure you got access to the systemd journal if you want to inspect the logs.

#### Building OPENVOCS®

The first step on building OPENVOCS® is to source the environment variables. This should be done using:

```
source env.sh
```

Once the environment is ready OPENVOCS® may be built using:

```
make
```

This will build the whole project.

#### Cleaning up a build

To cleanup a build use:

```
make clean
```

---

### [3.2 Installation - Base system][toc] {#Installation_baselinux}
To install the base system you should build a package for your distribution. Supported distributions are Debian 13, Ubuntu 24.04 and 26.04, and openSUSE Leap 16.0. Build it on the distribution it is for: it depends on the versions of the libraries found there.

#### Build the packages

```
make deb      # Debian, Ubuntu
make rpm      # openSUSE Leap
```

The packages are put into ./build.

#### The packages

Since version 4.5.0 each service is a package of its own. Install all of them on one
server, or only some of them on each host.

| Package | Content | Depends on |
|---|---|---|
| `openvocs-common` | libraries, tools (ov_password, ov_cc_log, LDAP import ...), /etc/openvocs/ov_config.sh, the user openvocs, openvocs.target | the libraries of the distribution |
| `openvocs-cc` | ov_cc, ov_cc.service, its web page (/srv/openvocs/ov_cc), the example users (/usr/share/openvocs/ov_cc/auth) | openvocs-common |
| `openvocs-vocs` | ov_cc_vocs, ov_cc_vocs.service, the web client (/srv/openvocs/HTML) | openvocs-common |
| `openvocs-ice-proxy` | ov_cc_ice_proxy, ov_cc_ice_proxy.service | openvocs-common |
| `openvocs-mixer` | ov_cc_mixer, ov_cc_mixer.target, ov_cc_mixer@.service | openvocs-common |
| `openvocs-vad` | ov_cc_vad, ov_cc_vad.service | openvocs-common |
| `openvocs-merge` | ov_cc_merge, ov_cc_merge.service | openvocs-common |
| `openvocs-interconnect` | ov_cc_interconnect, ov_cc_interconnect.target and the units of its mixers | openvocs-common, openvocs-mixer |
| `openvocs` | nothing, it installs all packages above | all of them |
| `openvocs-services`, `openvocs-config` | nothing, transitional (deb) for an update from 4.4.2 and before; may be removed | openvocs |

All of them need the same version of openvocs-common.

#### Install

Everything on one server:

```
sudo apt install ./build/openvocs*_<version>-<release>_*.deb             # Debian, Ubuntu
sudo zypper install --allow-unsigned-rpm build/openvocs*-<version>-<release>.*.rpm   # SUSE
```

(`--allow-unsigned-rpm` is for packages built without a key. How to verify and install the
signed ones of a release is told in [docs/Installation.md](docs/Installation.md), section 5.)

From a repository of your own with the packages it is `sudo apt install openvocs` or
`sudo zypper install openvocs`.

A single service, e.g. only the mixers on a media host:

```
sudo apt install ./build/openvocs-common_<version>-<release>_<arch>.deb \
    ./build/openvocs-mixer_<version>-<release>_<arch>.deb
sudo zypper install --allow-unsigned-rpm build/openvocs-common-<version>-<release>.*.rpm \
    build/openvocs-mixer-<version>-<release>.*.rpm
```

or `sudo apt install openvocs-mixer` (`zypper install openvocs-mixer`) from a repository.

#### The configuration

Each service package creates the default configuration of its service when it is
installed or updated, if there is none:

- An existing configuration is kept as it is, nothing is created or changed, the owners
  of its files neither.
- A missing one is created by `/etc/openvocs/ov_config.sh --service <name>` (cc, vocs,
  ice_proxy, mixer, vad, merge or interconnect), with the name of the last run of ov_config.sh,
  or else the name of the host (`hostname -f`). It creates only missing files, and never
  replaces one: the certificates and passwords the service needs, and its config files.
  What it creates in /etc/openvocs belongs to root:openvocs (the services read it, none
  changes it), what the services write to openvocs. For ov_cc it also moves the DB of 4.5.7
  and before from /etc/openvocs/ov_cc to /var/lib/openvocs/ov_cc/db (ov_cc is stopped
  for it, and started again).
- ov_cc: /etc/openvocs/ov_cc/config.json, ov_cc/domains/domain.json and
  /var/lib/openvocs/ov_cc/config_store.json. Its DB (users, roles, loops) is
  /var/lib/openvocs/ov_cc/db/auth: if there is none, the example users of the package
  (/usr/share/openvocs/ov_cc/auth) are copied there. The DB is no file of a package: an
  update never brings back what was removed at ov_cc. It sets a random password of the user admin.
  The password is not shown (the output of an installation ends up in the logs of apt
  and zypper): it is in /var/lib/openvocs-config/admin_password, readable by root
  only. Read it, log in, and remove the file:

  ```
  sudo cat /var/lib/openvocs-config/admin_password
  sudo rm /var/lib/openvocs-config/admin_password
  ```
- ov_cc_vocs, ov_cc_ice_proxy, ov_cc_mixer, ov_cc_vad, ov_cc_merge, ov_cc_interconnect share
  /etc/openvocs/config.yaml, which tells them how to connect to ov_cc: the second of them
  finds it and changes nothing. ov_cc_vocs also gets ov_cc_vocs/domains/domain.json, ov_cc_vocs
  and the ICE proxy the certificate /etc/openvocs/certificate/`<name>`.crt and .key.
- The services are neither enabled nor started. An update does not restart the services
  which run: restart them to use the new version,
  `sudo systemctl restart openvocs.target` (or the unit of the service), and
  `ov_cc_interconnect.target` where it is installed.
- `OV_CONFIG_SKIP=1` (e.g. `sudo OV_CONFIG_SKIP=1 apt install openvocs`) creates no
  configuration at all, e.g. when an image is built for several hosts: it would contain
  the keys and passwords of one. Run ov_config.sh on each host then.

If this fails (the installation goes on anyway, and tells it), or for another name of the
server, run ov_config.sh by hand, see below. Details are in
[docs/configuration.md](docs/configuration.md#packages-and-the-default-configuration).

The package of a module with a daemon of ov_cc, which reads /etc/openvocs/config.yaml,
depends on `openvocs-common` (`>= 4.8.0`, `<< 4.9`) and creates that file in its postinst (%post) if
it is missing, as the mixer does:

```
[ -x /usr/lib/openvocs/ov_config_service.sh ] &&
    /usr/lib/openvocs/ov_config_service.sh daemon || true
```

#### Update from 4.4.2 and before

This is about the packages only. The configurations of 4.6 and older are not supported any
more, they are created anew: see [docs/Upgrade.md](docs/Upgrade.md).

Up to version 4.4.2 there were three packages: `openvocs` (the software),
`openvocs-services` (the units of systemd) and `openvocs-config` (ov_config.sh and the files
it starts with). An update (`apt install ./build/openvocs*.deb`, `apt upgrade`,
`zypper install ...`) installs the new ones together: `openvocs` installs every service
package now. The files move to the new packages, the configuration stays as it was:

- programs, libraries and tools: to openvocs-common and the package of each service
- the units of systemd: to the package of their service (openvocs.target to openvocs-common)
- ov_config.sh: to openvocs-common
- the DB of ov_cc (/etc/openvocs/ov_cc/auth up to 4.5.7, with the example users) stays as
  it is, no package has it any more; ov_config.sh moves it to /var/lib/openvocs/ov_cc/db

`openvocs-services` and `openvocs-config` are empty then, remove them if you like (dpkg
removes openvocs-config by itself, zypper both). The DB of ov_cc stays, a purge of them
or of openvocs-cc included.

Debian, Ubuntu: the services which run go on with the former version, restart them. SUSE:
the removal of openvocs-services stops openvocs.target, the update starts what ran
before again at its end, with the new version.
openvocs.target starts only the services which are installed (`Wants=` instead of `Requires=`).

Up to version 4.0.3 there was one package with everything. The directory
/etc/openvocs/ov_mc_vocs is not used any more. After an update stop the services and run
ov_config.sh once, with the same parameters as before: it moves the certificate to
/etc/openvocs/certificate, the password of the services to /etc/openvocs/services, the
domain to /etc/openvocs/ov_cc_vocs and the copy of the users to /var/lib/openvocs/ov_cc_vocs,
and changes the configurations. Until then the services go on with the former files (the
packages do not create a configuration while it is there).

OPENVOCS® is now installed within your system. Important folders are /etc/openvocs (configuration), /var/lib/openvocs (state of the services) and /srv/openvocs/HTML (HTML sources).

#### Create an SBOM

```
make sbom
```

This writes the SBOM (software bill of materials, CycloneDX 1.6) of the last build to `build/openvocs-<version>-<distribution>-<arch>.cdx.json`: the packages of the libraries linked, with their versions, and the third party code within this repository. Run it after the build, on the distribution the package is for. It fails if a library or a third party file is not known to `scripts/sbom.py`: add it there.

#### Finish the installation

The packages created a configuration with the name of the host. To create it for another
name of the server, run the configuration script:

```
cd /etc/openvocs
sudo ./ov_config.sh <name of the server>
```

Use the name of the server the users type in, not its IP address: the login at ov_cc requires a second factor (WebAuthn), which browsers refuse at an IP address. The name has to resolve to the network address of the server, at the server itself as well: with 127.0.0.1 (see /etc/hosts) browsers get no audio.

This will preconfigure all of the configuration files:

- /etc/openvocs/ov_cc/config.json
- /etc/openvocs/config.yaml (shared by ov_cc_vocs, ov_cc_ice_proxy, ov_cc_mixer, ov_cc_vad, ov_cc_merge and ov_cc_interconnect)
- /var/lib/openvocs/ov_cc/config_store.json

In addition it will generate a certificate, which may be used for OPENVOCS® operations.
**NOTE**: feel encouraged to use your own certificates for OPENVOCS®, if necessary: replace
/etc/openvocs/certificate/`<name of the server>`.crt and .key. They are kept, if the script runs again.

No STUN server is configured. If the system is behind a NAT, name one of your own:

```
sudo OV_STUN_HOST=<your stun server> ./ov_config.sh <name of the server>
```

With the package openvocs-recorder installed, `SETUP_RECORDER=yes` creates the configuration
of the recorders as well, /etc/openvocs/recorder/config.json, and loads their plugin at
ov_cc_vocs:

```
sudo SETUP_RECORDER=yes ./ov_config.sh <name of the server>
```

The SIP gateway and the PBX use /etc/openvocs/config.yaml, and are configured at ov_cc.

ov_cc_vocs, ov_cc_ice_proxy, ov_cc_mixer, ov_cc_vad, ov_cc_merge and ov_cc_interconnect connect to ov_cc and get their
configuration from there. /etc/openvocs/config.yaml only tells them how to connect. ov_cc keeps the
configurations in config_store.json, an admin may change them at the
web page of ov_cc. If the script runs again with the same parameters, all configuration
files stay as they are, with whatever was changed. With other parameters it replaces
them, and keeps the former ones at /var/lib/openvocs-config/backup. A new version of
the script which would create other files keeps yours as well, and tells where the new
ones are.

The certificates and the passwords the services use at ov_cc are created in
/etc/openvocs/services, once: `password_vocs` is the one of ov_cc_vocs, which gets the
password hashes of all users, `password` the one of all other services. ov_cc is available at `https://<name of the server>:1445`.

It creates /etc/openvocs/services/password_media (`root:openvocs`, mode 0640): the
services (mixers, VAD, merge service, ICE proxy) log in at ov_cc_vocs with it. It is created
once and kept, if the script runs again.

The script sets a random password for the user admin, and shows it once at its end
(run by a package, `--service cc`, it writes it to
/var/lib/openvocs-config/admin_password instead, see above).
The passwords of the example users installed (user1 ... user10) are their user
names: change them before any operational use.

To finish the installation you should restart the systemctl daemon

```
sudo systemctl daemon-reload
```

#### Start the system
To start the OPENVOCS® system use:

```
sudo systemctl enable --now openvocs.target
```

It is started with each boot then (`start` instead of `enable --now` starts it once).

This is the final target for OPENVOCS® within your systemd configuration. openvocs.target will start all subtargets and subservices, but the interconnect, which is optional: `ov_cc_interconnect.target`.

Then the system is available at:

- `https://<name of the server>` for the users
- `https://<name of the server>:1445` (ov_cc) to configure the services, users, roles and loops

#### Example: the mixers on a host of their own

ov_config.sh configures all services of one host, connected over 127.0.0.1. Services on
other hosts work, but need some changes by hand. Here host A has ov_cc, ov_cc_vocs, the
ICE proxy, the VAD and the merge service, host B the mixers (A and B are the names of the hosts, `<A>` the
network address of A):

1. On A: `sudo apt install openvocs-cc openvocs-vocs openvocs-ice-proxy openvocs-vad openvocs-merge`
   (creates the configuration with the name of A).
2. On B: `sudo apt install openvocs-mixer` (creates /etc/openvocs/config.yaml and
   /etc/openvocs/services with certificates and passwords of its own).
3. Copy from A to B, into /etc/openvocs/services: `control.crt`, `services.crt`,
   `services.key`, `password` and `password_media` (`root:openvocs`, mode 0640, as
   ov_config.sh makes them). Then both hosts trust each other, and B logs in with the user of A.
4. ov_cc listens at 127.0.0.1:11600, with a certificate for 127.0.0.1: set
   `control/socket/host` of /etc/openvocs/ov_cc/config.json to `<A>`, create a new
   `services/control.crt` and `control.key` for that address (`subjectAltName = IP:<A>`,
   e.g. remove both and change `IP:$CONTROL_HOST` in ov_config.sh, or use openssl), and
   copy the certificate to B again. On A and on B set `control/socket/host` of
   /etc/openvocs/config.yaml to `<A>`: 127.0.0.1 is not served any more.
5. At the web page of ov_cc (`https://A:1445`): add a configuration of type mixer with the
   name of B (`control/name` of its config.yaml) as the one of A, and set the socket of the
   mixers of the vocs (`backend/socket`) and `mixer/manager` of B to `<A>`. TLS is not
   available for this connection: the password and the messages are in the clear, use a
   protected network or a tunnel (e.g. WireGuard) between the hosts. It is refused unless both
   ends allow it: `"plaintext" : true` next to `backend/socket` of the vocs, and
   `plaintext: true` in `control/service` of /etc/openvocs/config.yaml of B (one which is set
   at ov_cc is ignored), see [docs/configuration.md](docs/configuration.md).
6. On A `sudo systemctl enable --now openvocs.target`, on B
   `sudo systemctl enable --now ov_cc_mixer.target`.

#### Building OPENVOCS® library

The first step on building OPENVOCS® is to source the environment variables. This should be done using:

```
source env.sh
```

Once the environment is ready OPENVOCS® may be built using:

```
make && make target_install_lib
```

This will build the whole project and install the library packages at:

- /usr/local/include/openvocs/
- /usr/local/lib/openvocs/
- /usr/local/lib/pkgconfig/

### [3.3 Tests][toc] {#Tests}

```
source env.sh
scripts/ci.sh plain
```

builds the project and runs all tests. The other steps (sanitizers, fuzzing, static analysis, conformance of the parsers, coverage) are described in CONTRIBUTING.md.

The tests above are the ones of the libraries. Two steps start the services as they are built, at one host, within a temporary directory and on free ports:

```
scripts/ci.sh smoke
scripts/ci.sh e2e
```

- `smoke` (scripts/smoke_test.py): each service starts and ends. ov_cc is started with a DB and the configurations of its services, which connect to it with their certificates, get their configuration and find each other.
- `e2e` (scripts/e2e_test.py): ov_cc, ov_cc_vocs, ov_cc_ice_proxy, ov_cc_vad, ov_cc_merge, three ov_cc_mixer and two ov_cc_interconnect work together for voice clients. A client of the test is a websocket of the [Client API](#client_api) and, for its audio, test/e2e/ov_e2e_media_client.c instead of a browser (ICE, DTLS, SRTP, Opus). It checks login, roles, loops and their permissions, the messages the other clients get, that the audio of one client reaches the multicast group of the loop, the voice detection and the ears of another client, that two loops are merged and separated again, that two connected interconnects carry the audio of a loop in both directions, and what happens if ov_cc, a mixer or the ICE proxy is gone and back.

The audio between the services is multicast: where it is not delivered (some containers) `e2e` skips these checks, with a line `[SKIPPED]` for each one; with `OV_E2E_MULTICAST=1` it fails instead. `OV_TEST_KEEP=1` keeps the configs and logs of the services. The interconnect takes password files named by ov_cc below /etc/openvocs/services only, and the default file of the mixer, the ICE proxy, the voice detection and the merge service is there; for these tests test/e2e/ov_e2e_password_dir.c, loaded into the services, makes this a directory of the test.

`test/benchmark/json/run.sh` compares the speed of the JSON parser with the ones of other libraries, see the README there.

---

## [4. HowTo OPENVOCS® services][toc] {#OV_service}
The OPENVOCS® service tree will look as follows:
```
openvocs.target
|__ ov_cc.service
|__ ov_cc_vocs.service
|__ ov_cc_vad.service
|__ ov_cc_merge.service
|__ ov_cc_ice_proxy.service
|__ ov_cc_mixer.target
    |__ ov_cc_mixer@.service
```
ov_mfa, a login with a second factor (WebAuthn), is built with the project, but not part of the packages.

### openvocs.target
Main target for OPENVOCS®. Should be used to start, stop, restart the whole system. (Where the interconnect is installed, ov_cc_interconnect.target as well.)

### ov_cc.service
The control of OPENVOCS®. The services ov_cc_vocs, ov_cc_ice_proxy, ov_cc_mixer, ov_cc_vad, ov_cc_merge and ov_cc_interconnect log in there, get their configuration and send their log messages. Users, roles, loops, layouts and passwords are changed there only, the import from LDAP included.

### ov_cc_vocs.service
The main service of OPENVOCS®: the web server and the API of the clients, the users, roles and loops it gets from ov_cc, and the manager of the ICE proxies, the mixers, the voice detection and the merge service. It starts them with the configuration it gets from ov_cc.

### ov_cc_interconnect.target
Not part of openvocs.target: connects loops with another OPENVOCS® instance, see src/service/ov_cc_interconnect/README. It gets its configuration from ov_cc and starts its mixers itself.

### ov_cc_vad.service
This service is the voice activity indication service and used exclusively for this purpose. It gets its configuration from ov_cc. If voice activity indication is not working as expected you may reset this service.

### ov_cc_merge.service
This service forwards the audio between loops the users have merged. It gets its configuration from ov_cc, and the merges from ov_cc_vocs. While it is not running the clients show merged loops without audio exchange, see src/service/ov_cc_merge/README.

### ov_cc_ice_proxy.service
This is one instance of the ice proxy, the WebRTC Endpoint within OPENVOCS®. For simplicity only one ICE service is started by default, but you may start several ICE services in parallel e.g. for load balancing.

The ICE service is responsible for audio distribution within the system. It will route incoming audio from the WebRTC connection to multicast media streams and the outgoing stream of a user's mixer to the WebRTC connection of that user.

### ov_cc_mixer@.service
One instance of the mixer, which serves one user. It gets its configuration from ov_cc, and connects to ov_cc_vocs, which assigns the users. The more mixers the system starts, the more users are supported. A mixer may be started on different hardware or cloud based systems.

### ov_cc_mixer.target
The mixer definition of the current machine. This target defines how many mixer instances shall be started: 10, for 10 users at the same time. How to start more is told in [docs/Installation.md](docs/Installation.md#7-set-up-and-start), section 7.

## [5. The OPENVOCS® API][toc] {#OV_api}
The OPENVOCS® API is the client interface for OPENVOCS® communication. Using the API allows to build dedicated clients. Implementing the API allows to build dedicated servers. The API is the minimum information exchange definition required to run OPENVOCS® services.

### [5.1 Client API][toc] {#client_api}
The clients connect to a websocket of ov_cc_vocs, `wss://<host>/api`, and exchange JSON messages: login, role, WebRTC media, loops, the data of the DB they may see, and the messages they are sent without asking.

The usual order is: login, db_get_user_roles, authorize, db_get_role_loops, media, candidates, and after media_ready client_switch_loop_state.

[docs/api.md](docs/api.md) describes each event, its responses and errors, and the messages of the server.

### [5.2 Plugins][toc] {#plugins}
A plugin adds events of its own to the API of ov_cc_vocs or ov_cc, with access to the app and the DB of the service. It may subscribe to the events which are there, but cannot replace them. It is a shared object `<name>.so` in /usr/lib/openvocs/plugins, and is loaded if the configuration names it:

```
"plugins" : { "load" : { "<name>" : { } } }
```

For ov_cc_vocs this is part of the configuration of the vocs at ov_cc, for ov_cc of "control" within its config file. Another directory is set with "path" in the config file of the service.

What a plugin changes within the DB of ov_cc_vocs is sent to ov_cc, saved there, and distributed to each vocs. The vocs has to be registered at ov_cc. With TLS this is enough, without it the user of the vocs needs to be an admin. Admins, and the users of "admins", "daemon_users" and "vocs_users" of ov_cc, are changed at ov_cc only: ov_cc refuses changes of a vocs with one of them.

See src/lib/ov_app/include/ov_app_plugin.h, and src/lib/ov_app/test_plugin for an example.

### [5.3 Licenses of modules][toc] {#module_licenses}
The services of this repository never need a license. Plugins, and other services which register at ov_cc, need one if licensing is enabled: by "license" within "control" of the config file of ov_cc, or by a public key compiled in (`make OV_LICENSE_PUBLIC_KEY_FILE=<public.pem>`). It is disabled otherwise.

```
"license" : {
    "path"                : "/var/lib/openvocs/license",
    "public_key"          : "/etc/openvocs/license/public.pem",
    "reload_interval_sec" : 60
}
```

| Feature | Service or plugin |
|---|---|
| sip_gateway | sip_gateway, ov_sip_plugin |
| recorder | recorder, ov_recorder_plugin, ov_recorder_request_plugin |
| ed137 | ed137, ov_ed137_plugin |
| alsa_gateway | alsa_gateway, ov_alsa_gateway_plugin |
| pbx | pbx |
| siem, overview, fail2ban | ov_siem_plugin, ov_overview_plugin, ov_fail2ban_plugin |
| `*` or all | each of them |

Any other service or plugin needs the feature of its own name. A license is issued with ov_license_tool, and installed at ov_cc. Plugins of ov_cc_vocs are checked by the vocs itself: each host needs the license file. Plugins are loaded at the start of a service only.

A service without a valid license is disconnected from ov_cc, and gets no configuration any more. If the file of the license is gone or invalid while ov_cc runs, the one loaded before is used until it expires, is revoked or removed at ov_cc, or ov_cc is restarted. A signed revocation list is not replaced by an older one.

## [6. Citation][toc] {#Citation}
If you use this work in a publication, please cite OPENVOCS® with its version and http://openvocs.org.

## [7. Contributors][toc] {#Contributors}
Openvocs is maintained by https://spacecomms.com 

- Markus Töpfer

- Anja Bertard

- Tobias Kolb

  Earlier Maintainers (DLR e.V.)

- Michael Beer

- Falk Schiffner

## [8. Contact][toc] {#Contact}
- Project website: https://openvocs.org
- Maintainer & commercial support: https://spacecomms.com
- Support & lifecycle policy: [SUPPORT.md](SUPPORT.md)
- Release policy, SemVer & signed tags: [RELEASE_POLICY.md](RELEASE_POLICY.md)
- Contributing & CI: [CONTRIBUTING.md](CONTRIBUTING.md)
- Security architecture & vulnerability disclosure: [docs/SECURITY.md](docs/SECURITY.md), [docs/CVD_POLICY.md](docs/CVD_POLICY.md)


## [9. License][toc] {#Licenses}
OPENVOCS® is licensed under the Apache License 2.0, see LICENSE. Please see LICENSES for further information about how the content is licensed. The packages have all of these texts which concern them in one file (scripts/copyright.sh): `/usr/share/doc/<package>/copyright` (.deb), `/usr/share/licenses/openvocs-common/copyright` (.rpm).




[toc]: #table-of-content "go to Table of Content"
