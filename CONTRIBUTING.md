# Contributing to openvocs

## Set up

```bash
source env.sh
scripts/install_hooks.sh
```

`scripts/install_hooks.sh` makes git use the hooks of `scripts/hooks`:

| hook         | checks                                                        |
|--------------|---------------------------------------------------------------|
| `pre-commit` | no whitespace errors and conflict markers, at most 40 files, no files of `build/` |
| `pre-push`   | `scripts/ci.sh plain`, `js`, `doc` and `lint` on each pushed commit, in a worktree of its own |

`OV_COMMIT_MAX_FILES=0 git commit` allows a large commit once,
`OV_PRE_PUSH=skip git push` pushes once without the tests,
`OV_PRE_PUSH=asan git push` runs the tests with the sanitizers.

The hook skips `js` and `doc` without their tools or with another doxygen than
the CI, and tells so. `lint` needs cppcheck and the clang-tidy of the CI (18);
without them only `lint-scripts` runs, the part which builds nothing. A tool
which crashes is run once more, and is no finding.

No test may depend on the rights of the files of the checkout: the GitLab
runner checks out with umask 0. The hook makes the files of its worktree
writable for everybody (`CI_CHECKOUT_RIGHTS=open`), such a test fails there.
The CI takes these rights from its checkout first (`private`), as in an
ordinary clone.

## The steps of the CI

All steps run the same way on a developer machine as in the pipeline
(`.gitlab-ci.yml`):

| step                       | what                                                       |
|----------------------------|------------------------------------------------------------|
| `scripts/ci.sh plain`      | build, all tests                                           |
| `scripts/ci.sh asan`       | the same with AddressSanitizer and UndefinedBehaviorSanitizer |
| `scripts/ci.sh tsan`       | the tests of the threaded libraries with ThreadSanitizer   |
| `scripts/ci.sh lint`       | clang-tidy and cppcheck, layers of the libraries           |
| `scripts/ci.sh lint-scripts` | the part of `lint` which builds nothing: layers, shellcheck, the tests of the scripts |
| `scripts/ci.sh fuzz [s]`   | each parser for s seconds (nightly pipeline: 20 minutes)   |
| `scripts/ci.sh doc`        | API documentation (doxygen) to `build/doc/html`            |
| `scripts/ci.sh conformance`| TOML and YAML parsers against toml-test and yaml-test-suite |
| `scripts/ci.sh coverage`   | lines and branches the tests run, for each library         |
| `scripts/ci.sh smoke`      | each service starts and ends, the daemons get their configuration from `ov_cc` |
| `scripts/ci.sh e2e`        | all services together, with voice clients without a browser: login, loops, audio, services which are gone |
| `scripts/ci.sh mixed`      | the same with `ov_cc` of the last release and the other services of the present tree, and the other way round |
| `scripts/ci.sh soak [min]` | the services run for some time (default 30 minutes), clients come and go: memory, threads, file descriptors and logs may not grow |
| `scripts/ci.sh abi`        | exported symbols, the comparison with the ABI of the `.0` release of an LTS line, and a module which runs with several patch releases |
| `scripts/ci_docker.sh [image]` | build, tests, services and package within containers of Ubuntu, Debian and openSUSE Leap |

A pipeline runs for each push, and nightly on `development`: a pipeline
schedule of GitLab ("Nightly: fuzz-long, fault", cron `0 0 * * *`, time zone
Europe/Berlin) starts it at 0:00. Only that one runs the jobs `fuzz-long` (each
parser for 20 minutes), `fault` (`scripts/ci.sh fault`, hours) and `soak` (2
hours); it runs the tests as well, but builds no packages. A branch
`support/<line>` gets a schedule of its own, see
[RELEASE_POLICY.md](RELEASE_POLICY.md), section 8. The schedule is a setting of the GitLab
project, not of this repository: Build > Pipeline schedules. In another project
(a fork) it is to be created there: New schedule, interval pattern `0 0 * * *`,
the time zone, target branch `development`, no variables, Activated.

