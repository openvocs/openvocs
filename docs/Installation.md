# Installation of openvocs

This guide describes how openvocs is built, installed as packages and set up,
and explains every path the installation creates. The configuration files are
described in detail in [configuration.md](configuration.md), the
build in [README.md](../README.md#Installation).

## Contents

1. [Supported systems](#1-supported-systems)
2. [Build](#2-build)
3. [Build the packages](#3-build-the-packages)
4. [The packages](#4-the-packages)
5. [Install](#5-install)
6. [What the installation does](#6-what-the-installation-does)
7. [Set up and start](#7-set-up-and-start)
8. [The installed paths](#8-the-installed-paths)
9. [Owners and file modes](#9-owners-and-file-modes)
10. [Update and remove](#10-update-and-remove)
11. [Backup, rollback and restore](#11-backup-rollback-and-restore)

---

## 1. Supported systems

- Debian 13, Ubuntu 24.04 and 26.04 (`.deb` packages)
- openSUSE Leap 16.0 (`.rpm` packages)

Build the packages on the distribution they are for: they depend on the
versions of the libraries found there. The services run under systemd.

## 2. Build

Install the required libraries:

```
source env.sh
for item in `./scripts/show_packages.sh debian`; do sudo apt install -y $item; done          # Debian
for item in `./scripts/show_packages.sh debian ubuntu`; do sudo apt install -y $item; done   # Ubuntu
for item in `./scripts/show_packages.sh suse leap`; do sudo zypper install -y $item; done    # Leap 16
```

Then build:

```
source env.sh
make
```

The programs and libraries are in `build/bin` and `build/lib` then.
`make clean` removes the build.

## 3. Build the packages

```
make deb      # Debian, Ubuntu
make rpm      # openSUSE Leap
```

The packages are put into `./build`. With `OV_GPG_KEY_ID` or
`OV_GPG_PRIVATE_KEY` set they are signed. `make sbom` writes the software bill
of materials (CycloneDX) of the last build to `build/`.

## 4. The packages

Each service is a package of its own. Install all of them on one server, or
only some of them on each host.

| Package | Content | Depends on |
|---|---|---|
| `openvocs-common` | libraries, tools, `ov_config.sh`, the user `openvocs`, `openvocs.target` | the libraries of the distribution |
| `openvocs-cc` | `ov_cc` (control: users, roles, loops), its web page, the example users | openvocs-common |
| `openvocs-vocs` | `ov_cc_vocs` (voice service), the web client | openvocs-common |
| `openvocs-ice-proxy` | `ov_cc_ice_proxy` (media of the browsers, ICE/DTLS/SRTP) | openvocs-common |
| `openvocs-mixer` | `ov_cc_mixer` (mixes the loops) | openvocs-common |
| `openvocs-vad` | `ov_cc_vad` (voice activity detection) | openvocs-common |
| `openvocs-merge` | `ov_cc_merge` (merges two loops) | openvocs-common |
| `openvocs-interconnect` | `ov_cc_interconnect` (connects two systems) and its mixers | openvocs-common, openvocs-mixer |
| `openvocs` | nothing, it installs all packages above | all of them |
| `openvocs-services`, `openvocs-config` | nothing, transitional (deb) for an update from 4.4.2 and before; may be removed | openvocs |

All of them need the same version of `openvocs-common`.

The release of a package names the distribution it is built for:
`4.8.0-812~deb13`, `4.8.0-812~ubuntu24.04`, `4.8.0-812.lp160` (openSUSE Leap 16.0).
An update from the names without it (up to 4.6.11) works as any other one.
`<release>` below is this part, e.g. `812~deb13`.

## 5. Install

### Verify the packages of a release

First, before they are installed. Packages you built yourself have no signature, go on
with the next part. Packages of a release are signed from 4.8.0 on (4.7.0 and before are
not). The key is published at
<https://openvocs.com/downloads/openvocs-archive-keyring.asc>, its fingerprint is

```
D9F2 26D6 B093 C3AA 5085  813C F689 C2BD 3A74 F022
```

The packages of a release are in the package registry of the project at GitLab, as
`openvocs`, by version and distribution.

Compare the fingerprint before the key is imported. `SHA256SUMS` and `SHA256SUMS.asc` are next to the
packages. The signature covers the packages listed there, which `sha256sum` then compares
with the ones you have (`--ignore-missing`: not each package of the list). In the
directory of the packages:

```
curl -fO https://openvocs.com/downloads/openvocs-archive-keyring.asc
gpg --show-keys --with-fingerprint openvocs-archive-keyring.asc
gpg --import openvocs-archive-keyring.asc
gpg --verify SHA256SUMS.asc SHA256SUMS            # "Good signature", of this fingerprint
sha256sum --ignore-missing -c SHA256SUMS          # "OK" for each package you install
sudo rpm --import openvocs-archive-keyring.asc    # openSUSE Leap: zypper checks them again
```

Install nothing if one of them fails. `apt` does not check a package which is given as
a file: this is the only check there.

### Install the packages

Everything on one server, in the directory of the packages (`build/` if you built them):

```
sudo apt install ./openvocs*_<version>-<release>_*.deb      # Debian, Ubuntu
sudo zypper install ./openvocs*-<version>-<release>.*.rpm   # openSUSE Leap
```

zypper refuses packages without a signature. Only for those you built without a key:
`sudo zypper install --allow-unsigned-rpm ...`. Never use it for a release from 4.8.0 on:
what it would let pass is not the package of the release.

There is no public repository of openvocs for apt or zypper. `make apt-repo` and
`make rpm-repo` make one of the packages in `build/`, to serve it to your own hosts
(`OV_REPO_URL`: its address). There it is `sudo apt install openvocs` or
`sudo zypper install openvocs`.

A single service, e.g. only the mixers on a media host:

```
sudo apt install ./openvocs-common_<version>-<release>_<arch>.deb \
    ./openvocs-mixer_<version>-<release>_<arch>.deb
```

## 6. What the installation does

1. **User and group `openvocs`** (system user, no home, shell `nologin`). The
   services run as this user.
2. **Files of the packages**: programs, libraries, systemd units, web pages,
   scripts (see [section 8](#8-the-installed-paths)).
3. **Directories for state and logs**: `/var/lib/openvocs` (with `sessions/`,
   `license/`, `recorder/` and `recordings/`) and `/var/log/openvocs` (with `messages/`), owned by
   `openvocs:openvocs`.
4. **Default configuration**: each service package calls
   `/usr/lib/openvocs/ov_config_service.sh <service>`. If the service has no
   configuration yet, `/etc/openvocs/ov_config.sh --service <service>` creates
   it, with the name of the last run of `ov_config.sh`, or else the name of the
   host (`hostname -f`).
   - What exists is kept as it is (its owners as well), nothing is replaced.
   - For ov_cc a random password of the user `admin` is set. It is not shown
     (the output ends up in the logs of apt/zypper): it is in
     `/var/lib/openvocs-config/admin_password`, readable by root only.
   - `OV_CONFIG_SKIP=1` (e.g. `sudo OV_CONFIG_SKIP=1 apt install openvocs`)
     creates no configuration, e.g. for an image of several hosts: it would
     contain the keys and passwords of one.
5. **The services are neither enabled nor started.** An update does not
   restart the services which run.

## 7. Set up and start

### Set the name of the server

The packages created the configuration with the name of the host. For
another name:

```
cd /etc/openvocs
sudo ./ov_config.sh <name of the server>
```

Use the name the users type in, not an IP address: the login at ov_cc
requires a second factor (WebAuthn), which browsers refuse at an IP address.
The name has to resolve to the network address of the server, at the server
itself as well (`getent hosts <name>`), not to 127.0.0.1 or 127.0.1.1: nobody else
reaches the web pages and the audio then. The installers of Debian and Ubuntu write
`127.0.1.1 <name>` to `/etc/hosts`: enter the network address there instead.
`ov_config.sh` warns of it.

Environment variables of `ov_config.sh`:

| Variable | Meaning |
|---|---|
| `OV_STUN_HOST`, `OV_STUN_PORT` | STUN server of the ICE proxy (behind a NAT); none otherwise |
| `OV_KEY_TYPE` | type of the generated key: `rsa`, `ecdsa` or `mldsa65` |
| `SETUP_RECORDER=yes` | creates the configuration of the recorder as well (package openvocs-recorder) |

Run again with the same parameters, every file stays as it is, with your
changes. With other parameters files are replaced, the former ones are kept
in `/var/lib/openvocs-config/backup`. Certificates, passwords and the service
users are created once and kept.

Your own certificates: replace `/etc/openvocs/certificate/<name>.crt` and
`.key`. They are kept when the script runs again. The services read them at
their start only: `sudo systemctl restart openvocs.target` after each change,
see [9.3](#93-files-you-create-yourself).

### Start

```
sudo systemctl enable --now openvocs.target       # the installed services, but the interconnect
sudo systemctl enable --now ov_cc_mixer.target    # or a single service
sudo systemctl enable --now ov_cc_interconnect.target    # only where it is used
```

`openvocs.target` starts only the services which are installed. The interconnect is
optional and has a target of its own, `ov_cc_interconnect.target`: it is started, stopped
and restarted with that one, never with `openvocs.target`. After an update see
[section 10](#10-update-and-remove).

Each mixer serves one user at a time, and `ov_cc_mixer.target` starts 10 of them: an 11th
user at the same time gets no audio. For more, add instances with
`sudo systemctl edit ov_cc_mixer.target`:

```
[Unit]
Wants=ov_cc_mixer@11.service ov_cc_mixer@12.service
```

They are started and stopped with the target from then on. Start them now without a
restart of the others:

```
sudo systemctl start ov_cc_mixer@11 ov_cc_mixer@12
```

### First login

```
sudo cat /var/lib/openvocs-config/admin_password
```

Log in to the page of ov_cc (`https://<name>:1445`) as `admin` with this
password, then remove the file:

```
sudo rm /var/lib/openvocs-config/admin_password
```

If `ov_config.sh` was run by hand first (after `OV_CONFIG_SKIP=1`), there is no such
file: it showed the password once, at its end.

### Ports

| Port | Service | Reached from |
|---|---|---|
| 443/TCP | web server and API of ov_cc_vocs | users |
| 1445/TCP | web page of ov_cc | admins |
| 30001/UDP | media of the ICE proxy | users |
| 11600/TCP (TLS) | daemon socket of ov_cc | local services (127.0.0.1) |
| 11601–11603/TCP | frontend, backend, VAD of ov_cc_vocs | local (127.0.0.1) |
| 11614/TCP | merge service of ov_cc_vocs | local (127.0.0.1) |
| 11604/TCP | recorder plugin | local (127.0.0.1) |
| 11606–11609 | defaults of the interconnect | see docs/configuration.md |

The audio of the loops is sent by multicast (UDP) between the hosts of the services, in
the examples to groups of 239.255.0.0/16. Switches with IGMP snooping need an IGMP querier
in the network, else they may stop forwarding it after some minutes. On a host with several
networks set `multicast/interface`, see [configuration.md](configuration.md).

## 8. The installed paths

### 8.1 Files of the packages

These files belong to the packages: an update replaces them, removing the
package removes them. None of them is changed by hand, but for
`/srv/openvocs/HTML/config_vocs.js`, the settings of the web client
([configuration.md](configuration.md#15-web-client-settings)): an update keeps your changes.

#### Programs: `/usr/bin`

| Path | Package | Purpose |
|---|---|---|
| `/usr/bin/ov_cc` | openvocs-cc | control: users, roles, loops, configuration of all services, log store |
| `/usr/bin/ov_cc_vocs` | openvocs-vocs | voice service: login of the clients, signaling, web server of the client |
| `/usr/bin/ov_cc_ice_proxy` | openvocs-ice-proxy | media of the browsers (ICE, DTLS, SRTP) |
| `/usr/bin/ov_cc_mixer` | openvocs-mixer | mixes the loops |
| `/usr/bin/ov_cc_vad` | openvocs-vad | detects speech in the loops |
| `/usr/bin/ov_cc_merge` | openvocs-merge | forwards the audio between merged loops |
| `/usr/bin/ov_cc_interconnect` | openvocs-interconnect | connects two openvocs systems |
| `/usr/bin/ov_password` | openvocs-common | creates password hashes for the DB |
| `/usr/bin/ov_cc_log` | openvocs-common | reads the encrypted log store of ov_cc |
| `/usr/bin/ov_ldap_user_import`, `/usr/bin/ov_ldap_role_import` | openvocs-common | import of users and roles from LDAP |
| `/usr/bin/ov_domain_config_verify` | openvocs-common | checks domain files |
| `/usr/bin/ov_interconnect_command` | openvocs-common | commands to an interconnect |
| `/usr/bin/ov_stun_client`, `/usr/bin/ov_stun_server` | openvocs-common | STUN tools |
| `/usr/bin/ov_rtp_cli`, `/usr/bin/ov_mc_cli`, `/usr/bin/ov_test_mc`, `/usr/bin/ov_mc_socket_debug` | openvocs-common | diagnostic tools for RTP and multicast |

#### Libraries and scripts: `/usr/lib`

| Path | Package | Purpose |
|---|---|---|
| `/usr/lib/libov_*.so*` | openvocs-common | the libraries of openvocs, used by all programs |
| `/usr/lib/openvocs/ov_config_service.sh` | openvocs-common | called by the packages: creates the configuration of a service if there is none |
| `/usr/lib/openvocs/ov_cc_modules.sh` | openvocs-common | registers the modules of the page of ov_cc (called by packages with a module) |
| `/usr/lib/openvocs/ov_relink_units.sh` | openvocs-common | after an update, moves the links of enabled units (up to 4.5.4 they were in `/etc/systemd/system`) |

#### systemd units: `/usr/lib/systemd/system`

Your own changes belong in `/etc/systemd/system` (e.g. with
`systemctl edit`), not in these files. All services run as the user
`openvocs`. `ov_cc` and `ov_cc_vocs` may write to `/var/lib/openvocs` and
`/var/log/openvocs` only, the others to neither of them.

| Unit | Package | Starts |
|---|---|---|
| `openvocs.target` | openvocs-common | the installed services, but the interconnect |
| `ov_cc.service` | openvocs-cc | `ov_cc -c /etc/openvocs/ov_cc/config.json` |
| `ov_cc_vocs.service` | openvocs-vocs | `ov_cc_vocs -c /etc/openvocs/config.yaml` |
| `ov_cc_ice_proxy.service` | openvocs-ice-proxy | `ov_cc_ice_proxy -c /etc/openvocs/config.yaml` |
| `ov_cc_mixer.target`, `ov_cc_mixer@.service` | openvocs-mixer | instances of `ov_cc_mixer -c /etc/openvocs/config.yaml` |
| `ov_cc_vad.service` | openvocs-vad | `ov_cc_vad -c /etc/openvocs/config.yaml` |
| `ov_cc_merge.service` | openvocs-merge | `ov_cc_merge -c /etc/openvocs/config.yaml` |
| `ov_cc_interconnect.service`, `ov_cc_interconnect.target` | openvocs-interconnect | `ov_cc_interconnect -c /etc/openvocs/config.yaml` |
| `ov_cc_interconnect_mixer.target`, `ov_cc_interconnect_mixer@.service` | openvocs-interconnect | mixers of the interconnect, `ov_cc_mixer -c /etc/openvocs/ov_cc_interconnect/mixer_config.json` (only if that file exists) |

#### Web pages and example data

| Path | Package | Purpose |
|---|---|---|
| `/srv/openvocs/HTML/` | openvocs-vocs | the web client, served by ov_cc_vocs |
| `/srv/openvocs/ov_cc/` | openvocs-cc | the web page of ov_cc (administration) |
| `/srv/openvocs/ov_cc/modules/modules.json` | created by `ov_cc_modules.sh` | list of the installed modules of the page |
| `/usr/share/openvocs/ov_cc/auth/` | openvocs-cc | example DB (users, roles, loops). Copied only if ov_cc has no DB yet, never used itself |

#### Directories and script in `/etc/openvocs`

| Path | Package | Purpose |
|---|---|---|
| `/etc/openvocs/` | openvocs-common | configuration, `root:openvocs` 0755 |
| `/etc/openvocs/ov_config.sh` | openvocs-common | the setup script, `root:root` 0755 |
| `/etc/openvocs/services/` | openvocs-common | passwords and certificates of the services among each other, 0750 |
| `/etc/openvocs/certificate/` | openvocs-common | certificates of the web servers, 0750 |
| `/etc/openvocs/ov_cc/`, `/etc/openvocs/ov_cc/domains/` | openvocs-cc | configuration of ov_cc |
| `/etc/openvocs/ov_cc_vocs/`, `/etc/openvocs/ov_cc_vocs/domains/` | openvocs-vocs | configuration of ov_cc_vocs |
| `/etc/openvocs/ov_cc_interconnect/` | openvocs-interconnect | configuration of the mixers of the interconnect |

The packages contain only these directories. The files within are created by
`ov_config.sh` (section 8.2).

### 8.2 Configuration: created by `ov_config.sh`

These files belong to no package: an update does not change them, removing a
package leaves them. Below `/etc/openvocs` everything belongs to
`root:openvocs`: the services read, none of them writes (see
[section 9](#9-owners-and-file-modes)). Your changes are kept.

| Path | Used by | Content |
|---|---|---|
| `/etc/openvocs/ov_cc/config.json` | ov_cc | configuration of ov_cc |
| `/etc/openvocs/ov_cc/domains/domain.json` | ov_cc | web domain of the page of ov_cc (path `/srv/openvocs/ov_cc`, certificate) |
| `/etc/openvocs/config.yaml` | ov_cc_vocs, ov_cc_ice_proxy, ov_cc_mixer, ov_cc_vad, ov_cc_merge, ov_cc_interconnect | shared configuration of the services: how they reach ov_cc, with which user and certificate. Their actual configuration comes from ov_cc |
| `/etc/openvocs/ov_cc_vocs/domains/domain.json` | ov_cc_vocs | web domain of the client (path `/srv/openvocs/HTML`, certificate) |
| `/etc/openvocs/certificate/<name>.crt`, `<name>.key` | web servers, DTLS of the ICE proxy | certificate of the server, self-signed, 365 days. Replace it with your own |
| `/etc/openvocs/services/control.crt`, `control.key` | ov_cc, all services | TLS of the daemon socket of ov_cc (EC P-384, 10 years); the services trust exactly this certificate |
| `/etc/openvocs/services/services.crt`, `services.key` | all services, ov_cc | client certificate of all services at ov_cc (EC P-384, 10 years) |
| `/etc/openvocs/services/password` | all services | password of the user `ov_services` at ov_cc |
| `/etc/openvocs/services/password_vocs` | ov_cc_vocs | password of the user `ov_vocs` at ov_cc (gets the password hashes of all users) |
| `/etc/openvocs/services/password_media` | ICE proxy, mixers, VAD, ov_cc_merge, recorders | password at ov_cc_vocs. The services with `config.yaml` read this file unless `control/service/login/path` there names another one |
| `/etc/openvocs/recorder/config.json` | recorder (package of its own) | only with `SETUP_RECORDER=yes` |

To be created by hand, if needed:

| Path | Purpose |
|---|---|
| `/etc/openvocs/ov_cc_interconnect/mixer_config.json` | configuration of the mixers of the interconnect, `root:openvocs` 0640 |
| `/etc/openvocs/license/public.pem` | public key of the license, `root:openvocs` 0640 |

### 8.3 State of the services: `/var/lib/openvocs`

Owned by `openvocs:openvocs`: this is where the services write. Together with
`/etc/openvocs` this is the data to back up.

| Path | Created by | Content |
|---|---|---|
| `/var/lib/openvocs/` | openvocs-common | state of all services, 0750 |
| `/var/lib/openvocs/ov_cc/` | ov_config.sh | working directory of ov_cc (`control/path`), 0700 |
| `/var/lib/openvocs/ov_cc/db/auth/...`, `db/state.json` | ov_config.sh, ov_cc | **the DB of ov_cc**: users, roles, loops, password hashes. Without a DB the example DB is copied here; after that it belongs to ov_cc alone |
| `/var/lib/openvocs/ov_cc/config_store.json` | ov_config.sh, ov_cc | the configurations of all services, which ov_cc distributes |
| `/var/lib/openvocs/ov_cc/config_store.initial.json` | ov_config.sh | the version the script created last |
| `/var/lib/openvocs/ov_cc/log.key` | ov_cc | **key of the log store.** The logs cannot be read without it |
| `/var/lib/openvocs/ov_cc/accepted.json` | ov_cc | remembered messages of the vocs instances |
| `format` in `ov_cc/`, `ov_cc/db/`, `ov_cc_vocs/` and next to each `sessions.json` | the services | version of the format of the files there, see [10.2](#102-format-of-the-files-and-the-way-back). Part of the backup |
| `/var/lib/openvocs/ov_cc/cc_web/`, `cc_daemon/` | ov_cc | login sessions |
| `/var/lib/openvocs/ov_cc/reset_mfa` | you | one user name per line: these users register a new second factor at their next login. Read at the start of ov_cc and removed |
| `/var/lib/openvocs/ov_cc_vocs/` | ov_config.sh, ov_cc_vocs | copy of the users, roles and loops of ov_cc, and what the users set (volumes ...), 0700 |
| `/var/lib/openvocs/sessions/` | openvocs-common | sessions of the voice clients, 0700 |
| `/var/lib/openvocs/license/` | openvocs-common, you, ov_cc | license files, 0700 |
| `/var/lib/openvocs/recorder/`, `/var/lib/openvocs/recordings/` | openvocs-common | key and recordings of the recorder (package of its own), 0700 |

If no admin can log in any more:

```
echo admin | sudo tee /var/lib/openvocs/ov_cc/reset_mfa
sudo systemctl restart ov_cc
```

### 8.4 Logs: `/var/log/openvocs`

| Path | Created by | Content |
|---|---|---|
| `/var/log/openvocs/` | openvocs-common | logs, `openvocs:openvocs` 0750; ov_cc_vocs writes here as well |
| `/var/log/openvocs/messages/<host>/<pid>/audit_YYYY-MM-DD.log` | ov_cc | encrypted, append-only log store of all services and clients, one per host and process (0700) |

Read it with the tool of the same version:

```
sudo ov_cc_log -k /var/lib/openvocs/ov_cc/log.key /var/log/openvocs/messages/<host>/<pid>
```

By default a file is removed 10 days after its last message, all of them
together take at most 10 GB. If the clock of the host went on by more than the host was
running (it was off for days, or the clock is wrong) files are kept that much longer at
first; `/var/log/openvocs/messages/.clock` has the time known. In addition all services log to the systemd
journal (`journalctl -u ov_cc`).

### 8.5 Data of the setup: `/var/lib/openvocs-config`

Readable by root only (0700): it holds copies of the secrets.

| Path | Content |
|---|---|
| `/var/lib/openvocs-config/admin_password` | the first password of the user `admin`. Remove it after the first login |
| `/var/lib/openvocs-config/parameters` | the parameters of the last run of `ov_config.sh` (the name the packages create the configuration with) |
| `/var/lib/openvocs-config/backup/` | files `ov_config.sh` replaced in a run with other parameters, and what was left by updates of old versions |

### 8.6 Users and group

| Name | Purpose |
|---|---|
| user `openvocs` | system user of the services, no home (`/nonexistent`), shell `nologin` |
| group `openvocs` | may read `/etc/openvocs` |
| `admin` (in the DB of ov_cc) | administrator at the page of ov_cc |
| `ov_services`, `ov_vocs` (in the DB of ov_cc) | the services at ov_cc, no admins |

## 9. Owners and file modes

All services run as the user `openvocs` with the group `openvocs`. The rules:

- **Configuration, certificates, keys and passwords** (`/etc/openvocs`) belong
  to root. The services read them by their group and cannot change them: a
  service which was taken over cannot replace what another one reads.
- **State and logs** (`/var/lib/openvocs`, `/var/log/openvocs`) belong to
  `openvocs`: this is where the services write.
- **Data of the setup** (`/var/lib/openvocs-config`) is for root only.
- **Programs and web pages** belong to root, everybody may read them.

The packages and `ov_config.sh` set all of this. You need this section for files
you create or copy yourself, for a restored backup, and if a service refuses a
file.

### 9.1 Required owners and modes

| Path | Owner | Directories | Files |
|---|---|---|---|
| `/etc/openvocs/` itself | `root:openvocs` | 0755 | |
| `/etc/openvocs/ov_config.sh` | `root:root` | | 0755 |
| everything else below `/etc/openvocs/` | `root:openvocs` | 0750 | 0640 |
| `/var/lib/openvocs/` itself | `openvocs:openvocs` | 0750 | |
| `ov_cc/`, `ov_cc/db/`, `ov_cc_vocs/`, `sessions/`, `license/`, `recorder/`, `recordings/` in it | `openvocs:openvocs` | 0700 | 0600 |
| `/var/log/openvocs/` itself | `openvocs:openvocs` | 0750 | |
| `/var/log/openvocs/messages/` | `openvocs:openvocs` | 0700 | set by ov_cc |
| `/var/lib/openvocs-config/` | `root:root` | 0700 | 0600 |
| `/usr/bin/ov_*`, `/usr/lib/openvocs/*.sh` | `root:root` | 0755 | 0755 |
| `/srv/openvocs/` | `root:root` | 0755 | 0644 |

A directory with 0700 protects all that is below it: some directories of the DB
and copies in `backup/` have wider modes of their own, nobody else reaches them.

The log store is append-only: do not change owner, mode or content of the files
in `messages/`, and do not run `chown -R` on it while ov_cc runs.

### 9.2 What the services check

| File | Refused | Warning in the log only |
|---|---|---|
| configuration (`config.json`, `config.yaml`), domain files and their directory `domains/` | owner is neither root nor `openvocs`; writable by everybody; writable by the group (but see below); an ACL by which a group or a user other than root, the owner and `openvocs` may write | a configuration file which everybody may read |
| private keys (`*.key` of the certificates) | owner is neither root nor `openvocs`; any access for others; writable by the group; an ACL which gives another user or a foreign group access. At most 0640 | executable by the group; readable by the group if the owner is not root |
| password files (`services/password*`) | not readable for `openvocs` | any access for others; writable by the group; readable by the group if the owner is not root |
| secret of the TURN server | not readable for `openvocs` | any access for others; writable by the group; readable by the group if the owner is not root |
| `/var/lib/openvocs/ov_cc/log.key` | a link, not a regular file | any access for group or others |
| log store (`messages/<host>/<pid>/`) | owner is not `openvocs`; writable by group or others | |

- A file which is writable by its group is accepted with a warning only if it
  belongs to the user who runs the service and to the group of that user, and
  nobody else is in that group. This is meant for development: do not use it in
  an installation.
- **Not `root:root` 0600** below `/etc/openvocs`: the services could not read
  the file. A file of root needs the group `openvocs` and 0640.

### 9.3 Files you create yourself

Your own certificate, with the right owner and mode from the start:

```
sudo install -o root -g openvocs -m 0640 server.crt /etc/openvocs/certificate/<name>.crt
sudo install -o root -g openvocs -m 0640 server.key /etc/openvocs/certificate/<name>.key
```

Any other file below `/etc/openvocs` (`mixer_config.json`, `public.pem`, a
password file) is installed the same way. A new directory there:

```
sudo install -d -o root -g openvocs -m 0750 /etc/openvocs/license
```

The license file is among the state, so it belongs to `openvocs`:

```
sudo install -o openvocs -g openvocs -m 0600 license.json /var/lib/openvocs/license/license.json
```

If a program of its own renews the certificate (e.g. an ACME client), let it
install the files with these commands after each renewal. Do not add other users
to the group `openvocs`: its members can read all keys and passwords.

**A renewed certificate needs a restart of the services.** They read it at their
start, and use the former one until they are restarted, also once it is expired:

```
sudo systemctl restart openvocs.target
```

`ov_cc_interconnect` is no part of it. Where it runs, add
`sudo systemctl restart ov_cc_interconnect.target`, here and in the hook below.

This ends the calls and logins which are open: do it at a time without
operation, some days before the former one expires. As hook of the ACME client,
after the files were installed (certbot: a script in
`/etc/letsencrypt/renewal-hooks/deploy/`):

```
#!/bin/sh
set -e
d=/etc/openvocs/certificate
install -o root -g openvocs -m 0640 "$RENEWED_LINEAGE/fullchain.pem" "$d/<name>.crt"
install -o root -g openvocs -m 0640 "$RENEWED_LINEAGE/privkey.pem" "$d/<name>.key"
systemctl restart openvocs.target
```

The services log how many days their certificates are still valid, at the start
and once a day: a warning below 30 days, an error once it is expired
(`journalctl -u 'ov_*' | grep 'certificate .* expire'`, and `EXPIRED`).

### 9.4 Check and repair

List what differs from the table; no output means that all is right:

```
sudo find /etc/openvocs -mindepth 1 ! -path /etc/openvocs/ov_config.sh \
    \( ! -user root -o ! -group openvocs -o -type d ! -perm 0750 \
       -o -type f ! -perm 0640 \) -ls
sudo find /var/lib/openvocs /var/log/openvocs \
    \( ! -user openvocs -o ! -group openvocs \) -ls
```

Can the services read a file?

```
sudo -u openvocs head -c 1 /etc/openvocs/certificate/<name>.key > /dev/null && echo yes
```

To repair the configuration (e.g. after a backup was restored):

```
sudo chown -R -h root:openvocs /etc/openvocs
sudo find /etc/openvocs -mindepth 1 -type d -exec chmod 0750 {} +
sudo find /etc/openvocs -type f -exec chmod 0640 {} +
sudo chown root:root /etc/openvocs/ov_config.sh
sudo chmod 0755 /etc/openvocs /etc/openvocs/ov_config.sh
```

To repair the state, stop the services first:

```
sudo systemctl stop openvocs.target
sudo systemctl stop ov_cc_interconnect.target    # only where it is installed
sudo chown -R -h openvocs:openvocs /var/lib/openvocs
sudo chmod 0750 /var/lib/openvocs
sudo chmod 0700 /var/lib/openvocs/ov_cc /var/lib/openvocs/ov_cc/db \
    /var/lib/openvocs/ov_cc_vocs /var/lib/openvocs/sessions \
    /var/lib/openvocs/license /var/lib/openvocs/recorder \
    /var/lib/openvocs/recordings
sudo systemctl start openvocs.target
sudo systemctl start ov_cc_interconnect.target    # only where it is installed
```

These commands are for versions after 4.5.7. Up to 4.5.7 the DB of
ov_cc was in `/etc/openvocs/ov_cc` and belonged to `openvocs`: update first, the
update moves the DB and sets the owners.

Running `ov_config.sh <name of the server>` sets the owners and the modes of the
configuration as well, but it also creates the configuration for that name: use
the name of the last run.

## 10. Update and remove

**Update**: install the new packages as in section 5 (or `apt upgrade` /
`zypper update`). Configuration, DB and logs stay. The services which run go
on with the former version until they are restarted:

```
sudo systemctl restart openvocs.target
sudo systemctl restart ov_cc_interconnect.target    # only where it is installed
```

Make a backup before the update, with the services stopped: `/etc/openvocs` and
`/var/lib/openvocs`. It is the only way back if a new version changes the format of
a file, see 10.2.

### 10.1 Hosts with different versions

Services of 4.7.0 and of all 4.8 versions work together, so the hosts can be updated one
after the other. From a version before 4.7.0 stop the services of all hosts, update all of
them, and start them again. The order:

1. `ov_cc` (control)
2. each `ov_cc_vocs`
3. the media services: `ov_cc_ice_proxy`, `ov_cc_mixer`, `ov_cc_vad`, `ov_cc_merge`, those
   of the modules (recorder, SIP gateway), and `ov_cc_interconnect` where it is installed

A newer control or vocs knows the messages of the older ones. The other way round
fields which the older one does not know are ignored: what is new does not work until
it is updated. Within a major version messages and fields are only added, see
[api.md](api.md#versions). A service which registers tells its version of the protocol:
one which differs is logged by the receiver, none is refused. (Services before 4.8.0
tell none, and log none.)

Do not leave hosts at different versions longer than the update takes. All
`ov_cc_vocs` which share a directory (`/var/lib/openvocs/...`) have to be of the same
version.

### 10.2 Format of the files, and the way back

These directories have a file `format`, written once by the first version which knows it:

| Directory | Files |
|---|---|
| the DB (`/var/lib/openvocs/ov_cc/db`, `/var/lib/openvocs/ov_cc_vocs`) | `auth/`, `state.json` |
| `control/path` of ov_cc (`/var/lib/openvocs/ov_cc`) | `config_store.json`, `accepted.json` |
| login sessions | `sessions.json` |

```json
{ "format" : 1, "minor" : 0, "written_by" : "x.y.z" }
```

- Without the file the format is 1: all versions before 4.8.0.
- `format` is increased only if older versions cannot read the files any more. A
  service refuses a directory with a greater one than it knows, before anything is
  written: `ov_cc` and `ov_cc_vocs` do not start with such a DB or `control/path`, login
  sessions are neither loaded nor saved. The log tells the version which wrote it.
- `minor` is increased if something is added which older versions ignore, and accepted.
- That the file cannot be written (e.g. a disk mounted read-only) is no error.

**Going back** to a former version: stop the services, install the former packages,
start them. As long as `format` is 1 the files are read by the versions before 4.8.0 as
well, which ignore the file `format`. What a newer version added may be lost with the next save of the former
one. If the former version refuses the files, restore the backup made before the update.
Do not change or remove `format` to get around this: the former version would read the
files in part, and save that.

A password record with the key `algorithm` is one of a later version. It is refused at the
login and told in the log (`algorithm`), a new password set by an admin replaces it.

A file which cannot be read is kept with the ending `.damaged-<time>` next to the new one
(`sessions.json`, `config_store.json`, `rejected.json` of the licenses), the log tells it.

Notes on updates from 4.4.2 and before and from 4.0.3 and before are in
[README.md](../README.md#Installation_baselinux).

**Remove**: `sudo apt remove openvocs-<service>` or
`sudo zypper remove openvocs-<service>` stops the service and removes the
files of the package (section 8.1). What `ov_config.sh` and the services
created stays, with `apt purge` as well:

- `/etc/openvocs` (configuration, certificates, passwords)
- `/var/lib/openvocs` (DB of ov_cc, state, `log.key`)
- `/var/log/openvocs` (log store)
- `/var/lib/openvocs-config`
- the user and group `openvocs`

Remove these by hand if openvocs is to disappear from the system completely.

### Packages of modules

The packages of the modules (`openvocs-pro`, `openvocs-sip-gateway` ...) tell which
versions of `openvocs-common` they accept (`dpkg -s openvocs-pro`,
`rpm -q --requires openvocs-pro`):

- Built with a line with long term support (`4.8`, [SUPPORT.md](../SUPPORT.md)): the
  whole line, `>= 4.8.0`, `<< 4.9`. They are installed once. An update from `4.8.0`
  to a later `4.8.x`, or back, needs no new ones, only a restart of the services.
- Built with another line (`4.7.0`): this patch only. Each update of openvocs needs
  packages of the modules which are built for it: install both in one command.

An update to a new minor release (`4.9`) always needs new packages of the modules.
`apt` and `zypper` hold openvocs back, or offer to remove the module, until they are
there.

To build a module for the whole line, take a tag of the line as its submodule and
build its packages as always: the bounds come from `abi/lts_lines` of community.

```
git -C community fetch --tags && git -C community checkout v4.8.0
git add community && make && make deb        # openSUSE Leap: make rpm
```

## 11. Backup, rollback and restore

**Backup** before each update, on each host. The data of openvocs is within four
directories: configuration, certificates and passwords, the DB with users, roles
and loops, `log.key` (without it nobody can check the log store), the logs. Stop
the services, so nothing changes meanwhile:

```
sudo systemctl stop openvocs.target
sudo systemctl stop ov_cc_interconnect.target    # only where it is installed
sudo sh -c 'umask 077 && tar --acls --xattrs --numeric-owner -C / \
    -czf /root/openvocs-backup.tar.gz \
    etc/openvocs var/lib/openvocs var/lib/openvocs-config var/log/openvocs'
sudo tar -tzf /root/openvocs-backup.tar.gz > /dev/null && echo complete
sudo systemctl start openvocs.target
sudo systemctl start ov_cc_interconnect.target    # only where it is installed
```

Without the ones the host does not have. Copy as well, if you changed them:
`/srv/openvocs/HTML/config_vocs.js`, and your own units in `/etc/systemd/system`
(`systemctl edit`). `openvocs-backup.tar.gz` has private keys and password
hashes: it is readable by root only, keep it so wherever you copy it. Write down
the version as well, and keep its packages:

```
dpkg -l 'openvocs*'      # Debian, Ubuntu
rpm -qa 'openvocs*'      # openSUSE Leap
```

**Rollback** to the former version: install its packages, all of one version. DB
and configuration stay as they are, what was changed since the update is kept:

```
sudo systemctl stop openvocs.target
sudo systemctl stop ov_cc_interconnect.target    # only where it is installed
sudo apt install --allow-downgrades ./openvocs*_<version>-<release>_*.deb      # Debian, Ubuntu
sudo zypper install --oldpackage ./openvocs*-<version>-<release>.*.rpm         # openSUSE Leap
sudo systemctl start openvocs.target
sudo systemctl start ov_cc_interconnect.target    # only where it is installed
```

The packages of 4.7.0 are not signed: only for going back to them zypper needs
`--allow-unsigned-rpm` as well.

This is tested for each build from and to the last release (job `update`,
`scripts/ci_update_test.sh`). It works for versions from 4.7.0 on: an update from
4.6 or older is told in [Upgrade.md](Upgrade.md), going back to them is by the
backup.

**Restore** the state of the backup, e.g. on a new host: install the packages of the
version it was made with (section 5), then replace what they created:

```
sudo systemctl stop openvocs.target
sudo systemctl stop ov_cc_interconnect.target    # only where it is installed
sudo mkdir -m 0700 /root/openvocs-before
for d in etc/openvocs var/lib/openvocs var/lib/openvocs-config var/log/openvocs; do
    if sudo test -e /$d; then
        sudo mv /$d /root/openvocs-before/$(echo $d | tr / _)
    fi
done
sudo tar --acls --xattrs --numeric-owner -C / -xpzf /root/openvocs-backup.tar.gz
```

The backup has the numbers of the user and group `openvocs`. On another host they
may be others (`id openvocs`, `sudo ls -ln /var/lib/openvocs`): then run all
commands of section 9.4 to repair the configuration and the state, and for the
logs:

```
sudo chown -R -h openvocs:openvocs /var/log/openvocs
```

Start the services:

```
sudo systemctl start openvocs.target
sudo systemctl start ov_cc_interconnect.target    # only where it is installed
```

Once all works remove `/root/openvocs-before`. The hostname of the server is part of
the configuration and its certificate: on a host with another name run
`ov_config.sh <name>` (section 7).
