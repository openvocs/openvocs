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
| `pre-push`   | `scripts/ci.sh plain` on each pushed commit, in a worktree of its own |

`OV_COMMIT_MAX_FILES=0 git commit` allows a large commit once,
`OV_PRE_PUSH=skip git push` pushes once without the tests,
`OV_PRE_PUSH=asan git push` runs the tests with the sanitizers.

## The steps of the CI

All steps run the same way on a developer machine as in the pipeline
(`.gitlab-ci.yml`):

| step                       | what                                                       |
|----------------------------|------------------------------------------------------------|
| `scripts/ci.sh plain`      | build, all tests                                           |
| `scripts/ci.sh asan`       | the same with AddressSanitizer and UndefinedBehaviorSanitizer |
| `scripts/ci.sh tsan`       | the tests of the threaded libraries with ThreadSanitizer   |
| `scripts/ci.sh lint`       | clang-tidy and cppcheck, layers of the libraries           |
| `scripts/ci.sh fuzz [s]`   | each parser for s seconds (scheduled pipelines: one hour)  |
| `scripts/ci.sh doc`        | API documentation (doxygen) to `build/doc/html`            |
| `scripts/ci.sh conformance`| TOML and YAML parsers against toml-test and yaml-test-suite |
| `scripts/ci.sh coverage`   | lines and branches the tests run, for each library         |
| `scripts/ci.sh smoke`      | each service starts and ends, the daemons get their configuration from `ov_cc` |
| `scripts/ci.sh e2e`        | all services together, with voice clients without a browser: login, loops, audio, services which are gone |
| `scripts/ci_docker.sh [image]` | build, tests, services and package within containers of Ubuntu, Debian and openSUSE Leap |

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
the coverage rises, and never lowered.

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

`main` and `development` change only by merge request. The project settings
of GitLab to do so:

- Settings > Repository > Protected branches: `main` and `development`,
  allowed to push: no one, allowed to merge: Maintainers.
- Settings > Merge requests:
  - Pipelines must succeed
  - All threads must be resolved
- Settings > Merge requests > Approval rules: one approval, not by the
  author (Prevent approval by author).
- `.gitlab/CODEOWNERS` names who approves changes of the core libraries
  (`src/lib/ov_base`, `ov_value`, `ov_net`, `ov_io`, ...).