`scripts/ci_packages.sh` installs the packages needed, for each distribution.
Whoever needs another library adds it there, and to the lists in
`resources/debian` (a directory for each package: software, services, config) and
`resources/suse`. The packages of openvocs find the
libraries they depend on by themselves: `dpkg-shlibdeps` for .deb, `rpmbuild`
for .rpm.

A step fails for each failing test which is not listed for it in
`scripts/ci_known_failures.txt`. Nothing is added there to make a
pipeline green: a new failure is fixed.

`scripts/ci_clang_tidy_known.txt` lists the findings of clang-tidy not fixed
yet. A new finding fails `lint`, as does one fixed and still listed: the list
only shrinks. Where the code is right, the finding is marked with
`NOLINT(<check>)` and the reason. A library includes only libraries before
it in `OV_LIB_DIRS` of `src/lib/makefile` (`scripts/check_dependencies.py`).

`scripts/ci_doc_known.txt` does the same for the warnings of doxygen, per
header: a new public function, type or macro is documented.

`scripts/ci_coverage_min.txt` holds the minimum coverage. It is raised when
the coverage rises, and never lowered. The pipeline runs `coverage` in four parts
(`scripts/ci.sh coverage 1/4`), `coverage-report` adds them up.

After the packages are built, the job `update` installs those of the last
releases (`scripts/ci_former_releases.txt`), updates them to the new ones and goes
back, with a DB and a changed configuration (`scripts/ci_update_test.sh`).

## Before a commit

- `scripts/ci.sh plain` passes (the `pre-push` hook makes sure).
- A change of memory handling, ownership or callbacks:
  `scripts/ci.sh asan` passes as well.
- A change of a parser: its fuzzer (`test/fuzz/<library>`) runs for some
  minutes: `scripts/ci.sh fuzz 300`.
- New code comes with its test (`<source>_test.c`).

## Locks

`ov_thread_lock_lock()` waits for a lock as long as it takes; each timeout of
the lock it waited logs a warning (a deadlock?). It fails only for a misuse:
no lock, or the lock already held by the calling thread. Whatever must be
done under a lock - changing or reading state whose result counts - uses it.

`ov_thread_lock_try_lock()` gives up after the timeout. It is for work which
may be skipped while the lock is busy: a timer which comes again, a frame of
audio. A caller which fails or reports success without the lock is a bug: a
busy lock silently dropped a send, a login, a reconnect.

## Commits

- One commit is one change: a fix, a feature, a move. A reviewer reads it in
  one go, and `git revert` takes back exactly that change.
- Stage what belongs to the change, by path: `git add <paths>`, not
  `git add -A` or `git commit -a`. Work in progress of something else stays
  unstaged.
- The message says what changed and why; the first line is a summary of at
  most 72 characters.

## Merge requests

`main`, `development` and `support/*` change only by merge request. The project
settings of GitLab to do so:

- Settings > Repository > Protected branches: `main`, `development` and
  `support/*`, allowed to push: no one, allowed to merge: Maintainers.
- Settings > Merge requests:
  - Pipelines must succeed
  - All threads must be resolved
- Settings > Merge requests > Approval rules: one approval, not by the
  author (Prevent approval by author). This needs a second maintainer: what is
  practised today is told in [RELEASE_POLICY.md](RELEASE_POLICY.md), section 3.
- `.gitlab/CODEOWNERS` names who approves changes of the core libraries
  (`src/lib/ov_base`, `ov_value`, `ov_net`, `ov_io`, ...).

## Releases

Official releases use signed, annotated Semantic Versioning tags (`vX.Y.Z`) and
follow the lifecycle and verification rules in
[RELEASE_POLICY.md](RELEASE_POLICY.md) and [SUPPORT.md](SUPPORT.md). Use
`scripts/release_tag.sh check`, `scripts/release_tag.sh create`, and
`scripts/release_tag.sh verify` (or `make release-tag-check` /
`make release-tag-verify TAG=vX.Y.Z`) to cut and verify release tags.
