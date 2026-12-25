<!--
SPDX-FileCopyrightText: 2026 Spacecomms GmbH
SPDX-License-Identifier: Apache-2.0
-->

# Release Policy — OPENVOCS® community

This document defines versioning, branching, Long-Term Support (LTS) guarantees,
ABI stability, cryptographic release signing, and the release procedure for
OPENVOCS® (`community`).

For user-facing support channels, supported platforms, and the live support
table, see [SUPPORT.md](SUPPORT.md).

## 1. Semantic Versioning

OPENVOCS® follows [Semantic Versioning 2.0.0](https://semver.org/):
`MAJOR.MINOR.PATCH` (with optional pre-release identifiers such as
`MAJOR.MINOR.PATCH-rc.1`).

The authoritative source of the version number in the tree is
[makefiles/makefile_version.mk](makefiles/makefile_version.mk)
(`OV_VERSION_MAJOR`, `OV_VERSION_MINOR`, `OV_VERSION_PATCH`).

| Increment | When it is bumped | Compatibility guarantee |
|---|---|---|
| `MAJOR` | Breaking changes to wire protocols, or incompatible configuration/database schema changes: the daemons, clients and files of two versions of one `MAJOR` work together | May require migration steps documented in [changelog.md](changelog.md) |
| `MINOR` | New features, new configuration keys with safe defaults, or cutting a new LTS baseline. The ABI/API of the C libraries and the one of the plugins (`OV_APP_PLUGIN_VERSION`) may change with it: what is built with the headers of another `MINOR` is built again | Backwards-compatible within the same `MAJOR` unless noted in upgrade notes. The ABI is kept within one `MINOR` only (the soname of the libraries names it) |
| `PATCH` | Backwards-compatible bug fixes, hardening, and security patches only | Strictly backwards-compatible: zero ABI breaks (`make abi-check`), no `OV_APP_PLUGIN_VERSION` bumps, no breaking config changes. In an LTS line nothing is added either, see [section 6](#6-patch-releases-of-an-lts-line) |

### Git tag format

Every official release is tagged with a **signed, annotated SemVer Git tag**. The first
one is `v4.6.1`; `4.6.2`, `4.6.4` and `4.6.7` to `4.6.11` have none, only
their section in [changelog.md](changelog.md):

- Stable release: `v<MAJOR>.<MINOR>.<PATCH>` (for example, `v4.6.1`)
- Pre-release / release candidate: `v<MAJOR>.<MINOR>.<PATCH>-rc.<N>` (for
  example, `v4.8.0-rc.1`)

Lightweight tags and unprefixed version tags are not valid release tags. Legacy
tags created before this policy (`release2.0.1`, `gsoc_release_*`, etc.) are
kept for historical reference only.

### Satellite modules

External OPENVOCS® repositories (`pro`, `sip_gateway`, `pbx`, `recorder`,
`ed137`, `logbook`, `turn-server`, `alsa_gateway`) maintain their own SemVer
versions in their respective `makefiles/makefile_version.mk` (derived via
[makefiles/makefile_module_version.mk](makefiles/makefile_module_version.mk))
and pin a compatible `community` commit/tag via Git submodule.

They do not follow the number of `community`. What counts for an installation is the
version of `openvocs-common` their packages require. A minor release line of a module
belongs to one line of `community`: it gets bug fixes only, and the next minor release
of the module comes with the next one of `community`. **Planned, nothing of it is
released yet:**

| Line of the module | Line of `community` | Requires | Support |
|---|---|---|---|
| `1.0.x` | the one patch release it was built with | `openvocs-common` of this patch only | until the line `1.1` is released |
| `1.1.x` | `4.8` (planned LTS line) | `>= 4.8.0`, `<< 4.9` | bug fixes and security patches as long as `4.8` |
| `1.2.x` | `4.9` | the one patch release it was built with, as `4.9` is not planned as an LTS line | until the next minor release |

The shared libraries of a module are named by its own major and minor version
(`libov_<name>1.so.1.1`), as those of `community` by theirs (`libov_<name>2.so.4.8`):
two lines of a module are built with different libraries of `community`.

## 2. Branching & LTS Support Model

### Branches

- `development` — Protected integration branch where all new work lands via
  reviewed merge requests (`CONTRIBUTING.md`).
- `main` — Protected branch pointing to the latest stable release.
- `support/<major>.<minor>` — Dedicated maintenance branch for each designated
  LTS release line, created from its `.0` tag
  ([section 7](#7-cutting-the-lts-line-48)). Only bug fixes, security patches, and
  packaging fixes are merged to a support branch, each one from `development`
  ([section 6](#6-patch-releases-of-an-lts-line)).

### Support lifecycle

- **Designated LTS lines:** Receive **24 months** of active community bugfix and
  security maintenance from the initial `.0` release date.
  - `4.8` is the planned one, from `v4.8.0` on. Until then there is none.
- **Standard (non-LTS) minor releases:** Receive fixes until superseded by the
  next minor release.
- **Commercial Extended LTS:** Extended security maintenance beyond 24 months
  for designated LTS lines is available from Spacecomms GmbH
  ([SUPPORT.md](SUPPORT.md)).

### Security patches

Security vulnerabilities are handled under
[docs/CVD_POLICY.md](docs/CVD_POLICY.md) (response targets: critical within 30
days, high within 60 days, medium/low within 90 days or the next release).
Confirmed fixes are released as patch versions (`vX.Y.Z`) on every active LTS
support branch in parallel with `development`.

## 3. ABI, Build & Packaging Guarantees

Within a supported LTS line (`support/<major>.<minor>`):

1. **Symbol visibility & ABI gate:** All shared libraries (`libov_*.so`) are
   compiled with `-fvisibility=hidden` and checked by `make abi-check` /
   `scripts/ci.sh abi` ([abi/README.md](abi/README.md)). Patch releases must not
   break the exported ABI of `libov_*.so` or change `OV_APP_PLUGIN_VERSION`; the only
   exception is 7. below.
   The libraries are compared with the baseline of the `.0` release
   (`abi/x86_64`): a function which is gone, another parameter, a struct of a
   public header which grew or whose members moved fail the pipeline. That is each
   type of the public headers, those of plugins included, whether a library uses it
   or not. The helpers of the tests (`libov_test`, headers which are not installed)
   are no part of it.
   `scripts/release_tag.sh` tags no release of such a line without it.
   - *Reserved room:* configs and tables of callbacks which a caller allocates
     have `reserved` members. A patch release may use some of them, if 0 or `NULL`
     there means the behaviour of the releases before. It is noted with the reason
     in [abi/abignore](abi/abignore) and by an entry `ABI:` of the changelog.
     Callers initialize these structs with zeros (`= {0}`). A module which is to run
     with the whole line may not depend on such a member: the releases before
     ignore it.
   - *Nothing is added:* a patch release has no new public function, variable,
     library, type, macro or value of an enum, and changes no macro, no inline function
     and no include of a public header. A module built with it
     would not run with the releases before. The job `abi` fails for each of them.
     A fix which needs a new function keeps it within its library (`static`, or in
     a header of `src/`). If another library of openvocs has to call it, it is named
     `ov_<library>_internal_<what>`, exported with `OV_EXPORT` and declared in no
     public header: the packages `openvocs-*` are always of one build, and no module
     knows it. Anything else comes with the next minor release. An exception needs an
     entry with the reason in [abi/abignore](abi/abignore).
   - *Names of the libraries:* the soname has the minor release (`libov_base2.so.4.8`),
     as the ABI is kept within it only. A program or plugin built with
     another minor release does not start with the libraries of `4.8` and names the one
     which is missing, instead of using structs of another layout.
   - *Packages of the modules* are built once for the line: built with any `X.Y.Z`
     they require `openvocs-common` from `X.Y.0` up to the next minor release, and
     run with each patch release, earlier or later
     ([src/service/ov_cc/MODULES.md](src/service/ov_cc/MODULES.md) is about their
     pages). This rests on the two rules above, and is tested
     (`scripts/test_module_line.sh`). A new minor release needs new packages of the
     modules. In a line which is none with long term support they require the patch
     they were built with.
2. **Reproducible builds:** Binary build timestamps and package file mtimes are
   anchored to `SOURCE_DATE_EPOCH` (derived from the tagged commit's timestamp
   in [makefiles/makefile_version.mk](makefiles/makefile_version.mk)). The images of
   the CI are pinned by their digest, but the compiler and libraries installed there are
   the current ones of the distribution: the same bytes come from the same versions of
   them only.
3. **Signed packages & repositories:** Release `.deb` and `.rpm` packages,
   `SHA256SUMS`, and APT/RPM repository metadata are GPG-signed using
   [scripts/sign_packages.sh](scripts/sign_packages.sh) and
   [scripts/build_repo.sh](scripts/build_repo.sh). The package job
   ([scripts/ci_package.sh](scripts/ci_package.sh)) verifies the signed
   repositories against the published public release key when
   `OV_RELEASE_KEYRING` names it (e.g. a CI file variable holding the key
   published on the download server): `build_repo.sh verify-apt|verify-rpm
   --keyring "$OV_RELEASE_KEYRING"`. Without it, the repositories are only
   verified against the key they export themselves, which proves the
   signatures match that key, not that it is the release key. Set it for
   release pipelines; a variable which names no file fails the job, and so
   does a tag of an LTS line without it.
4. **SBOM:** Every package build publishes a CycloneDX SBOM (`make sbom`,
   `*.cdx.json`) alongside the distribution packages.
5. **What was accepted stays accepted:** A patch release does not refuse a
   configuration, a file, a file mode, an owner or a message which an earlier
   release of its line accepted. Is it to be refused, the patch release logs a
   warning which tells what to change, and the next minor release refuses it.
   The only exception is a hole which can be exploited and cannot be closed
   otherwise: then the release has an upgrade note in
   [docs/Upgrade.md](docs/Upgrade.md), with a command which finds what is
   concerned. The reference for `4.8` are the configurations `4.8.0` accepts: they
   work unchanged with each `4.8.x`. Those of releases before may be refused
   ([docs/Upgrade.md](docs/Upgrade.md)).
6. **Written formats are frozen:** DB, sessions, config store, log store,
   recordings and the messages between the services stay as they are written by the
   `.0` release. Each patch release of the line reads what any other one wrote, so
   going back works ([docs/Installation.md](docs/Installation.md), section 11),
   and services of different patch releases work together (job `mixed`).

7. **Emergency: a hole which cannot be closed without a break of the ABI.** A patch
   release may break the ABI only if the hole can be exploited, is of severity High or
   Critical, and there is no other way: neither reserved members nor a function within
   the library. Then:
   - The entry of the changelog begins with `ABI:` and tells what is broken and why no
     other way was found. [docs/Upgrade.md](docs/Upgrade.md) tells which modules are
     concerned and how to update. The exception is noted in [abi/abignore](abi/abignore).
   - The modules of openvocs are built anew and published at the same time.
   - The packages do not install together with modules built before: `openvocs-common`
     has `Breaks` (deb) or `Conflicts` (rpm) with their former versions, and the new
     modules need at least this patch release.
   - Whoever builds modules of their own has to build them anew. The announcement of
     the release says so first.

### Severities in the changelog

An entry which fixes a finding of severity Medium or higher ends with it:
`(Medium)`, `(High)`, `(Critical)`. An entry without one is of low severity or no
finding. The release notes of a patch release for an LTS line name the highest one,
which tells how soon to update. An entry about the ABI begins with `ABI:`.

- **Critical:** without a login: code of the attacker, or all of the data.
- **High:** a login is passed by or rights are gained, voice or secrets are
  disclosed, a service can be ended from the network.
- **Medium:** the same under conditions which are rare or need a login; a loss of
  data; a service which fails in operation.
- **Low:** anything else.

### Reviews: what is practised

[CONTRIBUTING.md](CONTRIBUTING.md) asks for an approval by somebody else than the
author. Today one maintainer writes nearly all changes, merges and tags them: an
approval by a second person is **not** practised, and nobody should
rely on it. Instead there are the pipeline (tests with sanitizers, fuzzing, fault
injection, static analysis) and reviews with AI tools before a release, whose
findings are in the changelog. Both find defects, but do not replace the view of a
second person. For an LTS line the changes of the core libraries
(`.gitlab/CODEOWNERS`) are to be approved by one as soon as there is one; until
then this paragraph stays.

**Open: a deputy.** One person is the only owner in `.gitlab/CODEOWNERS`, has the only
key in [.allowed_signers](.allowed_signers) and the key of the packages. If this person is not available, nobody makes a patch release, a critical one
included, for the 24 months an LTS line promises. Who else gets a key for tags, and access
to the key of the packages and its revocation certificate, is not decided yet.

## 4. Cryptographic Tag Signing & Verification

All official release tags (`vX.Y.Z`) must be **annotated** and
**cryptographically signed** (`git tag -s`).

### Signing methods

- **SSH signing (`gpg.format=ssh`, default):** Maintainers sign release tags
  with Ed25519 SSH keys registered in [.allowed_signers](.allowed_signers) at
  the repository root and uploaded as signing keys on GitLab and GitHub.
- **OpenPGP / GPG signing (`gpg.format=openpgp`):** Supported for maintainers
  and release environments using OpenPGP keys (the same trust model used for
  `.deb`/`.rpm` and APT/RPM repository signing).

### One-time maintainer setup (SSH signing)

```bash
git config gpg.format ssh
git config user.signingkey ~/.ssh/id_spacecomms.pub
git config gpg.ssh.allowedSignersFile .allowed_signers
git config tag.gpgSign true
```

To enable SSH signing across all repositories, pass `--global` (keeping
`gpg.ssh.allowedSignersFile` pointed to the repository's `.allowed_signers` or
a shared allowed-signers file).

### Verifying a release tag

Using the helper script (checks SemVer format, annotated tag object,
`makefiles/makefile_version.mk` match, and cryptographic signature):

```bash
scripts/release_tag.sh verify v4.6.1
```

Or directly with `git`:

```bash
# SSH-signed tag (using the repository's .allowed_signers)
git -c gpg.ssh.allowedSignersFile=.allowed_signers tag -v v4.6.1

# OpenPGP-signed tag (after importing the maintainer's public GPG key)
git tag -v v4.6.1
```

In GitLab CI, every pushed `v*` tag triggers the `release-tag` job
(`.gitlab-ci.yml`), which runs `scripts/release_tag.sh verify "$CI_COMMIT_TAG"`
to reject unsigned, lightweight, malformed, or version-mismatched tags.

### Key management & rotation

- Authorized Git tag signing keys are tracked in
  [.allowed_signers](.allowed_signers) with `namespaces="git"`. Changes to
  `.allowed_signers` require a reviewed merge request with maintainer approval
  on protected branches.
- When retiring a key, add a `valid-before="YYYYMMDDHHMMSS"` restriction in
  `.allowed_signers` rather than deleting the entry immediately, so historical
  tags remain verifiable while new signatures with the retired key are rejected.
- Git tag signing keys (SSH) are kept separate from APT/RPM package archive
  signing keys (GPG).

## 5. Release Checklist

Before creating a release tag `vX.Y.Z`:

1. **Bump version & metadata:**
   - Update `OV_VERSION_MAJOR`, `OV_VERSION_MINOR`, `OV_VERSION_PATCH` in
     [makefiles/makefile_version.mk](makefiles/makefile_version.mk). The version the
     web client shows (`src/HTML/VERSION.js`) is made of it by the build.
   - Add the `## Version X.Y.Z - YYYY-MM-DD` section to
     [changelog.md](changelog.md) (including any upgrade notes).
   - Update the header version/date in [README.md](README.md).
   - Update the supported versions table in [SUPPORT.md](SUPPORT.md) when
     opening or retiring a release line.
2. **ABI baseline (`.0` of an LTS line only):** see
   [section 7](#7-cutting-the-lts-line-48). The line must be in
   [abi/lts_lines](abi/lts_lines) and its baseline committed *before* `X.Y.0` is
   tagged: packages of modules built with a line which is not named there are pinned
   to one patch, and nothing tells that later patches have the same ABI.
   `scripts/release_tag.sh` refuses the tag of an LTS line without its baseline,
   and tells for each other `.0` release that it is of no LTS line.
3. **Verify CI gates:**
   - Ensure the merge request pipeline is green across `plain`, `asan`, `tsan`,
     `lint`, `abi`, `doc`, `conformance`, `smoke`, `e2e`, `distro`, `js`,
     `nullargs`, `coverage-report`, `fuzz`, `mixed`, `package`, and `update`.
   - For an LTS line: look at the last nightly pipeline of its branch
     (`fuzz-long`, `fault`, `soak`).
   - Set the version of the last release in
     [scripts/ci_former_releases.txt](scripts/ci_former_releases.txt) (which ones stay
     there is told in it).
4. **Create and verify the signed SemVer tag:**
   ```bash
   scripts/release_tag.sh create vX.Y.Z
   ```
   The script checks that the working tree is clean, the tag matches SemVer and
   `makefiles/makefile_version.mk`, `changelog.md` and `README.md` are updated,
   and that the latest GitLab pipeline of `HEAD` succeeded, creates a signed
   annotated tag, and immediately verifies the signature.

   The pipeline is read with [glab](https://gitlab.com/gitlab-org/cli)
   (`glab api projects/<project>/pipelines?sha=<HEAD>`, `glab auth login`
   once). The project is `OV_RELEASE_PROJECT` (default
   `openvocs/community/backend`, URL-encoded), not the one glab would take
   from one of several remotes (`:id`); the host is the one of the GitLab
   remote. The tag is refused if
   glab is missing or not logged in, if `HEAD` has no pipeline (push it
   first), or if its latest pipeline is not `success` (running, failed,
   canceled). The nightly pipeline does not count, as it has other jobs: neither a
   green one instead of that of the push, nor a red one, which is told as a warning.
   `X.Y.0` of an LTS line also needs its release candidate, see
   [section 7](#7-cutting-the-lts-line-48). `--force` tags anyway and prints a
   warning; use it only when the pipeline cannot be read and the gates of step 3
   were checked by hand.
   `OV_RELEASE_GLAB` names another glab command (the self-test
   `scripts/test_release_tag.sh` uses a fake one).
5. **Publish:**
   - Push the tag to `origin` (`git push origin vX.Y.Z`). The branch is there already:
     what is tagged is the merge commit of its merge request, and nobody pushes to a
     protected branch. `main` follows by a merge request from `development`.
   - Mirror both to GitHub (`git push github <branch> vX.Y.Z`).
   - The jobs `package-release` of the tag pipeline make `dist/<distribution>/`:
     `.deb`/`.rpm` packages, SBOM (`*.cdx.json`), `SHA256SUMS`, the signatures and
     the APT/RPM repository. The artifacts do not expire. Confirm that no log
     says `UNSIGNED` (for an LTS line the job fails then).
   - Wait until the whole pipeline of the tag is green, then start its job `publish` by
     hand (it cannot be started before each other job passed): it puts them to the
     package registry of the project (Deploy > Package registry, `openvocs`,
     version `X.Y.Z`). It refuses unsigned packages and to replace a file, and needs
     no credentials but the token of the job. The registry has the files of
     `dist/<distribution>/`, not the directory `repo/` of the APT/RPM repository, which is
     in the artifacts only: there is no public repository.
   - Update satellite modules (`pro`, `sip_gateway`, etc.) to the released
     `community` commit where applicable.

## 6. Patch releases of an LTS line

After `X.Y.0` the line gets patches only, and only if something is wrong.

| Allowed | Not allowed, comes with the next minor release |
|---|---|
| a fix of a bug, with a test which fails without it | features, also small ones and those which are off by default |
| a fix of a security finding, with a test | a new key of a configuration which is required, or changes what happens without it |
| a build or package fix; the successor of a platform ([SUPPORT.md](SUPPORT.md)) | another default |
| an update of a bundled dependency for such a fix | another format of a file, of the DB or of a message |
| corrections of the documentation | public functions, macros, values of enums, `OV_APP_PLUGIN_VERSION` (but for an emergency: section 3, 7.) |
| a warning that the next minor release refuses something | refusing what was accepted (section 3, 5.) |

**An inline function of a public header** is compiled into the modules: one built before
keeps the former body, whatever is installed. So `abi-check` fails for a changed body (not
for comments and whitespace). A fix of a bug there needs an entry `[allow_api]` with the
reason in [abi/abignore](abi/abignore): the former and the new body work with the libraries
of the whole line. The changelog tells which modules have to be built again to get the fix.

**The way of a fix: `development` first**, then `support/X.Y`. So no fix is lost in the
next minor release, and the nightly tests have seen it.

1. Merge request to `development` with the test and an entry in the changelog.
2. A branch from `support/X.Y`, `git cherry-pick -x <commit>`: `-x` notes the commit of
   `development` in the message. If the code differs there the message says what was
   changed. Merge request to `support/X.Y`.
3. Two exceptions: a bug which `development` does not have (any more) is fixed on
   `support/X.Y` only, and the message says why. A security finding under embargo is
   merged to both at the same time.

`scripts/check_support.sh`, part of the job `lint`, checks each commit and merge request
of `support/X.Y`: the version is one of the line, the line is in `abi/lts_lines`, the
baseline is the one of `X.Y.0`, the changelog has an entry and none below `ADDED`.
All other jobs are those of `development`, nightly ones included.

**A patch release** `X.Y.Z` is made as told in [section 5](#5-release-checklist), on
`support/X.Y`. Critical and high findings: at once. Others: together, when there are
some. The template of its changelog (without a section which would be empty):

```
## Version X.Y.Z - YYYY-MM-DD

Patch release of the LTS line X.Y. Highest severity: High (or: no security fix).
Update: packages of all hosts, then `systemctl restart openvocs.target`, and
`systemctl restart ov_cc_interconnect.target` where the interconnect is installed. Modules
need no new packages. Going back to each X.Y.x works.

### FIXED

- <library or service>: what went wrong, for whom, and what happens now. (High)

### CHANGED

- <what is only different>, or a new platform.

### UPDATE

- <only if the operator has to do something: the command which finds and repairs it>
```

Then the section is copied to the changelog of `development`, so it has all releases.

**How long:** 24 months from the date of `X.Y.0`, on the platforms and until the dates
in [SUPPORT.md](SUPPORT.md). The last patch release says that it is the last one.

**Modules** (`pro`, `sip_gateway`, `pbx`, `recorder`, `ed137`, `logbook`, `turn-server`,
`alsa_gateway`) take the tag `vX.Y.0` as commit of their submodule `community`, or any
later tag of the line: the packages work with all of it. Their versions are in
[section 1](#satellite-modules). A patch release of
community needs nothing of them. A module has patch releases of its own, when it has
a bug of its own.

## 7. Cutting the LTS line 4.8

In this order. The criteria are in [SUPPORT.md](SUPPORT.md): all of them have to be met
before `v4.8.0` is tagged (step 7), not before the release candidate (step 4). Some can be
met with a candidate only: its signed packages, and the 72 hours of step 5.

1. **Last changes in.** What changes public structs (the reserved members), removes
   something or refuses something is merged: later is too late. No finding of severity
   Medium or higher is open, and the last nightly pipeline is green. The 4 weeks and the
   14 nightly pipelines of the criteria may end after the candidate is tagged.
   `sudo scripts/ci.sh netns` on a Linux host: no job runs these tests, as the containers
   of the runner may not create networks. (In a clone of its own: `build/` belongs to
   root afterwards.)
2. **Settings** of [section 8](#8-settings-of-the-gitlab-project) are there: protected
   tags, the key for the packages. `support/*` is protected before the branch exists.
3. **Version** `4.8.0` in `makefiles/makefile_version.mk`, `changelog.md` and `README.md`,
   by a merge request: nobody pushes to `development`. `4.8` is in
   [abi/lts_lines](abi/lts_lines) already. [SUPPORT.md](SUPPORT.md) stays as it is until
   step 6: there is no release yet, and `4.7` is supported until then.
4. **Release candidate**, of the merge commit of step 3 once its pipeline is green:

   ```bash
   git switch development && git pull --ff-only
   scripts/release_tag.sh create v4.8.0-rc.1 && git push origin v4.8.0-rc.1
   ```

   Its packages are signed (no `UNSIGNED` in the logs of `package-release`) and named
   `4.8.0`. Verify and install them as an operator does
   ([docs/Installation.md](docs/Installation.md), section 5) on each platform. They are
   not published. Those of the release have the same version and a greater number of the
   build, so they are an update of them.

   **Under systemd, on each platform**, in a virtual machine or on a host: the containers of
   the CI have none, `systemd-analyze verify` in the job `package` reads the units only.
   After `ov_config.sh`:

   ```bash
   sudo systemctl enable --now openvocs.target
   systemctl list-units 'ov_cc*'          # all active, ten mixers
   ```

   Two users log in with the voice client, one talks in a loop and the other one hears it.
   Then all of it is restarted, and both are heard again:

   ```bash
   sudo systemctl restart openvocs.target
   systemctl show -p Id -p ActiveEnterTimestamp 'ov_cc*'    # each one is started anew
   systemctl --failed                     # nothing of openvocs
   ```

   What was seen, for each platform, is noted in the merge request of step 6.

   **From here on no source changes**, public headers least of all. If one has to, it is
   merged, and this step and the next ones are done again with `v4.8.0-rc.2`.
5. **72 hours:** start the job `soak-release` of the pipeline of the tag `v4.8.0-rc.1` by
   hand. It is run with the candidate and not with the commit which is tagged as
   `v4.8.0`, which does not exist before step 6. The pipeline stays green if this job
   fails. `scripts/release_tag.sh create v4.8.0` looks for the job itself.
6. **Baseline** of the ABI, once. The job `abi` (Ubuntu 24.04, `x86_64`) of the pipeline
   of the candidate made it, as there is none, and compared the candidate with it (as in
   each pipeline before, where it is thrown away): `build/ci/abi/x86_64/` of its artifacts
   (kept for 4 weeks) goes to `abi/x86_64/`. Or on an `x86_64` host with docker, which is
   the same image:

   ```bash
   scripts/ci_docker.sh --abi-baseline     # writes abi/x86_64/
   ```

   On a branch, with a merge request to `development`:

   ```bash
   git add abi/x86_64
   OV_COMMIT_MAX_FILES=0 git commit -m "ABI baseline of 4.8.0"    # more than 40 files
   ```

   The same merge request enters the release in [SUPPORT.md](SUPPORT.md): the date and the
   end of the 24 months in the table, the end of `4.7`, and that `4.8` is the LTS line in
   the text below it. It corrects the date of the release in `changelog.md`, may correct
   other documentation, and nothing else: only `abi/`, `docs/` and `*.md` may differ from the candidate, which is
   what `release_tag.sh` checks (`git diff --stat v4.8.0-rc.1 HEAD`). With another candidate
   whose public headers differ: `git rm -r abi/x86_64`, and again.
7. **Tag** the merge commit of step 6 once its pipeline is green and all criteria of
   [SUPPORT.md](SUPPORT.md) are met, which is noted in its merge request. The script does
   not check the 4 weeks without a finding and the 14 nightly pipelines:

   ```bash
   git switch development && git pull --ff-only
   scripts/release_tag.sh create v4.8.0 && git push origin v4.8.0
   ```

   Wait until the whole pipeline of the tag is green, with no `UNSIGNED` in the logs of
   `package-release`. Then start `publish`, which cannot be started before.
8. **Branch** `support/4.8` from the tag, in the web interface (Code > Branches > New
   branch, create from `v4.8.0`) or by the API:

   ```bash
   glab api -X POST "projects/openvocs%2Fcommunity%2Fbackend/repository/branches?branch=support%2F4.8&ref=v4.8.0"
   ```

   `git push` cannot create it: nobody may push to `support/*`, which is protected. GitLab
   lets those who may merge there create it, from a commit which is in a protected branch:
   `development` has it.
9. **First commit of `support/4.8`** (merge request): in
   [scripts/ci_former_releases.txt](scripts/ci_former_releases.txt) a line `4.8.0` with its
   commit and `update mixed`; the line of `4.7.0` stays with `update` only, as
   [docs/Upgrade.md](docs/Upgrade.md) promises the direct update from it to each `4.8.x`.
   Version `4.8.1`, an `## Unreleased` section with
   this as its entry.
10. **Schedule** of the nightly pipeline for `support/4.8` (section 8).
11. **`development` goes on with 4.9:** version `4.9.0`, `4.8.0` in
    `scripts/ci_former_releases.txt`. `4.8` stays in `abi/lts_lines`, and `abi/x86_64`
    where it is: the job `abi` tells the differences to it, and does not fail.
12. **Modules:** submodule `community` to `v4.8.0`, version (`1.1.0`, see
    [section 1](#satellite-modules)), tag, packages.
    `Requires: openvocs-common >= 4.8.0, < 4.9` is to be seen in them.
    Packages of modules built with a release candidate have the same bounds, though
    nothing compared its ABI with the baseline: they are for tests, are not published,
    and are built anew with `v4.8.0`.

## 8. Settings of the GitLab project

They are no part of this repository, a maintainer sets them once:

| Where | Name | Value |
|---|---|---|
| Settings > Repository > Protected branches | `support/*` (wildcard) | Allowed to merge: Maintainers. Allowed to push and merge: No one. Allowed to force push: off |
| the same | `development`, `main` | as `support/*` |
| Settings > Repository > Protected tags | `v*` (wildcard) | Allowed to create: Maintainers |
| Settings > Merge requests | Pipelines must succeed | on |
| Settings > CI/CD > Variables | `OV_GPG_PRIVATE_KEY` | output of `gpg --armor --export-secret-keys <id> \| base64 \| tr -d '\n'`. Type Variable, Masked, **Protect variable** on, Expand off, **Environment scope** `release-packages`: only the job `package-release` gets it, no job which runs other code |
| the same | `OV_GPG_PASSPHRASE` | the passphrase, if the key has one. Type Variable, Masked, Protect variable on, Expand off, Environment scope `release-packages` |
| the same | `OV_RELEASE_KEYRING` | Type **File**, Protect variable on, all environments (the job `publish` reads it as well): the public key as it is published (`gpg --armor --export <id>`) |
| the same | `OV_TOML_TEST_URL`, `OV_YAML_TEST_SUITE_URL` | Optional, not protected: a mirror of `toml-lang/toml-test` and of `yaml/yaml-test-suite`, with their tags. The job `conformance` clones both from github.com else, and `publish` waits for it: without them nothing is published while GitHub cannot be reached, or once one is gone. Only the commits named in `test/conformance/run.sh` are used, whatever the mirror has |
| Build > Pipeline schedules | Nightly: support/4.8 | interval pattern `0 12 * * 6` (Saturday noon), time zone Europe/Berlin, target branch `support/4.8`, no variables, Activated. Not at 0:00: `fuzz-long` shares its lanes with the nightly one of `development` |
| Settings > CI/CD > Runners > the runner > Edit | Maximum job timeout | empty, or at least `75h` (`soak-release`). `fault` needs 6 hours. A lower one counts, whatever `.gitlab-ci.yml` says |
| `config.toml` of the runner | `[runners.docker]` `cap_add` | `["SYS_PTRACE"]`: without it the jobs `soak` and `soak-release` cannot read the file descriptors of the services, and fail at their start (`OV_SOAK_FDS=1`) |
| Settings > General > Visibility | Package registry | on, for the job `publish` |

A protected variable is given to pipelines of protected branches and tags only.
With the scope `release-packages` the keys are given to the job `package-release` only:
the packages of `development`, `support/*` and merge requests are unsigned, which the
job `package` tells. The scope is set once the job has this environment on each branch
tags are made of: before, its packages would be unsigned as well.
