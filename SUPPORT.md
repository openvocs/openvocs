<!--
SPDX-FileCopyrightText: 2026 Spacecomms GmbH
SPDX-License-Identifier: Apache-2.0
-->

# Support Policy — OPENVOCS® community

Spacecomms GmbH maintains OPENVOCS® (`community`), the open-source core of the
OPENVOCS voice communication system. This document explains how to get help,
which versions and platforms are supported, and how long each release line
receives fixes.

For versioning rules, branching, cryptographic tag signing, and the release
process, see [RELEASE_POLICY.md](RELEASE_POLICY.md).

## Support channels

| Topic | Channel |
|---|---|
| Bug reports, build issues, documentation | Public issue tracker at [github.com/openvocs/openvocs/issues](https://github.com/openvocs/openvocs/issues) (or the Spacecomms GitLab tracker for internal contributors) |
| General questions & usage help | [github.com/openvocs/openvocs/discussions](https://github.com/openvocs/openvocs/discussions) and [Handbook/User_Handbook_2.0.md](Handbook/User_Handbook_2.0.md) |
| Security vulnerabilities | **Private report only** to `security@spacecomms.com` (subject prefix `[SECURITY]`). See [docs/CVD_POLICY.md](docs/CVD_POLICY.md). |
| Commercial support, SLAs & Extended LTS | Spacecomms GmbH — [spacecomms.com](https://spacecomms.com) / `info@spacecomms.com` |

Commercial support agreements with Spacecomms GmbH cover guaranteed response
SLAs, operational and integration support, Extended LTS maintenance beyond the
community LTS window, and the proprietary add-on modules (`openvocs-pro`,
`openvocs-sip-gateway`, `openvocs-pbx`, `openvocs-recorder`, `openvocs-ed137`,
`openvocs-logbook`, `openvocs-turn-server`, `openvocs-alsa-gateway`).

## Supported versions

OPENVOCS® distinguishes between three release tracks (defined in detail in
[RELEASE_POLICY.md](RELEASE_POLICY.md)):

- **LTS release lines (`support/<major>.<minor>`):** Designated minor lines
  receive bug fixes and security patches for **24 months** from the initial `.0`
  release date, with ABI and configuration compatibility preserved across patch
  releases.
- **Standard (non-LTS) minor releases:** Supported with bug fixes and security
  patches until superseded by the next minor release.
- **Commercial Extended LTS:** Security maintenance beyond the 24-month
  community LTS window is available by agreement with Spacecomms GmbH.

| Release line | Type | Initial release | Community support ends | Support branch | Extended LTS | Status |
|---|---|---|---|---|---|---|
| `4.8.x` | LTS (planned) | — | 24 months after `v4.8.0` | `support/4.8` | By agreement | Not released yet |
| `4.7.x` | Standard | 2026-12-22 | with the release of `v4.8.0` | — | By agreement | **Supported**, the current release is `4.7.0`. It is updated to `4.8.x` directly ([docs/Upgrade.md](docs/Upgrade.md)) |
| `4.6.x` | Standard | 2026-12-20 | 2026-12-22 | — | By agreement | End of life — upgrade to `4.8.x` once it is released |
| `4.5.x` and earlier | Standard | <= 2026-12-20 | 2026-12-20 | — | By agreement | End of life — upgrade to `4.8.x` once it is released |

There is currently no designated LTS release line. The planned one is **`4.8`**: it
begins with `v4.8.0`, once the criteria below are met, and is maintained on
`support/4.8`. After `4.8.0` it gets patches for bugs and security findings only
([RELEASE_POLICY.md](RELEASE_POLICY.md), section 6). Configurations of releases before
`4.8.0` may be refused ([docs/Upgrade.md](docs/Upgrade.md)).

### When a release line becomes an LTS line

All of these, noted in the merge request of the commit which is tagged as `.0`. They are
checked with its release candidate, from which it differs by the baseline of the ABI and
documentation only ([RELEASE_POLICY.md](RELEASE_POLICY.md), section 7, tells the order):

- For 4 weeks no new finding of severity Medium or higher (tests, fuzzing, fault
  injection, reviews, reports of users).
- 14 nightly pipelines in a row are green (`fuzz-long`, `fault`, `soak`, and all
  tests).
- The two releases before it have a signed tag, a green tag pipeline and signed
  packages. **For `4.8.0` instead** (packages are signed from it on, so no release before
  has signed ones): a release candidate `v4.8.0-rc.N` with a signed tag, a green tag
  pipeline and signed packages, which were verified with the published key and installed
  on each platform.
- The soak test ran for 72 hours without a finding (job `soak-release` of the release
  candidate, `scripts/soak_test.py`): after the first 2 hours the memory of no service
  grows by 2 % or more, and none gets more threads or file descriptors. Where the
  latter cannot be read the job fails at its start (`OV_SOAK_FDS`): the runner has to allow
  it ([RELEASE_POLICY.md](RELEASE_POLICY.md), section 8, `SYS_PTRACE`). Less than 2 % in 70 hours may still be a leak: the
  numbers at the end of the log are looked at, a service which grows steadily is a
  finding.
- The job `update` is green: from the last releases of the lines before
  (`scripts/ci_former_releases.txt`) to the new packages and back, on each platform.
  The job `mixed` as well: services of the last release next to the new ones.
- The baseline of the ABI is committed
  ([RELEASE_POLICY.md](RELEASE_POLICY.md), section 7).

The state on 2026-12-24: they are not met yet. There is no release candidate and no signed
package, the nightly pipelines have just begun, and the last findings of severity Medium
are of this week: 4 weeks without one end on 2027-01-21 at the earliest.

The `development` branch tracks active development and receives all bug and
security fixes before or alongside backports to active `support/<major>.<minor>`
branches.

## Supported platforms

### Server packages (Linux)

Official `.deb` and `.rpm` packages are built, installed, and verified in CI on
`x86_64` (`amd64`), and supported for native builds on `aarch64` (`arm64`), for
the following distributions:

| Platform | Supported until | What ends then |
|---|---|---|
| **Debian** 13 (Trixie) | 2028-08-09 | full support by Debian; its LTS team goes on until 2030-06-30 ([debian.org](https://www.debian.org/releases/trixie/)) |
| **Ubuntu** 24.04 LTS (Noble) | May 2029 | standard security maintenance by Canonical ([ubuntu.com](https://ubuntu.com/about/release-cycle)) |
| **Ubuntu** 26.04 LTS (Resolute) | May 2031 | standard security maintenance by Canonical ([ubuntu.com](https://ubuntu.com/about/release-cycle)) |
| **openSUSE Leap** 16.0 | 2027-10-31 | maintenance by openSUSE, 24 months for each minor release ([en.opensuse.org/Lifetime](https://en.opensuse.org/Lifetime), [endoflife.date](https://endoflife.date/opensuse)) |

(The dates are those of the vendors as of 2026-12-22; if a vendor changes one, the
new one counts.)

Support for a distribution ends when the upstream vendor ends standard security
support for that distribution release, unless an LTS line goes on longer (see
below). Debian 12 (LTS team only) and openSUSE Leap 15.6 (end of life) are
not supported after 4.6.11.

**A platform which ends within the 24 months of an LTS line** is not dropped
without a replacement. Whose successor is a new minor release of the distribution
(openSUSE Leap), is replaced:

- Its successor within the same major release of the distribution (Leap 16.1 for
  Leap 16.0) is added to the line by a patch release, at least 3 months before the
  end, built and tested as the others.
- The end is announced in [changelog.md](changelog.md) and here with that release.
- Until its end the old one gets packages of each patch release, afterwards none.
  Packages which are published stay.
- Users upgrade the distribution, then openvocs to the packages of the new one:
  the version of a package tells the distribution (`.lp160`, `.lp161`), and that of
  the new one counts as newer.

Whose successor is a new major release (Debian 14 for Debian 13), stays supported
until the end of the line, as long as its vendor or the LTS team of the vendor
publishes security updates: a new major release has other libraries, and comes with
a new minor release of openvocs, not with a patch release.

For `4.8`, whose 24 months go beyond both dates, this concerns openSUSE Leap 16.0 (replaced by 16.1 before 2027-10-31) and Debian 13
(stays, with the updates of the Debian LTS team from 2028-08-09 on).

**Libraries of the distribution.** openvocs does not ship OpenSSL, libsrtp2, Opus and the
other libraries it uses: they are packages of the distribution, which publishes their
security updates. Install these as well, and restart the services afterwards.

- **Ubuntu:** `libsrtp2`, which decrypts the audio from the network, is part of
  `universe`. Canonical assures security updates for it with
  [Ubuntu Pro](https://ubuntu.com/pro) only (`esm-apps`). Running openvocs on Ubuntu
  is supported with Ubuntu Pro enabled; without it you have to follow the security
  notices of libsrtp2 yourself.

**ARM (`aarch64`).** openvocs can be built and run there, and bugs are fixed. There are
no official packages, no jobs of the CI, and no baseline of the ABI: that a module runs
with the whole line `4.8.x` is assured for `x86_64` only. On ARM build your modules anew
with each update of openvocs.

### Web clients (browsers)

- **Firefox** (current ESR and latest stable): tested and recommended.
- **Chromium-based browsers** (current stable): best-effort support.

### Development platforms

- **macOS** (Apple Silicon / Intel): supported for local development and unit
  testing (`ov_os_macOS` / `kqueue`), not as a production server platform.

## Security fixes

Do **not** open public issues, pull requests, or discussions for undisclosed
security vulnerabilities. Follow [docs/CVD_POLICY.md](docs/CVD_POLICY.md) and
send reports to `security@spacecomms.com`.

Security fixes are applied to `development` and backported to all active LTS
support branches (`support/<major>.<minor>`), as well as any Extended LTS lines
under active commercial agreements. For architecture-level security controls and
hardening guidance, see [docs/SECURITY.md](docs/SECURITY.md).

## Before opening an issue

To help maintainers reproduce and diagnose a problem quickly, please include:

1. **Version:** exact Git tag (`v4.6.1`), package version (`dpkg -l 'openvocs*'`,
   `rpm -qa 'openvocs*'`), or Git commit hash.
2. **Environment:** OS/distribution and version, CPU architecture, systemd
   version, and browser name/version (for web client issues).
3. **Configuration:** minimal sanitized configuration demonstrating the issue —
   **strip all passwords, private keys, certificates, LDAP credentials, and
   session tokens** before posting.
4. **Logs:** relevant excerpts from `journalctl -u 'ov_cc*'` (all services, or
   the one concerned) and/or `ov_cc_log`.
5. **Reproduction steps:** exact steps or test case to trigger the issue,
   expected behaviour, and actual behaviour.

## Related documents

- [RELEASE_POLICY.md](RELEASE_POLICY.md) — Semantic Versioning, LTS lifecycle,
  ABI guarantees, and signed Git tag verification
- [docs/CVD_POLICY.md](docs/CVD_POLICY.md) — Coordinated Vulnerability
  Disclosure policy and response targets
- [docs/SECURITY.md](docs/SECURITY.md) — Security architecture and deployment
  hardening
- [CONTRIBUTING.md](CONTRIBUTING.md) — Build, test, CI checks, and merge request
  guidelines
- [abi/README.md](abi/README.md) — Shared library symbol visibility and ABI
  verification
- [changelog.md](changelog.md) — Version history
- [docs/Upgrade.md](docs/Upgrade.md) — Updates from earlier releases
