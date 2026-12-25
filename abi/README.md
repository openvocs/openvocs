# OpenVOCS ABI Stability & Verification

All OpenVOCS shared libraries (`libov_*.so`) are compiled with
`-fvisibility=hidden`. Only declarations inside public headers
(`src/lib/*/include/*.h`, wrapped with `#pragma GCC visibility push(default)`)
and explicitly annotated plugin entrypoints (`OV_EXPORT`) are exported.

## Commands

- `make abi-visibility` — Audits all built `libov_*.so` libraries for hidden
  symbol hygiene (zero non-`ov_*` / non-`openvocs_*` namespace leaks).
- `make abi-baseline` — Writes the ABI of the build to `abi/<architecture>/`:
  `*.abi` (`abidw`, on Linux with `abigail-tools`), `types.abi` (all types of the
  public headers), `*.syms` (the exported symbols), `api.txt` (macros, values of
  enums, names of types, functions and variables, inline functions, includes),
  `library_only.txt` (the structs nobody but the library
  allocates, by their comment: only these may grow) and `BASELINE` (version, distribution, tool). Run once when
  an LTS line is cut, see [RELEASE_POLICY.md](../RELEASE_POLICY.md), section 7. It
  does not overwrite a baseline.
- `make abi-check` — Runs visibility hygiene and compares the current build with
  the baseline. Each change of what is there fails: a function removed, a
  parameter added, a struct of a public header which grows or whose members
  move. A new function or library is allowed, but not in a line of `lts_lines`
  (nor with `OV_ABI_STRICT=1`): there whatever is new, changed or gone in `api.txt`
  fails as well: a macro, a value of an enum, a type, a prototype, the body of an inline
  function, an include. A module built with a patch release has to run with the
  `.0` release, so nothing it could use is added. The comparison is always the one
  with the `.0` release, never with the patch before.
- `scripts/test_abi.sh` — Tests the check itself with tiny libraries.
- `scripts/test_module_line.sh` — Builds a module (library, program, plugin) with
  `X.Y.0` and with a later patch, and runs each one with both.

## Files

- `lts_lines` — the minor releases with long term support, `4.8` is the first one. For these the
  baseline is required: by the job `abi` on `support/<line>` and for tags, and
  by `scripts/release_tag.sh`.
- `abignore` — changes which are allowed, each with its reason: reserved room
  which was used, a struct of the library which grew at its end, an addition.
  Reserved room of the callbacks within a config has an entry of its own,
  `[allow_nested]`, as abidiff cannot tell it from other changes there. An
  added function has one entry, `[suppress_function]`, for its symbol and its
  prototype. `[allow_api]` is for the text of the headers only, e.g. a fix in an inline
  function: it allows no symbol. That a name is gone is allowed by nothing. The
  names `ov_<library>_internal_<what>` may be added: functions one library of
  openvocs has for another one, in no public header.
- `<architecture>/` — the baseline, from the `.0` release of an LTS line on.

## What the baseline has

- **The types, in `types.abi`.** The `.abi` of a library has the types its functions
  use. The structs a plugin fills or gets (`ov_app_plugin.h`), and those which are given
  as `void *`, are in none of them. So `check_abi.sh` compiles a function for each
  struct, union, enum and typedef of the public headers (`scripts/api_names.py`), and
  takes the ABI of these. A type which is missing there afterwards is an error, for the
  baseline and the check.
- **The values of enums, in `api.txt`:** counted as the compiler does.
- **What only the text of the headers tells, in `api.txt`:**
  - the functions and variables each header declares: a symbol which is still exported,
    but is in no header any more, breaks a module which is compiled;
  - the inline functions, with a hash of their text. Comments and whitespace do not
    count. Their body is compiled into the modules, no library and no symbol tells that
    it changed;
  - the files each header includes: a module may rely on one of them;
  - the condition a macro, a function or an include is within (`#if ...`), as it is
    written. The guard of the header is left out. No compiler is asked: a macro which moved
    into an `#ifdef` is a change, whether it is defined at this platform or not.
- **Not what is for tests only:** `libov_test`, and the headers `make install` leaves out
  (`makefiles/makefile_lib.mk`): `testrun.h`, `ov_test_*.h`, `*_test_interface.h`,
  `ov_mc_test_common.h`, `ov_vocs_test_db.h`. A patch release may change them.
- **Not `libov_source_file`:** the library of `ov_source`, a tool for the development. It
  is in no package.

## One baseline, of one platform

The baseline is made on the platform of the CI job `abi` (Ubuntu 24.04,
`x86_64`), and compared there only:

- A change of the sources changes the layout on each platform. One platform finds
  it, more of them find the same change again.
- Public headers show types of libsrtp2 and OpenSSL. Their layout is the one of
  the distribution, the packages of openvocs are built for each one, and depend on
  the versions of these libraries there. A comparison across distributions would
  tell differences which are none of openvocs.
- The architecture is part of the path: elsewhere `abi-check` finds no
  baseline and compares nothing, unless one is made there.

Another architecture, e.g. for a customer with `aarch64`: `make abi-baseline`
there at the `.0` release, commit `abi/aarch64/`. There is none for `4.8`: the ABI is
assured for `x86_64` only ([SUPPORT.md](../SUPPORT.md)).

## CI Integration

- `scripts/ci.sh abi` runs the self test and the ABI gate locally and in
  `.gitlab-ci.yml`.
- Satellite modules can invoke the same script directly:
  ```bash
  bash "$OPENVOCS_ROOT/scripts/check_abi.sh" check \
      --lib-dir build/lib --headers-dir build/include --baseline-dir abi \
      --version <version of the module>
  ```
  `OV_LTS_LINES=<file>` names the lines with long term support of the module,
  `OV_ABI_CFLAGS` what its headers need to compile besides `build/include` of the module
  and of openvocs.
